#!/usr/bin/env python3
"""tools/calendar_helper/app.py: strangers asking for pairings must not stop anyone from pairing a Q2.

Needs Flask and requests, skips without them, and never contacts Google."""
import importlib.util
import ipaddress
import os
import re
import sys
import tempfile
import time
import unittest
from html import unescape
from pathlib import Path
from unittest import mock
from urllib.parse import parse_qs, urlparse

try:
    import flask  # noqa: F401
    import requests  # noqa: F401
except ImportError as error:
    print(f"SKIPPED test_pairing_limit: {error}")
    sys.exit(0)

ROOT = Path(__file__).resolve().parent.parent
TMP = tempfile.TemporaryDirectory()
os.environ.update(GOOGLE_CLIENT_ID="client-id", GOOGLE_CLIENT_SECRET="client-secret",
                  PUBLIC_BASE_URL="https://helper.test", CALENDAR_DB=os.path.join(TMP.name, "sessions.sqlite3"))
spec = importlib.util.spec_from_file_location("calendar_helper_app", ROOT / "tools/calendar_helper/app.py")
helper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(helper)


class PairingLimit(unittest.TestCase):
    def setUp(self):
        helper.pairs.clear()
        self.client = helper.app.test_client()

    def pair(self):
        reply = self.client.post("/pair")
        self.assertEqual(reply.status_code, 200, "refused with %d pairings waiting" % len(helper.pairs))
        return reply.get_json()

    def waiting(self, pairing):
        return self.client.get("/status", headers={"Authorization": "Bearer " + pairing["device"]}).status_code == 200

    def sign_in(self, pairing, **answer):
        """Opens the pairing's link and comes back from Google with this answer."""
        begun = self.client.get(pairing["url"])
        if begun.status_code == 200:  # asked first whether it is their Q2
            begun = self.client.get(unescape(begun.text.split('href="')[1].split('"')[0]))
        if begun.status_code != 302:
            return begun.status_code
        state = parse_qs(urlparse(begun.location).query)["state"][0]
        return self.client.get("/callback", base_url=helper.BASE, query_string=dict(answer, state=state)).status_code

    def test_a_code_cannot_be_guessed_and_lasts_ten_minutes(self):
        """Whoever opens the link gives their calendar to the Q2 that shows it, and nothing limits how many codes are tried."""
        made = [self.pair() for _ in range(100)]
        for pairing in made:
            self.assertRegex(pairing["code"], r"\A[\w-]{12,}\Z")     # 72 bits
            self.assertRegex(pairing["device"], r"\A[\w-]{43}\Z")    # 256 bits, as the Q2 expects
            self.assertTrue(0 < helper.pairs[pairing["code"]]["expires"] - time.time() <= 600)
        self.assertEqual(len({pairing[key] for pairing in made for key in ("code", "device")}), 200)
        for key in ("code", "device"):
            self.assertGreater(min(len({pairing[key][at] for pairing in made}) for at in range(12)), 20)  # no part is always the same

    def test_google_is_asked_a_few_times_for_one_pairing(self):
        refuses, accepts = mock.Mock(status_code=400), mock.Mock(status_code=200)
        accepts.json.return_value = {"refresh_token": "token"}
        pairing, other = self.pair(), self.pair()
        with mock.patch.object(helper.requests, "post", return_value=refuses) as google:
            self.assertEqual([self.sign_in(pairing, code="x") for _ in range(20)], [502] * 5 + [400] * 15)
            self.assertEqual(google.call_count, 5)
            self.assertEqual([self.waiting(pairing), self.waiting(other)], [False, True])     # its Q2 can start a new one
            # A person who fails and cancels, more often than anybody would, still gets there.
            for _ in range(4):
                self.assertEqual([self.sign_in(other, code="x"), self.sign_in(other, error="access_denied")], [502, 400])
            google.return_value = accepts
            self.assertEqual(self.sign_in(other, code="right"), 200)
        self.assertEqual(helper.session_get(other["device"]), "token")

    def test_a_flood_does_not_refuse_the_next_player(self):
        for _ in range(500):
            self.pair()
        mine = self.pair()
        for _ in range(500):
            self.pair()
        self.assertTrue(self.waiting(mine), "a pairing made during the flood was lost")

    def test_the_table_stays_bounded_and_drops_the_oldest(self):
        with mock.patch.object(helper, "PAIR_LIMIT", 3):
            made = [self.pair() for _ in range(5)]
        self.assertEqual(list(helper.pairs), [p["code"] for p in made[2:]])
        self.assertEqual([self.waiting(p) for p in made], [False, False, True, True, True])

    def test_the_limit_is_many_pairings_and_little_memory(self):
        self.assertGreaterEqual(helper.PAIR_LIMIT, 5000)
        self.assertLessEqual(helper.PAIR_LIMIT, 50000)

    def test_expired_pairings_go_first(self):
        with mock.patch.object(helper, "PAIR_LIMIT", 2):
            kept, expired = self.pair(), self.pair()
            helper.pairs[expired["code"]]["expires"] = 0
            new = self.pair()
        self.assertEqual(list(helper.pairs), [kept["code"], new["code"]])

    def test_the_proxy_counts_an_ipv6_network_as_one_caller(self):
        """The pattern in docs/google-calendar.md, on an address's bytes as nginx has them. IPv4 stays as it is."""
        text = (ROOT / "docs/google-calendar.md").read_text(encoding="utf-8")
        self.assertIn("\nlimit_req_zone $q2_caller ", text)
        self.assertIn("\n    default $binary_remote_addr;\n", text)
        pattern = re.search(r'\n    "~(.+)" \$q2_network;\n', text)[1].replace("(?<q2", "(?P<q2").encode()
        for address, network in (("192.0.2.1", None), ("::ffff:192.0.2.1", None), ("2001:db8::1:2:3:4", "2001:db8::"),
                                 ("2001:db8:a0a:a:ffff::1", "2001:db8:a0a:a::")): # 0a is a line feed
            found = re.search(pattern, ipaddress.ip_address(address).packed)
            self.assertEqual(found and found["q2_network"], network and ipaddress.ip_address(network).packed[:8], address)


if __name__ == "__main__":
    unittest.main()
