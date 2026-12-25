#!/usr/bin/env python3
"""Who a calendar pairing may connect: tools/calendar_helper/app.py's /authorize and /callback.

A pairing link can be sent to anyone, and whoever finishes it gives the sender's Q2 their calendar. So a person is
asked first, and only the browser that said yes can finish. Needs Flask and requests, skips without them, and never
contacts Google."""
import importlib.util
import os
import re
import sys
import tempfile
import unittest
from html import unescape
from html.parser import HTMLParser
from pathlib import Path
from unittest import mock
from urllib.parse import parse_qs, urlparse

try:
    import flask  # noqa: F401
    import requests  # noqa: F401
except ImportError as error:
    print(f"SKIPPED test_pairing_consent: {error}")
    sys.exit(0)

ROOT = Path(__file__).resolve().parent.parent
TMP = tempfile.TemporaryDirectory()
BASE = "https://helper.test"
os.environ.update(GOOGLE_CLIENT_ID="client-id", GOOGLE_CLIENT_SECRET="client-secret", PUBLIC_BASE_URL=BASE,
                  CALENDAR_DB=os.path.join(TMP.name, "sessions.sqlite3"))
spec = importlib.util.spec_from_file_location("calendar_helper_app", ROOT / "tools/calendar_helper/app.py")
helper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(helper)
helper.app.logger.disabled = True     # one test makes the exchange fail

NAVIGATE = "text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8"


class Granted:
    ok, status_code = True, 200

    def json(self):
        return {"refresh_token": "refresh-token", "access_token": "access-token"}


class Browser:
    """A person's browser: its own cookies, and the Accept header every browser sends."""

    def __init__(self, accept=NAVIGATE):
        self.client, self.headers = helper.app.test_client(), {"Accept": accept} if accept else {}

    def get(self, path, **query):
        return self.client.get(path, base_url=BASE, query_string=query or None, headers=self.headers)


class PairingConsent(unittest.TestCase):
    def setUp(self):
        helper.pairs.clear()
        google = mock.patch.object(helper.requests, "post", return_value=Granted())
        self.google = google.start()
        self.addCleanup(google.stop)
        self.q2 = helper.app.test_client()
        self.pairing = self.q2.post("/pair", base_url=BASE).get_json()

    def status(self):
        return self.q2.get("/status", base_url=BASE,
                           headers={"Authorization": "Bearer " + self.pairing["device"]}).get_json()["status"]

    def ask(self, browser):
        page = browser.get("/authorize", code=self.pairing["code"])
        self.assertEqual(page.status_code, 200, "a browser must be asked before it is sent to Google")
        return page

    def agree(self, browser, page):
        links = re.findall(r'href="([^"]+)"', page.text)
        self.assertEqual(len(links), 1, page.text)
        return browser.client.get(unescape(links[0]), base_url=BASE, headers=browser.headers)

    def state(self, reply):
        self.assertEqual(reply.status_code, 302)
        where = urlparse(reply.headers["Location"])
        self.assertEqual((where.scheme, where.netloc), ("https", "accounts.google.com"))
        return parse_qs(where.query)["state"][0]

    def test_a_person_who_agrees_is_connected(self):
        phone = Browser()
        state = self.state(self.agree(phone, self.ask(phone)))
        done = phone.get("/callback", state=state, code="google-code")
        self.assertEqual((done.status_code, self.status()), (200, "connected"))
        self.assertEqual(self.google.call_count, 1)

    def test_opening_the_link_only_asks(self):
        for _ in range(3):      # a preview, a second look: neither starts or uses up the pairing
            page = self.ask(Browser())
            self.assertNotIn("Location", page.headers)
            self.assertNotIn("accounts.google.com", page.text)
        self.assertNotIn("state", helper.pairs[self.pairing["code"]])
        self.assertEqual(self.status(), "pending")

    def test_the_question_can_be_answered(self):
        text = self.ask(Browser()).text
        self.assertIn("<strong>" + self.pairing["code"] + "</strong>", text)      # what the Q2's screen shows
        self.assertIn("close this page", text)
        self.assertNotIn(self.pairing["device"], text)
        seen, reader = [], HTMLParser()
        reader.handle_data = seen.append
        reader.feed(text)
        reader.close()
        self.assertIn("Continue to Google", "".join(seen))
        self.assertNotRegex("".join(seen), "[<>=]")                                # no tag is broken

    def test_every_accept_header_is_asked(self):
        for accept in (NAVIGATE, "*/*", "image/avif,image/webp,*/*;q=0.8", "application/json", "text/plain"):
            with self.subTest(accept=accept):
                self.ask(Browser(accept))

    def test_the_question_cannot_be_skipped(self):
        victim, sender = Browser(), Browser()
        link = re.search(r'href="([^"]+)"', self.ask(sender).text).group(1)
        prepared = parse_qs(urlparse(unescape(link)).query)
        self.assertEqual(sorted(prepared), ["code", "confirm"])
        for confirm in (prepared["confirm"][0], "", "yes", "\u00e9", self.pairing["code"]):
            with self.subTest(confirm=confirm):     # the sender's own answer does not count for another browser
                page = victim.get("/authorize", code=self.pairing["code"], confirm=confirm)
                self.assertEqual(page.status_code, 200)
                self.assertNotIn("Location", page.headers)
        self.assertNotIn("state", helper.pairs[self.pairing["code"]])

    def test_another_browser_cannot_finish(self):
        for name, sender in (("a browser", Browser()), ("a program", Browser(accept=None))):
            with self.subTest(sender=name):
                helper.pairs.clear()
                self.pairing = self.q2.post("/pair", base_url=BASE).get_json()
                page = sender.get("/authorize", code=self.pairing["code"])
                state = self.state(self.agree(sender, page) if page.status_code == 200 else page)
                victim = Browser()
                self.assertEqual(victim.get("/callback", state=state, code="victims-code").status_code, 400)
                self.begin_own(victim)
                self.assertEqual(victim.get("/callback", state=state, code="victims-code").status_code, 400)
                self.assertEqual((self.google.call_count, self.status()), (0, "pending"))

    def begin_own(self, browser):
        """The victim is in the middle of pairing a Q2 of their own: that yes must not count for this one."""
        own = self.q2.post("/pair", base_url=BASE).get_json()
        self.state(self.agree(browser, browser.get("/authorize", code=own["code"])))

    def test_a_refused_browser_does_not_use_up_the_pairing(self):
        phone = Browser()
        state = self.state(self.agree(phone, self.ask(phone)))
        self.assertEqual(Browser().get("/callback", state=state, code="x").status_code, 400)
        self.assertEqual(phone.get("/callback", state=state, code="google-code").status_code, 200)
        self.assertEqual(self.status(), "connected")

    def test_two_tabs_a_double_click_and_the_link_again(self):
        phone = Browser()
        first, second = self.ask(phone), self.ask(phone)
        states = {self.state(self.agree(phone, page)) for page in (first, first, second)}
        states.add(self.state(phone.get("/authorize", code=self.pairing["code"])))
        self.assertEqual(len(states), 1)        # one authorization, however often it is opened
        self.assertEqual(Browser().get("/authorize", code=self.pairing["code"]).status_code, 400)
        self.assertEqual(phone.get("/callback", state=states.pop(), code="google-code").status_code, 200)
        self.assertEqual(self.status(), "connected")

    def test_a_failed_exchange_starts_over(self):
        phone = Browser()
        first = self.state(self.agree(phone, self.ask(phone)))
        during = []

        def google_fails(*args, **kwargs):
            during.append(phone.get("/authorize", code=self.pairing["code"]))
            raise helper.requests.Timeout()

        self.google.side_effect = google_fails
        self.assertGreaterEqual(phone.get("/callback", state=first, code="google-code").status_code, 500)
        self.assertNotIn("Location", during[0].headers)     # not the spent link again
        self.google.side_effect = None
        second = self.state(self.agree(phone, self.ask(phone)))
        self.assertNotEqual(first, second)
        self.assertEqual(phone.get("/callback", state=first, code="google-code").status_code, 400)
        self.assertEqual(phone.get("/callback", state=second, code="google-code").status_code, 200)
        self.assertEqual(self.status(), "connected")

    def test_one_browser_pairs_two_players(self):
        phone, first = Browser(), self.pairing
        one = self.state(self.agree(phone, self.ask(phone)))
        self.pairing = second = self.q2.post("/pair", base_url=BASE).get_json()
        two = self.state(self.agree(phone, self.ask(phone)))
        self.assertNotEqual(one, two)
        for state, self.pairing in ((one, first), (two, second)):
            self.assertEqual(phone.get("/callback", state=state, code="google-code").status_code, 200)
            self.assertEqual(self.status(), "connected")

    def test_a_forged_cookie_is_not_echoed(self):
        for value in ('"><script>alert(1)</script>', "short", "x" * 44, "\u00e9" * 43):
            with self.subTest(value=value):
                page = helper.app.test_client(use_cookies=False).get("/authorize", base_url=BASE, query_string={
                    "code": self.pairing["code"], "confirm": value}, headers={"Accept": NAVIGATE, "Cookie": "__Host-q2-browser=" + value})
                self.assertEqual(page.status_code, 200)
                self.assertNotIn(value, page.text)

    def test_unknown_and_expired_links(self):
        self.assertEqual(Browser().get("/authorize", code="nope").status_code, 400)
        self.assertEqual(Browser().get("/authorize").status_code, 400)
        unopened = self.q2.post("/pair", base_url=BASE).get_json()["code"]
        helper.pairs[unopened]["expires"] = 0
        self.assertEqual(Browser().get("/authorize", code=unopened).status_code, 400)
        phone = Browser()
        state = self.state(self.agree(phone, self.ask(phone)))
        helper.pairs[self.pairing["code"]]["expires"] = 0
        for browser in (phone, Browser()):
            self.assertEqual(browser.get("/authorize", code=self.pairing["code"]).status_code, 400)
        self.assertEqual(phone.get("/callback", state=state, code="x").status_code, 400)
        for query in ({}, {"state": ""}, {"state": "", "code": "x"}, {"state": "nope", "code": "x"}):
            self.assertEqual(Browser().get("/callback", **query).status_code, 400)
        self.assertEqual(self.google.call_count, 0)

    def test_cookie_and_page_headers(self):
        phone = Browser()
        page = self.ask(phone)
        reply = self.agree(phone, page)
        for response in (page, reply):
            cookie = response.headers["Set-Cookie"]
            self.assertRegex(cookie, r"^__Host-q2-browser=[A-Za-z0-9_-]{43};")
            for part in ("Secure", "HttpOnly", "Path=/", "SameSite=Lax", "Max-Age=600"):
                self.assertIn(part, [p.strip() for p in cookie.split(";")])
            self.assertNotIn("Domain", cookie)
            self.assertEqual(response.headers["Cache-Control"], "no-store")
        self.assertEqual(page.headers.get("X-Frame-Options"), "DENY")
        self.assertIn("frame-ancestors 'none'", page.headers["Content-Security-Policy"])
        self.assertIn("default-src 'none'", page.headers["Content-Security-Policy"])


if __name__ == "__main__":
    unittest.main()
