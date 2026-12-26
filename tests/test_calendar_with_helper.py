#!/usr/bin/env python3
"""The app's Calendar code (tests/calendar_player.c) against the real helper, over HTTPS: connect, sync, a refused sign-in, disconnect.

Google is a stand-in. Needs Flask, requests and openssl, and skips cleanly without them."""
import http.client
import importlib.util
import os
import re
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest import mock
from urllib.parse import parse_qs, urlsplit

try:
    import flask  # noqa: F401
    import requests
    from werkzeug.serving import WSGIRequestHandler, make_server
except ImportError as error:
    print(f"SKIPPED test_calendar_with_helper: {error}")
    sys.exit(0)
if not shutil.which("openssl"):
    print("SKIPPED test_calendar_with_helper: no openssl")
    sys.exit(0)

ROOT = Path(__file__).resolve().parent.parent
PLAYER = Path(sys.argv.pop(1)).resolve()
TMP = tempfile.TemporaryDirectory()
DB = Path(TMP.name, "sessions.sqlite3")
os.environ.update(GOOGLE_CLIENT_ID="id", GOOGLE_CLIENT_SECRET="secret", PUBLIC_BASE_URL="https://localhost", CALENDAR_DB=str(DB))
spec = importlib.util.spec_from_file_location("calendar_helper_app", ROOT / "tools/calendar_helper/app.py")
helper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(helper)

EVENTS = [
    [{"summary": "Café 京都 🌧", "start": {"date": "2026-12-21"}, "end": {"date": "2026-12-23"}},
     {"summary": "NUL\0inside", "start": {"dateTime": "2026-12-22T09:00:00+07:00"}, "end": {"dateTime": "2026-12-22T10:30:00+07:00"}}],
    [{"start": {"date": "2026-12-24"}, "end": {"date": "2026-12-25"}}],
]
SAVED = ("Q2CAL/1\n2026-12-21\t2026-12-22\tAll day\tCafé 京都 🌧\n2026-12-22\t2026-12-22\t09:00-10:30\tNUL inside\n"
         "2026-12-24\t2026-12-24\tAll day\t(Untitled)\n")


class Google:
    """What Google answers, and the tokens it was asked to revoke."""

    def __init__(self):
        self.signed_in, self.online, self.revoked, self.count = set(), True, [], 0

    def reply(self, status, body):
        answer = requests.Response()
        answer.status_code = status
        answer.json = lambda: body
        return answer

    def post(self, url, data, **_):
        if not self.online:
            raise requests.ConnectionError()
        if url.endswith("/revoke"):
            known = data["token"] in self.signed_in
            self.signed_in.discard(data["token"])
            self.revoked.append(data["token"])
            return self.reply(200, {}) if known else self.reply(400, {"error": "invalid_token"})
        if data["grant_type"] == "authorization_code":
            self.count += 1
            self.signed_in.add(f"refresh-{self.count}")
            return self.reply(200, {"refresh_token": f"refresh-{self.count}", "access_token": "access"})
        if data["refresh_token"] not in self.signed_in:
            return self.reply(400, {"error": "invalid_grant"})
        return self.reply(200, {"access_token": "access"})

    def get(self, url, params, **_):
        page = int(params.get("pageToken", 0))
        return self.reply(200, {"items": EVENTS[page], **({"nextPageToken": str(page + 1)} if page + 1 < len(EVENTS) else {})})


class Quiet(WSGIRequestHandler):
    def log(self, *_):
        requests_seen.append(self.path)


def certificate(name):
    """A certificate for localhost that is its own authority."""
    cert, key = Path(TMP.name, name + ".pem"), Path(TMP.name, name + "-key.pem")
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", "/CN=localhost",
                    "-addext", "subjectAltName=DNS:localhost", "-keyout", key, "-out", cert], check=True, capture_output=True)
    return cert, key


requests_seen = []
CERT, KEY = certificate("helper")
OTHER, _ = certificate("other")


class PlayerAndHelper(unittest.TestCase):
    def setUp(self):
        self.google = Google()
        helper.requests.post, helper.requests.get = self.google.post, self.google.get
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(CERT, KEY)
        self.server = make_server("127.0.0.1", 0, helper.app, threaded=True, ssl_context=context, request_handler=Quiet)
        helper.BASE = f"https://localhost:{self.server.socket.getsockname()[1]}"
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        requests_seen.clear()
        self.cache = Path(TMP.name, "calendar.json")
        self.cache.unlink(missing_ok=True)
        self.start(CERT)

    def start(self, authorities):
        self.player = subprocess.Popen([PLAYER, helper.BASE, self.cache], stdin=subprocess.PIPE, stdout=subprocess.PIPE, encoding="utf-8", errors="replace",
                                       env={**os.environ, "HELPER_CA": str(authorities), "no_proxy": "localhost"})
        self.addCleanup(self.stop, self.player)

    def stop(self, player):
        player.communicate()
        self.assertEqual(player.returncode, 0)

    def press(self, button):
        self.player.stdin.write(button + "\n")
        self.player.stdin.flush()
        shown, _, self.address = self.player.stdout.readline().rstrip("\n").partition("|")
        return shown

    def browse(self, address, cookies, accept="text/html"):
        """One page in the phone's browser."""
        url = urlsplit(address)
        phone = http.client.HTTPSConnection(url.hostname, url.port, context=ssl.create_default_context(cafile=CERT), timeout=10)
        phone.request("GET", f"{url.path}?{url.query}", headers={**({"Accept": accept} if accept else {}), "Cookie": "; ".join(cookies)})
        answer = phone.getresponse()
        body = answer.read().decode()
        cookies += [cookie.split(";")[0] for cookie in answer.headers.get_all("Set-Cookie") or []]
        phone.close()
        return answer.status, answer.headers.get("Location"), body

    def agree(self, accept="text/html"):
        """The person opens the address the Q2 shows, agrees, and signs in at Google: where Google sends their browser, and its cookies."""
        cookies = []
        status, _, page = self.browse(self.address, cookies, accept)
        self.assertEqual(status, 200)
        status, google, _ = self.browse(re.search(r'href="([^"]+)"', page)[1].replace("&amp;", "&"), cookies, accept)
        self.assertEqual(status, 302)
        asked = parse_qs(urlsplit(google).query)
        return f"{asked['redirect_uri'][0]}?state={asked['state'][0]}&code=one-time", cookies

    def sign_in(self):
        self.assertEqual(self.browse(*self.agree())[0], 200)

    def connect(self):
        self.assertEqual(self.press("Connect"), "Authorize on Your Phone")
        self.assertEqual(self.press("Status"), "Authorize on Your Phone")
        self.sign_in()
        self.assertEqual(self.press("Status"), "Connected")

    def saved(self):
        return self.cache.read_text(encoding="utf-8")

    def test_connect_sync_and_disconnect(self):
        self.assertEqual(self.press("Sync Now"), "Not Connected")
        self.connect()
        self.assertEqual(self.press("Sync Now"), "Synced")
        self.assertEqual(self.saved(), SAVED)
        self.assertNotIn(b"refresh-1", DB.read_bytes())
        self.google.online = False
        self.assertEqual(self.press("Sync Now"), "Unavailable")
        self.assertEqual(self.press("Disconnect"), "Unavailable")
        self.assertEqual(self.saved(), SAVED)
        self.google.online = True
        self.assertEqual(self.press("Sync Now"), "Synced")
        self.assertEqual(self.press("Disconnect"), "Not Connected")
        self.assertEqual(self.google.revoked, ["refresh-1"])
        self.assertFalse(self.cache.exists())
        self.assertEqual(self.press("Status"), "Not Connected")

    def test_a_refused_sign_in_needs_only_connect(self):
        self.connect()
        self.assertEqual(self.press("Sync Now"), "Synced")
        self.google.signed_in.clear()
        self.assertEqual(self.press("Sync Now"), "Not Connected")
        self.assertEqual(self.saved(), SAVED)
        self.connect()
        self.assertEqual(self.press("Sync Now"), "Synced")
        self.assertEqual(self.google.signed_in, {"refresh-2"})

    def test_a_proxy_that_drops_accept_changes_nothing(self):
        """The person is asked all the same, and only their browser can finish."""
        self.assertEqual(self.press("Connect"), "Authorize on Your Phone")
        back, cookies = self.agree(accept=None)
        self.assertEqual(self.browse(back, [], accept=None)[0], 400)
        self.assertEqual(self.press("Status"), "Authorize on Your Phone")
        self.assertEqual(self.browse(back, cookies, accept=None)[0], 200)
        self.assertEqual(self.press("Status"), "Connected")

    def test_a_title_of_any_length_is_on_its_day(self):
        """Nothing keeps a title short, and a few hundred Japanese letters are more bytes than the page reads of a line."""
        def at(hour, title):
            return {"summary": title, "start": {"dateTime": f"2026-12-22T{hour:02}:00:00+07:00"}, "end": {"dateTime": f"2026-12-22T{hour:02}:30:00+07:00"}}
        self.connect()
        for title in ("\u4eac" * 1024, "\U0001f327" * 1024, "\u4f1a\u8b70 " * 300, "x" * 120, "short"):
            with self.subTest(title=title[:5]), mock.patch.dict(globals(), EVENTS=[[at(8, "Before"), at(9, title), at(10, "After")]]):
                self.assertEqual(self.press("Sync Now"), "Synced")
                count, *events = self.press("2026-12-22").split(" / ")
                self.assertEqual((count, len(events)), ("3", 3), events)
                self.assertEqual((events[0], events[2]), ("08:00-08:30  Before", "10:00-10:30  After"))
                self.assertTrue(events[1].startswith("09:00-09:30  " + title[:5]), events[1])

    def test_connect_again_replaces_an_unfinished_pairing(self):
        self.assertEqual(self.press("Connect"), "Authorize on Your Phone")
        first = self.address
        self.connect()
        self.assertNotEqual(self.address, first)
        self.assertEqual(self.browse(first, [])[0], 400)

    def test_address_with_an_editors_mark_or_a_space(self):
        for address in ("\ufeff" + helper.BASE, helper.BASE + " "):
            with self.subTest(address=address):
                with mock.patch.object(helper, "BASE", address):
                    self.start(CERT)
                self.connect()
                self.assertEqual(self.press("Sync Now"), "Synced")
                self.assertEqual(self.press("Disconnect"), "Not Connected")

    def test_a_disconnect_that_nobody_stayed_for_is_finished_later(self):
        for button, shown in (("Sync Now", "Not Connected"), ("Connect", "Authorize on Your Phone")):
            with self.subTest(button=button):
                self.connect()
                self.assertEqual(self.press("Sync Now"), "Synced")
                self.cache.write_text("Q2CAL/0\n")  # what is left when the page is closed before the helper answers
                self.google.online = False
                self.assertEqual(self.press("Sync Now"), "Unavailable")
                self.assertEqual((self.press("2026-12-22"), len(self.google.signed_in)), ("0", 1))
                self.google.online = True
                self.assertEqual(self.press(button), shown)
                self.assertEqual((self.google.signed_in, self.cache.exists()), (set(), False))

    def test_a_helper_with_another_certificate_is_refused(self):
        self.start(OTHER)
        for button in ("Connect", "Sync Now"):
            self.assertEqual(self.press(button), "Unavailable" if button == "Connect" else "Not Connected")
        self.assertEqual(requests_seen, [])


if __name__ == "__main__":
    unittest.main()
