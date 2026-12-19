import json
import os
import sqlite3
import tempfile
import unittest

from lynx_core import inventory as inv

PLAN = {"slots": {"ams0-0": {"total_g": 10.0, "by_layer_g": [2.0, 6.0, 10.0]},
                  "ext": {"total_g": 5.0, "by_layer_g": [5.0]}}}


class Base(unittest.TestCase):
    def setUp(self):
        self.c = inv.connect(":memory:")
        self.f = inv.add_filament(self.c, vendor="V", material="PLA", spool_tare_g=200.0)
        self.p = inv.add_printer(self.c, name="p1p", driver="bambu")
        self.s = inv.add_spool(self.c, filament_id=self.f, initial_g=1000.0)


class TestInventory(Base):
    def test_remaining_undo(self):
        inv.log_usage(self.c, self.s, 100, "slicer")
        u = inv.log_usage(self.c, self.s, 50, "manual")
        inv.log_usage(self.c, self.s, -10, "manual")
        self.assertEqual(inv.remaining_g(self.c, self.s), 860)
        inv.undo_usage(self.c, u)
        self.assertEqual(inv.remaining_g(self.c, self.s), 910)

    def test_weigh(self):
        inv.log_usage(self.c, self.s, 100, "slicer")
        inv.weigh_spool(self.c, self.s, 700.0)
        self.assertEqual(inv.remaining_g(self.c, self.s), 500.0)
        self.assertEqual(self.c.execute("SELECT COUNT(*) FROM usage WHERE source='weighed'").fetchone()[0], 1)

    def test_weigh_needs_tare(self):
        f = inv.add_filament(self.c, material="PETG")
        s = inv.add_spool(self.c, filament_id=f, initial_g=1000)
        with self.assertRaises(ValueError):
            inv.weigh_spool(self.c, s, 500)

    def test_reassign_slot(self):
        s2 = inv.add_spool(self.c, filament_id=self.f, initial_g=500)
        inv.assign_spool(self.c, self.s, self.p, "ext")
        inv.assign_spool(self.c, s2, self.p, "ext")
        self.assertIsNone(inv.get_spool(self.c, self.s)["slot"])
        self.assertEqual(inv.get_spool(self.c, s2)["slot"], "ext")

    def test_calibration(self):
        inv.set_calibration(self.c, self.f, self.p, 0.4, "flow_ratio", 0.95, "default")
        inv.set_calibration(self.c, self.f, self.p, 0.4, "flow_ratio", 0.97, "calibrated")
        self.assertEqual(inv.get_calibrations(self.c, self.f, self.p, 0.4), {"flow_ratio": (0.97, "calibrated")})
        with self.assertRaises(ValueError):
            inv.set_calibration(self.c, self.f, self.p, 0.4, "bogus", 1, "default")

    def test_estimate_partial(self):
        e = inv.estimate_partial_g
        self.assertEqual(e([2, 6, 10], 0), 0.0)
        self.assertEqual(e([2, 6, 10], -3), 0.0)
        self.assertEqual(e([2, 6, 10], 1), 1.0)
        self.assertEqual(e([2, 6, 10], 2), 4.0)
        self.assertEqual(e([2, 6, 10], 3), 8.0)
        self.assertEqual(e([2, 6, 10], 9), 10)
        self.assertEqual(e([], 2), 0.0)


class TestJobs(Base):
    def setUp(self):
        super().setUp()
        inv.assign_spool(self.c, self.s, self.p, "ams0-0")  # "ext" stays unassigned

    def test_finished_and_idempotent(self):
        j = inv.start_job(self.c, self.p, "cube", PLAN)
        self.assertEqual(inv.finish_job(self.c, j, "finished"), ["ext"])
        self.assertEqual(inv.remaining_g(self.c, self.s), 990)
        inv.finish_job(self.c, j, "finished")
        inv.finish_job(self.c, j, "failed", last_layer=2)
        self.assertEqual(inv.remaining_g(self.c, self.s), 990)

    def test_failed(self):
        j = inv.start_job(self.c, self.p, "cube", PLAN)
        inv.finish_job(self.c, j, "failed", last_layer=2)
        self.assertEqual(inv.remaining_g(self.c, self.s), 996)
        self.assertEqual(self.c.execute("SELECT source FROM usage").fetchone()[0], "estimate")

    def test_failed_without_layer_logs_nothing(self):
        j = inv.start_job(self.c, self.p, "cube", PLAN)
        inv.finish_job(self.c, j, "cancelled")
        self.assertEqual(inv.remaining_g(self.c, self.s), 1000)
        self.assertEqual(self.c.execute("SELECT state FROM job").fetchone()[0], "cancelled")

    def test_invalid_state_rejected(self):
        j = inv.start_job(self.c, self.p, "cube", PLAN)
        for st in ("FINISH", "running"):
            with self.assertRaises(ValueError):
                inv.finish_job(self.c, j, st, last_layer=2)
        self.assertEqual(self.c.execute("SELECT COUNT(*) FROM usage").fetchone()[0], 0)
        self.assertEqual(self.c.execute("SELECT state FROM job").fetchone()[0], "running")
        inv.finish_job(self.c, j, "finished")
        self.assertEqual(inv.remaining_g(self.c, self.s), 990)

    def test_failure_midway_rolls_back(self):
        s2 = inv.add_spool(self.c, filament_id=self.f, initial_g=1000)
        inv.assign_spool(self.c, s2, self.p, "ext")
        j = inv.start_job(self.c, self.p, "cube", PLAN)
        orig, n = inv._insert, [0]

        def flaky(conn, table, fields):
            n[0] += 1
            if n[0] == 2:
                raise OSError("disk")
            return orig(conn, table, fields)
        inv._insert = flaky
        try:
            with self.assertRaises(OSError):
                inv.finish_job(self.c, j, "finished")
        finally:
            inv._insert = orig
        self.assertEqual(self.c.execute("SELECT COUNT(*) FROM usage").fetchone()[0], 0)
        self.assertEqual(self.c.execute("SELECT state FROM job").fetchone()[0], "running")
        inv.finish_job(self.c, j, "finished")
        self.assertEqual(inv.remaining_g(self.c, self.s), 990)
        self.assertEqual(inv.remaining_g(self.c, s2), 995)

    def test_two_connections_finish_once(self):
        with tempfile.TemporaryDirectory() as t:
            path = os.path.join(t, "x.db")
            c1 = inv.connect(path)
            f = inv.add_filament(c1, material="PLA")
            p = inv.add_printer(c1, name="p", driver="bambu")
            s = inv.add_spool(c1, filament_id=f, initial_g=1000.0)
            inv.assign_spool(c1, s, p, "ams0-0")
            j = inv.start_job(c1, p, "x", PLAN)
            c2 = inv.connect(path)
            inv.finish_job(c1, j, "finished")
            inv.finish_job(c2, j, "finished")
            self.assertEqual(inv.remaining_g(c1, s), 990)
            c1.close()
            c2.close()

    def test_swapped_spool_not_charged(self):
        s2 = inv.add_spool(self.c, filament_id=self.f, initial_g=1000)
        j = inv.start_job(self.c, self.p, "cube", PLAN)
        inv.assign_spool(self.c, s2, self.p, "ams0-0")
        self.assertEqual(inv.finish_job(self.c, j, "finished"), ["ext"])
        self.assertEqual(inv.remaining_g(self.c, self.s), 990)
        self.assertEqual(inv.remaining_g(self.c, s2), 1000)

    def test_add_spool_with_slot_evicts(self):
        s2 = inv.add_spool(self.c, filament_id=self.f, initial_g=500, printer_id=self.p, slot="ams0-0")
        self.assertIsNone(inv.get_spool(self.c, self.s)["slot"])
        self.assertEqual(inv.get_spool(self.c, s2)["slot"], "ams0-0")

    def test_unique_slot_index(self):
        with self.assertRaises(sqlite3.IntegrityError):
            self.c.execute("UPDATE spool SET printer_id = ?, slot = 'ext'", (self.p,))
            self.c.execute("INSERT INTO spool(filament_id, initial_g, printer_id, slot) VALUES (?, 1, ?, 'ext')",
                           (self.f, self.p))

    def test_bad_column_rejected(self):
        with self.assertRaises(ValueError):
            inv.add_filament(self.c, material="PLA", **{"notes) VALUES ('x'); DROP TABLE spool; --": 1})
        with self.assertRaises(ValueError):
            inv.add_spool(self.c, filament_id=self.f, initial_g=1, bogus=1)
        self.assertEqual(len(inv.list_spools(self.c)), 1)

    def test_check_enough(self):
        inv.log_usage(self.c, self.s, 995, "manual")
        self.assertEqual(inv.check_enough(self.c, self.p, PLAN), [("ams0-0", self.s, 10.0, 5.0)])
        self.assertEqual(inv.check_enough(self.c, self.p, {"slots": {}}), [])



class TestPrinterArchivedMigration(unittest.TestCase):
    def test_old_database_gets_the_column(self):
        import os
        import sqlite3
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "old.db")
            old = sqlite3.connect(path)
            old.execute("CREATE TABLE printer(id INTEGER PRIMARY KEY, name TEXT NOT NULL, driver TEXT NOT NULL"
                        " CHECK(driver IN ('bambu','prusalink')), host TEXT, serial TEXT, model TEXT)")
            old.execute("INSERT INTO printer(name, driver) VALUES ('Old', 'bambu')")
            old.commit()
            old.close()
            for _ in range(2):  # a second connect must not fail on the existing column
                c = inv.connect(path)
                self.assertEqual([r["name"] for r in inv.list_printers(c)], ["Old"])
                self.assertEqual(inv.get_printer(c, 1)["archived"], 0)
                c.close()


class TestPercentEstimate(unittest.TestCase):
    def test_band_middle(self):
        self.assertEqual(inv.percent_band_middle(42), 42.5)
        self.assertAlmostEqual(inv.percent_band_middle(42.3), 42.65)
        self.assertEqual(inv.percent_band_middle(99.6), 99.8)
        self.assertEqual(inv.percent_band_middle(100), 100)
        self.assertEqual(inv.percent_band_middle(0), 0.5)

    def test_one_slot_is_percent_of_its_grams(self):
        slots = {"ext": {"total_g": 10.0, "by_layer_g": [6.0, 8.0, 10.0]}}  # a heavy first layer changes nothing
        self.assertAlmostEqual(inv.estimate_percent_g(slots, 25)["ext"], 2.5)
        self.assertAlmostEqual(inv.estimate_percent_g(slots, 100)["ext"], 10.0)
        self.assertAlmostEqual(inv.estimate_percent_g(slots, 150)["ext"], 10.0)
        self.assertEqual(inv.estimate_percent_g(slots, -5)["ext"], 0.0)

    def test_two_slots_split_along_the_layers(self):
        # "a" prints the first two layers, "b" only the last two: at 50 % of all grams b has had little.
        slots = {"a": {"total_g": 6.0, "by_layer_g": [3.0, 6.0, 6.0, 6.0]},
                 "b": {"total_g": 6.0, "by_layer_g": [0.0, 0.0, 3.0, 6.0]}}
        g = inv.estimate_percent_g(slots, 50)
        self.assertAlmostEqual(g["a"], 6.0)
        self.assertAlmostEqual(g["b"], 0.0)
        g = inv.estimate_percent_g(slots, 75)
        self.assertAlmostEqual((g["a"], g["b"]), (6.0, 3.0))
        g = inv.estimate_percent_g(slots, 25)
        self.assertAlmostEqual((g["a"], g["b"]), (3.0, 0.0))

    def test_without_layers_falls_back_to_percent_of_total(self):
        g = inv.estimate_percent_g({"ext": {"total_g": 8.0}, "x": {"total_g": 0.0, "by_layer_g": [0.0]}}, 50)
        self.assertEqual(g, {"ext": 4.0, "x": 0.0})

    def test_finish_job_from_percent(self):
        c = inv.connect(":memory:")
        p = inv.add_printer(c, name="MK4", driver="prusalink")
        s = inv.add_spool(c, filament_id=inv.add_filament(c, material="PLA"), initial_g=1000, printer_id=p, slot="ext")
        plan = {"slots": {"ext": {"total_g": 10.0, "by_layer_g": [2.0, 4.0, 6.0, 8.0, 10.0]}}}
        j = inv.start_job(c, p, "cube", plan)
        self.assertEqual(inv.finish_job(c, j, "cancelled", last_percent=40), [])
        (sid, grams, source), = c.execute("SELECT spool_id, grams, source FROM usage")
        self.assertEqual((sid, round(grams, 6), source), (s, 4.05, "estimate"))
        j = inv.start_job(c, p, "cube", plan)
        inv.finish_job(c, j, "failed", last_layer=1, last_percent=90)  # a layer, when known, wins
        j = inv.start_job(c, p, "cube", plan)
        inv.finish_job(c, j, "finished", last_percent=10)  # finished: the full plan
        self.assertEqual([round(r[0], 6) for r in c.execute("SELECT grams FROM usage ORDER BY id")], [4.05, 1.0, 10.0])


class TestCredentialsMigration(unittest.TestCase):
    def test_database_from_before_prusalink_credentials_opens(self):
        import os
        import sqlite3
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "old.db")
            old = sqlite3.connect(path)
            old.execute("CREATE TABLE printer(id INTEGER PRIMARY KEY, name TEXT NOT NULL, driver TEXT NOT NULL"
                        " CHECK(driver IN ('bambu','prusalink')), host TEXT, serial TEXT, model TEXT,"
                        " archived INTEGER NOT NULL DEFAULT 0)")
            old.execute("INSERT INTO printer(name, driver, host) VALUES ('MK4', 'prusalink', '10.0.0.5')")
            old.commit()
            old.close()
            for pw in (None, "pw"):  # a second connect must not fail on the existing columns, and keeps the value
                c = inv.connect(path)
                row = inv.get_printer(c, 1)
                self.assertEqual((row["name"], row["host"], row["password"], row["api_key"]), ("MK4", "10.0.0.5", pw, None))
                c.execute("UPDATE printer SET password = 'pw' WHERE id = 1")
                c.commit()
                c.close()


if __name__ == "__main__":
    unittest.main()
