"""found.py: printers taken from the app (orca.host.printers() and the printer presets)."""
import json
import os
import tempfile
import types
import unittest
from unittest import mock

from lynx_core import found, inventory as inv
from lynx_core.ui_api import handle


def dev(serial, name="P1P", **kw):
    return {"dev_id": serial, "name": name, "model": "Bambu Lab P1P", "connection": "cloud", "online": True, **kw}


def preset(name, system=False, **config):
    """config_value returns strings with backslashes and quotes escaped, as the host does."""
    esc = {k: v.replace("\\", "\\\\").replace('"', '\\"') for k, v in config.items()}
    return types.SimpleNamespace(name=name, is_default=False, is_system=system, config_value=esc.get)


def host(devices=(), presets=()):
    printers = types.SimpleNamespace(size=lambda: len(presets), preset=lambda i: presets[i])
    return types.SimpleNamespace(printers=lambda: list(devices),
                                 preset_bundle=lambda: types.SimpleNamespace(printers=printers))


class Base(unittest.TestCase):
    def setUp(self):
        self.c = inv.connect(":memory:")
        self.host = host()
        self.now = 100.0
        patch = mock.patch.object(found, "clock", lambda: self.now)
        patch.start()
        self.addCleanup(patch.stop)

    def settle(self):
        """Two reads, far enough apart for a match by name to count."""
        first = self.ok("found_printers")["added"]
        self.now += found.SETTLE_S
        return first + self.ok("found_printers")["added"]

    def call(self, op, **args):
        return handle(self.c, {"id": 1, "op": op, "args": args}, found=lambda: found.read_host(self.host))

    def ok(self, op, **args):
        r = self.call(op, **args)
        self.assertTrue(r["ok"], r)
        return r["result"]

    def printers(self):
        return [(p["name"], p["serial"]) for p in self.ok("list_printers")]


class TestBambu(Base):
    def test_added_once(self):
        self.host = host([dev("S1"), dev("S1"), dev(""), {}, dev("S2", "", model="X1C")])
        self.assertEqual([a["name"] for a in self.ok("found_printers")["added"]], ["P1P", "X1C"])
        self.assertEqual(self.ok("found_printers"), {"added": [], "offers": []})
        self.assertEqual(self.printers(), [("P1P", "S1"), ("X1C", "S2")])

    def test_a_printer_of_the_same_name_gets_the_serial(self):
        p = self.ok("add_printer", name="my p1p ", driver="bambu")["id"]
        self.host = host([dev("S1", "My P1P"), dev("S2", "Other")])
        self.assertEqual([(a["id"] == p, a["linked"]) for a in self.settle()], [(True, True), (False, False)])
        self.assertEqual(self.printers(), [("my p1p", "S1"), ("Other", "S2")])

    def test_two_devices_of_that_name_are_not_guessed(self):
        self.ok("add_printer", name="P1P", driver="bambu")
        self.host = host([dev("S1"), dev("S2")])
        self.assertEqual(self.settle(), [])
        self.assertEqual(len(self.ok("found_printers")["offers"]), 2)

    def test_a_second_device_of_the_name_that_comes_later_stops_the_match(self):
        self.ok("add_printer", name="P1P", driver="bambu")
        self.host = host([dev("S1")])
        self.assertEqual(self.ok("found_printers")["added"], [])
        self.now += found.SETTLE_S - 1
        self.host = host([dev("S1"), dev("S2")])
        self.assertEqual(self.settle(), [])
        self.host = host([dev("S1")])  # the other one is gone again: the wait starts over
        self.assertEqual(self.ok("found_printers")["added"], [])
        self.assertEqual(len(self.settle()), 1)

    def test_another_printer_without_a_serial_makes_it_a_question(self):
        p = self.ok("add_printer", name="Workshop", driver="bambu")["id"]
        self.host = host([dev("S1")])
        r = self.ok("found_printers")
        self.assertEqual((r["added"], r["offers"][0]["link_to"]), ([], [{"id": p, "name": "Workshop"}]))
        key = r["offers"][0]["key"]
        self.assertIn("no longer", self.call("add_found_printer", key=key, printer_id=p + 1)["error"])
        self.assertEqual(self.ok("add_found_printer", key=key, printer_id=p), {"id": p})
        self.assertEqual(self.printers(), [("Workshop", "S1")])
        self.host = host([dev("S1"), dev("S2", "New")])
        self.assertEqual(len(self.ok("found_printers")["added"]), 1)

    def test_add_as_new(self):
        self.ok("add_printer", name="Workshop", driver="bambu")
        self.host = host([dev("S1")])
        self.ok("add_found_printer", key=self.ok("found_printers")["offers"][0]["key"])
        self.assertEqual(self.printers(), [("Workshop", None), ("P1P", "S1")])
        self.assertFalse(self.call("add_found_printer", key="bambu:S1")["ok"])  # never twice

    def test_a_removed_printer_stays_removed_but_is_offered(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "s.sqlite3")
            self.c = inv.connect(path)
            self.host = host([dev("S1")])
            self.ok("remove_printer", printer_id=self.ok("found_printers")["added"][0]["id"])
            self.c.close()
            self.c = inv.connect(path)  # a restart
            r = self.ok("found_printers")
            self.assertEqual((r["added"], r["offers"][0]["removed"]), ([], True))
            self.ok("add_found_printer", key=r["offers"][0]["key"])
            self.assertEqual(self.printers(), [("P1P", "S1")])
            self.assertEqual(self.c.execute("SELECT COUNT(*) FROM ignored_printer").fetchone()[0], 0)
            self.c.close()

    def test_a_cleared_serial_is_not_filled_in_again(self):
        self.host = host([dev("S1")])
        p = self.ok("found_printers")["added"][0]["id"]
        self.ok("update_printer", printer_id=p, serial="")
        self.assertEqual(self.settle(), [])  # long enough for a match by name
        self.assertEqual(self.printers(), [("P1P", None)])

    def test_serials_differ_in_case_and_spaces_only(self):
        p = self.ok("add_printer", name="A", driver="bambu", serial="01p00a")["id"]
        self.assertIn("already has", self.call("add_printer", name="B", driver="bambu", serial=" 01P00A")["error"])
        q = self.ok("add_printer", name="B", driver="bambu", serial="X")["id"]
        self.assertIn("already has", self.call("update_printer", printer_id=q, serial="01P00a")["error"])
        self.assertEqual(self.printers()[0], ("A", "01p00a"))  # as typed
        self.host = host([dev("01P00A", "Other name")])
        self.assertEqual(self.ok("found_printers"), {"added": [], "offers": []})
        self.assertEqual(self.printers()[0], ("A", "01P00A"))  # as the app spells it: device_status() needs that
        self.ok("remove_printer", printer_id=p)
        self.host = host([dev("01p00A")])
        self.assertEqual(self.ok("found_printers")["added"], [])

    def test_the_name_of_a_printer_with_another_serial_is_a_question(self):
        p = self.ok("add_printer", name="p1p", driver="bambu", serial="TYPO")["id"]
        self.host = host([dev("S1")])
        self.assertEqual(self.settle(), [])
        offer, = self.ok("found_printers")["offers"]
        self.assertEqual(offer["link_to"], [{"id": p, "name": "p1p"}])
        self.ok("add_found_printer", key=offer["key"], printer_id=p)
        self.assertEqual(self.printers(), [("p1p", "S1")])
        self.host = host([dev("S1"), dev("S2")])  # S1 is there: no typing error, so nothing to link
        self.assertEqual((self.settle(), self.ok("found_printers")["offers"][0]["link_to"]), ([], []))

    def test_removing_a_printer_without_a_serial_does_not_add_the_offered_device(self):
        p = self.ok("add_printer", name="Workshop", driver="bambu")["id"]
        self.host = host([dev("S1")])
        self.ok("found_printers")
        self.ok("remove_printer", printer_id=p)
        self.assertEqual((self.settle(), len(self.ok("found_printers")["offers"])), ([], 1))

    def test_a_printer_removed_before_serials_were_kept_does_not_come_back(self):
        inv.add_printer(self.c, name="P1P", driver="bambu", archived=1)
        self.host = host([dev("S1"), dev("S2", "New")])
        self.assertEqual([a["name"] for a in self.settle()], ["New"])
        self.assertTrue(self.ok("found_printers")["offers"][0]["removed"])

    def test_a_removed_serial_does_not_hold_back_another_printer_of_the_name(self):
        self.host = host([dev("S1")])
        p = self.ok("found_printers")["added"][0]["id"]
        inv.end_job(self.c, inv.start_job(self.c, p, "job", {"slots": {}}), "finished")  # history: the row is kept
        self.ok("remove_printer", printer_id=p)
        self.host = host([dev("S1"), dev("S2")])
        self.assertEqual(len(self.settle()), 1)
        self.assertEqual(self.printers(), [("P1P", "S2")])
        self.assertEqual([o["key"] for o in self.ok("found_printers")["offers"]], ["bambu:S1"])

    def remove_bare(self, name, *devices):
        """Offers left after removing a printer without a serial, as {serial: ignored}; what was added instead."""
        p = self.ok("add_printer", name=name, driver="bambu")["id"]
        self.host = host(devices)
        self.ok("found_printers")
        self.ok("remove_printer", printer_id=p)
        added = [a["name"] for a in self.settle()]
        return {o["key"][6:]: o["removed"] for o in self.ok("found_printers")["offers"]}, added

    def test_removing_a_bare_printer_ignores_only_the_device_of_its_name(self):
        self.assertEqual(self.remove_bare("garage", dev("S1", "Garage"), dev("S2", "Desk")), ({"S1": True}, ["Desk"]))

    def test_removing_a_bare_printer_that_may_be_any_device_ignores_none(self):
        self.assertEqual(self.remove_bare("Old", dev("S1", "Garage"), dev("S2", "Desk")), ({"S1": False, "S2": False}, []))
        self.ok("add_found_printer", key="bambu:S1")
        self.ok("ignore_found_printer", key="bambu:S2")
        self.assertEqual(self.printers(), [("Garage", "S1")])
        self.assertEqual([o["removed"] for o in self.ok("found_printers")["offers"]], [True])

    def test_removing_a_bare_printer_leaves_a_lone_other_device_on_offer(self):
        self.assertEqual(self.remove_bare("Office", dev("S1", "X1C")), ({"S1": False}, []))

    def test_adding_forgets_an_ignored_serial_however_it_was_written(self):
        self.c.execute("INSERT INTO ignored_printer VALUES (' s1 ')")
        self.host = host([dev("S1")])
        self.ok("add_found_printer", key="bambu:S1")
        self.assertEqual(self.c.execute("SELECT COUNT(*) FROM ignored_printer").fetchone()[0], 0)

    def test_switching_to_prusalink_does_not_ignore_the_serial(self):
        p = self.ok("add_printer", name="A", driver="bambu", serial="S1")["id"]
        self.ok("update_printer", printer_id=p, driver="prusalink", host="h")
        self.host = host([dev("S1")])
        self.assertEqual(len(self.ok("found_printers")["added"]), 1)

    def test_ignored_offer_is_not_asked_about_again(self):
        self.ok("add_printer", name="Workshop", driver="bambu")
        self.host = host([dev("S1")])
        self.ok("ignore_found_printer", key="bambu:S1")
        self.assertTrue(self.ok("found_printers")["offers"][0]["removed"])

    def test_malformed_host_entries_are_skipped(self):
        odd = types.SimpleNamespace(is_default=False)  # no other attribute
        good = preset("MK4", host_type="prusalink", print_host="h", printhost_apikey="k")
        self.host = host([None, "x", 5, {"dev_id": 7}, {"dev_id": "S1", "name": None}], [odd, good])
        r = self.ok("found_printers")
        self.assertEqual(([a["name"] for a in r["added"]], [o["name"] for o in r["offers"]]), (["Bambu printer"], ["MK4"]))

    def test_the_same_serial_is_not_typed_in_twice(self):
        self.ok("add_printer", name="A", driver="bambu", serial="S1")
        self.assertIn("already has serial", self.call("add_printer", name="B", driver="bambu", serial="S1")["error"])

    def test_host_function_missing_raising_or_empty(self):
        def boom():
            raise RuntimeError("UI thread only")
        for h in (types.SimpleNamespace(), types.SimpleNamespace(printers=boom, preset_bundle=boom),
                  types.SimpleNamespace(printers=lambda: None), host()):
            self.host = h
            self.assertEqual(self.ok("found_printers"), {"added": [], "offers": []})
        self.assertEqual(handle(self.c, {"id": 1, "op": "found_printers"})["result"], {"added": [], "offers": []})


class TestPrusaLink(Base):
    SECRET = 's3cret\\"x'

    def mk4(self, name="MK4 0.4", **kw):
        return preset(name, **{"host_type": "prusalink", "print_host": "192.168.1.20", "printhost_authorization_type": "user",
                               "printhost_user": "maker", "printhost_password": self.SECRET, "printhost_apikey": "", **kw})

    def test_offered_never_added_and_the_password_never_leaves(self):
        self.host = host(presets=[self.mk4(), self.mk4("MK4 0.6", print_host="http://192.168.1.20/"),
                                  self.mk4("sys", print_host="10.0.0.1")])
        r = self.ok("found_printers")
        self.assertEqual((r["added"], [o["detail"] for o in r["offers"]]), ([], ["192.168.1.20", "10.0.0.1"]))
        self.assertEqual(self.printers(), [])
        replies = [r, self.call("add_found_printer", key=r["offers"][0]["key"]), self.call("list_printers"),
                   self.call("found_printers"), self.call("add_found_printer", key="prusalink:nowhere")]
        self.assertNotIn("s3cret", json.dumps(replies))
        row = inv.list_printers(self.c)[0]
        self.assertEqual((row["host"], row["password"], row["api_key"]), ("192.168.1.20", self.SECRET, None))
        self.assertEqual(len(self.ok("found_printers")["offers"]), 1)  # the added one is gone from the list

    def test_api_key_other_user_and_what_is_skipped(self):
        self.host = host(presets=[
            self.mk4("key", print_host="a", printhost_authorization_type="key", printhost_apikey="KEY"),
            self.mk4("user", print_host="b", printhost_user="someone"),  # the driver signs in as maker only
            self.mk4("octo", print_host="c", host_type="octoprint"), self.mk4("empty", print_host=""),
            self.mk4("login", print_host="http://u:s3cret@d"), self.mk4("system", print_host="e", system=True)])
        offers = self.ok("found_printers")["offers"]
        self.assertEqual([(o["name"], o["sign_in"]) for o in offers], [("key", True), ("user", False)])
        self.ok("add_found_printer", key=offers[0]["key"])
        self.assertEqual(inv.list_printers(self.c)[0]["api_key"], "KEY")


class TestCurrentPrinter(Base):
    def current(self, edited=None):
        if edited:
            bundle = types.SimpleNamespace(printers=types.SimpleNamespace(edited_preset=lambda: edited))
            self.host.preset_bundle = lambda: bundle
        return found.current_printer(self.c, self.host)

    def test_which_printer_a_slice_is_for(self):
        self.assertIsNone(self.current())
        a = self.ok("add_printer", name="A", driver="bambu", serial="s1")["id"]
        self.assertEqual(self.current(), a)
        b = self.ok("add_printer", name="B", driver="bambu", serial="S2")["id"]
        m = self.ok("add_printer", name="MK4", driver="prusalink", host="mk4.local")["id"]
        self.assertIsNone(self.current())
        self.host = host([dev("S1", selected=True), dev("S2")])
        self.assertEqual(self.current(), a)
        self.host = host([dev("S1"), dev("S2", selected=True)])
        self.assertEqual(self.current(preset("x", host_type="octoprint", print_host="")), b)
        self.assertEqual(self.current(preset("x", host_type="prusalink", print_host="http://MK4.local/")), m)
        self.assertIsNone(self.current(preset("x", host_type="prusalink", print_host="10.0.0.9")))  # not the Bambu one
        self.host = host([dev("S1"), dev("S9", selected=True)])
        self.assertIsNone(self.current())


if __name__ == "__main__":
    unittest.main()
