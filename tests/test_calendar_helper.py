#!/usr/bin/env python3
"""Tests for tools/calendar_helper/app.py: pairing, the OAuth hand-off, event conversion and disconnect.

Needs Flask and requests (tools/calendar_helper/requirements.txt) and skips cleanly without them.
Google is never contacted: requests.post and requests.get are replaced in every test."""
from contextlib import closing
import datetime as dt
import importlib.util
import io
import os
import re
import sqlite3
import sys
import tempfile
import threading
import unittest
from html import unescape
from pathlib import Path
from unittest import mock
from urllib.parse import parse_qs, urlparse

try:
    import flask.testing
    import requests
except ImportError as error:
    print(f"SKIPPED test_calendar_helper: {error}")
    sys.exit(0)

ROOT = Path(__file__).resolve().parent.parent
TMP = tempfile.TemporaryDirectory()
os.environ.update(
    GOOGLE_CLIENT_ID="client-id",
    GOOGLE_CLIENT_SECRET="client-secret",
    PUBLIC_BASE_URL="https://helper.test",
    CALENDAR_DB=os.path.join(TMP.name, "sessions.sqlite3"),
)
spec = importlib.util.spec_from_file_location("calendar_helper_app", ROOT / "tools/calendar_helper/app.py")
helper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(helper)


class Person(flask.testing.FlaskClient):
    """A browser on the helper's own address, as its cookie needs, whose owner agrees when the helper asks."""

    def open(self, *args, **kwargs):
        reply = super().open(*args, **{"base_url": helper.BASE, **kwargs})
        agree = re.search(r'href="([^"]+&amp;confirm=[^"]+)"', reply.text) if reply.mimetype == "text/html" else None
        return super().open(unescape(agree[1])) if agree else reply


helper.app.test_client_class = Person


class Reply:
    """Just enough of requests.Response for the helper."""

    def __init__(self, status=200, body=None):
        self.status_code, self.ok, self._body = status, status < 400, body if body is not None else {}

    def json(self):
        return self._body


class NotJson(Reply):
    def json(self):
        raise ValueError("not JSON")


def bearer(device):
    return {"Authorization": "Bearer " + device}


class HelperTest(unittest.TestCase):
    def setUp(self):
        helper.pairs.clear()
        with closing(sqlite3.connect(helper.DB)) as db, db:
            db.execute("DELETE FROM sessions")
        self.client = helper.app.test_client()

    def connect(self, refresh="refresh-token"):
        """Pair a device and finish the OAuth hand-off; returns the device credential."""
        data = self.client.post("/pair").get_json()
        redirect = self.client.get("/authorize", query_string={"code": data["code"]})
        self.assertEqual(redirect.status_code, 302)
        state = parse_qs(urlparse(redirect.headers["Location"]).query)["state"][0]
        with mock.patch.object(helper.requests, "post", return_value=Reply(200, {"refresh_token": refresh})):
            done = self.client.get("/callback", query_string={"state": state, "code": "google-code"})
        self.assertEqual(done.status_code, 200)
        return data["device"]

    def test_session_connections_close_after_success_and_failure(self):
        connect = sqlite3.connect
        opened = []

        def track(*args, **kwargs):
            db = connect(*args, **kwargs)
            opened.append(db)  # keep a reference so garbage collection cannot close it
            return db

        with mock.patch.object(helper.sqlite3, "connect", side_effect=track):
            device = self.connect()
            self.assertEqual(self.client.get("/status", headers=bearer(device)).get_json(),
                             {"status": "connected"})
            with self.assertRaises(sqlite3.IntegrityError):
                helper.session_put(device, None)
            self.assertEqual(helper.session_get(device), "refresh-token")
            with mock.patch.object(helper.requests, "post", return_value=Reply()):
                self.assertEqual(self.client.post("/disconnect", headers=bearer(device)).status_code, 200)
            self.assertIsNone(helper.session_get(device))

        self.assertTrue(opened)
        for db in opened:
            with self.assertRaises(sqlite3.ProgrammingError):
                db.execute("SELECT 1")

    def test_pair_then_connect(self):
        data = self.client.post("/pair").get_json()
        self.assertEqual(data["url"], "https://helper.test/authorize?code=" + data["code"])
        self.assertEqual(self.client.get("/status", headers=bearer(data["device"])).get_json(), {"status": "pending"})
        redirect = self.client.get("/authorize", query_string={"code": data["code"]})
        query = parse_qs(urlparse(redirect.headers["Location"]).query)
        self.assertTrue(redirect.headers["Location"].startswith("https://accounts.google.com/"))
        self.assertEqual(query["code_challenge_method"], ["S256"])
        # Reading events is all that anybody agrees to: every other permission would be kept with the token.
        self.assertEqual(query["scope"], ["https://www.googleapis.com/auth/calendar.events.readonly"])
        state = query["state"][0]
        with mock.patch.object(helper.requests, "post", return_value=Reply(200, {"refresh_token": "r"})) as post:
            done = self.client.get("/callback", query_string={"state": state, "code": "google-code"})
        self.assertEqual(done.status_code, 200)
        self.assertEqual(post.call_args.kwargs["data"]["code"], "google-code")
        self.assertEqual(self.client.get("/status", headers=bearer(data["device"])).get_json(), {"status": "connected"})

    def test_cancel_retry_and_finish_pairing_once(self):
        data = self.client.post("/pair").get_json()
        url = data["url"]

        def begin():
            response = self.client.get(url)
            self.assertEqual(response.status_code, 302)
            return parse_qs(urlparse(response.location).query)["state"][0]

        cancelled = begin()
        with mock.patch.object(helper.requests, "post") as post:
            reply = self.client.get("/callback", query_string={"state": cancelled, "error": "access_denied"})
            self.assertEqual(reply.status_code, 400)
            post.assert_not_called()
        failed = begin()
        self.assertNotEqual(failed, cancelled)
        with mock.patch.object(helper.requests, "post", side_effect=requests.Timeout()):
            reply = self.client.get("/callback", query_string={"state": failed, "code": "first"})
            self.assertEqual(reply.status_code, 502)
        state = begin()
        self.assertNotEqual(state, failed)

        during = []

        def exchange(*args, **kwargs):
            during.append(self.client.get(url).status_code)
            return Reply(body={"refresh_token": "saved"})

        with mock.patch.object(helper.requests, "post", side_effect=exchange) as post:
            reply = self.client.get("/callback", query_string={"state": state, "code": "second"})
            self.assertEqual(reply.status_code, 200)
            self.assertEqual(self.client.get(url).status_code, 400)
            post.assert_called_once()
        self.assertEqual(during, [400])
        self.assertEqual(helper.session_get(data["device"]), "saved")
        self.assertEqual(self.client.get("/status", headers=bearer(data["device"])).get_json(),
                         {"status": "connected"})

    def late_callback(self, *, disconnect=False, grant=None, result=None):
        data = self.client.post("/pair").get_json()
        response = self.client.get(data["url"])
        state = parse_qs(urlparse(response.location).query)["state"][0]
        if grant is None:
            grant = {"refresh_token": "late-refresh", "access_token": "late-access"}
        revocations = []

        def provider(url, **kwargs):
            if url == "https://oauth2.googleapis.com/token":
                if disconnect:
                    reply = self.client.post("/disconnect", headers=bearer(data["device"]))
                    self.assertEqual(reply.status_code, 200)
                else:
                    helper.pairs[data["code"]]["expires"] = 0
                return Reply(body=grant)
            revocations.append((url, kwargs, helper.lock.locked()))
            if isinstance(result, Exception):
                raise result
            return result or Reply()

        with mock.patch.object(helper.requests, "post", side_effect=provider) as post:
            args = {"state": state, "code": "code"}
            reply = self.client.get("/callback", query_string=args)
            self.assertEqual(self.client.get("/callback", query_string=args).status_code, 400)
            self.assertEqual(post.call_count, 2)
        self.assertIsNone(helper.session_get(data["device"]))
        self.assertEqual(self.client.get("/status", headers=bearer(data["device"])).status_code, 401)
        self.assertEqual(len(revocations), 1)
        url, options, locked = revocations[0]
        self.assertFalse(locked)
        self.assertEqual(url, "https://oauth2.googleapis.com/revoke")
        self.assertIs(options.get("allow_redirects"), False)
        self.assertEqual(options.get("timeout"), 15)
        self.assertNotIn(b"late-refresh", reply.data)
        self.assertNotIn(b"late-access", reply.data)
        return reply, options["data"]

    def test_disconnect_during_exchange_revokes_the_late_refresh_token(self):
        reply, sent = self.late_callback(disconnect=True)
        self.assertEqual(reply.status_code, 400)
        self.assertEqual(sent, {"token": "late-refresh"})

    def test_no_token_is_lost_whenever_google_answers_a_disconnect(self):
        """The browser comes back from Google each time Disconnect lets go of the lock, with the token still to be asked
        for or already on its way."""
        real = helper.lock

        class Lock:
            """The helper's own, but something happens right after it was released for the nth time."""
            def __init__(self, turn, happens):
                self.turn, self.happens = turn, happens

            def __enter__(self):
                real.acquire()

            def __exit__(self, *_):
                real.release()
                self.turn -= 1
                if self.turn == 0:
                    self.happens()

        for turn, asked in ((1, False), (2, False), (1, True), (2, True)):
            with self.subTest(turn=turn, asked=asked):
                data = self.client.post("/pair").get_json()
                state = parse_qs(urlparse(self.client.get(data["url"]).location).query)["state"][0]
                issued, revoked, pages, left = [], [], [], []
                paused, done = threading.Event(), threading.Event()

                def callback():
                    pages.append(self.client.get("/callback", query_string={"state": state, "code": "c"}).status_code)
                    done.set()

                def disconnect():
                    left.append(self.client.post("/disconnect", headers=bearer(data["device"])).status_code)

                def pause():
                    paused.set()
                    done.wait(10)

                player = threading.Thread(target=disconnect)

                def provider(url, **kwargs):
                    if url.endswith("/revoke"):
                        revoked.append(kwargs["data"]["token"])
                        return Reply()
                    if asked:
                        helper.lock = Lock(turn, pause)
                        player.start()
                        self.assertTrue(paused.wait(10))
                    issued.append("late")
                    return Reply(body={"refresh_token": "late"})

                try:
                    with mock.patch.object(helper.requests, "post", side_effect=provider):
                        if asked:
                            callback()
                            player.join(10)
                        else:
                            helper.lock = Lock(turn, callback)
                            disconnect()
                finally:
                    helper.lock = real
                self.assertEqual((left, pages), ([200], [400]))  # neither the Q2 nor the browser says "connected"
                self.assertEqual(revoked, issued)
                self.assertEqual(issued, ["late"] if asked else [])
                self.assertIsNone(helper.session_get(data["device"]))

    def test_disconnect_leaves_the_pairing_of_another_q2(self):
        ours, other = (self.client.post("/pair").get_json()["device"] for _ in range(2))
        self.assertEqual(self.client.post("/disconnect", headers=bearer(ours)).status_code, 200)
        self.assertEqual(self.client.get("/status", headers=bearer(ours)).status_code, 401)
        self.assertEqual(self.client.get("/status", headers=bearer(other)).get_json(), {"status": "pending"})

    def test_expiry_during_exchange_revokes_the_late_refresh_token(self):
        reply, sent = self.late_callback()
        self.assertEqual(reply.status_code, 400)
        self.assertEqual(sent, {"token": "late-refresh"})

    def test_late_access_only_grant_is_revoked(self):
        reply, sent = self.late_callback(grant={"access_token": "late-access"})
        self.assertEqual(reply.status_code, 400)
        self.assertEqual(sent, {"token": "late-access"})

    def test_already_revoked_late_grant_stays_cancelled(self):
        reply, _ = self.late_callback(result=Reply(400, {"error": "invalid_token"}))
        self.assertEqual(reply.status_code, 400)

    def test_failed_late_revocation_reports_manual_cleanup_without_a_session(self):
        unreadable = mock.Mock(status_code=400)
        unreadable.json.side_effect = ValueError("late-access")
        for result in (requests.Timeout("late-refresh"), Reply(503), Reply(307), unreadable,
                       Reply(400, {"error": "invalid_request"}), Reply(400, [])):
            with self.subTest(result=result):
                reply, sent = self.late_callback(disconnect=True, result=result)
                self.assertEqual(sent, {"token": "late-refresh"})
                self.assertEqual(reply.status_code, 502)
                self.assertIn(b"Google Account", reply.data)

    def test_a_grant_that_cannot_be_saved_is_revoked(self):
        # As with a full disk: SQLite refuses, and nobody could use or end what is not in the database.
        for result, says in ((Reply(), b""), (Reply(503), b"Google Account"), (requests.Timeout("late-refresh"), b"Google Account")):
            with self.subTest(result=result):
                data = self.client.post("/pair").get_json()
                location = self.client.get("/authorize", query_string={"code": data["code"]}).location
                state = parse_qs(urlparse(location).query)["state"][0]
                revoked = []

                def provider(url, **kwargs):
                    if url.endswith("/token"):
                        return Reply(body={"refresh_token": "late-refresh"})
                    revoked.append((url, kwargs["data"], helper.lock.locked()))
                    if isinstance(result, Exception):
                        raise result
                    return result

                with mock.patch.object(helper.requests, "post", side_effect=provider), \
                        mock.patch.object(helper, "DB", os.path.join(TMP.name, "no-such-folder", "db")), self.assertLogs(helper.app.logger) as log:
                    reply = self.client.get("/callback", query_string={"state": state, "code": "code"})
                self.assertEqual((reply.status_code, revoked), (502, [("https://oauth2.googleapis.com/revoke", {"token": "late-refresh"}, False)]))
                self.assertIn(says, reply.data)
                self.assertNotIn("late-refresh", reply.text + "".join(log.output))
                self.assertIsNone(helper.session_get(data["device"]))
                # The link still works, for when there is room again.
                self.assertEqual(self.client.get("/authorize", query_string={"code": data["code"]}).status_code, 302)

    def test_unknown_pairing_code_and_state_are_rejected(self):
        self.assertEqual(self.client.get("/authorize", query_string={"code": "nope"}).status_code, 400)
        self.assertEqual(self.client.get("/callback", query_string={"state": "nope", "code": "x"}).status_code, 400)
        self.assertEqual(self.client.get("/callback").status_code, 400)

    def test_refresh_grant_rejection_is_distinct_from_temporary_failure(self):
        device = self.connect()
        for failure, expected in (
            (Reply(400, {"error": "invalid_grant"}), 401),
            (Reply(400, {"error": "invalid_client"}), 502),
            (Reply(503, {"error": "invalid_grant"}), 502),
            (requests.Timeout(), 502),
            (Reply(200, []), 502),
            (Reply(200, {"access_token": " "}), 502),
            (Reply(200, {"access_token": 1}), 502),
        ):
            with self.subTest(failure=failure), \
                 mock.patch.object(helper.requests, "post", side_effect=[failure]), \
                 mock.patch.object(helper.requests, "get") as fetch:
                reply = self.client.get("/events-native", headers=bearer(device))
                self.assertEqual(reply.status_code, expected)
                fetch.assert_not_called()
                self.assertEqual(helper.session_get(device), "refresh-token")

        with mock.patch.object(helper.requests, "post", return_value=Reply(200, {"access_token": "new"})), \
             mock.patch.object(helper.requests, "get", return_value=Reply(200, {"items": []})) as fetch:
            reply = self.client.get("/events-native", headers=bearer(device))
        self.assertEqual(reply.data, b"Q2CAL/1\n")
        self.assertEqual(fetch.call_args.kwargs["headers"]["Authorization"], "Bearer new")

    def test_rejected_refresh_allows_an_explicit_disconnect_and_new_pairing(self):
        old = self.connect()
        with mock.patch.object(helper.requests, "post", return_value=Reply(400, {"error": "invalid_grant"})):
            self.assertEqual(self.client.get("/events-native", headers=bearer(old)).status_code, 401)
        with mock.patch.object(helper.requests, "post", return_value=Reply()) as revoke:
            self.assertEqual(self.client.post("/disconnect", headers=bearer(old)).status_code, 200)
            self.assertEqual(revoke.call_args.kwargs["data"], {"token": "refresh-token"})
        self.assertEqual(self.client.get("/status", headers=bearer(old)).status_code, 401)
        new = self.connect("replacement")
        self.assertEqual(helper.session_get(new), "replacement")

    def test_every_device_route_needs_a_known_bearer_key(self):
        for method, path in (("get", "/status"), ("get", "/events-native"), ("post", "/disconnect")):
            with self.subTest(path=path):
                call = getattr(self.client, method)
                self.assertEqual(call(path).status_code, 401)
                self.assertEqual(call(path, headers={"Authorization": "Basic x"}).status_code, 401)
        for method, path in (("get", "/status"), ("get", "/events-native")):
            with self.subTest(path=path):
                self.assertEqual(getattr(self.client, method)(path, headers=bearer("unknown-device")).status_code, 401)

    def test_a_calendar_leaves_by_one_route_only(self):
        """The one with a size limit. A new route belongs in this list only with a limit of its own."""
        self.assertEqual({rule.rule for rule in helper.app.url_map.iter_rules() if rule.endpoint != "static"},
                         {"/pair", "/pair-native", "/authorize", "/callback", "/status", "/events-native", "/disconnect"})
        device = self.connect()
        with mock.patch.object(helper.requests, "post") as post, mock.patch.object(helper.requests, "get") as get:
            self.assertEqual(self.client.get("/events", headers=bearer(device)).status_code, 404)
        post.assert_not_called()
        get.assert_not_called()

    def test_disconnecting_an_unknown_device_is_a_no_op(self):
        with mock.patch.object(helper.requests, "post") as post:
            reply = self.client.post("/disconnect", headers=bearer("unknown-device"))
        self.assertEqual((reply.status_code, reply.get_json()), (200, {"status": "disconnected"}))
        post.assert_not_called()

    def test_native_pages_stop_at_the_utf8_budget_without_a_partial_response(self):
        device = self.connect()
        event = {"summary": "Café", "start": {"date": "2026-12-24"}, "end": {"date": "2026-12-25"}}
        line = "2026-12-24\t2026-12-24\tAll day\tCafé\n".encode()
        expected = b"Q2CAL/1\n" + line * 2
        first = Reply(body={"items": [event], "nextPageToken": "more"})
        second = Reply(body={"items": [event]})
        with mock.patch.object(helper.requests, "post", return_value=Reply(body={"access_token": "at"})):
            with mock.patch.object(helper, "NATIVE_LIMIT", len(expected), create=True), \
                 mock.patch.object(helper.requests, "get", side_effect=[first, second]) as get:
                reply = self.client.get("/events-native", headers=bearer(device))
                self.assertEqual((reply.status_code, reply.data), (200, expected))
                self.assertEqual(get.call_args.kwargs["params"]["pageToken"], "more")
            with mock.patch.object(helper, "NATIVE_LIMIT", len(expected) - 1, create=True), \
                 mock.patch.object(helper.requests, "get", side_effect=[first, first, second]) as get:
                reply = self.client.get("/events-native", headers=bearer(device))
                self.assertEqual(reply.status_code, 413)
                self.assertNotIn(line, reply.data)
                self.assertEqual(get.call_count, 2)

    def test_calendar_pages_keep_valid_neighbors_and_fail_as_a_unit(self):
        device = self.connect()
        valid = {"summary": "A", "start": {"date": "2026-12-24"}, "end": {"date": "2026-12-25"}}
        items = [valid, None, {"start": None}, {"end": []}, dict(valid, summary=7)]
        first = Reply(body={"items": items, "nextPageToken": "more"})
        second = Reply(body={"items": [dict(valid, summary="B")]})
        with mock.patch.object(helper.requests, "post", return_value=Reply(body={"access_token": "at"})):
            with mock.patch.object(helper.requests, "get", side_effect=[first, second]):
                reply = self.client.get("/events-native", headers=bearer(device))
                self.assertEqual(reply.status_code, 200)
                self.assertEqual([row.split(b"\t")[-1] for row in reply.data.splitlines()],
                                 [b"Q2CAL/1", b"A", b"(Untitled)", b"B"])
            for failure in (requests.Timeout(), Reply(body={"items": {}}), Reply(503),
                            Reply(403, {"error": {"errors": [{"reason": "rateLimitExceeded"}]}}),
                            Reply(body={"nextPageToken": []})):
                with mock.patch.object(helper.requests, "get", side_effect=[first, failure]):
                    reply = self.client.get("/events-native", headers=bearer(device))
                    self.assertEqual(reply.status_code, 502)
                    self.assertNotIn(b"Q2CAL/1", reply.data)
            with mock.patch.object(helper.requests, "get", return_value=first):  # there is always one more page
                self.assertEqual(self.client.get("/events-native", headers=bearer(device)).status_code, 413)

    def test_a_sync_ends_when_the_q2_no_longer_waits(self):
        """Each answer comes in time, all of them together do not: the thread is free again for the other Q2s."""
        self.assertIn("CURLOPT_TIMEOUT,30L", (ROOT / "src/calendar_http.c").read_text())
        device, now = self.connect(), [1000.0]

        def slow(*args, **kwargs):
            now[0] += 14
            return Reply(body={"access_token": "at", "items": [], "nextPageToken": "more"})

        with mock.patch.object(helper, "time", mock.Mock(time=helper.time.time, monotonic=lambda: now[0])), \
             mock.patch.object(helper.requests, "post", side_effect=slow), \
             mock.patch.object(helper.requests, "get", side_effect=slow) as get:
            reply = self.client.get("/events-native", headers=bearer(device))
        self.assertEqual((reply.status_code, get.call_count), (504, 2))
        self.assertNotIn(b"Q2CAL/1", reply.data)
        self.assertEqual(helper.session_get(device), "refresh-token")

    def test_half_a_character_in_a_title_does_not_stop_the_other_events(self):
        device = self.connect()
        titles = ["A", "cut \ud83d", "\U0001f389 Tiệc sinh nhật 誕生日", "\udc00", "B"]
        items = [{"summary": title, "start": {"date": "2026-12-24"}, "end": {"date": "2026-12-25"}} for title in titles]
        with mock.patch.object(helper.requests, "post", return_value=Reply(body={"access_token": "at"})), \
             mock.patch.object(helper.requests, "get", return_value=Reply(body={"items": items})):
            reply = self.client.get("/events-native", headers=bearer(device))
        self.assertEqual(reply.status_code, 200)
        self.assertEqual([row.split("\t")[-1] for row in reply.data.decode("utf-8").splitlines()[1:]],
                         ["A", "cut ?", titles[2], "?", "B"])

    def test_a_list_of_several_pages_arrives_whole_and_in_order(self):
        device = self.connect()
        now, hour = dt.datetime.now(dt.timezone.utc), dt.timedelta(hours=1)
        starts = [now + n * hour for n in range(-60 * 24, 200 * 24, 5)]

        def google(url, *, params, **kwargs):
            """Answers as Google's reference for events.list says."""
            low, high = (dt.datetime.fromisoformat(params[name]) for name in ("timeMin", "timeMax"))
            by_start = params.get("orderBy") == "startTime"
            if not low.tzinfo or not high.tzinfo or by_start and params.get("singleEvents") != "true":
                return Reply(400)
            events = [{"summary": str(n), "start": {"dateTime": start.isoformat()}, "end": {"dateTime": (start + hour).isoformat()}}
                      for n, start in enumerate(starts) if start + hour > low and start < high]
            if not by_start:
                events.reverse()
            size = min(int(params.get("maxResults", 250)), 250)
            pages = [events[n:n + size] for n in range(0, len(events), size)]
            pages.insert(1, [])  # a page may be empty although more follow
            page, fields = int(params.get("pageToken", 0)), params.get("fields", "items,nextPageToken")
            body = {"items": pages[page]}
            if page + 1 < len(pages):
                body["nextPageToken"] = str(page + 1)
            if "items(" in fields:
                body["items"] = [{name: event[name] for name in event if name in fields} for event in pages[page]]
            return Reply(body={name: body[name] for name in body if name in fields})

        with mock.patch.object(helper.requests, "post", return_value=Reply(body={"access_token": "at"})), \
             mock.patch.object(helper.requests, "get", side_effect=google):
            reply = self.client.get("/events-native", headers=bearer(device))
        self.assertEqual(reply.status_code, 200)
        numbers = [int(row.split("\t")[3]) for row in reply.get_data(as_text=True).splitlines()[1:]]
        self.assertEqual(numbers, list(range(numbers[0], numbers[-1] + 1)))
        self.assertLess(starts[numbers[0]], now - dt.timedelta(days=30))
        self.assertGreater(starts[numbers[-1]], now + dt.timedelta(days=89))

    def test_events_native_conversion(self):
        device = self.connect()
        items = [
            {"summary": "  Holiday  ", "start": {"date": "2026-12-24"}, "end": {"date": "2026-12-26"}},
            {"summary": "Stand-up", "start": {"dateTime": "2026-12-21T09:00:00Z"}, "end": {"dateTime": "2026-12-21T09:30:00Z"}},
            {"summary": "Cancelled", "status": "cancelled", "start": {"date": "2026-12-22"}, "end": {"date": "2026-12-23"}},
            {"start": {"date": "2026-12-27"}, "end": {"date": "2026-12-28"}},
            {"summary": "No end", "start": {"date": "2026-12-29"}},
        ]
        with mock.patch.object(helper.requests, "post", return_value=Reply(200, {"access_token": "at"})), \
             mock.patch.object(helper.requests, "get", return_value=Reply(200, {"items": items})):
            reply = self.client.get("/events-native", headers=bearer(device))
        self.assertEqual(reply.status_code, 200)
        self.assertEqual(
            reply.get_data(as_text=True),
            "Q2CAL/1\n"
            "2026-12-24\t2026-12-25\tAll day\tHoliday\n"
            "2026-12-21\t2026-12-21\t09:00-09:30\tStand-up\n"
            "2026-12-27\t2026-12-27\tAll day\t(Untitled)\n",
        )

    def test_timed_events_keep_their_own_days_and_hours_on_one_line_each(self):
        device = self.connect()
        items, expected = [], "Q2CAL/1\n"
        # Google gives the times in the calendar's own time zone; an event that ends at midnight is not on the next day.
        for start, end, line in (
            ("2026-12-22T06:30:00+07:00", "2026-12-22T07:30:00+07:00", "2026-12-22\t2026-12-22\t06:30-07:30"),
            ("2026-12-21T20:00:00-05:00", "2026-12-21T21:00:00-05:00", "2026-12-21\t2026-12-21\t20:00-21:00"),
            ("2026-12-21T21:00:00+01:00", "2026-12-22T00:00:00+01:00", "2026-12-21\t2026-12-21\t21:00-00:00"),
            ("2026-12-21T00:00:00+01:00", "2026-12-21T00:00:00+01:00", "2026-12-21\t2026-12-21\t00:00-00:00"),
            # The clocks go back in the night to 25 October.
            ("2026-10-24T23:00:00+02:00", "2026-10-25T03:30:00+01:00", "2026-10-24\t2026-10-25\t23:00-03:30"),
            ("2026-10-23T18:00:00+02:00", "2026-10-26T00:00:00+01:00", "2026-10-23\t2026-10-25\t18:00-00:00"),
        ):
            items.append({"summary": "Dentist\t2nd floor\r\nBring card", "start": {"dateTime": start}, "end": {"dateTime": end}})
            expected += line + "\tDentist 2nd floor Bring card\n"
        with mock.patch.object(helper.requests, "post", return_value=Reply(body={"access_token": "at"})), \
             mock.patch.object(helper.requests, "get", return_value=Reply(body={"items": items})):
            reply = self.client.get("/events-native", headers=bearer(device))
        self.assertEqual((reply.status_code, reply.get_data(as_text=True)), (200, expected))

    def test_disconnect_revokes_and_forgets_the_session(self):
        device = self.connect("refresh-1")
        with mock.patch.object(helper.requests, "post", return_value=Reply(200)) as post:
            reply = self.client.post("/disconnect", headers=bearer(device))
        self.assertEqual(reply.get_json(), {"status": "disconnected"})
        self.assertEqual(post.call_args.args[0], "https://oauth2.googleapis.com/revoke")
        self.assertEqual(post.call_args.kwargs["data"], {"token": "refresh-1"})
        self.assertEqual(self.client.get("/status", headers=bearer(device)).status_code, 401)

    def test_a_failed_revoke_keeps_the_session_so_disconnect_can_be_retried(self):
        device = self.connect("refresh-1")
        for failure in (dict(return_value=Reply(503)), dict(side_effect=requests.ConnectionError())):
            with self.subTest(failure=failure), mock.patch.object(helper.requests, "post", **failure):
                self.assertEqual(self.client.post("/disconnect", headers=bearer(device)).status_code, 502)
                self.assertEqual(self.client.get("/status", headers=bearer(device)).get_json(), {"status": "connected"})
        with mock.patch.object(helper.requests, "post", return_value=Reply(200)) as post:
            self.assertEqual(self.client.post("/disconnect", headers=bearer(device)).get_json(), {"status": "disconnected"})
        self.assertEqual(post.call_args.kwargs["data"], {"token": "refresh-1"})
        self.assertEqual(self.client.get("/status", headers=bearer(device)).status_code, 401)

    def test_no_request_to_google_follows_a_redirect(self):
        """These requests carry the client secret, codes and tokens. requests' own redirect code runs; only the wire is replaced.
        Google's certificate is checked and the time limited for each of them."""
        def send(adapter, request, **kwargs):
            url = urlparse(request.url)
            asked.append(url.hostname)
            limits.append((kwargs["timeout"], bool(kwargs["verify"])))
            reply = requests.Response()
            reply.status_code, reply.url, reply.request = 200, request.url, request
            reply.raw = io.BytesIO(b'{"access_token": "at", "refresh_token": "another", "items": []}')
            if url.path == moved:
                reply.status_code, reply.headers["Location"] = status, "https://elsewhere.test/"
            return reply

        def sign_in(device):
            data = self.client.post("/pair").get_json()
            google = self.client.get("/authorize", query_string={"code": data["code"]}).location
            return self.client.get("/callback", query_string={"state": parse_qs(urlparse(google).query)["state"][0], "code": "c"})

        def events(device):
            return self.client.get("/events-native", headers=bearer(device))

        def disconnect(device):
            return self.client.post("/disconnect", headers=bearer(device))

        for status in (302, 307, 308):
            for moved, ask in (("/token", sign_in), ("/token", events), ("/calendar/v3/calendars/primary/events", events),
                               ("/revoke", disconnect)):
                with self.subTest(status=status, moved=moved, ask=ask.__name__):
                    device, asked, limits = self.connect(), [], []
                    with mock.patch.object(requests.adapters.HTTPAdapter, "send", send):
                        reply = ask(device)
                    self.assertTrue(asked)
                    # requests waits for ever unless told, and the helper has only a few threads.
                    self.assertEqual(set(limits), {(15, True)})
                    self.assertNotIn("elsewhere.test", asked)
                    self.assertEqual(reply.status_code, 502)
                    self.assertEqual(helper.session_get(device), "refresh-token")

    def test_a_token_google_no_longer_knows_is_forgotten(self):
        # Google answers 400 to revoking a token that is already revoked or expired: nothing is left to revoke.
        device = self.connect("refresh-1")
        with mock.patch.object(helper.requests, "post", return_value=Reply(400, {"error": "invalid_token"})):
            self.assertEqual(self.client.post("/disconnect", headers=bearer(device)).get_json(), {"status": "disconnected"})
        self.assertEqual(self.client.get("/status", headers=bearer(device)).status_code, 401)

    def test_any_other_revoke_error_keeps_the_session(self):
        # `invalid_request` means the token is not revocable (a malformed request): it may still be valid at Google.
        device = self.connect("refresh-1")
        for label, answer in (("invalid_request", Reply(400, {"error": "invalid_request"})), ("no error code", Reply(400, {})),
                              ("a list", Reply(400, ["not", "an", "object"])), ("not JSON", NotJson(400))):
            with self.subTest(label), mock.patch.object(helper.requests, "post", return_value=answer):
                self.assertEqual(self.client.post("/disconnect", headers=bearer(device)).status_code, 502)
                self.assertEqual(self.client.get("/status", headers=bearer(device)).get_json(), {"status": "connected"})


if __name__ == "__main__":
    unittest.main(verbosity=1)
