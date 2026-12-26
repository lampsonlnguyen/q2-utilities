#!/usr/bin/env python3
"""A copy of the calendar helper's database must not give anyone the Google refresh tokens in it.

Runs the real tools/calendar_helper/app.py with Google's answers replaced. Needs Flask and requests, skips without
them, and never contacts Google."""
import hashlib
import importlib.util
import os
import re
import sqlite3
import sys
import tempfile
import unittest
from contextlib import closing
from html import unescape
from pathlib import Path
from unittest import mock
from urllib.parse import parse_qs, urlparse

try:
    import flask  # noqa: F401
    import requests  # noqa: F401
except ImportError as error:
    print(f"SKIPPED test_token_encryption: {error}")
    sys.exit(0)

FOLDER = tempfile.TemporaryDirectory()
DB = Path(FOLDER.name) / "sessions.sqlite3"
os.environ.update(GOOGLE_CLIENT_ID="id", GOOGLE_CLIENT_SECRET="secret", PUBLIC_BASE_URL="https://helper.test", CALENDAR_DB=str(DB))
TOKEN = "1//0example-refresh-token_that-is-long-enough-to-look-for"


def start():
    spec = importlib.util.spec_from_file_location("helper", Path(__file__).resolve().parent.parent / "tools/calendar_helper/app.py")
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


class TokenEncryption(unittest.TestCase):
    def setUp(self):
        DB.unlink(missing_ok=True)
        self.helper = start()

    def rows(self):
        with closing(sqlite3.connect(DB)) as db:
            return dict(db.execute("SELECT device, refresh FROM sessions"))

    def save_unencrypted(self, device, token):
        """What a helper from before this change left behind."""
        with closing(sqlite3.connect(DB)) as db, db:
            db.execute("INSERT INTO sessions VALUES (?,?)", (self.helper.device_key(device), token))

    def assertNotOnDisk(self, *secrets):
        for file in DB.parent.iterdir():
            for secret in secrets:
                self.assertNotIn(secret.encode(), file.read_bytes(), f"{secret} is in {file.name}")

    def test_a_token_is_not_in_the_database_file(self):
        self.helper.session_put("credential", TOKEN)
        self.assertNotOnDisk(TOKEN, TOKEN[:12], TOKEN[-12:], TOKEN.encode().hex(), "credential")
        self.assertEqual(self.helper.session_get("credential"), TOKEN)

    def test_it_survives_a_restart(self):
        self.helper.session_put("credential", TOKEN)
        self.assertEqual(start().session_get("credential"), TOKEN)

    def test_the_stored_form_and_its_key(self):
        """Written out again here, so that a change cannot lock out saved tokens or make the key from something stored."""
        self.helper.session_put("credential", TOKEN)
        (key, stored), = self.rows().items()
        self.assertTrue(stored.startswith("v1."))
        nonce, text = bytes.fromhex(stored[3:])[:16], bytes.fromhex(stored[3:])[16:]
        for secret, opens in (("credential", True), (key, False), ("", False)):
            stream = hashlib.shake_256(b"refresh token" + nonce + secret.encode()).digest(len(text))
            with self.subTest(secret=secret):
                self.assertEqual(bytes(a ^ b for a, b in zip(text, stream)) == TOKEN.encode(), opens)

    def test_what_the_server_stores_does_not_open_it(self):
        self.helper.session_put("credential", TOKEN)
        (key, stored), = self.rows().items()
        for guess in (key, "", "another credential"):
            with self.subTest(guess=guess):
                try:
                    self.assertNotEqual(self.helper.unseal(guess, stored), TOKEN)
                except UnicodeDecodeError:
                    pass
        self.assertIsNone(self.helper.session_get(key))
        self.assertIsNone(self.helper.session_get("another credential"))

    def test_a_damaged_token_means_connecting_again(self):
        """Not an error at every request, which would keep this Q2 from syncing, connecting and disconnecting for good."""
        nonce = b"n" * 16
        no_text = "v1." + (nonce + self.helper.scramble("credential", nonce, b"\xff\xfe")).hex()
        for stored in ("v1.", "v1.0", "v1.not hex", no_text):
            with self.subTest(stored=stored), mock.patch.object(self.helper.requests, "post") as google:
                self.helper.session_put("another", TOKEN)
                self.save_unencrypted("credential", stored)
                client, bearer = self.helper.app.test_client(), {"Authorization": "Bearer credential"}
                self.assertEqual(client.get("/status", headers=bearer).status_code, 401)
                self.assertEqual(client.get("/events-native", headers=bearer).status_code, 401)
                self.assertEqual(client.post("/disconnect", headers=bearer).status_code, 200)
                google.assert_not_called()
                self.assertEqual(list(self.rows()), [self.helper.device_key("another")])
                self.assertEqual(self.helper.session_get("another"), TOKEN)

    def test_equal_tokens_do_not_look_equal(self):
        stored = set()
        for device in ("one", "two", "two"):
            self.helper.session_put(device, TOKEN)
            stored.update(self.rows().values())
        self.assertEqual(len(stored), 3)
        texts = [bytes.fromhex(value.split(".")[1]) for value in stored]
        self.assertEqual(len({text[-len(TOKEN):] for text in texts}), 3)    # not only the random start differs

    def test_a_token_saved_before_is_encrypted_when_next_used(self):
        self.save_unencrypted("credential", TOKEN)
        self.save_unencrypted("another", "1//the-token-of-a-player-that-is-switched-off")
        self.assertEqual(self.helper.session_get("credential"), TOKEN)
        self.assertNotOnDisk(TOKEN, TOKEN[:12], TOKEN[-12:])
        encrypted = self.rows()
        self.assertEqual(self.helper.session_get("credential"), TOKEN)
        self.assertEqual(self.rows(), encrypted)        # once is enough
        self.assertEqual(self.helper.session_get("another"), "1//the-token-of-a-player-that-is-switched-off")

    def test_disconnect_revokes_the_real_token(self):
        for name, save in (("encrypted", self.helper.session_put), ("saved before", self.save_unencrypted)):
            with self.subTest(name), mock.patch.object(self.helper.requests, "post", return_value=mock.Mock(status_code=200)) as google:
                save("credential", TOKEN)
                reply = self.helper.app.test_client().post("/disconnect", headers={"Authorization": "Bearer credential"})
                self.assertEqual(reply.status_code, 200)
                self.assertEqual(google.call_args.kwargs["data"], {"token": TOKEN})
                self.assertEqual(self.rows(), {})

    def test_pairing_and_syncing(self):
        client = self.helper.app.test_client()
        pairing = client.post("/pair").get_json()
        page = client.get("/authorize", base_url=self.helper.BASE, query_string={"code": pairing["code"]}).text
        google = client.get(unescape(re.search(r'href="([^"]+)"', page)[1])).location
        state = parse_qs(urlparse(google).query)["state"][0]
        answer = mock.Mock(ok=True, status_code=200)
        answer.json.return_value = {"refresh_token": TOKEN, "access_token": "access", "items": []}
        with mock.patch.object(self.helper.requests, "post", return_value=answer) as post, \
                mock.patch.object(self.helper.requests, "get", return_value=answer):
            self.assertEqual(client.get("/callback", base_url=self.helper.BASE, query_string={"state": state, "code": "code"}).status_code, 200)
            self.assertNotOnDisk(TOKEN)
            bearer = {"Authorization": "Bearer " + pairing["device"]}
            self.assertEqual(client.get("/status", headers=bearer).get_json(), {"status": "connected"})
            self.assertEqual(client.get("/events-native", headers=bearer).status_code, 200)
            self.assertEqual(post.call_args.kwargs["data"]["refresh_token"], TOKEN)

    def test_any_text_comes_back(self):
        for token in ("x", "é中\U0001f600", "v2.not ours", "a" * 5000):
            with self.subTest(token=token[:12]):
                self.helper.session_put("credential", token)
                self.assertEqual(self.helper.session_get("credential"), token)
                self.assertEqual(self.helper.session_pop("credential"), token)
                self.assertIsNone(self.helper.session_get("credential"))
                self.save_unencrypted("credential", token)
                self.assertEqual(self.helper.session_get("credential"), token)
                self.assertEqual(self.helper.session_pop("credential"), token)

    def test_no_token_is_still_refused(self):
        with self.assertRaises(sqlite3.IntegrityError):
            self.helper.session_put("credential", None)
        self.assertEqual(self.rows(), {})


if __name__ == "__main__":
    unittest.main()
