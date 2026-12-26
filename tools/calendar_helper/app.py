"""OAuth helper with persistent SQLite sessions; deploy behind HTTPS."""
import os
import re
import secrets
import time
import threading
import sqlite3
import hashlib
from contextlib import contextmanager
from flask import Flask, request, redirect, jsonify, abort
import requests

app = Flask(__name__)
app.config["MAX_CONTENT_LENGTH"] = 4096
CLIENT = os.environ["GOOGLE_CLIENT_ID"]
SECRET = os.environ["GOOGLE_CLIENT_SECRET"]
BASE = os.environ["PUBLIC_BASE_URL"].rstrip("/")
if not BASE.startswith("https://"):
    raise RuntimeError("PUBLIC_BASE_URL must use HTTPS")
SCOPES = "https://www.googleapis.com/auth/calendar.events.readonly"
pairs = {}
DB = os.environ.get('CALENDAR_DB', 'calendar-sessions.sqlite3')
if os.path.exists(DB):
    os.chmod(DB, 0o600)  # Google refresh tokens: the umask below only covers a file made from here on
os.umask(0o077)

@contextmanager
def database():
    # A sqlite3 connection commits or rolls back on context exit, but stays open.
    db = sqlite3.connect(DB)
    try:
        with db:
            yield db
    finally:
        db.close()

with database() as db:
    db.execute('CREATE TABLE IF NOT EXISTS sessions (device TEXT PRIMARY KEY, refresh TEXT NOT NULL)')

def device_key(device):
    return hashlib.sha256(device.encode()).hexdigest()

# Only the Q2 keeps its credential: the table has a hash of it. A key made from the credential therefore keeps
# the tokens in a copy of the database unreadable, and there is no other key to look after.
def scramble(device, nonce, data):
    stream = hashlib.shake_256(b"refresh token" + nonce + device.encode()).digest(len(data))
    return bytes(a ^ b for a, b in zip(data, stream))

def seal(db, device):
    """Encrypt the device's token in place, unless it already is."""
    key = device_key(device)
    row = db.execute('SELECT refresh FROM sessions WHERE device=?', (key,)).fetchone()
    if row and not row[0].startswith("v1."):
        nonce = secrets.token_bytes(16)
        db.execute('PRAGMA secure_delete=ON')   # or the old text stays in the file's free space
        db.execute('UPDATE sessions SET refresh=? WHERE device=?',
                   ("v1." + (nonce + scramble(device, nonce, row[0].encode())).hex(), key))

def unseal(device, stored):
    if not stored.startswith("v1."):
        return stored       # saved before tokens were encrypted
    try:
        data = bytes.fromhex(stored[3:])
        return scramble(device, data[:16], data[16:]).decode()
    except ValueError:
        return None         # damaged: this Q2 has to connect again

def session_get(device):
    with database() as db:
        row = db.execute('SELECT refresh FROM sessions WHERE device=?', (device_key(device),)).fetchone()
        seal(db, device)
        return unseal(device, row[0]) if row else None

def session_put(device, refresh):
    with database() as db:
        db.execute('INSERT OR REPLACE INTO sessions VALUES (?,?)', (device_key(device), refresh))
        seal(db, device)

def session_pop(device):
    with database() as db:
        key = device_key(device)
        row = db.execute('SELECT refresh FROM sessions WHERE device=?', (key,)).fetchone()
        db.execute('DELETE FROM sessions WHERE device=?', (key,))
        return unseal(device, row[0]) if row else None
lock = threading.Lock()

@app.after_request
def no_cache(response):
    response.headers["Cache-Control"] = "no-store"
    response.headers["Referrer-Policy"] = "no-referrer"
    return response

TRIES = 5           # codes that Google is asked about for one pairing: a person needs one
PAIR_LIMIT = 10000  # a few MB; filling it within one person's pairing is left to the proxy's rate limit

@app.post("/pair")
def pair():
    with lock:
        now = time.time()
        for key in list(pairs):
            if pairs[key]["expires"] < now:
                del pairs[key]
        # /pair is open to anyone, so a full table must not refuse the next player: the oldest makes room.
        if len(pairs) >= PAIR_LIMIT:
            del pairs[next(iter(pairs))]
        code = secrets.token_urlsafe(9)
        device = secrets.token_urlsafe(32)
        pairs[code] = dict(device=device, expires=now+600)
    return jsonify(code=code, device=device, url=BASE+"/authorize?code="+code)

@app.post("/pair-native")
def pair_native():
    response = pair()
    data = response.get_json()
    return app.response_class(data["device"]+"\n"+data["url"]+"\n", mimetype="text/plain")

COOKIE = "__Host-q2-browser"
LINK_ENDED = ("This link is mistyped, used or expired. If your Q2 is not connected yet, compare the link with its screen, "
              "or choose Connect Google Calendar on its Google Calendar page for a new one.")
NOT_CONNECTED = ("Your Q2 is not connected yet: the sign-in at Google was cancelled or failed. If its screen still shows the link, "
                 "open it again. If not, choose Connect Google Calendar on its Google Calendar page.")

@app.errorhandler(400)
@app.errorhandler(502)
def say_what_to_do(error):
    """A sign-in that brings nothing ends in /callback, in many ways that need no text of their own."""
    if request.path == "/callback" and error.description == type(error).description:
        error.description = NOT_CONNECTED
    return error

def browser_id():
    value = request.cookies.get(COOKIE, "")
    return value if re.fullmatch(r"[A-Za-z0-9_-]{43}", value) else secrets.token_urlsafe(32)

def remember(response, browser):
    # Lax, not Strict: Google's redirect back to /callback comes from another site.
    response.set_cookie(COOKIE, browser, max_age=600, secure=True, httponly=True, samesite="Lax")
    return response

def ask_first(code, browser):
    """Whoever finishes a pairing link gives their calendar to the Q2 that made it, so ask before Google does."""
    with lock:
        p = pairs.get(code)
        if not p or p["expires"] <= time.time() or "state" in p:
            abort(400, description=LINK_ENDED)
    response = app.response_class(f"""<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width"><title>Connect a Q2 to your calendar</title>
<h1>Connect a Q2 to your calendar?</h1>
<p>Continue only if you are pairing your own Q2 now and the address on its screen ends in <strong translate="no">{code}</strong></p>
<p>If someone sent you this link, close this page. Continuing would let their Q2 read your calendar.</p>
<p><a href="{BASE}/authorize?code={code}&amp;confirm={device_key(browser)}">Continue to Google</a></p></html>""")
    response.headers["Content-Security-Policy"] = "default-src 'none'; base-uri 'none'; frame-ancestors 'none'"
    response.headers["X-Frame-Options"] = "DENY"
    return remember(response, browser)

@app.get("/authorize")
def authorize():
    import hashlib, base64
    from urllib.parse import urlencode
    code = request.args.get("code", "")
    browser = browser_id()
    with lock:
        p = pairs.get(code, {})
        if p.get("browser") == browser and "google" in p and p["expires"] > time.time():
            return redirect(p["google"])    # a double click, or the link opened again
    if not secrets.compare_digest(request.args.get("confirm", "").encode(), device_key(browser).encode()):
        return ask_first(code, browser)
    with lock:
        p = pairs.get(code)
        if not p or p["expires"] <= time.time() or "state" in p:
            abort(400, description=LINK_ENDED)
        p["state"] = secrets.token_urlsafe(32)
        p["verifier"] = secrets.token_urlsafe(48)
        challenge = base64.urlsafe_b64encode(hashlib.sha256(p["verifier"].encode()).digest()).decode().rstrip("=")
        params = dict(client_id=CLIENT, redirect_uri=BASE+"/callback", response_type="code", scope=SCOPES, access_type="offline", prompt="consent", state=p["state"], code_challenge=challenge, code_challenge_method="S256")
        p["browser"] = browser
        p["google"] = "https://accounts.google.com/o/oauth2/v2/auth?"+urlencode(params)
    return remember(redirect(p["google"]), browser)

def revoke_late_grant(value):
    """Retire a grant that arrived after its local pairing ended."""
    try:
        res = requests.post("https://oauth2.googleapis.com/revoke", data={"token": value},
                            timeout=15, allow_redirects=False)
        if res.status_code == 200:
            return
        if res.status_code == 400:
            body = res.json()
            if isinstance(body, dict) and body.get("error") == "invalid_token":
                return
    except (requests.RequestException, ValueError):
        pass
    # Never include the token or provider response in the browser error.
    abort(502, description="Pairing cancelled. Revocation could not be confirmed. "
                           "Remove this app's access in your Google Account before reconnecting.")

@app.get("/callback")
def callback():
    state = request.args.get("state", "")
    with lock:
        p = next((p for p in pairs.values() if p.get("state") == state), {})
        if p and p["browser"] != request.cookies.get(COOKIE):
            abort(400, description="Finish in the browser that opened the link from your Q2.")
        p.pop("google", None)  # Google has answered: the link is used up
    auth = request.args.get("code", "")
    if not state:
        abort(400)
    with lock:
        now = time.time()
        key = next((k for k, p in pairs.items() if p.get("state") == state
                    and "verifier" in p and p["expires"] > now), None)
        if key is None:
            abort(400, description=LINK_ENDED)
        pair = pairs[key]
        # Claim this callback once. Keeping state set blocks a second authorization
        # while the token exchange runs outside the lock.
        verifier = pair.pop("verifier")
    try:
        if not auth or "error" in request.args:
            abort(400)
        pair["tries"] = pair.get("tries", 0) + 1
        try:
            res = requests.post("https://oauth2.googleapis.com/token", data=dict(
                client_id=CLIENT, client_secret=SECRET, code=auth, code_verifier=verifier,
                redirect_uri=BASE+"/callback", grant_type="authorization_code"), timeout=15, allow_redirects=False)
            if res.status_code != 200:
                abort(502)
            token = res.json()
        except (requests.RequestException, ValueError):
            abort(502)
        if not isinstance(token, dict):
            abort(502)
        refresh = token.get("refresh_token")
        if not isinstance(refresh, str) or not refresh.strip():
            refresh = None
        with lock:
            late = pairs.get(key) is not pair or pair["expires"] <= time.time()
            saved = False
            if not late:
                if not refresh:
                    abort(502)
                try:
                    session_put(pair["device"], refresh)
                    saved = True
                    del pairs[key]
                except sqlite3.Error:
                    app.logger.exception("A sign-in could not be saved")
        if not late and not saved:
            # Nobody could use or end a grant that is not in the database.
            revoke_late_grant(refresh)
            abort(502)
        if late:
            # Only a cancelled pairing needs cleanup. Never hold the pairing lock
            # across a provider request or store this grant as a connected device.
            value = refresh or token.get("access_token")
            if not isinstance(value, str) or not value.strip():
                abort(502)
            revoke_late_grant(value)
            abort(400, description="Pairing expired or was disconnected. To connect, choose Connect Google Calendar on your Q2's Google Calendar page.")
    finally:
        with lock:
            pair.pop("state", None)  # allow a fresh attempt after cancellation or failure
            if pair.get("tries", 0) >= TRIES:
                pairs.pop(key, None)
    return "Google Calendar connected. Return to your Q2."

def credential():
    value = request.headers.get("Authorization", "")
    if not value.startswith("Bearer "):
        abort(401)
    return value[7:]

@app.get("/status")
def status():
    device = credential()
    with lock:
        if session_get(device):
            return jsonify(status="connected")
        if any(p["device"]==device and p["expires"]>time.time() for p in pairs.values()):
            return jsonify(status="pending")
    abort(401)

def calendar_events():
    """Fetch one page at a time."""
    import datetime as dt
    device = credential()
    with lock:
        refresh = session_get(device)
    if not refresh:
        abort(401)
    give_up = time.monotonic() + 30     # as long as the Q2 waits: later answers reach nobody
    try:
        res = requests.post("https://oauth2.googleapis.com/token", data=dict(
            client_id=CLIENT, client_secret=SECRET, refresh_token=refresh,
            grant_type="refresh_token"), timeout=15, allow_redirects=False)
        token = res.json()
    except (requests.RequestException, ValueError):
        abort(502)
    if not isinstance(token, dict):
        abort(502)
    # Only a rejected refresh grant should send the player to its sign-in path.
    # Leave session removal and revocation to the explicit disconnect operation.
    if res.status_code == 400 and token.get("error") == "invalid_grant":
        abort(401)
    access = token.get("access_token")
    if res.status_code != 200 or not isinstance(access, str) or not access.strip():
        abort(502)
    headers = {"Authorization": "Bearer "+access}
    now = dt.datetime.now(dt.timezone.utc)
    params = dict(timeMin=(now-dt.timedelta(days=31)).isoformat(), timeMax=(now+dt.timedelta(days=90)).isoformat(), singleEvents="true", orderBy="startTime", maxResults=250, fields="nextPageToken,items(id,summary,start,end,status)")
    for _ in range(20):
        if time.monotonic() >= give_up:
            abort(504)
        try:
            res = requests.get("https://www.googleapis.com/calendar/v3/calendars/primary/events",
                               headers=headers, params=params, timeout=15, allow_redirects=False)
            if res.status_code != 200:
                abort(502)
            data = res.json()
        except (requests.RequestException, ValueError):
            abort(502)
        if not isinstance(data, dict) or not isinstance(data.get("items", []), list):
            abort(502)
        yield from data.get("items", [])
        token = data.get("nextPageToken", "")
        if not isinstance(token, str):
            abort(502)
        if not token:
            return
        params["pageToken"] = token
    abort(413)

NATIVE_LIMIT = 1024 * 1024

@app.get("/events-native")
def events_native():
    import datetime as dt
    body = bytearray(b"Q2CAL/1\n")
    for event in calendar_events():
        if not isinstance(event, dict):
            continue
        if event.get("status") == "cancelled":
            continue
        start = event.get("start", {})
        end = event.get("end", {})
        if not isinstance(start, dict) or not isinstance(end, dict):
            continue
        a = start.get("date") or start.get("dateTime")
        b = end.get("date") or end.get("dateTime")
        if not isinstance(a, str) or not isinstance(b, str):
            continue
        try:
            if "date" in start:
                first = dt.date.fromisoformat(a)
                last = dt.date.fromisoformat(b) - dt.timedelta(days=1)
                label = "All day"
            else:
                first = dt.datetime.fromisoformat(a.replace("Z", "+00:00")).date()
                finish = dt.datetime.fromisoformat(b.replace("Z", "+00:00"))
                last = (finish - dt.timedelta(microseconds=1)).date()
                label = a[11:16] + "-" + b[11:16]
            if last < first:
                last = first
        except (ValueError, OverflowError):
            continue
        summary = event.get("summary")
        title = " ".join(summary.split())[:120] if isinstance(summary, str) else ""
        # JSON can carry half of an emoji: a "?" for it, or its event would cost the owner all the others.
        line = f"{first}\t{last}\t{label}\t{title or '(Untitled)'}\n".encode("utf-8", "replace")
        if len(body) + len(line) > NATIVE_LIMIT:
            abort(413)
        body.extend(line)
    return app.response_class(bytes(body), mimetype="text/plain")

def google_error(res):
    try:
        body = res.json()
    except ValueError:
        return None
    return body.get("error") if isinstance(body, dict) else None

@app.post("/disconnect")
def disconnect():
    device = credential()
    with lock:
        refresh = session_get(device)
        # In the same step: a pairing that Google answers from here on finds itself cancelled, and revokes its token.
        for code in list(pairs):
            if pairs[code]["device"] == device:
                del pairs[code]
    if refresh:
        # Forget the token only once Google has revoked it, so a failed revoke can be retried.
        try:
            res = requests.post("https://oauth2.googleapis.com/revoke", data={"token":refresh}, timeout=15, allow_redirects=False)
        except requests.RequestException:
            abort(502)
        # Google answers 400 invalid_token for a token that is already revoked or expired: nothing is left to
        # revoke. Any other failure, 400 invalid_request ("not revocable") included, may leave it valid.
        if res.status_code != 200 and not (res.status_code == 400 and google_error(res) == "invalid_token"):
            abort(502)
    with lock:
        session_pop(device)
    return jsonify(status="disconnected")
