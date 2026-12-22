"""Print tracking from OrcaSlicer's own events: no MQTT here, no access code. Pure logic, no `orca` import.

The plug-in feeds it three things: the statistics of the plate just sliced (sliced), the fact that a job was
sent to a device (job_sent, any thread) and the printer's state string plus status (state_changed, UI thread).
Every deduction goes through inventory.finish_job, which claims the job row first, so one print is never
deducted twice. The printer-side job id is kept in the job's plan_json ("printer_job_id"): no schema change,
old databases open as before.

PrusaLink printers are fed by prusalink.listen's events instead (prusalink_event, UI thread): no layer, a percent.
Orca's upload to a print host names no printer and no plate (UploadStarted, with upload_name: the file's name on
the printer), so an upload pends the plan of the plate sliced last under that file name; the next PrusaLink print,
on any printer, whose file name is the same (extension and case aside) within PENDING_TTL_S takes it.

State rules (same as bambu.events): RUNNING/PAUSE are active. PREPARE/SLICING are heating or preparing, nothing
is extruded yet and the printer still reports no layer, so they neither start nor end a job; the job starts
when RUNNING arrives (cancelling during PREPARE costs no filament).
"""
import json
import threading
import time

from . import inventory as inv, plan as planmod, ui_api
from .bambu import ACTIVE, CANCEL_ERROR

# A sent plan belongs to the print that starts within this long after sending: upload plus heating.
PENDING_TTL_S = 30 * 60
UPLOAD = ("upload",)  # the _pending key of a print host upload: no printer is known, and no serial equals it
# A PrusaLink job lost at or above this percent with no more than LOST_DONE_S left may well have finished: ask.
LOST_DONE_PERCENT, LOST_DONE_S = 99, 5 * 60
PRUSA_END = {"job_finished": "finished", "job_cancelled": "cancelled", "job_lost": "failed"}
KINDS = {"finished": "job_finished", "failed": "job_failed", "cancelled": "job_cancelled"}


def _base(name):
    name = (name or "").lower()
    for ext in (".gcode", ".3mf"):
        name = name.removesuffix(ext)
    return name.strip()


def _same_name(a, b):
    a, b = _base(a), _base(b)
    return not a or not b or a in b or b in a


def _upload_base(name):
    name = (name or "").strip().lower()
    for ext in (".bgcode", ".gcode", ".3mf"):
        name = name.removesuffix(ext)
    return name


def _same_upload(uploaded, job_name):
    """A print host upload and a PrusaLink job are one print only when their file names agree (extension and case
    aside); an unknown name never matches."""
    a, b = _upload_base(uploaded), _upload_base(job_name)
    return bool(a) and a == b


def _slot_list(slots):
    """Slots by name; a filament without a slot is keyed by its number."""
    return [f"filament {s} (no slot chosen)" if s.isdigit() else ui_api.slot_label(s) for s in slots]


def _slot_names(slots):
    return ", ".join(_slot_list(slots))


def _slot_plan(plan, trays, mapping=None):
    if mapping:  # filament id -> slot name, from the print dialog
        names = [mapping.get(k) for k in plan["slots"]]
        # A filament without a slot keeps its id: unassigned, the user is asked. Two on one slot are merged.
        return planmod.remap_plan(plan, {k: n or k for k, n in zip(plan["slots"], names)})
    # shortcut: one filament and no AMS -> the external spool; with no mapping every other plate stays keyed by
    # filament id, so its slots come back unassigned and the user is asked.
    if len(plan["slots"]) == 1 and not any(t["slot"].startswith("ams") and t.get("exists", True) for t in trays):
        return planmod.remap_plan(plan, planmod.default_mapping(plan))
    return plan


class Tracker:
    def __init__(self, conn, clock=time.time):
        self.conn, self.clock = conn, clock
        self.plans = {}  # plate index -> sliced plan, keyed by filament id
        self._pending = {}  # device id -> (plan, project name, time sent, slot mapping or None)
        self._lock = threading.Lock()  # guards plans and _pending: job_sent runs on a worker thread
        self._unknown = set()  # device ids already reported as not matching any printer's serial
        self._last_plate = -1  # the plate sliced last, whose plan a print host upload pends
        self._percent = {}  # PrusaLink printer id -> last percent reported for its running job

    def clear(self):
        with self._lock:
            self.plans.clear()  # a new or closed project: no plan of the old one may be sent

    def sliced(self, stats, plate_index=-1, device_status=None, printer_id=None):
        """The check whether the loaded filament is enough, or None. printer_id: the printer it is probably for
        (found.current_printer), needed when there are several. device_status: serial -> the host's device_status dict, or None when the printer is not connected."""
        with self._lock:
            self.plans.pop(plate_index, None)  # a failed parse must not leave the previous plan behind
            self._last_plate = plate_index
        plan = planmod.plan_from_statistics(stats)
        with self._lock:
            self.plans[plate_index] = plan
        printers = inv.list_printers(self.conn)
        printer = printers[0] if len(printers) == 1 else next((p for p in printers if p["id"] == printer_id), None)
        if printer is None:
            return None  # which printer it is for is not known before sending
        status = device_status(printer["serial"]) if device_status and printer["serial"] else None
        status = status if status and status.get("connected", True) else None  # offline: trays are only the external one
        # Not connected: whether an AMS holds the filament is unknown, so no slot is assumed. With an AMS the
        # slot is picked in the print dialog; until then the filament keeps its id and the page says so.
        # A PrusaLink printer has the one spool holder, connected or not.
        if printer["driver"] == "prusalink":
            status = {"trays": []}
        checked = _slot_plan(plan, status.get("trays") or []) if status else plan
        return ui_api.check_plan(self.conn, printer["id"], checked)

    def job_sent(self, dev_id, name, plate_index=-1, mapping=None):
        with self._lock:
            plan = self.plans.get(plate_index) if plate_index >= 0 else None  # unknown plate: do not guess
            if plan:
                self._pending[dev_id] = (plan, name, self.clock(), mapping)
            else:
                self._pending.pop(dev_id, None)  # an older plan must not be taken by this print

    def upload_sent(self, upload_name=""):
        """A G-code upload to a print host started (any thread): pend the last slice's plan for the PrusaLink print of
        that file. upload_name: the file's name on the printer ("" from a host that does not say: then no print takes
        the plan)."""
        with self._lock:
            plate = self._last_plate
            plan = self.plans.get(plate)
            if plan:
                self._pending[UPLOAD] = (plan, upload_name or "", self.clock(), None)
            else:
                self._pending.pop(UPLOAD, None)

    def _take_pending(self, dev_id, job_name):
        with self._lock:
            item = self._pending.get(dev_id)
            if item and self.clock() - item[2] > PENDING_TTL_S:
                del self._pending[dev_id]
                return None
            if item and (_same_upload if dev_id == UPLOAD else _same_name)(item[1], job_name):
                del self._pending[dev_id]
                return item
        return None

    def state_changed(self, dev_id, status, state):
        printer = inv.printer_by_serial(self.conn, dev_id)
        if printer is None:
            if dev_id in self._unknown or state not in ACTIVE:
                return []
            self._unknown.add(dev_id)  # once per session: a wrong serial must not stay silent
            return [{"event": "unknown_printer", "printer": dev_id, "printer_id": None, "job": "A print",
                     "deducted": [], "unassigned": [], "manual": False,
                     "note": f"This printer is not on the Printers list, so its print is not tracked. "
                             "Add or link it under Printers, Add printer."}]
        status = status or {}
        cur = status.get("job_id") or None
        cur = None if cur == "0" else cur
        layer = status.get("layer")
        layer = layer if isinstance(layer, int) and layer > 0 else None  # 0 or negative: unknown
        row = self.conn.execute("SELECT id, name, plan_json FROM job WHERE printer_id = ? AND state = 'running'"
                                " ORDER BY id DESC LIMIT 1", (printer["id"],)).fetchone()
        stored = json.loads(row["plan_json"] or "{}").get("printer_job_id") if row else None
        other_job = bool(stored and cur and stored != cur)  # the layer then belongs to the new job
        # State events arrive only at transitions, so an older layer would be far too low: unknown means ask.
        last = None if other_job else layer
        out = []
        if row:
            end = None
            if state == "IDLE" or other_job:
                end = ("failed", True)  # the end of that job was never reported
            elif state == "FINISH":
                end = ("finished", False)
            elif state == "FAILED":
                end = ("cancelled" if status.get("print_error") == CANCEL_ERROR else "failed", False)
            if end:
                out.append(self._end(printer, row, end[0], last, end[1]))
                row = None
        if row is None and state in ACTIVE:
            out.append(self._start(printer, dev_id, status, cur))
        return out

    def _start(self, printer, dev_id, status, cur):
        pend = self._take_pending(dev_id, status.get("job_name"))
        plan = _slot_plan(pend[0], status.get("trays") or [], pend[3]) if pend else {"slots": {}, "no_plan": True}
        if pend and pend[3]:
            plan = {**plan, "slot_mapping": pend[3]}  # kept with the job: how its slots were chosen
        if cur:
            plan = {**plan, "printer_job_id": cur}
        # Recorded so a real print shows whether the sent project name and the printer's job name ever match.
        plan = {**plan, "printer_job_name": status.get("job_name") or "", **({"sent_name": pend[1]} if pend else {})}
        name = status.get("job_name") or (pend[1] if pend else None) or "Unknown print"
        job_id = inv.start_job(self.conn, printer["id"], name, plan)
        slots = json.loads(self.conn.execute("SELECT plan_json FROM job WHERE id = ?", (job_id,)).fetchone()[0])["slots"]
        unassigned = [s for s, i in slots.items() if i["spool_id"] is None]
        note = ("Tracking this print." if pend else
                "No slice result for this print, so its usage is unknown: enter it manually when it ends.")
        if unassigned:
            note += " No spool is loaded in: " + _slot_names(unassigned) + "."
        return {"event": "job_started", "printer": printer["name"], "printer_id": printer["id"], "job": name,
                "deducted": [], "unassigned": unassigned, "slot_names": _slot_list(unassigned), "manual": not pend, "note": note}

    def _end(self, printer, row, state, last, lost):
        unassigned = inv.finish_job(self.conn, row["id"], state, last)
        deducted = [dict(r) for r in self.conn.execute(
            "SELECT spool_id, grams, source FROM usage WHERE job_id = ? ORDER BY id", (row["id"],))]
        plan = json.loads(row["plan_json"] or "{}")
        # Nothing to deduct from: no slice result, or a stopped print whose layer is unknown.
        manual = bool(plan.get("no_plan")) or (state != "finished" and last is None and bool(plan.get("slots")))
        note = "Usage unknown, enter it manually." if manual else ""
        if manual and not plan.get("no_plan"):
            note = "Usage unknown (the printer reported no layer), enter it manually."
        if lost and not manual:
            note = f"The end of this print was not reported; usage estimated up to layer {last}."
        elif lost:
            note = "The end of this print was not reported. " + note
        elif state != "finished" and not manual:
            note = f"Estimated from layer {last}, about one layer either way."
        if unassigned:
            note = (note + " " if note else "") + "No spool was loaded in: " + _slot_names(unassigned) + "."
        return {"event": "job_lost" if lost else KINDS[state], "printer": printer["name"],
                "printer_id": printer["id"], "job": row["name"], "deducted": deducted, "unassigned": unassigned,
                "slot_names": _slot_list(unassigned), "manual": manual, "note": note}

    def prusalink_event(self, printer_id, ev):
        """One prusalink.listen event of printer printer_id (UI thread) -> activity events. job_lost may carry
        time_remaining (seconds left at the last poll before it was lost), added by watch.Listeners."""
        printer = inv.get_printer(self.conn, printer_id)
        if printer is None or printer["archived"] or printer["driver"] != "prusalink":
            return []  # removed or changed while the event was on its way
        kind, jid = ev.get("type"), ev.get("job_id")
        rows = self.conn.execute("SELECT id, name, plan_json FROM job WHERE printer_id = ? AND state = 'running'"
                                 " ORDER BY id DESC", (printer_id,)).fetchall()
        row = rows[0] if rows else None
        stored = json.loads(row["plan_json"] or "{}").get("printer_job_id") if row else None
        if kind == "progress":
            if row and ev.get("percent") is not None:
                self._percent[printer_id] = ev["percent"]
            return []
        if kind == "job_started":
            out = []
            if row:
                same = (str(stored) == str(jid)) if None not in (stored, jid) else row["name"] == ev.get("name")
                if same:
                    return []  # the app was restarted during this print: keep tracking it
                out.append(self._end_percent(printer, row, "failed", self._percent.get(printer_id), True))
            self._percent.pop(printer_id, None)
            return out + [self._start(printer, UPLOAD, {"job_name": ev.get("name"), "trays": []}, jid)]
        if kind not in PRUSA_END or row is None:
            return []
        # An end that is not late is the end of the driver's open job, which is ours: its id is not compared, since
        # the driver keeps one print open across an MK3 job id change. A late end was never open in the driver.
        if ev.get("late") and (jid is None and len(rows) != 1 or jid is not None and str(jid) != str(stored)):
            return []  # without a job id it may only end the printer's one running job; with one, only that job
        percent = ev.get("percent")
        percent = self._percent.get(printer_id) if percent is None else percent
        self._percent.pop(printer_id, None)
        tr = ev.get("time_remaining")
        ask = (kind == "job_lost" and percent is not None and percent >= LOST_DONE_PERCENT
               and (tr is None or tr <= LOST_DONE_S))
        return [self._end_percent(printer, row, PRUSA_END[kind], percent, kind == "job_lost", ask)]

    def _end_percent(self, printer, row, state, percent, lost, ask=False):
        """_end for a printer that reports a percent, not a layer. ask: maybe finished, the user says how much."""
        plan = json.loads(row["plan_json"] or "{}")
        ask = ask and bool(plan.get("slots"))  # with no plan there is no full use to offer: usage unknown
        unassigned = inv.finish_job(self.conn, row["id"], state, last_percent=None if ask else percent)
        deducted = [dict(r) for r in self.conn.execute(
            "SELECT spool_id, grams, source FROM usage WHERE job_id = ? ORDER BY id", (row["id"],))]
        no_plan = bool(plan.get("no_plan"))
        manual = no_plan or ask or (state != "finished" and percent is None)
        if ask:
            full = ", ".join(f"{i['total_g']:.1f} g ({ui_api.slot_label(s)})" for s, i in plan["slots"].items())
            note = (f"The end of this print was not reported, at {percent:g} %. Did it finish? If so, log its full "
                    f"use: {full}; if not, log what it used.")
        elif no_plan:
            note = "Usage unknown, enter it manually."
        elif manual:
            note = "Usage unknown (the printer reported no progress), enter it manually."
        elif state == "finished":
            note = ""
        elif percent <= 0:
            note = "Nothing was printed yet (0 %), so nothing was charged."
        elif plan.get("layer_time_s"):  # PrusaLink's percent is of the print time
            note = f"Estimated from {percent:g} % of the print time, read off the sliced layers."
        else:
            note = f"Estimated from {percent:g} % printed, as that share of the filament."
        if lost and not ask:
            note = "The end of this print was not reported. " + note
        if unassigned:
            note = (note + " " if note else "") + "No spool was loaded in: " + _slot_names(unassigned) + "."
        return {"event": "job_lost" if lost else KINDS[state], "printer": printer["name"],
                "printer_id": printer["id"], "job": row["name"], "deducted": deducted, "unassigned": unassigned,
                "slot_names": _slot_list(unassigned), "manual": manual, "note": note}
