"""Fixtures in tests/fixtures/prusalink are SYNTHETIC, built from the PrusaLink OpenAPI spec (see its README)."""
import hashlib
import http.server
import json
import os
import subprocess
import sys
import tempfile
import threading
import time
import unittest

from lynx_core import prusalink as pl

FIX = os.path.join(os.path.dirname(__file__), "fixtures", "prusalink")


def load(name):
    with open(os.path.join(FIX, name + ".json")) as f:
        return json.load(f)["polls"]


def replay(polls, state=None):
    state, out = state or {}, []
    for p in polls:
        state, evs = pl.step(state, *((p["status"], p["job"]) if p else (None,)))
        out += evs
    return state, out


def st(state, jid=None, progress=None):
    """A bare status poll (no /api/v1/job reply)."""
    s = {"printer": {"state": state}}
    if jid is not None:
        s["job"] = {"id": jid, "progress": progress}
    return {"status": s, "job": None}


def named(state, jid, progress, name="a.gcode"):
    """A status poll plus its /api/v1/job reply, so the job has a file name."""
    p = st(state, jid, progress)
    p["job"] = {"id": jid, "state": state, "progress": progress, "file": {"name": name.upper(), "display_name": name}}
    return p


NAME = "cube_0.2mm_PLA_MK4_1h.bgcode"


def started(jid):
    return {"type": "job_started", "name": NAME, "total_layers": None, "job_id": jid}


def end(kind, jid, percent, name=NAME, **kw):
    return {"type": kind, "name": name, "layer": None, "total_layers": None, "percent": percent, "job_id": jid, **kw}


def prog(p):
    return {"type": "progress", "layer": None, "percent": p}


class Events(unittest.TestCase):
    def test_full_print(self):
        state, evs = replay(load("mk4_full"))
        self.assertEqual(evs, [started(420), prog(50.0), prog(99.0), end("job_finished", 420, 99.0)])
        self.assertFalse(state["open"])

    def test_finished_state_keeps_the_job(self):
        state, _ = replay(load("mk4_full")[:6])  # two FINISHED polls with no job object
        self.assertEqual((state["state"], state["job"]["job_id"], state["job"]["name"]), ("FINISHED", 420, NAME))

    def test_stopped_is_cancelled(self):
        _, evs = replay(load("mk4_stopped"))
        self.assertEqual(evs, [started(421), prog(31.0), end("job_cancelled", 421, 31.0)])

    def test_error_is_a_hold_not_an_end(self):
        polls = load("mk3_error")
        state, evs = replay(polls[:2])
        self.assertEqual(evs[1:], [])
        self.assertEqual((state["open"], state["error"], state["job"]["percent"]), (True, "Thermal runaway", 12.0))
        state, evs = replay(polls[:3])  # back under a new id, same file: the same print
        self.assertEqual([e["type"] for e in evs], ["job_started", "progress"])
        self.assertEqual(state["job"]["job_id"], 8)
        _, evs = replay(polls)  # faults again, then the print is gone
        self.assertEqual(evs[-1], end("job_lost", 8, 13.0))

    def test_new_id_after_hold_with_other_file_is_another_print(self):
        a, b = load("mk3_error")[0], load("mk3_error")[2]
        b = json.loads(json.dumps(b))
        b["job"]["file"] = {"name": "OTHER.GCO", "display_name": "other.gcode"}
        _, evs = replay([a, st("ERROR"), b])
        self.assertEqual([(e["type"], e.get("job_id")) for e in evs],
                         [("job_started", 7), ("job_lost", 7), ("job_started", 8)])
        _, evs = replay([a, b])  # same file but no hold between: two prints
        self.assertEqual([e["type"] for e in evs], ["job_started", "job_lost", "job_started"])

    def test_error_while_idle_is_silent(self):
        self.assertEqual(replay([st("IDLE"), st("ERROR"), st("IDLE"), st("ERROR")])[1], [])

    def test_pause_attention_busy_resume(self):
        _, evs = replay(load("mk4_pause"))
        self.assertEqual(evs, [started(422), prog(21.0), end("job_finished", 422, 21.0)])

    def test_attach_mid_print(self):
        _, evs = replay(load("mk4_full")[2:])
        self.assertEqual(evs[0], started(420))
        self.assertEqual(sum(e["type"] == "job_started" for e in evs), 1)
        self.assertNotIn("late", evs[0])

    def test_attach_after_finish_is_late_and_anonymous(self):
        # Buddy reports no job in FINISHED: the tracker has to take its own running job of this printer.
        _, evs = replay(load("mk4_full")[4:])
        self.assertEqual(evs, [{"type": "job_finished", "name": None, "layer": None, "total_layers": None,
                                "percent": None, "late": True}])

    def test_attach_idle_is_silent(self):
        self.assertEqual(replay(load("mk4_full")[:1])[1], [])

    def test_missed_finish_between_polls_is_lost(self):
        polls = load("mk4_full")
        _, evs = replay(polls[:4] + polls[6:])  # PRINTING 99 % -> IDLE, FINISHED never seen
        self.assertEqual(evs[-1], end("job_lost", 420, 99.0))

    def test_ready_after_print_is_lost_too(self):
        _, evs = replay([st("PRINTING", 1, 40.0), st("READY")])
        self.assertEqual([e["type"] for e in evs], ["job_started", "job_lost"])

    def test_job_id_change_while_printing(self):
        _, evs = replay([st("PRINTING", 1, 80.0), st("PRINTING", 2, 1.0)])
        self.assertEqual(evs, [
            {"type": "job_started", "name": None, "total_layers": None, "job_id": 1},
            end("job_lost", 1, 80.0, name=None),
            {"type": "job_started", "name": None, "total_layers": None, "job_id": 2}])

    def test_offline_gap_keeps_the_job_open(self):
        polls = load("mk4_full")
        state, evs = replay(polls[1:3] + [None, None])
        self.assertEqual(evs, [started(420), prog(50.0)])
        self.assertTrue(state["open"])
        self.assertFalse(state["online"])
        _, evs = replay(polls[4:5], state)  # back online in FINISHED: a normal end, not late
        self.assertEqual(evs, [end("job_finished", 420, 50.0)])

    def test_offline_then_idle_is_lost(self):
        state, _ = replay([st("PRINTING", 3, 60.0), None])
        self.assertEqual(replay([st("IDLE")], state)[1], [end("job_lost", 3, 60.0, name=None)])

    def test_attention_before_print_opens_nothing(self):
        _, evs = replay([st("IDLE"), st("ATTENTION", 9, 0.0), st("PRINTING", 9, 0.0)])
        self.assertEqual(evs, [{"type": "job_started", "name": None, "total_layers": None, "job_id": 9}])
        self.assertEqual(replay([st("IDLE"), st("ATTENTION", 9, 0.0), st("IDLE")])[1], [])

    def test_attention_with_old_job_does_not_reopen_it(self):
        state, _ = replay(load("mk4_full")[1:5])  # ended: FINISHED
        self.assertEqual(replay([st("IDLE"), st("ATTENTION", 420, 99.0), st("IDLE")], state)[1], [])

    def test_busy_between_terminal_polls_ends_once(self):
        for terminal, kind in (("FINISHED", "job_finished"), ("STOPPED", "job_cancelled")):
            _, evs = replay([st("PRINTING", 5, 40.0), st(terminal), st("BUSY"), st("ATTENTION"), st(terminal)])
            self.assertEqual([e["type"] for e in evs], ["job_started", kind])
            _, evs = replay([st(terminal), st("BUSY"), st(terminal)])  # attached after the end: one late event
            self.assertEqual([(e["type"], e.get("late")) for e in evs], [(kind, True)])

    def assert_two_prints(self, polls, last):
        evs = replay(polls)[1]
        self.assertEqual([(e["type"], e.get("job_id")) for e in evs],
                         [("job_started", 1), ("job_lost", 1), ("job_started", 2)] + last)

    def test_same_file_printed_again_is_not_merged(self):
        # Progress reset: the old print's end was missed, the same file started again.
        self.assert_two_prints([named("PRINTING", 1, 40.0), named("ATTENTION", 1, 40.0), None,
                                named("PRINTING", 2, 0.0), st("IDLE")], [("job_lost", 2)])
        self.assert_two_prints([named("PRINTING", 1, 90.0), st("BUSY"), named("PRINTING", 2, 1.0)], [])

    def test_print_held_before_its_first_percent_is_not_merged(self):
        self.assert_two_prints([named("PRINTING", 1, 0.0), st("ERROR"), named("PRINTING", 2, 0.0),
                                named("PRINTING", 2, 2.0), st("FINISHED")], [("progress", None), ("job_finished", 2)])
        self.assert_two_prints([named("PRINTING", 1, 0.5), st("ERROR"), named("PRINTING", 2, 40.0)], [])
        # held just past the slack, restart read at the slack: still a restart
        self.assert_two_prints([named("PRINTING", 1, 1.5), st("ERROR"), named("PRINTING", 2, 1.0)], [])

    def test_hold_naming_another_job_is_not_merged(self):
        self.assert_two_prints([named("PRINTING", 1, 98.0), None, named("ATTENTION", 2, 98.0),
                                named("PRINTING", 2, 98.0), st("FINISHED")], [("job_finished", 2)])

    def test_terminal_with_another_job_id_closes_the_open_job(self):
        for gap in ([], [None]):
            with self.subTest(gap=gap):
                evs = replay([st("PRINTING", 1, 90.0)] + gap + [st("FINISHED", 2, 100.0)])[1]
                self.assertEqual([(e["type"], e.get("job_id"), e.get("late")) for e in evs],
                                 [("job_started", 1, None), ("job_lost", 1, None), ("job_finished", 2, True)])

    def test_unknown_id_end_does_not_hide_a_known_one(self):
        for between in ([None], [st("BUSY")]):
            with self.subTest(between=between):
                evs = replay([st("FINISHED")] + between + [st("FINISHED", 5, 100.0)])[1]
                self.assertEqual([(e["type"], e.get("job_id"), e.get("late")) for e in evs],
                                 [("job_finished", None, True), ("job_finished", 5, True)])

    def test_other_end_after_an_end_is_reported(self):
        for between in ([], [None], [st("BUSY")]):
            with self.subTest(between=between):
                state, evs = replay([st("PRINTING", 1, 50.0), st("FINISHED")] + between + [st("STOPPED")])
                self.assertEqual([e["type"] for e in evs], ["job_started", "job_finished", "job_cancelled"])
                self.assertEqual(evs[-1], {"type": "job_cancelled", "name": None, "layer": None,
                                           "total_layers": None, "percent": None, "late": True})
                self.assertIsNone(state["job"])  # the finished job is not lent to the cancel

    def test_end_with_a_new_job_id_is_reported(self):
        # MK3 keeps the job id on FINISHED while ENDING: job 1 polled twice is one end, job 2 another.
        _, evs = replay([st("PRINTING", 1, 90.0), st("FINISHED", 1, 100.0), st("FINISHED"), st("FINISHED", 1, 100.0),
                         st("FINISHED", 2, 100.0)])
        self.assertEqual([(e["type"], e.get("job_id"), e.get("late")) for e in evs],
                         [("job_started", 1, None), ("job_finished", 1, None), ("job_finished", 2, True)])

    def test_finished_then_new_print_without_idle(self):
        _, evs = replay([st("PRINTING", 1, 90.0), st("FINISHED"), st("PRINTING", 2, 1.0), st("FINISHED")])
        self.assertEqual([(e["type"], e.get("job_id")) for e in evs],
                         [("job_started", 1), ("job_finished", 1), ("job_started", 2), ("job_finished", 2)])

    def test_paused_then_stopped(self):
        _, evs = replay([st("PRINTING", 1, 30.0), st("PAUSED", 1, 30.0), st("STOPPED")])
        self.assertEqual(evs[1:], [end("job_cancelled", 1, 30.0, name=None)])

    def test_printing_without_job_object_keeps_the_job(self):
        state, evs = replay([st("PRINTING", 4, 10.0), st("PRINTING"), st("PRINTING", 4, 11.0)])
        self.assertEqual([e["type"] for e in evs], ["job_started", "progress"])
        self.assertEqual(evs[1]["percent"], 11.0)

    def test_busy_from_idle_starts_nothing(self):
        self.assertEqual(replay([st("IDLE"), st("BUSY"), st("ATTENTION"), st("IDLE")])[1], [])

    def test_name_of_another_job_is_not_taken(self):
        new = pl.normalise({"printer": {"state": "PRINTING"}, "job": {"id": 2, "progress": 1.0}},
                           {"id": 1, "file": {"name": "OLD.BGC"}})
        self.assertIsNone(new["job"]["name"])


class FakePoller:
    def __init__(self, polls, stop):
        self.polls, self.stop = list(polls), stop

    def poll(self):
        p = self.polls.pop(0)
        if not self.polls:
            self.stop.set()
        if p is None:
            raise TimeoutError("timed out")
        return p["status"], p["job"]


class Listen(unittest.TestCase):
    def run_listen(self, polls, on_event):
        stop, states = threading.Event(), []
        with self.assertLogs("lynx_core.prusalink", "WARNING") as logs:
            pl.listen("h", {}, on_event, states.append, stop=stop, poller=FakePoller(polls, stop), sleep=lambda s: None)
        return states, logs.output

    def test_failing_callback_and_offline(self):
        seen = []

        def on_event(e):
            seen.append(e["type"])
            raise RuntimeError("boom")

        states, logs = self.run_listen([st("PRINTING", 1, 1.0), None, None, st("PRINTING", 2, 1.0)], on_event)
        self.assertEqual(seen, ["job_started", "job_lost", "job_started"])
        self.assertEqual(len(states), 4)
        self.assertEqual(sum("not reachable" in line for line in logs), 1)  # logged once per outage

    def test_failing_on_state_does_not_stop(self):
        stop, seen = threading.Event(), []

        def on_state(s):
            raise RuntimeError("boom")

        with self.assertLogs("lynx_core.prusalink", "ERROR"):
            pl.listen("h", {}, lambda e: seen.append(e["type"]), on_state, stop=stop,
                      poller=FakePoller([st("PRINTING", 1, 1.0), st("FINISHED")], stop), sleep=lambda s: None)
        self.assertEqual(seen, ["job_started", "job_finished"])

    def test_stop_ends_the_wait(self):
        stop = threading.Event()

        class Once:
            def poll(self):
                threading.Timer(0.05, stop.set).start()
                return st("IDLE")["status"], None

        t = threading.Thread(target=pl.listen, args=("h", {}, lambda e: None),
                             kwargs={"interval": 60, "stop": stop, "poller": Once()})
        t.start()
        t.join(5)
        self.assertFalse(t.is_alive())

    def test_bad_shapes_do_not_end_the_job_or_the_loop(self):
        seen, stop = [], threading.Event()
        weird = [{"status": {"printer": {"state": "PRINTING"}, "job": {"id": 5, "progress": "x", "file": 3}},
                  "job": ["x"]}]  # passes nowhere near the poller's checks: step itself must not kill listen
        with self.assertLogs("lynx_core.prusalink", "ERROR"):
            pl.listen("h", {}, lambda e: seen.append(e["type"]), stop=stop, sleep=lambda s: None,
                      poller=FakePoller([st("PRINTING", 5, 50.0)] + weird + [st("PRINTING", 5, 51.0)], stop))
        self.assertEqual(seen, ["job_started", "progress"])  # the bad poll counted as offline: 50 -> 51 only

    def test_auth_error_ends_the_loop(self):
        class Refusing:
            def poll(self):
                raise pl.AuthError("no")
        with self.assertRaises(pl.AuthError):
            pl.listen("h", {}, lambda e: None, poller=Refusing(), sleep=lambda s: None)

    def test_a_network_denial_by_the_host_ends_the_loop(self):
        class Denied:  # the plug-in host's audit hook refusing the request: not an offline printer
            def poll(self):
                raise PermissionError("urllib.Request: audit permission required")
        with self.assertRaises(PermissionError):
            pl.listen("h", {}, lambda e: None, poller=Denied(), sleep=lambda s: None)


PASSWORD, KEY, REALM = "secret", "abc123", "Printer API"


class Handler(http.server.BaseHTTPRequestHandler):
    mode = "digest"
    body = None  # bytes to send instead of the status, with the declared length below
    length = None
    seen = []

    def log_message(self, *a):
        pass

    def authorised(self):
        if self.mode == "key":
            return self.headers.get("X-Api-Key") == KEY
        auth = self.headers.get("Authorization", "")
        if not auth.startswith("Digest "):
            return False
        f = dict(p.strip().split("=", 1) for p in auth[7:].split(","))
        f = {k: v.strip('"') for k, v in f.items()}
        md5 = lambda s: hashlib.md5(s.encode()).hexdigest()
        ha1, ha2 = md5(f"{f['username']}:{REALM}:{PASSWORD}"), md5(f"GET:{f['uri']}")
        return f["username"] == "maker" and f["response"] == md5(f"{ha1}:{f['nonce']}:{f['nc']}:{f['cnonce']}:auth:{ha2}")

    def do_GET(self):
        type(self).seen.append((self.command, self.path))
        if not self.authorised():
            self.send_response(401)
            if self.mode == "digest":
                self.send_header("WWW-Authenticate", f'Digest realm="{REALM}", nonce="n0nce", qop="auth"')
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.path == "/api/v1/job":
            self.send_response(204)
            self.end_headers()
            return
        body = self.body if self.body is not None else json.dumps(
            {"printer": {"state": "PRINTING"}, "job": {"id": 5, "progress": 3.0}}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(self.length if self.length is not None else len(body)))
        self.end_headers()
        self.wfile.write(body)


class Http(unittest.TestCase):
    def setUp(self):
        Handler.seen, Handler.body, Handler.length = [], None, None
        self.srv = http.server.HTTPServer(("127.0.0.1", 0), Handler)
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.host = f"127.0.0.1:{self.srv.server_port}"

    def tearDown(self):
        self.srv.shutdown()
        self.srv.server_close()

    def test_digest(self):
        Handler.mode = "digest"
        status, job = pl.Poller(self.host, {"password": PASSWORD}).poll()
        self.assertEqual((status["job"]["id"], job), (5, None))  # 204 -> None
        self.assertTrue(all(m == "GET" for m, _ in Handler.seen))
        with self.assertRaises(pl.AuthError):
            pl.Poller(self.host, {"password": "wrong"}).poll()

    def test_api_key_header(self):
        Handler.mode = "key"
        p = pl.Poller(self.host, {"api_key": KEY, "password": "ignored"})
        self.assertEqual(p.poll()[0]["job"]["progress"], 3.0)
        with self.assertRaises(pl.AuthError):
            pl.Poller(self.host, {"api_key": "bad"}).poll()

    def test_a_redirect_is_not_followed_and_the_key_goes_nowhere(self):
        other_seen = []

        class Other(http.server.BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_GET(self):
                other_seen.append(self.headers.get("X-Api-Key"))
                self.send_response(200)
                self.send_header("Content-Length", "2")
                self.end_headers()
                self.wfile.write(b"{}")
        other = http.server.HTTPServer(("127.0.0.1", 0), Other)
        threading.Thread(target=other.serve_forever, daemon=True).start()
        self.addCleanup(other.server_close)
        self.addCleanup(other.shutdown)

        class Redirect(Handler):
            def do_GET(self):
                self.send_response(302)
                self.send_header("Location", f"http://127.0.0.1:{other.server_port}/x")
                self.send_header("Content-Length", "0")
                self.end_headers()
        srv = http.server.HTTPServer(("127.0.0.1", 0), Redirect)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        self.addCleanup(srv.server_close)
        self.addCleanup(srv.shutdown)
        for creds in ({"api_key": KEY}, {"password": PASSWORD}):
            with self.assertRaises(OSError):
                pl.Poller(f"127.0.0.1:{srv.server_port}", creds).poll()
        self.assertEqual(other_seen, [])

    def test_truncated_and_empty_replies_are_offline(self):
        Handler.mode = "key"
        # OSError and ValueError are what listen() treats as offline; a truncated or empty body is an OSError.
        for body, length, exc in ((b'{"printer": {"st', 200, OSError), (b"", None, OSError), (b"[]", None, OSError),
                                  (b"not json", None, ValueError)):
            Handler.body, Handler.length = body, length
            with self.subTest(body=body):
                with self.assertRaises(exc):
                    pl.Poller(self.host, {"api_key": KEY}, timeout=2).poll()

    def test_listen_survives_a_truncated_reply(self):
        Handler.mode, Handler.body, Handler.length = "key", b'{"printer"', 100
        stop, states = threading.Event(), []
        calls = []

        def sleep(_):
            calls.append(1)
            Handler.body = Handler.length = None  # the next reply is whole
            if len(calls) == 2:
                stop.set()

        with self.assertLogs("lynx_core.prusalink", "WARNING"):
            pl.listen(self.host, {"api_key": KEY}, lambda e: None, states.append, stop=stop, sleep=sleep)
        self.assertEqual([s["online"] for s in states], [False, True])

    def test_status_without_printer_state_is_offline(self):
        Handler.mode = "key"
        for body in (b"{}", b'{"printer": "PRINTING"}', b'{"printer": {}}', b'{"printer": {"state": 3}}',
                     b'{"printer": {"state": "PRINTING"}, "job": ["x"]}'):
            Handler.body = body
            with self.subTest(body=body), self.assertRaises(OSError):
                pl.Poller(self.host, {"api_key": KEY}, timeout=2).poll()

    def test_environment_proxy_is_not_used(self):
        Handler.mode = "key"
        old = {k: os.environ.get(k) for k in ("http_proxy", "HTTP_PROXY", "no_proxy", "NO_PROXY")}
        os.environ.update(http_proxy="http://127.0.0.1:9", HTTP_PROXY="http://127.0.0.1:9")
        for k in ("no_proxy", "NO_PROXY"):
            os.environ.pop(k, None)
        try:
            self.assertEqual(pl.Poller(self.host, {"api_key": KEY}, timeout=2).poll()[0]["job"]["id"], 5)
            Handler.mode = "digest"
            self.assertEqual(pl.Poller(self.host, {"password": PASSWORD}, timeout=2).poll()[0]["job"]["id"], 5)
        finally:
            for k, v in old.items():
                os.environ.pop(k, None) if v is None else os.environ.__setitem__(k, v)

    def test_recorder_retries_a_bad_version_reply(self):
        Handler.mode, Handler.body = "key", b'["x"]'
        tool = os.path.join(os.path.dirname(__file__), "..", "tools", "prusalink_record.py")
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "rec.jsonl")
            proc = subprocess.Popen([sys.executable, tool, "--host", self.host, "--out", out, "--interval", "0.1"],
                                    env={**os.environ, "PRUSALINK_API_KEY": KEY}, stderr=subprocess.PIPE)
            try:
                time.sleep(0.6)
                Handler.body = json.dumps({"printer": {"state": "IDLE"}, "hostname": "prusa.lan", "api": "2"}).encode()
                time.sleep(0.6)
            finally:
                proc.terminate()
                _, err = proc.communicate(timeout=5)
            with open(out) as f:
                lines = [json.loads(line) for line in f]
        self.assertNotIn(b"Traceback", err)
        self.assertIn("error", lines[0])
        version = next(r["version"] for r in lines if "version" in r)
        self.assertEqual(version, {"printer": {"state": "IDLE"}, "api": "2"})  # hostname dropped
        self.assertIn("status", lines[-1])

    def test_offline_is_oserror(self):
        port = self.srv.server_port
        self.tearDown()
        with self.assertRaises(OSError):
            pl.Poller(f"127.0.0.1:{port}", {"api_key": KEY}, timeout=1).poll()
        self.setUp()


if __name__ == "__main__":
    unittest.main()
