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
    data = bytes.fromhex(stored[3:])
    return scramble(device, data[:16], data[16:]).decode()

def session_get(device):
    with sqlite3.connect(DB) as db:
        row = db.execute('SELECT refresh FROM sessions WHERE device=?', (device_key(device),)).fetchone()
        seal(db, device)
        return unseal(device, row[0]) if row else None

def session_put(device, refresh):
    with sqlite3.connect(DB) as db:
        db.execute('INSERT OR REPLACE INTO sessions VALUES (?,?)', (device_key(device), refresh))
        seal(db, device)

def session_pop(device):
    with sqlite3.connect(DB) as db:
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
        if not p or p["expires"] < time.time() or "state" in p:
            abort(400)
        p["state"] = secrets.token_urlsafe(32)
        p["verifier"] = secrets.token_urlsafe(48)
        challenge = base64.urlsafe_b64encode(hashlib.sha256(p["verifier"].encode()).digest()).decode().rstrip("=")
        params = dict(client_id=CLIENT, redirect_uri=BASE+"/callback", response_type="code", scope=SCOPES, access_type="offline", prompt="consent", state=p["state"], code_challenge=challenge, code_challenge_method="S256")
    return redirect("https://accounts.google.com/o/oauth2/v2/auth?"+urlencode(params))

@app.get("/callback")
def callback():
    state = request.args.get("state", "")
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
