import json
import unittest

from lynx_core import inventory as inv
from lynx_core.ui_api import filament_label, handle


class Base(unittest.TestCase):
    def setUp(self):
        self.c = inv.connect(":memory:")
        self.n = 0

    def call(self, op, **args):
        self.n += 1
        r = handle(self.c, {"id": self.n, "op": op, "args": args})
        self.assertEqual(r["id"], self.n)
        return r

    def ok(self, op, **args):
        r = self.call(op, **args)
        self.assertTrue(r["ok"], r)
        return r["result"]

    def err(self, op, fragment, **args):
        r = self.call(op, **args)
        self.assertFalse(r["ok"], r)
        self.assertIn(fragment, r["error"])


class TestRemovePrinter(Base):
    def setUp(self):
        super().setUp()
        self.f = self.ok("add_filament", material="PLA")["id"]
        self.p = self.ok("add_printer", name="P1P", driver="bambu", serial="SN1")["id"]
        self.s = self.ok("add_spool", filament_id=self.f, initial_g=1000, printer_id=self.p, slot="ext")["id"]

    def test_remove_hides_printer_unloads_spools_keeps_history(self):
        inv.finish_job(self.c, inv.start_job(self.c, self.p, "cube", {"slots": {}}), "finished")
        self.ok("remove_printer", printer_id=self.p)
        self.assertEqual(self.ok("list_printers"), [])
        row = inv.get_printer(self.c, self.p)
        self.assertEqual((row["archived"], row["serial"]), (1, ""))  # the serial is in ignored_printer
        spool, = self.ok("list_spools")
        self.assertEqual((spool["printer_id"], spool["slot"], spool["archived"], spool["location"]),
                         (None, None, False, "Not loaded"))
        self.assertEqual(self.ok("list_jobs")[0]["printer"], "P1P")
        self.assertNotEqual(self.ok("add_printer", name="P1S", driver="bambu", serial="SN1")["id"], self.p)

    def test_refused_cases(self):
        j = inv.start_job(self.c, self.p, "cube", {"slots": {}})
        r = handle(self.c, {"id": 1, "op": "remove_printer", "args": {"printer_id": self.p}})
        self.assertEqual((r["ok"], r["conflict"], r["held_id"], r["arg"]), (False, True, j, "end_running"))
        self.assertIn("still printing on P1P", r["error"])
        self.assertEqual(len(self.ok("list_printers")), 1)
        inv.finish_job(self.c, j, "failed")
        self.err("remove_printer", "does not exist", printer_id=999)
        self.ok("remove_printer", printer_id=self.p)
        self.err("remove_printer", "does not exist", printer_id=self.p)

    def test_remove_ends_the_running_job_only_when_confirmed_by_id(self):
        j = inv.start_job(self.c, self.p, "cube", {"slots": {}})
        for bad in (j + 1, None):
            args = {"printer_id": self.p, **({} if bad is None else {"end_running": bad})}
            self.assertTrue(handle(self.c, {"id": 1, "op": "remove_printer", "args": args})["conflict"])
        self.assertEqual(inv.get_printer(self.c, self.p)["archived"], 0)
        self.ok("remove_printer", printer_id=self.p, end_running=j)
        self.assertEqual(self.ok("list_jobs")[0]["state"], "failed")
        self.assertEqual(self.ok("list_printers"), [])

    def test_a_failed_removal_leaves_the_job_running(self):
        j = inv.start_job(self.c, self.p, "cube", {"slots": {}})
        self.c.execute("CREATE TRIGGER no BEFORE UPDATE OF archived ON printer BEGIN SELECT RAISE(ABORT, 'no'); END")
        self.err("remove_printer", "database error", printer_id=self.p, end_running=j)
        self.assertEqual(self.ok("list_jobs")[0]["state"], "running")
        self.assertEqual(self.ok("list_spools")[0]["slot"], "ext")

    def test_conflict_names_every_running_job_and_confirming_ends_all(self):
        a = inv.start_job(self.c, self.p, "cubeA", {"slots": {}})
        b = inv.start_job(self.c, self.p, "cubeB", {"slots": {}})
        r = handle(self.c, {"id": 1, "op": "remove_printer", "args": {"printer_id": self.p}})
        self.assertEqual(r["held_id"], b)
        self.assertIn("cubeA", r["error"])
        self.assertIn("cubeB", r["error"])
        self.ok("remove_printer", printer_id=self.p, end_running=b)
        self.assertEqual({j["state"] for j in self.ok("list_jobs")}, {"failed"})
        self.assertEqual(self.ok("list_printers"), [])

    def test_archived_printer_is_unknown_everywhere(self):
        self.ok("remove_printer", printer_id=self.p)
        self.err("add_spool", "does not exist", filament_id=self.f, initial_g=10, printer_id=self.p, slot="ext")
        self.err("assign_spool", "does not exist", spool_id=self.s, printer_id=self.p, slot="ext")
        self.err("update_printer", "does not exist", printer_id=self.p, name="x")
        self.err("printer_slots", "does not exist", printer_id=self.p)
        self.err("check_plan", "does not exist", printer_id=self.p, plan={"slots": {}})


class TestFlow(Base):
    def test_full_flow(self):
        f = self.ok("add_filament", vendor="Prusament", material="PLA", name="Galaxy <b>Black</b>",
                    color_hex="#1a1a1a", spool_tare_g=200)["id"]
        p = self.ok("add_printer", name="P1P", driver="bambu")["id"]
        s = self.ok("add_spool", filament_id=f, initial_g=1000, printer_id=p, slot="ext")["id"]
        self.ok("log_manual_usage", spool_id=s, grams=100, note="benchy")
        spool, = self.ok("list_spools")
        self.assertEqual((spool["remaining_g"], spool["percent"], spool["location"]), (900, 90.0, "P1P / External spool"))
        self.assertEqual((spool["vendor"], spool["color_hex"], spool["name"]), ("Prusament", "#1A1A1A", "Galaxy <b>Black</b>"))
        w = self.ok("weigh_spool", spool_id=s, gross_g=1000)["usage_id"]  # 800 g of filament left
        self.assertEqual(self.ok("list_spools")[0]["remaining_g"], 800)
        self.assertEqual([u["source"] for u in self.ok("list_usage", spool_id=s)], ["weighed", "manual"])
        self.ok("undo_usage", usage_id=w)
        self.assertEqual(self.ok("list_spools")[0]["remaining_g"], 900)
        self.ok("assign_spool", spool_id=s)  # unload
        self.assertEqual(self.ok("list_spools")[0]["location"], "Not loaded")
        self.ok("archive_spool", spool_id=s)
        self.assertEqual(self.ok("list_spools"), [])
        self.assertEqual(len(self.ok("list_spools", include_archived=True)), 1)
        self.assertEqual(len(self.ok("list_usage", spool_id=s)), 1)
        self.err("log_manual_usage", "archived", spool_id=s, grams=1)

    def test_slot_is_taken_over(self):
        f = self.ok("add_filament", material="PETG")["id"]
        p = self.ok("add_printer", name="X", driver="prusalink", host="10.0.0.2")["id"]
        a = self.ok("add_spool", filament_id=f, initial_g=500)["id"]
        b = self.ok("add_spool", filament_id=f, initial_g=500, printer_id=p, slot="t1")["id"]
        r = self.call("assign_spool", spool_id=a, printer_id=p, slot="t1")
        self.assertFalse(r["ok"])
        self.assertTrue(r["conflict"])
        self.assertIn(f"t1 holds spool #{b} (PETG); replace it?", r["error"])
        r = self.call("add_spool", filament_id=f, initial_g=1, printer_id=p, slot="t1")
        self.assertTrue(r["conflict"])
        self.ok("assign_spool", spool_id=b, printer_id=p, slot="t1")  # its own slot is no conflict
        self.assertEqual(r["held_id"], b)
        r = self.call("assign_spool", spool_id=a, printer_id=p, slot="t1", replace=b + 1)  # not the spool shown
        self.assertTrue(r["conflict"])
        self.assertEqual(r["held_id"], b)
        self.ok("assign_spool", spool_id=a, printer_id=p, slot="t1", replace=b)
        by_id = {s["id"]: s["location"] for s in self.ok("list_spools")}
        self.assertEqual(by_id, {a: "X / t1", b: "Not loaded"})


class TestBadInput(Base):
    def setUp(self):
        super().setUp()
        self.f = self.ok("add_filament", material="PLA", spool_tare_g=200)["id"]
        self.s = self.ok("add_spool", filament_id=self.f, initial_g=1000)["id"]

    def test_envelope(self):
        for msg in (None, [], "x", 5, {}, {"id": 1}, {"id": 1, "op": 7}, {"id": 1, "op": "nope"},
                    {"id": 1, "op": "list_spools", "args": []}, {"id": 1, "op": "list_spools", "args": "x"}):
            r = handle(self.c, msg)
            self.assertFalse(r["ok"], msg)
            self.assertIsInstance(r["error"], str)
        self.assertEqual(handle(self.c, {"id": 9, "op": "nope"})["id"], 9)
        self.assertTrue(handle(self.c, {"id": 1, "op": "list_spools", "args": None})["ok"])

    def test_args(self):
        self.err("list_filaments", "unexpected argument", bogus=1)
        self.err("add_spool", "missing argument", filament_id=self.f)
        self.err("add_spool", "missing argument", filament_id=self.f, initial_g=None)
        self.err("add_spool", "initial_g must be greater than 0", filament_id=self.f, initial_g=0)
        self.err("add_spool", "initial_g must be a number", filament_id=self.f, initial_g="100")
        self.err("add_spool", "initial_g must be a number", filament_id=self.f, initial_g=True)
        self.err("add_spool", "initial_g must be a number", filament_id=self.f, initial_g=float("nan"))
        self.err("add_spool", "filament_id must be a whole number", filament_id="1", initial_g=5)
        self.err("add_spool", "filament 99 does not exist", filament_id=99, initial_g=5)
        self.err("add_spool", "printer 99 does not exist", filament_id=self.f, initial_g=5, printer_id=99, slot="a")
        self.err("add_spool", "both a printer and a slot", filament_id=self.f, initial_g=5, slot="a")

    def test_huge_numbers_and_ids(self):
        for big in (1e300, 10 ** 400, 1e7 + 1):
            self.err("add_spool", "too large", filament_id=self.f, initial_g=big)
            self.err("log_manual_usage", "too large", spool_id=self.s, grams=big)
        self.err("add_filament", "too large", material="PLA", price_per_kg=1e8)
        self.err("add_filament", "too large", material="PLA", spool_tare_g=10 ** 400)
        self.ok("add_spool", filament_id=self.f, initial_g=1e7)
        for bad in (0, -1, 2 ** 63, 10 ** 30):
            self.err("log_manual_usage", "between 1 and", spool_id=bad, grams=1)
            self.err("undo_usage", "between 1 and", usage_id=bad)

    def test_filament_printer(self):
        self.err("add_filament", "material is required", material="  ")
        self.err("add_filament", "#RRGGBB", material="PLA", color_hex="red")
        self.err("add_filament", "#RRGGBB", material="PLA", color_hex="#12345")
        self.err("add_filament", "diameter_mm", material="PLA", diameter_mm=-1)
        self.err("add_filament", "spool_tare_g must not be negative", material="PLA", spool_tare_g=-5)
        self.err("add_filament", "too long", material="x" * 201)
        self.err("add_printer", "one of: bambu, prusalink", name="p", driver="octoprint")
        self.err("add_printer", "missing argument", name="p")

    def test_spool_ops(self):
        self.err("log_manual_usage", "grams must be greater than 0", spool_id=self.s, grams=0)
        self.err("log_manual_usage", "grams must be greater than 0", spool_id=self.s, grams=-3)
        self.err("log_manual_usage", "spool 99 does not exist", spool_id=99, grams=3)
        self.err("weigh_spool", "gross_g must be greater than 0", spool_id=self.s, gross_g=0)
        self.err("weigh_spool", "below the empty spool weight", spool_id=self.s, gross_g=150)
        self.err("weigh_spool", "spool 99", spool_id=99, gross_g=500)
        self.err("list_usage", "spool 99", spool_id=99)
        self.err("undo_usage", "usage entry 99", usage_id=99)
        self.err("archive_spool", "spool 99", spool_id=99)
        self.err("assign_spool", "printer 99", spool_id=self.s, printer_id=99, slot="a")
        self.assertEqual(self.ok("list_spools")[0]["remaining_g"], 1000)

    def test_weigh_without_tare(self):
        f = self.ok("add_filament", material="ABS")["id"]
        s = self.ok("add_spool", filament_id=f, initial_g=800)["id"]
        self.err("weigh_spool", "empty spool weight", spool_id=s, gross_g=900)


class TestCheckPlan(Base):
    def setUp(self):
        super().setUp()
        f = self.ok("add_filament", vendor="Prusament", material="PLA", name="Black")["id"]
        self.p = self.ok("add_printer", name="P1P", driver="bambu")["id"]
        self.s = self.ok("add_spool", filament_id=f, initial_g=250, printer_id=self.p, slot="ext")["id"]
        self.ok("log_manual_usage", spool_id=self.s, grams=10)

    def plan(self, **grams):
        return {"slots": {k: {"total_g": v} for k, v in grams.items()}}

    def test_enough_short_and_unassigned(self):
        r = self.ok("check_plan", printer_id=self.p, plan=self.plan(ext=12.34, ams1=5))
        self.assertEqual(r["slots"], [
            dict(slot="ext", label="External spool", spool_id=self.s, spool="Prusament PLA Black", needed_g=12.3, remaining_g=240.0, enough=True),
            dict(slot="ams1", label="ams1", spool_id=None, spool=None, needed_g=5.0, remaining_g=None, enough=False)])
        short, = self.ok("check_plan", printer_id=self.p, plan=self.plan(ext=300))["slots"]
        self.assertEqual((short["enough"], short["remaining_g"]), (False, 240.0))

    def test_bad_input(self):
        self.err("check_plan", "does not exist", printer_id=99, plan=self.plan(ext=1))
        self.err("check_plan", "plan must look like", printer_id=self.p, plan={"slots": []})
        self.err("check_plan", "total_g", printer_id=self.p, plan={"slots": {"ext": {}}})


class TestPrinterAndJobs(Base):
    def test_update_printer(self):
        a = self.ok("add_printer", name="A", driver="bambu")["id"]
        b = self.ok("add_printer", name="B", driver="bambu", serial="S2")["id"]
        self.ok("update_printer", printer_id=a, serial=" S1 ")
        self.err("update_printer", "already has serial", printer_id=a, serial="S2")
        self.err("update_printer", "nothing to change", printer_id=a)
        self.err("update_printer", "does not exist", printer_id=99, serial="x")
        self.err("update_printer", "name is required", printer_id=a, name="")
        self.ok("update_printer", printer_id=b, serial="")
        self.assertEqual([p["serial"] for p in self.ok("list_printers")], ["S1", None])

    def test_list_jobs_and_status(self):
        p = self.ok("add_printer", name="A", driver="bambu")["id"]
        inv.start_job(self.c, p, "cube", {"slots": {}})
        j, = self.ok("list_jobs")
        self.assertEqual((j["name"], j["printer"], j["state"]), ("cube", "A", "running"))
        self.assertEqual(self.ok("tracking_status"), {"note": None})


class TestPrinterSlots(Base):
    def test_labels(self):
        from lynx_core.ui_api import slot_label
        self.assertEqual(slot_label("ext"), "External spool")
        self.assertEqual(slot_label("ext3"), "External spool 3")
        self.assertEqual(slot_label("ams0-1"), "A2 (AMS-1, slot 2)")
        self.assertEqual(slot_label("ams1-3"), "B4 (AMS-2, slot 4)")
        self.assertEqual(slot_label("ams128-0"), "A (AMS HT-1)")
        self.assertEqual(slot_label("3"), "3")

    def test_slots_from_printer_or_fallback(self):
        p = self.ok("add_printer", name="P1S", driver="bambu", serial="SN")["id"]
        trays = [{"slot": "ext", "type": "", "exists": False},
                 {"slot": "ams0-0", "type": "PETG", "color": "#C0C0C0", "exists": True},
                 {"slot": "ams0-1", "type": "", "exists": False}]
        seen = []

        def status(sn):
            seen.append(sn)
            return {"trays": trays}
        r = handle(self.c, {"id": 1, "op": "printer_slots", "args": {"printer_id": p}}, status)["result"]
        self.assertEqual(seen, ["SN"])
        self.assertTrue(r["connected"])
        self.assertEqual([s["slot"] for s in r["slots"]], ["ext", "ams0-0", "ams0-1"])
        self.assertIn("PETG #C0C0C0", r["slots"][1]["hint"])
        self.assertIn("empty", r["slots"][2]["hint"])
        r = handle(self.c, {"id": 1, "op": "printer_slots", "args": {"printer_id": p}},
                   lambda sn: {"connected": False, "trays": trays[:1]})["result"]
        self.assertFalse(r["connected"])
        self.assertEqual(len(r["slots"]), 5)
        # Not connected (or outside the app): the external spool and one AMS, plus a slot already in use.
        fil = inv.add_filament(self.c, material="PLA")
        inv.add_spool(self.c, filament_id=fil, initial_g=1000, printer_id=p, slot="ams1-2")
        r = self.ok("printer_slots", printer_id=p)
        self.assertFalse(r["connected"])
        self.assertEqual([s["slot"] for s in r["slots"]], ["ext", "ams0-0", "ams0-1", "ams0-2", "ams0-3", "ams1-2"])
        self.assertIsNotNone(r["slots"][-1]["spool_id"])
        self.err("printer_slots", "does not exist", printer_id=99)


class TestPush(unittest.TestCase):
    def test_dev_server_push_and_page_script(self):
        import json, os, shutil, subprocess, sys, tempfile, threading, urllib.request
        sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "plugin"))
        from dev_server import make_server
        from lynx_core import spools_page
        with tempfile.TemporaryDirectory() as tmp:
            ready, box = threading.Event(), []

            def serve():  # the sqlite connection must be made on the thread that uses it
                box.append(make_server(os.path.join(tmp, "s.sqlite3")))
                ready.set()
                box[0].serve_forever()
            threading.Thread(target=serve, daemon=True).start()
            ready.wait()
            server = box[0]
            self.addCleanup(server.server_close)
            self.addCleanup(server.shutdown)
            base = f"http://127.0.0.1:{server.server_port}"
            req = urllib.request.Request(f"{base}/api", headers={"Content-Type": "application/json"}, data=json.dumps(
                {"id": 1, "op": "add_printer", "args": {"name": "P", "driver": "bambu"}}).encode())
            pid = json.load(urllib.request.urlopen(req))["result"]["id"]
            msg = json.load(urllib.request.urlopen(f"{base}/push?printer={pid}"))
            self.assertEqual(msg["push"], "plan_check")
            self.assertEqual(msg["result"]["slots"][0]["spool_id"], None)  # no spool in the sample slot
            act = json.load(urllib.request.urlopen(f"{base}/push?activity=1"))
            self.assertEqual((act["push"], len(act["events"])), ("activity", 3))
            self.assertIn("push=", urllib.request.urlopen(f"{base}/?push={pid}").read().decode())
            script = os.path.join(tmp, "page.js")
            body = spools_page.PAGE.split("<script>", 1)[1].split("</script>", 1)[0]
            with open(script, "w") as f:
                f.write(body)
            if shutil.which("node"):
                subprocess.run(["node", "--check", script], check=True)


class TestEditDelete(Base):
    def test_update_filament_sets_clears_and_keeps(self):
        f = self.ok("add_filament", material="PLA", vendor="Prusament", color_hex="#112233", spool_tare_g=200,
                    price_per_kg=25)["id"]
        self.ok("update_filament", filament_id=f, name="Galaxy", vendor=None, spool_tare_g=180)
        row, = self.ok("list_filaments")
        self.assertEqual((row["name"], row["vendor"], row["spool_tare_g"]), ("Galaxy", None, 180))
        self.assertEqual((row["material"], row["color_hex"], row["price_per_kg"]), ("PLA", "#112233", 25))  # not sent
        self.ok("update_filament", filament_id=f, color_hex=None, name="")
        row, = self.ok("list_filaments")
        self.assertEqual((row["color_hex"], row["name"]), (None, None))

    def test_update_filament_refuses_bad_input(self):
        f = self.ok("add_filament", material="PLA")["id"]
        self.err("update_filament", "material is required", filament_id=f, material=None)
        self.err("update_filament", "material is required", filament_id=f, material="")
        self.err("update_filament", "diameter_mm is required", filament_id=f, diameter_mm=None)
        self.err("update_filament", "#RRGGBB", filament_id=f, color_hex="red")
        self.err("update_filament", "nothing to change", filament_id=f)
        self.err("update_filament", "does not exist", filament_id=f + 1, name="x")
        self.err("update_filament", "missing argument", filament_id=None, name="x")

    def test_nulls_still_mean_not_given_elsewhere(self):
        self.ok("add_filament", material="PLA", vendor=None)
        self.assertEqual(self.ok("list_filaments")[0]["diameter_mm"], 1.75)

    def test_delete_filament_only_without_spools(self):
        f = self.ok("add_filament", material="PLA")["id"]
        g = self.ok("add_filament", material="PETG")["id"]
        p = self.ok("add_printer", name="P1P", driver="bambu")["id"]
        inv.set_calibration(self.c, g, p, 0.4, "flow_ratio", 0.98, "calibrated")
        s = self.ok("add_spool", filament_id=f, initial_g=1000)["id"]
        self.ok("archive_spool", spool_id=s)
        self.err("delete_filament", "has 1 spool,", filament_id=f)  # archived spools keep their history
        self.ok("delete_filament", filament_id=g)
        self.assertEqual([r["id"] for r in self.ok("list_filaments")], [f])
        self.assertEqual(inv.get_calibrations(self.c, g, p, 0.4), {})
        self.err("delete_filament", "does not exist", filament_id=g)

    def test_remove_printer_without_history_deletes_it_with_history_archives_it(self):
        f = self.ok("add_filament", material="PLA")["id"]
        p = self.ok("add_printer", name="P1P", driver="bambu")["id"]
        s = self.ok("add_spool", filament_id=f, initial_g=1000, printer_id=p, slot="ext")["id"]
        self.ok("remove_printer", printer_id=p)
        self.assertEqual(self.ok("list_printers"), [])
        self.assertIsNone(inv.get_printer(self.c, p))
        spool, = self.ok("list_spools")
        self.assertEqual((spool["id"], spool["location"]), (s, "Not loaded"))
        q = self.ok("add_printer", name="P1S", driver="bambu")["id"]
        inv.start_job(self.c, q, "benchy", {"slots": {}})
        inv.finish_job(self.c, 1, "finished")
        self.ok("remove_printer", printer_id=q)
        self.assertEqual(inv.get_printer(self.c, q)["archived"], 1)


class TestPrusaLinkPrinter(Base):
    SECRET = " s3cret pass "  # kept as typed, spaces included

    def no_secret(self, *ops):
        for op, args in ops:
            self.assertNotIn("s3cret", json.dumps(self.call(op, **args)))

    def test_credentials_are_write_only(self):
        p = self.ok("add_printer", name="MK4", driver="prusalink", host="10.0.0.5", password=self.SECRET)["id"]
        self.assertEqual(inv.get_printer(self.c, p)["password"], self.SECRET)
        row, = self.ok("list_printers")
        self.assertEqual((row["driver"], row["host"], row["auth"]), ("prusalink", "10.0.0.5", "password"))
        self.assertNotIn("password", row)
        self.assertNotIn("api_key", row)
        fil = self.ok("add_filament", material="PLA")["id"]
        self.ok("add_spool", filament_id=fil, initial_g=1000, printer_id=p, slot="ext")
        inv.start_job(self.c, p, "cube", {"slots": {}})
        self.no_secret(("list_printers", {}), ("list_spools", {}), ("list_jobs", {}), ("printer_slots", {"printer_id": p}),
                       ("update_printer", {"printer_id": p, "name": "MK4 S"}),
                       ("update_printer", {"printer_id": p, "password": "s3cret 2"}),
                       ("add_printer", {"name": "x", "driver": "prusalink", "password": "s3cret\n"}))

    def test_one_credential_at_a_time(self):
        p = self.ok("add_printer", name="MK4", driver="prusalink", api_key="KEY")["id"]
        self.assertEqual(self.ok("list_printers")[0]["auth"], "api_key")
        self.ok("update_printer", printer_id=p, password="pw")
        r = inv.get_printer(self.c, p)
        self.assertEqual((r["password"], r["api_key"]), ("pw", None))
        self.ok("update_printer", printer_id=p, name="MK4")  # not given: kept
        self.assertEqual(inv.get_printer(self.c, p)["password"], "pw")
        self.ok("update_printer", printer_id=p, password="")  # empty: cleared
        self.assertIsNone(self.ok("list_printers")[0]["auth"])
        self.err("update_printer", "not both", printer_id=p, password="a", api_key="b")
        self.err("add_printer", "not both", name="y", driver="prusalink", password="a", api_key="b")

    def test_kind_and_validators(self):
        b = self.ok("add_printer", name="P1S", driver="bambu", serial="SN")["id"]
        self.err("add_printer", "only a PrusaLink", name="x", driver="bambu", password="pw")
        self.err("update_printer", "only a PrusaLink", printer_id=b, api_key="k")
        self.err("update_printer", "must be one of", printer_id=b, driver="octoprint")
        self.err("add_printer", "must be text", name="x", driver="prusalink", password=5)
        self.err("add_printer", "without line breaks", name="x", driver="prusalink", password="a\nb")
        self.err("add_printer", "200", name="x", driver="prusalink", api_key="k" * 201)
        self.ok("update_printer", printer_id=b, driver="prusalink", host="mk4.local", password="pw")
        r = inv.get_printer(self.c, b)
        self.assertEqual((r["driver"], r["host"], r["password"]), ("prusalink", "mk4.local", "pw"))
        self.ok("update_printer", printer_id=b, driver="bambu")  # back to Bambu: the secret goes
        r = inv.get_printer(self.c, b)
        self.assertEqual((r["driver"], r["password"], r["api_key"]), ("bambu", None, None))

    def test_a_prusalink_printer_keeps_no_serial(self):
        b = self.ok("add_printer", name="P1S", driver="bambu", serial="SN1")["id"]
        self.ok("update_printer", printer_id=b, driver="prusalink", host="mk4.local", password="pw")
        self.assertIsNone(inv.get_printer(self.c, b)["serial"])  # Bambu events must not find it, the serial is free
        self.ok("add_printer", name="Other P1S", driver="bambu", serial="SN1")
        p = self.ok("add_printer", name="MK4", driver="prusalink", serial="SN2", password="pw")["id"]
        self.assertIsNone(inv.get_printer(self.c, p)["serial"])

    def test_removed_printer_keeps_no_secret(self):
        p = self.ok("add_printer", name="MK4", driver="prusalink", password="pw")["id"]
        inv.start_job(self.c, p, "cube", {"slots": {}})
        r = self.call("remove_printer", printer_id=p)
        self.ok("remove_printer", printer_id=p, end_running=r["held_id"])
        r = inv.get_printer(self.c, p)
        self.assertEqual((r["archived"], r["password"]), (1, None))

    def test_one_slot_and_live_state(self):
        p = self.ok("add_printer", name="MK4", driver="prusalink", host="h", password="pw")["id"]
        b = self.ok("add_printer", name="P1S", driver="bambu", serial="SN")["id"]
        r = handle(self.c, {"id": 1, "op": "printer_slots", "args": {"printer_id": p}},
                   lambda sn: {"trays": [{"slot": "ams0-0"}]})["result"]
        self.assertEqual(([s["slot"] for s in r["slots"]], r["connected"], r["fixed"]), (["ext"], False, True))
        self.assertNotIn("fixed", self.ok("printer_slots", printer_id=b))
        live = {p: {"online": True, "state": "PRINTING", "percent": 42, "error": None}}
        rows = handle(self.c, {"id": 1, "op": "list_printers"}, live=live.get)["result"]
        self.assertEqual(rows[0]["live"]["percent"], 42)
        self.assertNotIn("live", rows[1])  # Bambu: its state is the Device tab's
        self.assertNotIn("live", self.ok("list_printers")[0])


class TestSpoolPageOps(Base):
    def setUp(self):
        super().setUp()
        self.p = self.ok("add_printer", name="P1P", driver="bambu")["id"]

    def count(self, table):
        return self.c.execute(f"SELECT COUNT(*) FROM {table}").fetchone()[0]

    def test_spool_with_filament_is_both_or_neither(self):
        new = dict(material="PLA", vendor="Bambu", name="PLA Basic", color_hex="#ffffff", initial_g=1000)
        a = self.ok("add_spool_with_filament", **new, printer_id=self.p, slot="ext")
        spool, = self.ok("list_spools")
        self.assertEqual((spool["id"], spool["filament_id"], spool["label"], spool["slot_label"]),
                         (a["id"], a["filament_id"], "Bambu PLA Basic", "External spool"))
        r = self.call("add_spool_with_filament", **new, printer_id=self.p, slot="ext")
        self.assertEqual((r["conflict"], r["held_id"]), (True, a["id"]))
        self.err("add_spool_with_filament", "material is required", material=" ", initial_g=5)
        self.err("add_spool_with_filament", "greater than 0", material="PLA", initial_g=0)
        self.err("add_spool_with_filament", "does not exist", material="PLA", initial_g=5, printer_id=99, slot="ext")
        self.err("add_spool_with_filament", "both a printer and a slot", material="PLA", initial_g=5, slot="ext")
        self.assertEqual((self.count("filament"), self.count("spool")), (1, 1))
        self.ok("add_spool_with_filament", **new, printer_id=self.p, slot="ext", replace=a["id"])
        self.assertEqual((self.count("filament"), self.count("spool")), (2, 2))

    def test_a_failed_insert_leaves_no_filament(self):
        with self.assertRaises(Exception):
            inv.add_spool(self.c, new_filament={"material": "PLA"}, initial_g=None)
        self.assertEqual(self.count("filament"), 0)

    def test_weigh_saves_a_missing_tare_with_the_weighing(self):
        s = self.ok("add_spool_with_filament", material="ABS", initial_g=1000)["id"]
        self.err("weigh_spool", "below the empty spool weight", spool_id=s, gross_g=100, tare_g=200)
        self.err("weigh_spool", "must not be negative", spool_id=s, gross_g=100, tare_g=-1)
        self.assertEqual((self.ok("list_spools")[0]["tare_g"], self.count("usage")), (None, 0))
        self.c.execute("CREATE TEMP TRIGGER fail BEFORE INSERT ON usage BEGIN SELECT RAISE(ABORT, 'disk full'); END")
        self.err("weigh_spool", "disk full", spool_id=s, gross_g=812, tare_g=200)
        self.assertIsNone(self.ok("list_spools")[0]["tare_g"])  # both or neither
        self.c.execute("DROP TRIGGER fail")
        self.ok("weigh_spool", spool_id=s, gross_g=812, tare_g=200)
        spool, = self.ok("list_spools")
        self.assertEqual((spool["tare_g"], spool["remaining_g"]), (200, 612))

    def test_restore_spool(self):
        s = self.ok("add_spool_with_filament", material="PLA", initial_g=1000, printer_id=self.p, slot="ext")["id"]
        self.err("restore_spool", "not archived", spool_id=s)
        self.ok("archive_spool", spool_id=s)
        self.err("restore_spool", "both a printer and a slot", spool_id=s, slot="ext")
        self.assertEqual(self.ok("restore_spool", spool_id=s), {"id": s, "loaded": False})
        self.assertIsNone(self.ok("list_spools")[0]["slot"])
        self.ok("archive_spool", spool_id=s)
        self.assertTrue(self.ok("restore_spool", spool_id=s, printer_id=self.p, slot="ext")["loaded"])  # undo
        self.ok("archive_spool", spool_id=s)
        other = self.ok("add_spool_with_filament", material="PLA", initial_g=5, printer_id=self.p, slot="ext")["id"]
        self.assertFalse(self.ok("restore_spool", spool_id=s, printer_id=self.p, slot="ext")["loaded"])
        self.assertEqual({x["id"]: x["slot"] for x in self.ok("list_spools")}, {s: None, other: "ext"})

    def test_label_names_the_material_once(self):
        for material, name, label in (("PA", "Space Grey", "PA Space Grey"), ("PLA", "pla Basic", "pla Basic"),
                                      ("ABS+", "ABS+ Red", "ABS+ Red"), ("PETG", None, "PETG")):
            self.assertEqual(filament_label({"vendor": None, "material": material, "name": name}), label)

    def test_usage_names_its_print(self):
        s = self.ok("add_spool_with_filament", material="PLA", initial_g=1000, printer_id=self.p, slot="ext")["id"]
        inv.finish_job(self.c, inv.start_job(self.c, self.p, "benchy", {"slots": {"ext": {"total_g": 5}}}), "finished")
        self.ok("log_manual_usage", spool_id=s, grams=1)
        self.assertEqual([u["job"] for u in self.ok("list_usage", spool_id=s)], [None, "benchy"])


if __name__ == "__main__":
    unittest.main()
