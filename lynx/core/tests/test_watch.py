import threading
import unittest
import unittest.mock

from lynx_core import prusalink, watch


def printer(id_, driver="prusalink", host="10.0.0.5", password="pw", api_key=None, archived=0):
    return {"id": id_, "driver": driver, "host": host, "password": password, "api_key": api_key, "archived": archived}


class FakeListen:
    """Stands in for prusalink.listen: records each start and blocks until its stop event is set."""

    def __init__(self, fail=None):
        self.calls, self.started, self.fail = [], threading.Semaphore(0), fail

    def __call__(self, host, creds, on_event, on_state, interval, stop):
        self.calls.append({"host": host, "creds": creds, "on_event": on_event, "on_state": on_state, "stop": stop})
        self.started.release()
        if self.fail:
            raise self.fail
        stop.wait(5)


class TestListeners(unittest.TestCase):
    def setUp(self):
        self.got, self.fake = [], FakeListen()
        self.ls = watch.Listeners(lambda pid, ev: self.got.append((pid, ev)), listen=self.fake)
        self.addCleanup(self.ls.stop)

    def wait(self, n):
        for _ in range(n):
            self.assertTrue(self.fake.started.acquire(timeout=5))

    def test_one_listener_per_polled_prusalink_printer(self):
        self.ls.sync([printer(1), printer(2, api_key="KEY", password="pw"), printer(3, driver="bambu"),
                      printer(4, host=None), printer(5, password=None), printer(6, archived=1)])
        self.wait(2)
        self.assertEqual(sorted((c["host"], tuple(c["creds"].items())) for c in self.fake.calls),
                         [("10.0.0.5", (("api_key", "KEY"),)), ("10.0.0.5", (("password", "pw"),))])
        self.ls.sync([printer(1), printer(2, api_key="KEY", password="pw")])  # unchanged: no restart
        self.assertEqual(len(self.fake.calls), 2)

    def test_change_and_removal_stop_the_listener(self):
        self.ls.sync([printer(1)])
        self.wait(1)
        first = self.fake.calls[0]
        self.ls.sync([printer(1, password="new")])
        self.wait(1)
        self.assertTrue(first["stop"].is_set())
        self.assertEqual(self.fake.calls[1]["creds"], {"password": "new"})
        self.ls.sync([printer(1, driver="bambu")])
        self.assertTrue(self.fake.calls[1]["stop"].is_set())
        self.assertIsNone(self.ls.live(1))

    def test_events_live_state_and_time_remaining(self):
        self.ls.sync([printer(1)])
        self.wait(1)
        c = self.fake.calls[0]
        c["on_state"]({"online": True, "open": True, "state": "PRINTING",
                       "job": {"job_id": 5, "percent": 99, "time_remaining": 40}})
        self.assertEqual(self.ls.live(1), {"online": True, "state": "PRINTING", "percent": 99, "error": None})
        c["on_state"]({"online": True, "open": False, "state": "IDLE", "job": None})  # the poll that lost the job
        c["on_event"]({"type": "job_lost", "percent": 99, "job_id": 5})
        c["on_event"]({"type": "progress", "percent": 3})
        self.assertEqual(self.got, [(1, {"type": "job_lost", "percent": 99, "job_id": 5, "time_remaining": 40}),
                                    (1, {"type": "progress", "percent": 3})])
        self.ls.sync([])
        c["on_event"]({"type": "job_finished"})  # a poll in flight when the printer was removed
        c["on_state"]({"online": True, "open": False, "state": "IDLE"})
        self.assertEqual(len(self.got), 2)
        self.assertIsNone(self.ls.live(1))

    def test_changed_is_told_only_of_what_the_page_would_show(self):
        told = []
        self.ls._changed = told.append
        self.ls.sync([printer(1)])
        self.wait(1)
        c = self.fake.calls[0]

        def poll(percent, remaining):
            c["on_state"]({"online": True, "open": True, "state": "PRINTING",
                           "job": {"job_id": 5, "percent": percent, "time_remaining": remaining}})
        poll(41, 600)
        poll(41.7, 595)
        self.assertEqual((told, self.ls.live(1)["percent"]), ([1], 41))
        poll(42, 590)
        self.assertEqual(told, [1, 1])
        self.ls.sync([printer(1, password="new")])
        self.wait(1)
        poll(50, 500)  # the old listener's last poll
        self.assertEqual((told, self.ls.live(1)), ([1, 1], None))

    def test_auth_error_is_shown_not_retried(self):
        self.fake.fail = prusalink.AuthError("PrusaLink refused the credentials (401)")
        self.ls.sync([printer(1)])
        self.wait(1)
        for _ in range(100):
            if self.ls.live(1):
                break
            threading.Event().wait(0.01)
        self.assertIn("refused", self.ls.live(1)["error"])
        self.assertNotIn("pw", str(self.ls.live(1)))

    def wait_live(self, pid):
        for _ in range(500):
            if self.ls.live(pid):
                return self.ls.live(pid)
            threading.Event().wait(0.01)
        return None

    def test_network_denial_is_shown(self):
        self.fake.fail = PermissionError("urllib.Request: audit permission required")
        self.ls.sync([printer(1)])
        self.wait(1)
        self.assertIn("not allowed", self.wait_live(1)["error"])


    def test_an_ended_listener_is_started_again_by_the_next_sync(self):
        self.fake.fail = PermissionError("urllib.Request: audit permission required")  # e.g. a revoked grant
        self.ls.sync([printer(1)])
        self.wait(1)
        self.assertIn("not allowed", self.wait_live(1)["error"])
        for _ in range(500):  # the listener thread ends
            if not self.ls._running[1][2].is_alive():
                break
            threading.Event().wait(0.01)
        self.fake.fail = None
        self.ls.sync([printer(1)])  # e.g. the grant was given again and a printer saved
        self.wait(1)
        self.assertEqual(len(self.fake.calls), 2)

    def test_stop_from_another_thread_ends_every_listener_and_later_syncs(self):
        self.ls.sync([printer(1), printer(2)])
        self.wait(2)
        t = threading.Thread(target=self.ls.stop)
        t.start()
        t.join()
        self.assertTrue(all(c["stop"].is_set() for c in self.fake.calls))
        self.assertIsNone(self.ls.live(1))
        self.ls.sync([printer(3)])  # after stop: nothing starts
        self.assertFalse(self.fake.started.acquire(timeout=0.2))
        self.fake.calls[0]["on_state"]({"online": True, "open": False, "state": "IDLE"})  # a poll in flight
        self.assertIsNone(self.ls.live(1))


class TestAllow(unittest.TestCase):
    def setUp(self):
        self.asked, self.answer, self.fake = [], None, FakeListen()
        self.ls = watch.Listeners(lambda pid, ev: None, listen=self.fake, allow=self.allow)
        self.addCleanup(self.ls.stop)

    def allow(self, host):
        self.asked.append(host)
        return self.answer

    def test_allowed_host_is_asked_once_and_polled(self):
        self.ls.sync([printer(1)])
        self.assertTrue(self.fake.started.acquire(timeout=5))
        self.ls.sync([printer(1)])
        self.assertEqual(self.asked, ["10.0.0.5"])

    def test_refused_host_is_not_polled_or_asked_again_until_changed(self):
        self.answer = "Network access to the printer was not allowed."
        self.ls.sync([printer(1)])
        self.ls.sync([printer(1)])
        self.assertEqual(self.asked, ["10.0.0.5"])
        self.assertEqual(self.fake.calls, [])
        self.assertEqual(self.ls.live(1)["error"], self.answer)
        self.answer = None
        self.ls.sync([printer(1, host="10.0.0.6")])  # an edit asks again
        self.assertTrue(self.fake.started.acquire(timeout=5))
        self.assertEqual(self.asked, ["10.0.0.5", "10.0.0.6"])
        self.ls.sync([])
        self.assertIsNone(self.ls.live(1))

    def test_a_refusal_is_told(self):
        told, self.answer = [], "no"
        self.ls._changed = told.append
        self.ls.sync([printer(1)])
        self.ls.sync([printer(1)])
        self.assertEqual(told, [1])

    def test_retry_asks_an_unchanged_refused_printer_again(self):
        self.answer = "no"
        self.ls.sync([printer(1)])
        self.ls.sync([printer(1)], retry=(2,))  # another printer edited: not asked again
        self.assertEqual(self.asked, ["10.0.0.5"])
        self.answer = None
        self.ls.sync([printer(1)], retry=(1,))
        self.assertEqual(self.asked, ["10.0.0.5", "10.0.0.5"])
        self.assertTrue(self.fake.started.acquire(timeout=5))

    def test_stop_while_a_printer_is_asked_about_starts_nothing(self):
        def allow(host):  # the plug-in unloads while the prompt is up
            self.ls.stop()
            return None
        self.ls._allow = allow
        self.ls.sync([printer(1)])
        self.assertFalse(self.fake.started.acquire(timeout=0.5) and not self.fake.calls[0]["stop"].is_set())
        self.assertIsNone(self.ls.live(1))

    def test_a_sync_during_the_prompt_does_not_start_a_second_listener(self):
        def allow(host):  # the modal prompt runs the event loop: a page message syncs again meanwhile
            self.asked.append(host)
            if len(self.asked) == 1:
                self.ls.sync([printer(1)])
            return None
        self.ls._allow = allow
        self.ls.sync([printer(1)])
        self.assertTrue(self.fake.started.acquire(timeout=5))
        self.assertFalse(self.fake.started.acquire(timeout=0.3))
        self.assertEqual((len(self.asked), len(self.fake.calls)), (1, 1))
        self.ls.stop()
        self.assertTrue(self.fake.calls[0]["stop"].is_set())  # its stop event was kept

    def nested(self, rows, retry=(), answer=None):
        """allow() that, on its first prompt, runs a sync of `rows` (a page message during the modal prompt)."""
        def allow(host):
            self.asked.append(host)
            if len(self.asked) == 1:
                self.ls.sync(rows, retry)
                return answer
            return None
        self.ls._allow = allow

    def test_a_printer_removed_during_its_prompt_gets_no_listener(self):
        self.nested([])
        self.ls.sync([printer(1)])
        self.assertFalse(self.fake.started.acquire(timeout=0.3))
        self.assertEqual(self.fake.calls, [])
        self.assertIsNone(self.ls.live(1))

    def test_a_printer_edited_during_its_prompt_is_polled_with_the_new_settings(self):
        self.nested([printer(1, host="10.0.0.6")])
        self.ls.sync([printer(1)])
        self.assertTrue(self.fake.started.acquire(timeout=5))
        self.assertFalse(self.fake.started.acquire(timeout=0.3))
        self.assertEqual([c["host"] for c in self.fake.calls], ["10.0.0.6"])
        self.assertEqual(self.asked, ["10.0.0.5", "10.0.0.6"])

    def nested_thread_start(self, rows):
        """threading.Thread.start that, once, runs a sync of `rows` first (the threading permission prompt)."""
        real, done = threading.Thread.start, []

        def start(thread):
            if not done:
                done.append(1)
                self.ls.sync(rows)
            real(thread)
        patcher = unittest.mock.patch.object(threading.Thread, "start", start)
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_a_printer_removed_during_the_thread_prompt_is_not_kept(self):
        self.nested_thread_start([])
        self.ls.sync([printer(1)])
        self.assertEqual(self.ls._running, {})
        self.assertIsNone(self.ls.live(1))

    def test_a_printer_edited_during_the_thread_prompt_keeps_only_the_new_listener(self):
        self.nested_thread_start([printer(1, host="10.0.0.6")])
        self.ls.sync([printer(1)])
        (cfg, _, _), = self.ls._running.values()
        self.assertEqual(cfg[0], "10.0.0.6")
        self.assertEqual(len(self.ls._running), 1)

    def test_a_retry_during_the_prompt_is_not_lost(self):
        self.nested([printer(1)], retry=(1,), answer="no")  # saved again while its prompt is up, then No
        self.ls.sync([printer(1)])
        self.assertEqual(self.asked, ["10.0.0.5", "10.0.0.5"])  # asked again after the No
        self.assertTrue(self.fake.started.acquire(timeout=5))

    def test_removed_refused_printer_leaves_no_state(self):
        self.answer = "no"
        self.ls.sync([printer(1)])
        self.ls.sync([])
        self.assertIsNone(self.ls.live(1))


if __name__ == "__main__":
    unittest.main()
