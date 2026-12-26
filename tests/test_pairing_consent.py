#!/usr/bin/env python3
"""Who a calendar pairing may connect: tools/calendar_helper/app.py's /authorize and /callback.

A pairing link can be sent to anyone, and whoever finishes it gives the sender's Q2 their calendar. So a person is
asked first, and only the browser that said yes can finish. Needs Flask and requests, skips without them, and never
contacts Google."""
import base64
import hashlib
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

    def ask(self, browser, code=None):
        page = browser.get("/authorize", code=code or self.pairing["code"])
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
        self.assertIn('<strong translate="no">' + self.pairing["code"] + "</strong>", text)      # what the Q2's screen shows
        self.assertIn("close this page", text)
        self.assertNotIn(self.pairing["device"], text)
        seen, reader = [], HTMLParser()
        reader.handle_data = seen.append
        reader.feed(text)
        reader.close()
        self.assertIn("Continue to Google", "".join(seen))
        self.assertNotRegex("".join(seen), "[<>=]")                                # no tag is broken

    def test_every_accept_header_is_asked(self):
        for accept in (NAVIGATE, "*/*", "image/avif,image/webp,*/*;q=0.8", "application/json", "text/plain", None):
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

    def test_another_browser_cannot_finish_behind_a_proxy_that_drops_accept(self):
        sender = Browser()
        state = self.state(self.agree(sender, self.ask(sender)))
        self.assertEqual(Browser(accept=None).get("/callback", state=state, code="victims-code").status_code, 400)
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

    def test_the_page_after_google_loaded_again_asks_google_once(self):
        """Google takes a code that comes twice for a stolen one, and may end the permission it gave for it."""
        phone, again = Browser(), []
        state = self.state(self.agree(phone, self.ask(phone)))

        def google(*args, **kwargs):
            if not again:
                again.append(None)     # should Google be asked for the second one, it ends here
                again.append(phone.get("/callback", state=state, code="google-code").status_code)
            return Granted()

        self.google.side_effect = google
        self.assertEqual(phone.get("/callback", state=state, code="google-code").status_code, 200)
        self.assertEqual((again[1], self.google.call_count, self.status()), (400, 1, "connected"))

    def test_one_browser_pairs_two_players(self):
        phone, first = Browser(), self.pairing
        one = self.state(self.agree(phone, self.ask(phone)))
        self.pairing = second = self.q2.post("/pair", base_url=BASE).get_json()
        two = self.state(self.agree(phone, self.ask(phone)))
        self.assertNotEqual(one, two)
        for state, self.pairing in ((one, first), (two, second)):
            self.assertEqual(phone.get("/callback", state=state, code="google-code").status_code, 200)
            self.assertEqual(self.status(), "connected")

    def test_an_address_in_a_log_does_not_answer_for_its_browser(self):
        """A proxy writes down the addresses it is asked for."""
        page = self.ask(Browser())
        cookie = re.match("__Host-q2-browser=([^;]+)", page.headers["Set-Cookie"])[1]
        self.assertNotIn(cookie, page.text)
        logged = parse_qs(urlparse(unescape(re.search(r'href="([^"]+)"', page.text)[1])).query)["confirm"][0]
        for value in (cookie, logged):
            with self.subTest(logged=value == logged):
                reply = helper.app.test_client(use_cookies=False).get("/authorize", base_url=BASE, query_string={
                    "code": self.pairing["code"], "confirm": value}, headers={"Cookie": "__Host-q2-browser=" + value})
                self.assertEqual(reply.status_code, 200)     # asked, not sent to Google
        self.assertNotIn("state", helper.pairs[self.pairing["code"]])

    def test_a_forged_cookie_is_not_echoed(self):
        for value in ('"><script>alert(1)</script>', "short", "x" * 44, "\u00e9" * 43):
            with self.subTest(value=value):
                page = helper.app.test_client(use_cookies=False).get("/authorize", base_url=BASE, query_string={
                    "code": self.pairing["code"], "confirm": value}, headers={"Accept": NAVIGATE, "Cookie": "__Host-q2-browser=" + value})
                self.assertEqual(page.status_code, 200)
                self.assertNotIn(value, page.text)

    def ended(self, response, says="This link is mistyped, used or expired", status=400):
        """The page says how to go on. Nobody has to guess what a "Bad Request" is."""
        self.assertEqual(response.status_code, status)
        self.assertIn(says, response.get_data(as_text=True))
        self.assertIn("choose Connect Google Calendar on ", response.get_data(as_text=True))

    def test_unknown_and_expired_links(self):
        self.ended(Browser().get("/authorize", code="nope"))
        self.ended(Browser().get("/authorize"))
        unopened = self.q2.post("/pair", base_url=BASE).get_json()["code"]
        late = Browser()
        asked = self.ask(late, unopened)
        helper.pairs[unopened]["expires"] = 0
        self.ended(Browser().get("/authorize", code=unopened))
        self.ended(self.agree(late, asked))
        phone = Browser()
        state = self.state(self.agree(phone, self.ask(phone)))
        helper.pairs[self.pairing["code"]]["expires"] = 0
        for browser in (phone, Browser()):
            self.ended(browser.get("/authorize", code=self.pairing["code"]))
        self.ended(phone.get("/callback", state=state, code="x"))
        self.ended(Browser().get("/callback", state="nope", code="x"))
        for query in ({}, {"state": ""}, {"state": "", "code": "x"}):
            self.ended(Browser().get("/callback", **query), "not connected yet")
        self.assertEqual(self.google.call_count, 0)

    def test_a_sign_in_that_brings_nothing(self):
        def answer(status, body):
            return [mock.Mock(status_code=status, json=lambda: body)]
        def too_late(*_, **__):
            helper.pairs[self.pairing["code"]]["expires"] = 0
            return answer(200, {})[0]
        phone = Browser()
        for name, query, google, status in (
                ("cancelled", {"error": "access_denied"}, None, 400), ("no code", {}, None, 400),
                ("no answer", {"code": "x"}, helper.requests.Timeout(), 502), ("refused", {"code": "x"}, answer(400, {}), 502),
                ("not an object", {"code": "x"}, answer(200, []), 502), ("no token", {"code": "x"}, answer(200, {}), 502),
                ("too late", {"code": "x"}, too_late, 502)):
            with self.subTest(name):
                self.pairing = self.q2.post("/pair", base_url=BASE).get_json()
                state = self.state(self.agree(phone, self.ask(phone)))
                self.google.side_effect = google
                self.ended(phone.get("/callback", state=state, **query), "not connected yet", status)
                if name != "too late":
                    self.ask(phone)     # the link on the Q2's screen can be opened again, as the page says
        # A Q2 that is connected is not told that it is not.
        self.google.side_effect = None
        self.pairing = self.q2.post("/pair", base_url=BASE).get_json()
        state = self.state(self.agree(phone, self.ask(phone)))
        self.assertEqual(phone.get("/callback", state=state, code="x").status_code, 200)
        self.google.side_effect = helper.requests.Timeout()
        events = self.q2.get("/events-native", base_url=BASE, headers={"Authorization": "Bearer " + self.pairing["device"]})
        self.assertEqual(events.status_code, 502)
        self.assertNotIn("not connected", events.text)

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


class StrictGoogle:
    """Google's side of the sign-in, with the rules its documentation has: an address of the client's own, a verifier
    that fits the challenge (RFC 7636), codes that work once, and a refresh token only for offline access: at the first
    consent, and again only when the person is asked again."""

    def __init__(self):
        self.codes, self.agreed_before, self.given = {}, False, []

    def sign_in(self, address):
        where = urlparse(address)
        asked = {name: value for name, (value,) in parse_qs(where.query, strict_parsing=True).items()}
        assert (where.scheme, where.netloc, where.path) == ("https", "accounts.google.com", "/o/oauth2/v2/auth")
        assert (asked["client_id"], asked["redirect_uri"], asked["response_type"]) == ("client-id", BASE + "/callback", "code")
        assert asked["code_challenge_method"] == "S256" and re.fullmatch("[A-Za-z0-9_-]{43}", asked["code_challenge"]), asked
        code = f"code-{len(self.codes)}"
        self.codes[code] = asked["code_challenge"], asked.get("access_type") == "offline" and (
            not self.agreed_before or asked.get("prompt") == "consent")
        self.agreed_before = True
        return {"state": asked["state"], "code": code}

    def post(self, url, data, **_):
        assert url == "https://oauth2.googleapis.com/token"
        challenge, lasting = self.codes.pop(data["code"], (None, False))
        verifier = data.get("code_verifier", "")
        fits = base64.urlsafe_b64encode(hashlib.sha256(verifier.encode()).digest()).decode().rstrip("=") == challenge
        answer = mock.Mock(ok=False, status_code=400)
        answer.json.return_value = {"error": "invalid_grant"}
        if (fits and re.fullmatch("[A-Za-z0-9._~-]{43,128}", verifier) and data["grant_type"] == "authorization_code" and
                (data["client_id"], data["client_secret"], data["redirect_uri"]) == ("client-id", "client-secret", BASE + "/callback")):
            answer.ok, answer.status_code = True, 200
            answer.json.return_value = {"access_token": "access", "expires_in": 3599, "token_type": "Bearer"}
            if lasting:
                self.given.append(f"refresh-{len(self.given)}")
                answer.json.return_value["refresh_token"] = self.given[-1]
        return answer


class GoogleRules(unittest.TestCase):
    def setUp(self):
        helper.pairs.clear()
        self.google = StrictGoogle()
        post = mock.patch.object(helper.requests, "post", self.google.post)
        post.start()
        self.addCleanup(post.stop)

    def connect(self, phone):
        """One Q2's Connect, finished on the phone: the Q2's status, and the query Google sent the phone back with."""
        q2 = helper.app.test_client()
        pairing = q2.post("/pair", base_url=BASE).get_json()
        page = phone.get("/authorize", code=pairing["code"])
        link = unescape(re.search(r'href="([^"]+)"', page.text).group(1))
        sent = phone.client.get(link, base_url=BASE, headers=phone.headers)
        back = self.google.sign_in(sent.headers["Location"])
        reply = phone.get("/callback", **back)
        self.assertEqual(reply.status_code, 200, reply.text)
        status = q2.get("/status", base_url=BASE, headers={"Authorization": "Bearer " + pairing["device"]}).get_json()["status"]
        return status, back

    def test_every_q2_of_one_account_connects(self):
        phone = Browser()
        for count in range(1, 4):       # the second is another Q2, or the same one after Disconnect
            status, back = self.connect(phone)
            self.assertEqual((status, len(self.google.given)), ("connected", count))
            self.assertEqual(phone.get("/callback", **back).status_code, 400)       # the page loaded again
        self.assertEqual(len(set(self.google.given)), 3)


if __name__ == "__main__":
    unittest.main()
