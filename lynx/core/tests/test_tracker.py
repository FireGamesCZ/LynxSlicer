import json
import threading
import unittest

from lynx_core import inventory as inv
from lynx_core.bambu import CANCEL_ERROR
from lynx_core.tracker import PENDING_TTL_S, Tracker

STATS = {"summary": {"filaments": [{"id": 0, "weight": 10.0}]},
         "layers": [{"weight": 2.0} for _ in range(5)]}
STATS2 = {"summary": {"filaments": [{"id": 0, "weight": 7.0}]}, "layers": [{"weight": 7.0}]}
STATS_2F = {"summary": {"filaments": [{"id": 1, "weight": 10.0}, {"id": 2, "weight": 6.0}]},
            "layers": [{"weight": 3.2, "filaments": [{"id": 1, "weight": 2.0}, {"id": 2, "weight": 1.2}]}
                       for _ in range(5)]}
AMS = [{"slot": "ams0-1", "exists": True}]


def status(**kw):
    """A full device_status dict as the host returns it; layer is None when unknown."""
    return {"state": "RUNNING", "percent": 0, "layer": None, "total_layers": None, "job_name": "cube",
            "job_id": "7", "gcode_file": "", "print_error": 0, "trays": [], **kw}


class Clock:
    t = 1000.0

    def __call__(self):
        return self.t


class TestTracker(unittest.TestCase):
    def setUp(self):
        self.conn = inv.connect(":memory:")
        self.pid = inv.add_printer(self.conn, name="P1", driver="bambu", serial="SN1")
        fil = inv.add_filament(self.conn, material="PLA")
        self.spool = inv.add_spool(self.conn, filament_id=fil, initial_g=1000, printer_id=self.pid, slot="ext")
        self.clock = Clock()
        self.t = Tracker(self.conn, self.clock)

    def sent(self, name="cube", dev="SN1", plate=0):
        self.t.sliced(STATS, plate)
        self.t.job_sent(dev, name, plate)

    def st(self, state, dev="SN1", **kw):
        return self.t.state_changed(dev, status(**kw), state)

    def used(self):
        return self.conn.execute("SELECT grams, source FROM usage").fetchall()

    def test_normal_print_deducts_once(self):
        self.sent()
        ev, = self.st("RUNNING")
        self.assertEqual(ev["event"], "job_started")
        self.assertEqual(self.st("PAUSE"), [])
        ev, = self.st("FINISH", layer=5)
        self.assertEqual(ev["event"], "job_finished")
        self.assertEqual(ev["deducted"], [{"spool_id": self.spool, "grams": 10.0, "source": "slicer"}])
        self.assertFalse(ev["manual"])
        self.assertEqual(self.st("FINISH"), [])
        self.assertEqual(len(self.used()), 1)

    def test_cancel_estimates_and_error_code_decides(self):
        self.sent()
        self.st("RUNNING")
        ev, = self.st("FAILED", layer=3, print_error=CANCEL_ERROR)
        self.assertEqual(ev["event"], "job_cancelled")
        self.assertEqual((ev["deducted"][0]["source"], ev["deducted"][0]["grams"]), ("estimate", 5.0))
        self.assertIn("Estimated", ev["note"])
        self.sent()
        self.st("RUNNING", job_id="8")
        ev, = self.st("FAILED", job_id="8", layer=2, print_error=0x12345)
        self.assertEqual(ev["event"], "job_failed")

    def test_restart_mid_print_then_finish(self):
        self.sent()
        self.st("RUNNING")
        t2 = Tracker(self.conn, self.clock)
        self.assertEqual(t2.state_changed("SN1", status(), "RUNNING"), [])
        ev, = t2.state_changed("SN1", status(layer=5), "FINISH")
        self.assertEqual(len(ev["deducted"]), 1)
        self.assertEqual(Tracker(self.conn).state_changed("SN1", status(), "FINISH"), [])
        self.assertEqual(len(self.used()), 1)

    def test_restart_after_print_ended(self):
        self.sent()
        self.st("RUNNING")
        self.st("FINISH")
        self.assertEqual(Tracker(self.conn).state_changed("SN1", status(), "FINISH"), [])
        self.assertEqual(len(self.used()), 1)

    def test_lost_job(self):
        self.sent()
        self.st("RUNNING", layer=4)
        ev, = self.st("IDLE", layer=4)
        self.assertEqual(ev["event"], "job_lost")
        self.assertEqual(ev["deducted"][0]["source"], "estimate")
        # the layer seen at RUNNING is not reused when the end reports none
        self.sent()
        self.st("RUNNING", layer=4)
        ev, = self.st("IDLE")
        self.assertTrue(ev["manual"])
        self.assertEqual(ev["deducted"], [])
        # a different printer job id while running: old one lost, new one started
        self.sent()
        self.st("RUNNING", job_id="8", layer=1)
        a, b = self.st("RUNNING", job_id="9")
        self.assertEqual((a["event"], b["event"]), ("job_lost", "job_started"))

    def test_lost_after_restart_has_no_layer(self):
        self.sent()
        self.st("RUNNING")
        ev, = Tracker(self.conn).state_changed("SN1", status(), "IDLE")
        self.assertEqual((ev["event"], ev["manual"], ev["deducted"]), ("job_lost", True, []))

    def test_finished_job_id_differs_means_lost(self):
        self.sent()
        self.st("RUNNING")
        ev, = Tracker(self.conn).state_changed("SN1", status(job_id="99"), "FINISH")
        self.assertEqual(ev["event"], "job_lost")

    def test_started_elsewhere_needs_manual_usage(self):
        ev, = self.st("RUNNING")
        self.assertTrue(ev["manual"])
        ev, = self.st("FINISH")
        self.assertEqual((ev["deducted"], ev["manual"]), ([], True))
        self.assertIn("manually", ev["note"])
        self.assertEqual(self.used(), [])

    def test_stale_or_foreign_plan_not_applied(self):
        self.sent()
        self.clock.t += PENDING_TTL_S + 1
        ev, = self.st("RUNNING")
        self.assertTrue(ev["manual"])
        self.st("FINISH")
        self.sent("other")
        ev, = self.st("RUNNING", job_id="8")  # job name "cube" does not match what was sent
        self.assertTrue(ev["manual"])

    def test_unknown_device_and_prepare_ignored(self):
        self.sent()
        self.assertEqual([e["event"] for e in self.st("RUNNING", dev="OTHER")], ["unknown_printer"])  # no job
        self.assertEqual(self.st("PREPARE"), [])
        self.assertEqual(self.st("SLICING"), [])
        self.assertEqual(self.conn.execute("SELECT COUNT(*) FROM job").fetchone()[0], 0)

    def test_no_status_path(self):
        self.sent()
        self.assertEqual(self.t.state_changed("SN1", None, "RUNNING")[0]["event"], "job_started")
        ev, = self.t.state_changed("SN1", None, "FINISH")
        self.assertEqual(len(ev["deducted"]), 1)
        self.sent()
        self.t.state_changed("SN1", None, "RUNNING")
        ev, = self.t.state_changed("SN1", None, "FAILED")
        self.assertEqual((ev["deducted"], ev["manual"]), ([], True))

    def test_job_sent_from_another_thread(self):
        self.t.sliced(STATS, 0)
        th = threading.Thread(target=self.t.job_sent, args=("SN1", "cube", 0))
        th.start()
        th.join()
        self.assertEqual(self.st("RUNNING")[0]["manual"], False)

    def test_ams_plan_is_left_unassigned(self):
        self.sent()
        ev, = self.st("RUNNING", trays=AMS)
        self.assertEqual(ev["unassigned"], ["0"])
        ev, = self.st("FINISH")
        self.assertEqual((ev["deducted"], ev["unassigned"]), ([], ["0"]))

    def ams_print(self, mapping, trays=AMS):
        fil = inv.add_filament(self.conn, material="PLA")
        self.a0 = inv.add_spool(self.conn, filament_id=fil, initial_g=500, printer_id=self.pid, slot="ams0-0")
        self.a1 = inv.add_spool(self.conn, filament_id=fil, initial_g=500, printer_id=self.pid, slot="ams0-1")
        self.t.sliced(STATS_2F, 0)
        self.t.job_sent("SN1", "cube", 0, mapping)
        return self.st("RUNNING", trays=trays)[0]

    def test_mapping_charges_each_filament_its_own_spool(self):
        self.ams_print({"1": "ams0-1", "2": "ams0-0"})
        ev, = self.st("FINISH", layer=5)
        self.assertEqual({(d["spool_id"], d["grams"]) for d in ev["deducted"]}, {(self.a1, 10.0), (self.a0, 6.0)})

    def test_mapping_cancel_estimates_per_spool(self):
        self.ams_print({"1": "ams0-0", "2": "ams0-1"})
        ev, = self.st("FAILED", layer=3, print_error=CANCEL_ERROR)
        self.assertEqual({(d["spool_id"], d["grams"], d["source"]) for d in ev["deducted"]},
                         {(self.a0, 5.0, "estimate"), (self.a1, 3.0, "estimate")})

    def test_mapping_to_slot_without_spool_is_unassigned(self):
        ev = self.ams_print({"1": "ams0-1", "2": "ams0-2"})
        self.assertEqual(ev["unassigned"], ["ams0-2"])
        ev, = self.st("FINISH", layer=5)
        self.assertEqual([(d["spool_id"], d["grams"]) for d in ev["deducted"]], [(self.a1, 10.0)])
        self.assertEqual(ev["unassigned"], ["ams0-2"])

    def test_filament_missing_from_mapping_is_unassigned_and_sharing_a_slot_merges(self):
        self.assertEqual(self.ams_print({"1": "ams0-1"})["unassigned"], ["2"])
        self.st("FINISH")
        # two filaments on one slot are merged into it, so the slot's spool is assigned
        self.assertEqual(self.ams_print({"1": "ams0-1", "2": "ams0-1"}, trays=AMS)["unassigned"], [])
        ev, = self.st("FINISH", layer=5)
        self.assertEqual([d["spool_id"] for d in ev["deducted"]], [self.a1])

    def test_mapping_absent_keeps_current_behaviour(self):
        self.assertEqual(self.ams_print(None)["unassigned"], ["1", "2"])
        self.st("FINISH")
        self.assertEqual(self.ams_print({})["unassigned"], ["1", "2"])

    def test_mapping_survives_restart(self):
        self.ams_print({"1": "ams0-1", "2": "ams0-0"})
        ev, = Tracker(self.conn).state_changed("SN1", status(layer=5), "FINISH")
        self.assertEqual({d["spool_id"] for d in ev["deducted"]}, {self.a0, self.a1})
        plan = inv.json.loads(self.conn.execute("SELECT plan_json FROM job").fetchone()[0])
        self.assertEqual(plan["slot_mapping"], {"1": "ams0-1", "2": "ams0-0"})

    def test_removed_printer_is_not_tracked_or_picked(self):
        from lynx_core import ui_api
        inv.finish_job(self.conn, inv.start_job(self.conn, self.pid, "old", {"slots": {}}), "finished")  # history: archived, not deleted
        ui_api.remove_printer(self.conn, self.pid)
        self.assertIsNone(self.t.sliced(STATS))  # no live printer: nothing to check against
        inv.add_printer(self.conn, name="P2", driver="bambu", serial="SN1")  # the serial can be reused
        self.assertEqual(self.t.sliced(STATS)["printer_id"], self.pid + 1)
        self.assertEqual(self.t.state_changed("SN1", status(), "RUNNING")[0]["printer_id"], self.pid + 1)

    def test_sliced_returns_check_for_single_printer(self):
        r = self.t.sliced(STATS, device_status=lambda sn: status(trays=[{"slot": "ext", "exists": True}]))
        self.assertEqual(r["slots"][0]["slot"], "ext")
        inv.add_printer(self.conn, name="P2", driver="bambu")
        self.assertIsNone(self.t.sliced(STATS))
        r = self.t.sliced(STATS, printer_id=self.pid)
        self.assertEqual((r["printer_id"], r["printer"]), (self.pid, "P1"))
        with self.assertRaises(ValueError):
            self.t.sliced({"summary": {"filaments": [{"id": 0, "weight": 1}, {"id": 1, "weight": 1}]},
                           "layers": [{"weight": 2}]})
        self.assertNotIn(-1, self.t.plans)

    def test_sliced_does_not_assume_ext_with_ams_or_offline(self):
        with_ams = self.t.sliced(STATS, device_status=lambda sn: status(trays=AMS))
        self.assertEqual([s["slot"] for s in with_ams["slots"]], ["0"])
        offline = self.t.sliced(STATS, device_status=lambda sn: None)
        self.assertEqual([s["slot"] for s in offline["slots"]], ["0"])
        self.assertEqual([s["slot"] for s in self.t.sliced(STATS)["slots"]], ["0"])
        # connected=False (the host knows the machine but gets no pushes) counts as no status
        gone = self.t.sliced(STATS, device_status=lambda sn: {**status(trays=[{"slot": "ext", "exists": True}]), "connected": False})
        self.assertEqual([s["slot"] for s in gone["slots"]], ["0"])

    def test_a_prusalink_slice_is_checked_against_its_one_holder(self):
        mk4 = inv.add_printer(self.conn, name="MK4", driver="prusalink", host="10.0.0.5")
        r = self.t.sliced(STATS, device_status=lambda sn: self.fail("not a Bambu printer"), printer_id=mk4)
        self.assertEqual((r["printer"], [s["slot"] for s in r["slots"]]), ("MK4", ["ext"]))

    def test_the_checked_printer_is_not_the_charged_one(self):
        other = inv.add_printer(self.conn, name="P2", driver="bambu", serial="SN2")
        self.t.sliced(STATS, 0, printer_id=other)
        self.t.job_sent("SN1", "cube", 0)
        self.st("RUNNING")
        ev, = self.st("FINISH", layer=5)
        self.assertEqual([d["spool_id"] for d in ev["deducted"]], [self.spool])

    def test_serial_case_and_slot_names(self):
        self.conn.execute("UPDATE printer SET serial = ' sn1'")
        self.t.sliced(STATS_2F, 0)
        self.t.job_sent("SN1", "cube", 0, {"1": "ext", "2": "ams0-1"})
        ev, = self.st("RUNNING")
        self.assertEqual((ev["event"], ev["slot_names"]), ("job_started", ["A2 (AMS-1, slot 2)"]))

    def test_unknown_device_is_reported_once(self):
        self.assertEqual(self.st("IDLE", dev="WRONG"), [])
        ev, = self.st("RUNNING", dev="WRONG")
        self.assertEqual((ev["event"], ev["printer"]), ("unknown_printer", "WRONG"))
        self.assertEqual(self.st("PAUSE", dev="WRONG"), [])
        self.assertEqual(self.conn.execute("SELECT count(*) FROM job").fetchone()[0], 0)

    def test_unknown_layer_is_manual_never_zero_grams(self):
        for state, extra in (("FAILED", {}), ("FAILED", {"print_error": CANCEL_ERROR}), ("IDLE", {})):
            for layer in (0, None, -1):
                self.sent()
                self.st("RUNNING", job_id="5")
                t2 = Tracker(self.conn)  # restarted: no remembered layer
                ev, = t2.state_changed("SN1", status(job_id="5", layer=layer, **extra), state)
                self.assertEqual((ev["manual"], ev["deducted"]), (True, []), (state, layer))
                self.assertIn("manually", ev["note"])
        self.assertEqual(self.used(), [])

    def test_plan_is_per_plate(self):
        self.t.sliced(STATS, 0)
        self.t.sliced(STATS2, 1)
        self.t.job_sent("SN1", "cube", 0)
        self.st("RUNNING")
        ev, = self.st("FINISH")
        self.assertEqual(ev["deducted"][0]["grams"], 10.0)
        self.t.job_sent("SN1", "cube", 1)
        self.st("RUNNING", job_id="8")
        ev, = self.st("FINISH", job_id="8")
        self.assertEqual(ev["deducted"][0]["grams"], 7.0)

    def test_unknown_or_unsliced_plate_gives_no_plan(self):
        self.t.sliced(STATS, 0)
        for plate in (-1, 3):
            self.t.job_sent("SN1", "cube", plate)
            self.assertTrue(self.st("RUNNING", job_id=str(10 + plate))[0]["manual"])
            self.st("FINISH", job_id=str(10 + plate))
        self.t.job_sent("SN1", "cube", 0)
        self.t.job_sent("SN1", "cube", 3)  # the older pending plan must not survive
        self.assertTrue(self.st("RUNNING", job_id="20")[0]["manual"])

    def test_reslice_replaces_and_clear_drops(self):
        self.t.sliced(STATS, 0)
        self.t.sliced(STATS2, 0)
        self.t.job_sent("SN1", "cube", 0)
        self.st("RUNNING")
        self.assertEqual(self.st("FINISH")[0]["deducted"][0]["grams"], 7.0)
        self.t.clear()
        self.t.job_sent("SN1", "cube", 0)
        self.assertTrue(self.st("RUNNING", job_id="8")[0]["manual"])

    def test_names_recorded_and_mismatch_needs_both(self):
        self.sent("cube")
        self.st("RUNNING", job_name="")  # printer name unknown: plan applies
        row = self.conn.execute("SELECT plan_json FROM job").fetchone()[0]
        self.assertIn('"sent_name": "cube"', row)
        self.st("FINISH")
        self.sent("cube")
        self.st("RUNNING", job_id="8", job_name="other")
        row = self.conn.execute("SELECT plan_json FROM job ORDER BY id DESC").fetchone()[0]
        self.assertIn('"printer_job_name": "other"', row)
        self.assertIn('"no_plan": true', row)

    def test_same_state_new_job_id_ends_old_as_lost_without_new_layer(self):
        self.sent()
        self.st("RUNNING", layer=4)
        self.sent()
        a, b = self.st("RUNNING", job_id="8", layer=2)  # layer 2 belongs to the new job
        self.assertEqual((a["event"], b["event"]), ("job_lost", "job_started"))
        self.assertEqual((a["manual"], a["deducted"]), (True, []))
        self.assertEqual(self.used(), [])

    def test_pause_then_running_does_not_restart(self):
        self.sent()
        self.assertEqual(len(self.st("RUNNING")), 1)
        self.assertEqual(self.st("PAUSE", layer=2), [])
        self.assertEqual(self.st("RUNNING", layer=2), [])
        self.assertEqual(self.conn.execute("SELECT COUNT(*) FROM job").fetchone()[0], 1)

    def test_two_printers_interleaved_and_pending_not_shared(self):
        inv.add_printer(self.conn, name="P2", driver="bambu", serial="SN2")
        self.sent(dev="SN1")
        ev, = self.st("RUNNING", dev="SN2", job_id="70")  # printer B: A's plan is not consumed
        self.assertTrue(ev["manual"])
        a, = self.st("RUNNING", dev="SN1")
        self.assertFalse(a["manual"])
        self.assertEqual(self.st("FINISH", dev="SN2", job_id="70")[0]["deducted"], [])
        ev, = self.st("FINISH", dev="SN1")
        self.assertEqual(len(ev["deducted"]), 1)


if __name__ == "__main__":
    unittest.main()


NAME = "cube_0.2mm_PLA_MK4_1h.bgcode"


def poll(state, jid=None, percent=None, remaining=None, name=NAME):
    """One PrusaLink (status, job) reply; jid None: no job object (Buddy in FINISHED / STOPPED / IDLE)."""
    if jid is None:
        return {"printer": {"state": state}}, None
    return ({"printer": {"state": state}, "job": {"id": jid, "progress": percent, "time_remaining": remaining}},
            {"id": jid, "state": state, "progress": percent, "file": {"display_name": name}})


OFFLINE = None


class FakePoller:
    """Replays polls (OFFLINE raises OSError, like a printer that does not answer), then sets done."""

    def __init__(self, polls):
        self.polls, self.done = list(polls), threading.Event()

    def poll(self):
        if not self.polls:
            self.done.set()
            raise OSError("no more polls")
        p = self.polls.pop(0)
        if p is OFFLINE:
            raise OSError("offline")
        return p


class TestPrusaLink(unittest.TestCase):
    def setUp(self):
        self.conn = inv.connect(":memory:")
        self.pid = inv.add_printer(self.conn, name="MK4", driver="prusalink", host="10.0.0.5", password="pw")
        fil = inv.add_filament(self.conn, material="PLA")
        self.spool = inv.add_spool(self.conn, filament_id=fil, initial_g=1000, printer_id=self.pid, slot="ext")
        self.clock = Clock()
        self.t = Tracker(self.conn, self.clock)

    def uploaded(self, upload=NAME, stats=STATS):
        self.t.sliced(stats, 0)
        self.t.upload_sent(upload)

    def run_driver(self, *polls):
        """The real driver over the polls, through watch.Listeners; its events fed to the tracker here, as the
        plug-in would on the UI thread."""
        import functools
        import queue
        from lynx_core import prusalink, watch
        fake, got = FakePoller(polls), queue.Queue()
        listen = functools.partial(prusalink.listen, poller=fake, sleep=lambda s: None)
        ls = watch.Listeners(lambda pid, ev: got.put((pid, ev)), interval=0, listen=listen)
        ls.sync(inv.list_printers(self.conn))
        self.assertTrue(fake.done.wait(5))
        ls.stop()
        out = []
        while not got.empty():
            out += self.t.prusalink_event(*got.get())
        return out

    def used(self):
        return [(r["grams"], r["source"]) for r in self.conn.execute("SELECT grams, source FROM usage ORDER BY id")]

    def state(self):
        return self.conn.execute("SELECT state FROM job ORDER BY id DESC").fetchone()[0]

    def test_finished_charges_the_full_plan(self):
        self.uploaded()
        evs = self.run_driver(poll("PRINTING", 5, 1, 3600), poll("PRINTING", 5, 50, 1800), poll("FINISHED"))
        self.assertEqual([e["event"] for e in evs], ["job_started", "job_finished"])
        self.assertFalse(evs[0]["manual"])
        self.assertEqual(evs[0]["job"], NAME)
        self.assertEqual(evs[1]["deducted"], [{"spool_id": self.spool, "grams": 10.0, "source": "slicer"}])
        self.assertEqual(self.state(), "finished")
        plan = json.loads(self.conn.execute("SELECT plan_json FROM job").fetchone()[0])
        self.assertEqual((plan["printer_job_id"], plan["sent_name"]), (5, NAME))

    def test_cancelled_at_n_percent_is_estimated(self):
        self.uploaded()
        evs = self.run_driver(poll("PRINTING", 5, 40, 900), poll("STOPPED"))
        self.assertEqual(evs[-1]["event"], "job_cancelled")
        (grams, source), = self.used()
        self.assertEqual((round(grams, 6), source), (4.05, "estimate"))  # 40.5 % of 10 g
        self.assertIn("40 % printed, as that share of the filament", evs[-1]["note"])
        self.assertEqual(self.state(), "cancelled")

    def test_offline_gap_keeps_the_job_and_its_percent(self):
        self.uploaded()
        evs = self.run_driver(poll("PRINTING", 5, 30, 900), OFFLINE, OFFLINE, poll("PRINTING", 5, 60, 500), OFFLINE,
                              poll("IDLE"))
        self.assertEqual([e["event"] for e in evs], ["job_started", "job_lost"])
        self.assertEqual([(round(g, 6), s) for g, s in self.used()], [(6.05, "estimate")])
        self.assertIn("not reported", evs[-1]["note"])
        self.assertFalse(evs[-1]["manual"])
        self.assertEqual(self.state(), "failed")

    def test_lost_at_99_percent_asks_instead_of_charging(self):
        self.uploaded()
        evs = self.run_driver(poll("PRINTING", 5, 99, 40), poll("IDLE"))
        ev = evs[-1]
        self.assertEqual((ev["event"], ev["manual"], ev["deducted"]), ("job_lost", True, []))
        self.assertIn("Did it finish", ev["note"])
        self.assertIn("10.0 g (External spool)", ev["note"])
        self.assertEqual(self.used(), [])
        self.assertEqual(self.state(), "failed")

    def test_lost_at_99_percent_with_much_time_left_is_estimated(self):
        self.uploaded()
        evs = self.run_driver(poll("PRINTING", 5, 99, 3600), poll("IDLE"))
        self.assertFalse(evs[-1]["manual"])
        self.assertEqual([(round(g, 6), s) for g, s in self.used()], [(9.95, "estimate")])

    def test_lost_at_99_percent_without_time_left_asks(self):
        self.uploaded()
        self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME, "job_id": 5})
        ev, = self.t.prusalink_event(self.pid, {"type": "job_lost", "name": NAME, "percent": 99.5, "job_id": 5})
        self.assertTrue(ev["manual"])

    def test_late_end_without_id_ends_the_only_running_job(self):
        self.uploaded()
        self.run_driver(poll("PRINTING", 5, 70, 600))
        self.t = Tracker(self.conn, self.clock)  # the app was restarted; the print finished meanwhile
        evs = self.run_driver(poll("FINISHED"))  # a fresh driver that first sees FINISHED (no job) reports it late
        self.assertEqual([e["event"] for e in evs], ["job_finished"])
        self.assertEqual(self.used(), [(10.0, "slicer")])
        # Cancelled while the app was closed: the last percent died with the old tracker, so the user is asked.
        self.uploaded()
        self.run_driver(poll("PRINTING", 6, 10, 600))
        self.t = Tracker(self.conn, self.clock)
        ev, = self.run_driver(poll("STOPPED"))
        self.assertEqual((ev["event"], ev["manual"]), ("job_cancelled", True))
        self.assertEqual(self.used(), [(10.0, "slicer")])
        self.assertEqual(self.state(), "cancelled")

    def test_late_end_is_not_given_to_another_or_an_ambiguous_job(self):
        self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME, "job_id": 5})
        late = {"type": "job_finished", "name": None, "percent": 100, "late": True}
        self.assertEqual(self.t.prusalink_event(self.pid, {**late, "job_id": 9}), [])  # another job's end
        inv.start_job(self.conn, self.pid, "second", {"slots": {}})  # two running: an end without id is ambiguous
        self.assertEqual(self.t.prusalink_event(self.pid, late), [])
        self.assertEqual(self.conn.execute("SELECT COUNT(*) FROM job WHERE state = 'running'").fetchone()[0], 2)

    def test_restart_during_the_same_print_keeps_tracking(self):
        self.uploaded()
        self.run_driver(poll("PRINTING", 5, 20, 600))
        self.t = Tracker(self.conn, self.clock)
        evs = self.run_driver(poll("PRINTING", 5, 30, 500), poll("FINISHED"))
        self.assertEqual([e["event"] for e in evs], ["job_finished"])
        self.assertEqual(self.conn.execute("SELECT COUNT(*) FROM job").fetchone()[0], 1)

    def test_new_job_after_a_restart_ends_the_old_one_for_the_user(self):
        self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME, "job_id": 5})
        t2 = Tracker(self.conn, self.clock)
        evs = t2.prusalink_event(self.pid, {"type": "job_started", "name": "other.bgcode", "job_id": 6})
        self.assertEqual([e["event"] for e in evs], ["job_lost", "job_started"])
        self.assertTrue(evs[0]["manual"] and evs[1]["manual"])  # no plan: usage unknown

    def test_plan_only_for_a_matching_recent_upload(self):
        self.uploaded(upload="bracket_0.2mm_PLA_MK4_1h.bgcode")
        ev, = self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME, "job_id": 5})
        self.assertTrue(ev["manual"])  # a cube printed from the USB stick does not take the bracket's plan
        self.t.prusalink_event(self.pid, {"type": "job_cancelled", "name": NAME, "percent": 50, "job_id": 5})
        self.uploaded()
        self.clock.t += PENDING_TTL_S + 1
        ev, = self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME, "job_id": 6})
        self.assertTrue(ev["manual"])
        self.assertEqual(self.used(), [])

    def test_upload_takes_only_the_print_of_the_same_file(self):
        def started(name, jid):
            ev, = self.t.prusalink_event(self.pid, {"type": "job_started", "name": name, "job_id": jid})
            self.t.prusalink_event(self.pid, {"type": "job_cancelled", "name": name, "percent": 0, "job_id": jid})
            return ev["manual"]
        self.uploaded(upload="cube.bgcode")
        self.assertTrue(started("cube_2.bgcode", 1))  # a longer name is another file
        self.assertFalse(started("CUBE.gcode", 2))  # extension and case aside, the same file takes it
        self.uploaded(upload="")  # a host that does not say what it uploaded
        self.assertTrue(started("cube.bgcode", 3))
        self.uploaded()
        self.assertTrue(started(None, 4))  # a job without a name takes no plan
        self.assertTrue(started("", 5))

    def test_percent_maps_through_the_print_time(self):
        # 5 layers of 2 g; the first takes 100 s, the others 25 s each.
        stats = {"summary": {"filaments": [{"id": 0, "weight": 10.0}]},
                 "layers": [{"weight": 2.0, "time": t} for t in (100, 25, 25, 25, 25)]}
        self.uploaded(stats=stats)
        self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME, "job_id": 5})
        ev, = self.t.prusalink_event(self.pid, {"type": "job_cancelled", "name": NAME, "percent": 62, "job_id": 5})
        (grams, source), = self.used()
        # 62 % -> the band middle 62.5 % -> 125 s of 200 s: the end of layer 2, 4 g (by grams alone: 6.25 g)
        self.assertEqual((round(grams, 6), source), (4.0, "estimate"))
        self.assertIn("62 % of the print time", ev["note"])

    def test_cancel_or_loss_at_0_percent_charges_nothing(self):
        self.uploaded()
        evs = self.run_driver(poll("PRINTING", 5, 0, 3600), poll("STOPPED"))
        self.assertEqual((evs[-1]["event"], evs[-1]["manual"], evs[-1]["deducted"]), ("job_cancelled", False, []))
        self.assertIn("0 %", evs[-1]["note"])
        self.uploaded()
        self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME, "job_id": 6})
        ev, = self.t.prusalink_event(self.pid, {"type": "job_lost", "name": NAME, "percent": 0, "job_id": 6})
        self.assertEqual(ev["deducted"], [])
        self.assertEqual(self.used(), [])

    def test_lost_near_the_end_without_a_plan_says_usage_unknown(self):
        self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME, "job_id": 5})
        ev, = self.t.prusalink_event(self.pid, {"type": "job_lost", "name": NAME, "percent": 99.5, "job_id": 5})
        self.assertTrue(ev["manual"])
        self.assertNotIn("full use", ev["note"])
        self.assertIn("Usage unknown", ev["note"])

    def test_late_end_with_an_id_does_not_end_a_job_without_one(self):
        self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME})  # no job id reported
        late = {"type": "job_finished", "name": None, "percent": 100, "late": True, "job_id": 9}
        self.assertEqual(self.t.prusalink_event(self.pid, late), [])
        self.assertEqual(self.state(), "running")

    def test_cancel_with_unknown_percent_asks(self):
        self.uploaded()
        self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME, "job_id": 5})
        ev, = self.t.prusalink_event(self.pid, {"type": "job_cancelled", "name": NAME, "percent": None, "job_id": 5})
        self.assertTrue(ev["manual"])
        self.assertIn("no progress", ev["note"])

    def test_cancel_without_progress_on_an_empty_plan_is_usage_unknown(self):
        self.uploaded(stats={"summary": {"filaments": []}, "layers": []})
        self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME, "job_id": 5})
        ev, = self.t.prusalink_event(self.pid, {"type": "job_cancelled", "name": NAME, "percent": None, "job_id": 5})
        self.assertEqual((ev["event"], ev["manual"]), ("job_cancelled", True))
        self.assertIn("Usage unknown", ev["note"])
        self.assertEqual(self.state(), "cancelled")

    def test_progress_is_remembered_when_the_end_has_none(self):
        self.uploaded()
        self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME, "job_id": 5})
        self.t.prusalink_event(self.pid, {"type": "progress", "layer": None, "percent": 20})
        self.t.prusalink_event(self.pid, {"type": "job_cancelled", "name": NAME, "percent": None, "job_id": 5})
        self.assertEqual([(round(g, 6), s) for g, s in self.used()], [(2.05, "estimate")])

    def test_two_filaments_without_mapping_are_unassigned(self):
        self.uploaded(stats=STATS_2F)
        ev, = self.t.prusalink_event(self.pid, {"type": "job_started", "name": NAME, "job_id": 5})
        self.assertEqual(sorted(ev["unassigned"]), ["1", "2"])

    def test_other_printers_are_left_alone(self):
        bambu = inv.add_printer(self.conn, name="P1", driver="bambu", serial="SN1")
        self.assertEqual(self.t.prusalink_event(bambu, {"type": "job_started", "name": NAME}), [])
        self.assertEqual(self.t.prusalink_event(999, {"type": "job_started", "name": NAME}), [])
        self.assertEqual(self.conn.execute("SELECT COUNT(*) FROM job").fetchone()[0], 0)
