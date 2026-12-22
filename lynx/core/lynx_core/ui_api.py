"""Message dispatcher between the Spools page and the inventory. No UI, no threads.

Request {"id": n, "op": "...", "args": {...}} -> reply {"id": n, "ok": true, "result": ...}
or {"id": n, "ok": false, "error": "message for the user"}. handle() never raises.
"""
import math
import re
import sqlite3
from datetime import datetime

from . import found as fnd, inventory as inv

DRIVERS = ("bambu", "prusalink")
MAX_NUM = 1e7  # grams, degrees, price: far above anything real, far below overflow
MAX_ID = 2**63 - 1  # SQLite INTEGER range


class Bad(ValueError):
    """A problem the user can fix; the message is shown as is."""


class Conflict(Bad):
    """The slot holds another spool; the page may ask the user and resend with replace=<held_id>."""

    def __init__(self, message, held_id, arg="replace", action="Replace"):
        super().__init__(message)
        self.held_id = held_id
        self.arg = arg  # the argument the page resends with held_id to confirm
        self.action = action  # the confirm button's label


# --- argument validators: each takes (name, value) and returns the cleaned value ---

def _num(name, v):
    if isinstance(v, bool) or not isinstance(v, (int, float)):
        raise Bad(f"{name} must be a number")
    if abs(v) > MAX_NUM:  # before isfinite(): that raises OverflowError for huge ints
        raise Bad(f"{name} is too large (max {MAX_NUM:g})")
    if not math.isfinite(v):
        raise Bad(f"{name} must be a number")
    return float(v)


def _pos(name, v):
    v = _num(name, v)
    if v <= 0:
        raise Bad(f"{name} must be greater than 0")
    return v


def _nonneg(name, v):
    v = _num(name, v)
    if v < 0:
        raise Bad(f"{name} must not be negative")
    return v


def _id(name, v):
    if isinstance(v, bool) or not isinstance(v, int):
        raise Bad(f"{name} must be a whole number")
    if not 1 <= v <= MAX_ID:
        raise Bad(f"{name} must be between 1 and {MAX_ID}")
    return v


def _text(name, v):
    if not isinstance(v, str):
        raise Bad(f"{name} must be text")
    if len(v) > 200:
        raise Bad(f"{name} is too long (max 200 characters)")
    return v.strip()


def _color(name, v):
    v = _text(name, v)
    if not re.fullmatch(r"#[0-9a-fA-F]{6}", v):
        raise Bad(f"{name} must look like #RRGGBB, for example #FF8800")
    return v.upper()


def _secret(name, v):
    """A password or API key: kept as typed (no strip), never echoed back."""
    if not isinstance(v, str):
        raise Bad(f"{name} must be text")
    if len(v) > 200 or any(ord(c) < 32 for c in v):
        raise Bad(f"{name} must be at most 200 characters, without line breaks")
    return v


def _driver(name, v):
    if v not in DRIVERS:
        raise Bad(f"{name} must be one of: {', '.join(DRIVERS)}")
    return v


def _flag(name, v):
    if not isinstance(v, bool):
        raise Bad(f"{name} must be true or false")
    return v


def _plan(name, v):
    slots = v.get("slots") if isinstance(v, dict) else None
    if not isinstance(slots, dict) or not all(isinstance(i, dict) for i in slots.values()):
        raise Bad(f"{name} must look like {{\"slots\": {{\"ext\": {{\"total_g\": 12.3}}}}}}")
    for slot, info in slots.items():
        _nonneg(f"{name} slot {slot} total_g", info.get("total_g"))
    return v


# --- lookups ---

def _need(conn, getter, id_, what):
    row = getter(conn, id_)
    if row is None:
        raise Bad(f"{what} {id_} does not exist")
    return row


def _live_printer(conn, id_):
    row = _need(conn, inv.get_printer, id_, "printer")
    if row["archived"]:
        raise Bad(f"printer {id_} does not exist")  # a removed printer is gone as far as the page is concerned
    return row


def _live_spool(conn, id_):
    row = _need(conn, inv.get_spool, id_, "spool")
    if row["archived"]:
        raise Bad(f"spool {id_} is archived")
    return row


def _row(r):
    return {k: r[k] for k in r.keys()}


# --- operations: func(conn, **cleaned_args) -> result ---

def filament_label(f):
    """Vendor, material and name; a name like "PLA Basic" already says the material."""
    said = re.search(rf"(?<!\w){re.escape(f['material'])}(?!\w)", f["name"] or "", re.IGNORECASE)
    material = None if said else f["material"]
    return " ".join(x for x in (f["vendor"], material, f["name"]) if x)


def list_filaments(conn):
    return [{**_row(r), "label": filament_label(r)} for r in inv.list_filaments(conn)]


def _filament_fields(material, vendor=None, name=None, color_hex=None, diameter_mm=None,
                     spool_tare_g=None, density_g_cm3=None, price_per_kg=None):
    if not material:
        raise Bad("material is required, for example PLA")
    fields = dict(material=material, vendor=vendor or None, name=name or None, color_hex=color_hex,
                  spool_tare_g=spool_tare_g, density_g_cm3=density_g_cm3, price_per_kg=price_per_kg)
    if diameter_mm is not None:
        fields["diameter_mm"] = diameter_mm
    return fields


def add_filament(conn, **fields):
    return {"id": inv.add_filament(conn, **_filament_fields(**fields))}


FILAMENT_TEXT = ("material", "vendor", "name", "color_hex")


def update_filament(conn, filament_id, **fields):
    """Sets the fields given; a field given as None is cleared (see NULLABLE_OPS). Others stay as they are."""
    _need(conn, inv.get_filament, filament_id, "filament")
    if "material" in fields and not fields["material"]:
        raise Bad("material is required, for example PLA")
    if "diameter_mm" in fields and fields["diameter_mm"] is None:
        raise Bad("diameter_mm is required")
    fields = {k: (v or None) if k in FILAMENT_TEXT else v for k, v in fields.items()}
    if not fields:
        raise Bad("nothing to change")
    with conn:
        conn.execute(f"UPDATE filament SET {', '.join(f'{k} = ?' for k in fields)} WHERE id = ?",
                     [*fields.values(), filament_id])
    return {"id": filament_id}


def delete_filament(conn, filament_id):
    _need(conn, inv.get_filament, filament_id, "filament")
    n = conn.execute("SELECT COUNT(*) FROM spool WHERE filament_id = ?", (filament_id,)).fetchone()[0]
    if n:
        raise Bad(f"this filament has {n} spool{'' if n == 1 else 's'}, archived ones included, and their usage"
                  " history needs it; it cannot be deleted")
    with conn:  # its calibrations mean nothing without it
        conn.execute("DELETE FROM calibration WHERE filament_id = ?", (filament_id,))
        conn.execute("DELETE FROM filament WHERE id = ?", (filament_id,))
    return {"id": filament_id}


SECRETS = ("password", "api_key")


def _printer_out(r, live=None):
    """A printer for the page: the credentials are write-only, only which one is set goes out."""
    out = {k: r[k] for k in r.keys() if k not in SECRETS}
    out["auth"] = "api_key" if r["api_key"] else "password" if r["password"] else None
    if live and r["driver"] == "prusalink":
        out["live"] = live(r["id"])
    return out


def list_printers(conn, live=None):
    """live: printer id -> the PrusaLink listener's last poll (watch.Listeners.live), None outside the app."""
    return [_printer_out(r, live) for r in inv.list_printers(conn)]


def _credentials(password, api_key):
    """At most one credential; setting one clears the other. None: neither given, leave both alone."""
    if password and api_key:
        raise Bad("give a password or an API key, not both")
    if password:
        return {"password": password, "api_key": None}
    if api_key:
        return {"api_key": api_key, "password": None}
    return {k: None for k, v in dict(password=password, api_key=api_key).items() if v == ""}  # "" clears


def add_printer(conn, name, driver, host=None, serial=None, model=None, password=None, api_key=None):
    if not name:
        raise Bad("name is required")
    if driver == "bambu" and (password or api_key):
        raise Bad("only a PrusaLink printer takes a password or an API key")
    if driver == "bambu" and inv.printer_by_serial(conn, serial):
        raise Bad(f"another printer already has serial {serial}")
    creds = _credentials(password, api_key)
    return {"id": inv.add_printer(conn, name=name, driver=driver, host=host or None,
                                  serial=(serial or None) if driver == "bambu" else None, model=model or None,
                                  **creds)}  # a PrusaLink printer has no serial: Bambu events match printers by it


def update_printer(conn, printer_id, name=None, serial=None, host=None, model=None, driver=None, password=None,
                   api_key=None):
    """password / api_key: None leaves the stored one, "" clears it, a value replaces both."""
    p = _live_printer(conn, printer_id)
    if name is not None and not name:
        raise Bad("name is required")
    if (driver or p["driver"]) == "bambu" and (password or api_key):
        raise Bad("only a PrusaLink printer takes a password or an API key")
    if serial and any(q["id"] != printer_id and inv.serial_key(q["serial"]) == inv.serial_key(serial)
                      for q in inv.list_printers(conn)):
        raise Bad(f"another printer already has serial {serial}")
    # an empty text clears the field; None (not given) leaves it alone
    given = {k: v or None for k, v in dict(name=name, serial=serial, host=host, model=model).items() if v is not None}
    if driver is not None and driver != p["driver"]:
        given["driver"] = driver
    given.update(_credentials(password, api_key))
    if given.get("driver") == "bambu":
        given.update(password=None, api_key=None)  # a Bambu printer keeps no PrusaLink secret
    elif given.get("driver") == "prusalink":
        given["serial"] = None  # hidden on the page, but Bambu events would still find the printer by it
    if not given:
        raise Bad("nothing to change")
    with conn:
        conn.execute(f"UPDATE printer SET {', '.join(f'{k} = ?' for k in given)} WHERE id = ?",
                     [*given.values(), printer_id])
        if serial == "" and p["driver"] == "bambu" and "driver" not in given:
            fnd.ignore(conn, p["serial"])  # cleared on purpose: the found printers must not fill it in again
    return {"id": printer_id}


def _local(iso):
    """A stored UTC time as the user's local time."""
    return datetime.fromisoformat(iso).astimezone().strftime("%Y-%m-%d %H:%M") if iso else "at an unknown time"


def remove_printer(conn, printer_id, end_running=None, found=None):
    p = _live_printer(conn, printer_id)
    running = conn.execute("SELECT id, name, started_at FROM job WHERE printer_id = ? AND state = 'running'"
                           " ORDER BY id DESC", (printer_id,)).fetchall()
    if running and running[0]["id"] != end_running:
        jobs = "; ".join(f"{j['name']}, started {_local(j['started_at'])}" for j in running)
        raise Conflict(f"Recorded as still printing on {p['name']}: {jobs}. Remove anyway? These jobs are ended "
                       "as failed and you enter their filament use by hand.", running[0]["id"], "end_running",
                       "Remove anyway")
    history = any(conn.execute(f"SELECT 1 FROM {t} WHERE printer_id = ?", (printer_id,)).fetchone()
                  for t in ("job", "calibration"))
    with conn:
        for j in running:  # the end was never reported (app closed, printer gone): ended as the tracker does a lost job
            inv.end_job(conn, j["id"], "failed")
        if inv.serial_key(p["serial"]):
            fnd.ignore(conn, p["serial"])  # it must not come back by itself
        elif p["driver"] == "bambu" and found:
            fnd.ignore_unnamed(conn, p["name"], found["bambu"])
        conn.execute("UPDATE spool SET printer_id = NULL, slot = NULL WHERE printer_id = ?", (printer_id,))
        if history:  # hidden, not deleted: jobs and calibrations keep referring to it
            # A removed printer keeps no secret. serial '': it is in ignored_printer; NULL: it was not known.
            conn.execute("UPDATE printer SET archived = 1, serial = ?, password = NULL, api_key = NULL WHERE id = ?",
                         ("" if inv.serial_key(p["serial"]) else None, printer_id))
        else:
            conn.execute("DELETE FROM printer WHERE id = ?", (printer_id,))
    return {"id": printer_id}


def found_printers(conn, found=None):
    """Printers the app knows (found.read_host's result, None outside the app). The clear cases are added here and
    now ("added"); the rest is offered. Credentials stay on this side."""
    found = found or fnd.NOTHING
    return {"added": fnd.sync(conn, found["bambu"]), "offers": fnd.offers(conn, found)}


def add_found_printer(conn, key, printer_id=None, found=None):
    """One click on an offer; printer_id: a Bambu printer without a serial that it is."""
    id_ = fnd.add(conn, found or fnd.NOTHING, key, printer_id)
    if id_ is None:
        raise Bad("this printer is no longer on the list of found printers; open the list again")
    return {"id": id_}


def ignore_found_printer(conn, key, found=None):
    """Stop asking about a found Bambu printer; it stays on offer."""
    for d in (found or fnd.NOTHING)["bambu"]:
        if isinstance(d, dict) and key == f"bambu:{d.get('dev_id')}":
            with conn:
                fnd.ignore(conn, d["dev_id"])
    return {"key": key}


def list_jobs(conn):
    rows = conn.execute("SELECT j.id, j.name, p.name AS printer, j.state, j.started_at, j.ended_at FROM job j"
                        " JOIN printer p ON p.id = j.printer_id ORDER BY j.id DESC LIMIT 20")
    return [_row(r) for r in rows]


def tracking_status(conn):
    """The plug-in answers this itself, with what its host can do; here everything works."""
    return {"note": None}


def list_spools(conn, include_archived=False):
    out = []
    for s in inv.list_spools(conn, include_archived):
        f = inv.get_filament(conn, s["filament_id"])
        p = inv.get_printer(conn, s["printer_id"]) if s["printer_id"] is not None else None
        left = inv.remaining_g(conn, s["id"])
        out.append(dict(
            id=s["id"], filament_id=f["id"], vendor=f["vendor"], material=f["material"], name=f["name"], label=filament_label(f),
            color_hex=f["color_hex"], tare_g=f["spool_tare_g"], initial_g=s["initial_g"],
            remaining_g=round(left, 1), percent=round(100 * left / s["initial_g"], 1) if s["initial_g"] else 0.0,
            printer_id=s["printer_id"], slot=s["slot"], slot_label=slot_label(s["slot"]), archived=bool(s["archived"]), opened_at=s["opened_at"],
            location=f"{p['name']} / {slot_label(s['slot'])}" if p else "Not loaded"))
    return out


def _check_location(conn, printer_id, slot):
    if (printer_id is None) != (not slot):
        raise Bad("give both a printer and a slot, or neither")
    if printer_id is not None:
        _live_printer(conn, printer_id)


def _check_free(conn, printer_id, slot, spool_id=None, replace=None):
    """Refuse to evict the spool in a slot unless replace is the id of the spool that holds it now."""
    if printer_id is None:
        return
    held = inv._slot_spool(conn, printer_id, slot)
    if held is None or held == spool_id or held == replace:
        return
    name = filament_label(inv.get_filament(conn, inv.get_spool(conn, held)["filament_id"]))
    raise Conflict(f"{slot_label(slot)} holds spool #{held} ({name}); replace it?", held)


def add_spool(conn, filament_id, initial_g, printer_id=None, slot=None, replace=None):
    _need(conn, inv.get_filament, filament_id, "filament")
    _check_location(conn, printer_id, slot)
    _check_free(conn, printer_id, slot, replace=replace)
    return {"id": inv.add_spool(conn, filament_id=filament_id, initial_g=initial_g,
                                printer_id=printer_id, slot=slot or None)}


def add_spool_with_filament(conn, initial_g, printer_id=None, slot=None, replace=None, **filament):
    """add_spool for a filament that is not listed yet: both are created, or on any refusal neither."""
    fields = _filament_fields(**filament)
    _check_location(conn, printer_id, slot)
    _check_free(conn, printer_id, slot, replace=replace)
    id_ = inv.add_spool(conn, new_filament=fields, initial_g=initial_g, printer_id=printer_id, slot=slot or None)
    return {"id": id_, "filament_id": inv.get_spool(conn, id_)["filament_id"]}


def assign_spool(conn, spool_id, printer_id=None, slot=None, replace=None):
    _live_spool(conn, spool_id)
    _check_location(conn, printer_id, slot)
    _check_free(conn, printer_id, slot, spool_id, replace)
    inv.assign_spool(conn, spool_id, printer_id, slot or None)
    return {"id": spool_id}


def weigh_spool(conn, spool_id, gross_g, tare_g=None):
    """tare_g: the empty spool's weight when the filament has none yet; saved with it."""
    spool = _live_spool(conn, spool_id)
    tare = inv.get_filament(conn, spool["filament_id"])["spool_tare_g"] if tare_g is None else tare_g
    if tare is None:
        raise Bad("this filament has no empty spool weight; add one to the filament before weighing")
    if gross_g < tare:
        raise Bad(f"gross weight {gross_g:g} g is below the empty spool weight {tare:g} g")
    return {"usage_id": inv.weigh_spool(conn, spool_id, gross_g, tare_g)}


def log_manual_usage(conn, spool_id, grams, note=None):
    _live_spool(conn, spool_id)
    return {"usage_id": inv.log_usage(conn, spool_id, grams, "manual", note=note or None)}


def list_usage(conn, spool_id):
    _need(conn, inv.get_spool, spool_id, "spool")
    rows = conn.execute("SELECT u.id, u.grams, u.source, u.note, u.created_at, j.name AS job FROM usage u"
                        " LEFT JOIN job j ON j.id = u.job_id WHERE u.spool_id = ? ORDER BY u.id DESC", (spool_id,))
    return [_row(r) for r in rows]


def undo_usage(conn, usage_id):
    if conn.execute("SELECT 1 FROM usage WHERE id = ?", (usage_id,)).fetchone() is None:
        raise Bad(f"usage entry {usage_id} does not exist")
    inv.undo_usage(conn, usage_id)
    return {"id": usage_id}


def archive_spool(conn, spool_id):
    _live_spool(conn, spool_id)
    with conn:  # an archived spool must not keep holding its slot
        conn.execute("UPDATE spool SET archived = 1, printer_id = NULL, slot = NULL WHERE id = ?", (spool_id,))
    return {"id": spool_id}


def restore_spool(conn, spool_id, printer_id=None, slot=None):
    """Back from the archive, not loaded. With a printer and slot (undoing an archive) back into that slot, unless
    another spool or a removed printer has made that impossible."""
    if not _need(conn, inv.get_spool, spool_id, "spool")["archived"]:
        raise Bad(f"spool {spool_id} is not archived")
    if (printer_id is None) != (not slot):
        raise Bad("give both a printer and a slot, or neither")
    printer = inv.get_printer(conn, printer_id) if printer_id is not None else None
    loaded = bool(printer and not printer["archived"] and inv._slot_spool(conn, printer_id, slot) is None)
    with conn:
        conn.execute("UPDATE spool SET archived = 0, printer_id = ?, slot = ? WHERE id = ?",
                     (printer_id if loaded else None, slot if loaded else None, spool_id))
    return {"id": spool_id, "loaded": loaded}


def plan_push(result):
    """The one shape of a Python -> page message that is not a reply (it has no id)."""
    return {"push": "plan_check", "result": result}  # result None: the last slice could not be checked


def activity_push(events):
    """Python -> page: what the print tracker just did (tracker.state_changed events)."""
    return {"push": "activity", "events": events}


def live_push(printer_id, live):
    """Python -> page: a PrusaLink printer's state changed; live as in list_printers (None: not polled)."""
    return {"push": "printer_live", "printer_id": printer_id, "live": live}


def printers_push(added):
    """Python -> page: found.sync added or linked printers outside a request of the page."""
    return {"push": "printers_added", "added": added}


def check_plan(conn, printer_id, plan):
    """Per slot of a plan already keyed by printer slot name: the loaded spool and whether it is enough."""
    printer = _live_printer(conn, printer_id)
    short = {slot: left for slot, _, _, left in inv.check_enough(conn, printer_id, plan)}
    slots = []
    for slot, info in plan["slots"].items():
        spool_id = inv._slot_spool(conn, printer_id, slot)
        spool = None
        if spool_id is not None:
            spool = filament_label(inv.get_filament(conn, inv.get_spool(conn, spool_id)["filament_id"]))
        slots.append(dict(slot=slot, label=slot_label(slot), spool_id=spool_id, spool=spool, needed_g=round(info["total_g"], 1),
                          remaining_g=None if spool_id is None else round(short.get(slot, inv.remaining_g(conn, spool_id)), 1),
                          enough=spool_id is not None and slot not in short))
    return {"printer_id": printer_id, "printer": printer["name"], "slots": slots}


def slot_label(slot):
    """A slot name as the Bambu screen and OrcaSlicer's Device tab show it (CalibrationWizardSavePage)."""
    if m := re.fullmatch(r"ext(\d*)", slot or ""):
        return f"External spool {m[1]}".rstrip()
    m = re.fullmatch(r"ams(\d+)-(\d+)", slot or "")
    if not m:
        return slot
    unit, tray = int(m[1]), int(m[2])
    if unit >= 128:  # AMS HT: one slot per unit
        return f"{chr(65 + unit - 128)} (AMS HT-{unit - 127})"
    return f"{chr(65 + unit)}{tray + 1} (AMS-{unit + 1}, slot {tray + 1})"


def _slot_hint(slot, tray):
    if slot.startswith("ext"):
        where = "The spool holder on the back of the printer."
    elif slot.startswith("ams"):
        where = "A is the first AMS, B the second; slots count from the left."
    else:
        where = ""
    if tray is None:
        return where
    if not tray.get("exists", True) or not tray.get("type"):
        return f"{where} The printer reports this slot empty.".strip()
    loaded = " ".join(x for x in (tray.get("type"), tray.get("color")) if x)
    return f"{where} The printer reports {loaded} here.".strip()


def printer_slots(conn, printer_id, device_status=None):
    """Slots to offer for a printer: what it reports when connected, else the external spool and one AMS."""
    printer = _live_printer(conn, printer_id)
    status = device_status(printer["serial"]) if device_status and printer["serial"] else None
    status = status if status and status.get("connected", True) else None  # offline: trays are only the external one
    trays = {t["slot"]: t for t in (status or {}).get("trays") or []}
    prusa = printer["driver"] == "prusalink"
    if prusa:  # one spool holder; the MMU3 and XL tools are not modelled
        status, trays = None, {}
    names = ["ext"] if prusa else list(trays) if trays else ["ext"] + [f"ams0-{i}" for i in range(4)]
    if "ext" not in names:
        names.insert(0, "ext")
    used = [r["slot"] for r in conn.execute("SELECT slot FROM spool WHERE printer_id = ? AND archived = 0"
                                            " AND slot IS NOT NULL ORDER BY slot", (printer_id,))]
    names += [n for n in used if n not in names]  # a slot in use stays selectable even if not reported now
    return {"connected": status is not None, **({"fixed": True} if prusa else {}),
            "slots": [dict(slot=n, label=slot_label(n), hint="" if prusa else _slot_hint(n, trays.get(n) if status else None),
                           spool_id=inv._slot_spool(conn, printer_id, n)) for n in names]}


# op -> (function, {arg: validator}, required args)
FILAMENT_ARGS = dict(material=_text, vendor=_text, name=_text, color_hex=_color, diameter_mm=_pos,
                     spool_tare_g=_nonneg, density_g_cm3=_pos, price_per_kg=_nonneg)
SPOOL_ARGS = dict(initial_g=_pos, printer_id=_id, slot=_text, replace=_id)
OPS = {
    "list_filaments": (list_filaments, {}, ()),
    "add_filament": (add_filament, FILAMENT_ARGS, ("material",)),
    "update_filament": (update_filament, dict(filament_id=_id, **FILAMENT_ARGS), ("filament_id",)),
    "delete_filament": (delete_filament, dict(filament_id=_id), ("filament_id",)),
    "list_printers": (list_printers, {}, ()),
    "add_printer": (add_printer, dict(name=_text, driver=_driver, host=_text, serial=_text, model=_text,
                                      password=_secret, api_key=_secret), ("name", "driver")),
    "update_printer": (update_printer, dict(printer_id=_id, name=_text, serial=_text, host=_text, model=_text,
                                            driver=_driver, password=_secret, api_key=_secret), ("printer_id",)),
    "remove_printer": (remove_printer, dict(printer_id=_id, end_running=_id), ("printer_id",)),
    "found_printers": (found_printers, {}, ()),
    "add_found_printer": (add_found_printer, dict(key=_text, printer_id=_id), ("key",)),
    "ignore_found_printer": (ignore_found_printer, dict(key=_text), ("key",)),
    "list_jobs": (list_jobs, {}, ()),
    "printer_slots": (printer_slots, dict(printer_id=_id), ("printer_id",)),
    "tracking_status": (tracking_status, {}, ()),
    "list_spools": (list_spools, dict(include_archived=_flag), ()),
    "add_spool": (add_spool, dict(filament_id=_id, **SPOOL_ARGS), ("filament_id", "initial_g")),
    "add_spool_with_filament": (add_spool_with_filament, {**FILAMENT_ARGS, **SPOOL_ARGS}, ("material", "initial_g")),
    "assign_spool": (assign_spool, dict(spool_id=_id, printer_id=_id, slot=_text, replace=_id), ("spool_id",)),
    "weigh_spool": (weigh_spool, dict(spool_id=_id, gross_g=_pos, tare_g=_nonneg), ("spool_id", "gross_g")),
    "log_manual_usage": (log_manual_usage, dict(spool_id=_id, grams=_pos, note=_text), ("spool_id", "grams")),
    "list_usage": (list_usage, dict(spool_id=_id), ("spool_id",)),
    "undo_usage": (undo_usage, dict(usage_id=_id), ("usage_id",)),
    "archive_spool": (archive_spool, dict(spool_id=_id), ("spool_id",)),
    "restore_spool": (restore_spool, dict(spool_id=_id, printer_id=_id, slot=_text), ("spool_id",)),
    "check_plan": (check_plan, dict(printer_id=_id, plan=_plan), ("printer_id", "plan")),
}
# Edit ops: a null argument clears that field instead of meaning "not given"; an absent one is left alone.
NULLABLE_OPS = {"update_filament"}


def _dispatch(conn, message, device_status=None, live=None, found=None):
    if not isinstance(message, dict):
        raise Bad("request must be an object")
    op, args = message.get("op"), message.get("args", {})
    if args is None:
        args = {}
    if not isinstance(op, str) or op not in OPS:
        raise Bad(f"unknown operation {op!r}")
    if not isinstance(args, dict):
        raise Bad("args must be an object")
    func, validators, required = OPS[op]
    extra = sorted(set(args) - set(validators))
    if extra:
        raise Bad(f"unexpected argument(s): {', '.join(map(str, extra))}")
    missing = [a for a in required if args.get(a) is None]
    if missing:
        raise Bad(f"missing argument(s): {', '.join(missing)}")
    # None means "not given" so the page can send empty optional fields as null (except in NULLABLE_OPS)
    keep_none = op in NULLABLE_OPS
    clean = {k: validators[k](k, v) if v is not None else None for k, v in args.items()
             if v is not None or keep_none}
    if func is printer_slots:
        clean["device_status"] = device_status
    if func is list_printers:
        clean["live"] = live
    if func in (found_printers, add_found_printer, ignore_found_printer, remove_printer):
        clean["found"] = found() if found else None
    return func(conn, **clean)


def handle(conn, message, device_status=None, live=None, found=None):
    """device_status: the host's serial -> status function, for printer_slots; live: printer id -> PrusaLink
    state, for list_printers; found: () -> found.read_host's result. All None outside the app."""
    rid = message.get("id") if isinstance(message, dict) else None
    try:
        return {"id": rid, "ok": True, "result": _dispatch(conn, message, device_status, live, found)}
    except Conflict as e:
        return {"id": rid, "ok": False, "error": str(e), "conflict": True, "held_id": e.held_id,
                "arg": e.arg, "action": e.action}
    except Bad as e:
        return {"id": rid, "ok": False, "error": str(e)}
    except sqlite3.Error as e:
        return {"id": rid, "ok": False, "error": f"database error: {e}"}
    except Exception as e:  # shortcut: last-resort net so the page never hangs; narrow if real bugs hide here
        return {"id": rid, "ok": False, "error": f"unexpected error: {type(e).__name__}: {e}"}
