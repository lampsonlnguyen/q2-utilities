"""OAuth helper with persistent SQLite sessions; deploy behind HTTPS."""
import os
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

@app.get("/authorize")
def authorize():
    import hashlib, base64
    from urllib.parse import urlencode
    code = request.args.get("code", "")
    with lock:
        p = pairs.get(code)
        if not p or p["expires"] <= time.time() or "state" in p:
            abort(400)
        p["state"] = secrets.token_urlsafe(32)
        p["verifier"] = secrets.token_urlsafe(48)
        challenge = base64.urlsafe_b64encode(hashlib.sha256(p["verifier"].encode()).digest()).decode().rstrip("=")
        params = dict(client_id=CLIENT, redirect_uri=BASE+"/callback", response_type="code", scope=SCOPES, access_type="offline", prompt="consent", state=p["state"], code_challenge=challenge, code_challenge_method="S256")
    return redirect("https://accounts.google.com/o/oauth2/v2/auth?"+urlencode(params))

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
    auth = request.args.get("code", "")
    if not state:
        abort(400)
    with lock:
        now = time.time()
        key = next((k for k, p in pairs.items() if p.get("state") == state
                    and "verifier" in p and p["expires"] > now), None)
        if key is None:
            abort(400)
        pair = pairs[key]
        # Claim this callback once. Keeping state set blocks a second authorization
        # while the token exchange runs outside the lock.
        verifier = pair.pop("verifier")
    try:
        if not auth or "error" in request.args:
            abort(400)
        try:
            res = requests.post("https://oauth2.googleapis.com/token", data=dict(
                client_id=CLIENT, client_secret=SECRET, code=auth, code_verifier=verifier,
                redirect_uri=BASE+"/callback", grant_type="authorization_code"), timeout=15)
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
            if not late:
                if not refresh:
                    abort(502)
                session_put(pair["device"], refresh)
                del pairs[key]
        if late:
            # Only a cancelled pairing needs cleanup. Never hold the pairing lock
            # across a provider request or store this grant as a connected device.
            value = refresh or token.get("access_token")
            if not isinstance(value, str) or not value.strip():
                abort(502)
            revoke_late_grant(value)
            abort(400, description="Pairing expired or was disconnected. Start a new pairing to connect.")
    finally:
        with lock:
            pair.pop("state", None)  # allow a fresh attempt after cancellation or failure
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
