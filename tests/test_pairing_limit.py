#!/usr/bin/env python3
"""tools/calendar_helper/app.py: strangers asking for pairings must not stop anyone from pairing a Q2.

Needs Flask and requests, skips without them, and never contacts Google."""
import importlib.util
import ipaddress
import os
import re
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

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
