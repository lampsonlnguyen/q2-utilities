"""OAuth helper with persistent SQLite sessions; deploy behind HTTPS."""
import os
import re
import secrets
import time
import threading
import sqlite3
import hashlib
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
os.umask(0o077)
with sqlite3.connect(DB) as db:
    db.execute('CREATE TABLE IF NOT EXISTS sessions (device TEXT PRIMARY KEY, refresh TEXT NOT NULL)')

def device_key(device):
    return hashlib.sha256(device.encode()).hexdigest()

def session_get(device):
    with sqlite3.connect(DB) as db:
        row = db.execute('SELECT refresh FROM sessions WHERE device=?', (device_key(device),)).fetchone()
        return row[0] if row else None

def session_put(device, refresh):
    with sqlite3.connect(DB) as db:
        db.execute('INSERT OR REPLACE INTO sessions VALUES (?,?)', (device_key(device), refresh))

def session_pop(device):
    with sqlite3.connect(DB) as db:
        key = device_key(device)
        row = db.execute('SELECT refresh FROM sessions WHERE device=?', (key,)).fetchone()
        db.execute('DELETE FROM sessions WHERE device=?', (key,))
        return row[0] if row else None
lock = threading.Lock()

@app.after_request
def no_cache(response):
    response.headers["Cache-Control"] = "no-store"
    response.headers["Referrer-Policy"] = "no-referrer"
    return response

@app.post("/pair")
def pair():
    with lock:
        now = time.time()
        for key in list(pairs):
            if pairs[key]["expires"] < now:
                del pairs[key]
        if len(pairs) >= 100:
            abort(429)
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
            abort(400)
    response = app.response_class(f"""<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width"><title>Connect a Q2 to your calendar</title>
<h1>Connect a Q2 to your calendar?</h1>
<p>Continue only if you are pairing your own Q2 now and the address on its screen ends in <strong>{code}</strong></p>
<p>If someone sent you this link, close this page. Continuing would let their Q2 read your calendar.</p>
<p><a href="{BASE}/authorize?code={code}&amp;confirm={browser}">Continue to Google</a></p></html>""")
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
    # Every browser sends Accept, so no person skips the question, here or in /callback.
    if "Accept" in request.headers and not secrets.compare_digest(request.args.get("confirm", "").encode(), browser.encode()):
        return ask_first(code, browser)
    with lock:
        p = pairs.get(code)
        if not p or p["expires"] < time.time() or "state" in p:
            abort(400)
        p["state"] = secrets.token_urlsafe(32)
        p["verifier"] = secrets.token_urlsafe(48)
        challenge = base64.urlsafe_b64encode(hashlib.sha256(p["verifier"].encode()).digest()).decode().rstrip("=")
        params = dict(client_id=CLIENT, redirect_uri=BASE+"/callback", response_type="code", scope=SCOPES, access_type="offline", prompt="consent", state=p["state"], code_challenge=challenge, code_challenge_method="S256")
        p["browser"] = browser
        p["google"] = "https://accounts.google.com/o/oauth2/v2/auth?"+urlencode(params)
    return remember(redirect(p["google"]), browser)

@app.get("/callback")
def callback():
    state = request.args.get("state", "")
    with lock:
        p = next((p for p in pairs.values() if p.get("state") == state), {})
        if p and "Accept" in request.headers and p["browser"] != request.cookies.get(COOKIE):
            abort(400, description="Finish in the browser that opened the link from your Q2.")
        p.pop("google", None)  # Google has answered: the link is used up
    auth = request.args.get("code", "")
    if not state or not auth:
        abort(400)
    with lock:
        p = next((p for p in pairs.values() if p.get("state")==state and p["expires"]>time.time()), None)
        if not p:
            abort(400)
        del p["state"]
    res = requests.post("https://oauth2.googleapis.com/token", data=dict(client_id=CLIENT, client_secret=SECRET, code=auth, code_verifier=p["verifier"], redirect_uri=BASE+"/callback", grant_type="authorization_code"), timeout=15)
    if not res.ok:
        abort(502)
    token = res.json()
    if not token.get("refresh_token"):
        abort(502)
    with lock:
        session_put(p["device"], token["refresh_token"])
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

@app.get("/events")
def events():
    import datetime as dt
    device = credential()
    with lock:
        refresh = session_get(device)
    if not refresh:
        abort(401)
    res = requests.post("https://oauth2.googleapis.com/token", data=dict(client_id=CLIENT, client_secret=SECRET, refresh_token=refresh, grant_type="refresh_token"), timeout=15)
    if not res.ok:
        abort(502)
    headers = {"Authorization": "Bearer "+res.json()["access_token"]}
    now = dt.datetime.now(dt.timezone.utc)
    params = dict(timeMin=(now-dt.timedelta(days=31)).isoformat(), timeMax=(now+dt.timedelta(days=90)).isoformat(), singleEvents="true", orderBy="startTime", maxResults=250, fields="nextPageToken,items(id,summary,start,end,status)")
    result = []
    for _ in range(20):
        res = requests.get("https://www.googleapis.com/calendar/v3/calendars/primary/events", headers=headers, params=params, timeout=15)
        if not res.ok:
            abort(502)
        data = res.json()
        result.extend(data.get("items", []))
        if not data.get("nextPageToken"):
            return jsonify(events=result)
        params["pageToken"] = data["nextPageToken"]
    abort(413)

@app.get("/events-native")
def events_native():
    import datetime as dt
    data = events().get_json()
    lines = ["Q2CAL/1"]
    for event in data["events"]:
        if event.get("status") == "cancelled":
            continue
        start = event.get("start", {})
        end = event.get("end", {})
        a = start.get("date") or start.get("dateTime")
        b = end.get("date") or end.get("dateTime")
        if not a or not b:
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
        except ValueError:
            continue
        title = " ".join((event.get("summary") or "(Untitled)").split())[:120]
        lines.append(f"{first}\t{last}\t{label}\t{title}")
    body = "\n".join(lines) + "\n"
    if len(body.encode("utf-8")) > 1024 * 1024:
        abort(413)
    return app.response_class(body, mimetype="text/plain")

@app.post("/disconnect")
def disconnect():
    device = credential()
    with lock:
        refresh = session_pop(device)
        for code in list(pairs):
            if pairs[code]["device"] == device:
                del pairs[code]
    if refresh:
        res = requests.post("https://oauth2.googleapis.com/revoke", data={"token":refresh}, timeout=15)
        if not res.ok:
            abort(502)
    return jsonify(status="disconnected")
