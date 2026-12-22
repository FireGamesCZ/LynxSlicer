"""Printers the app already knows, so nobody types a serial number. Pure logic: no `orca` import, no threads.

Two sources, read from orca.host on the UI thread by read_host():
- bambu: orca.host.printers() (LynxSlicer's host), the user's own Bambu printers. sync() adds an unknown one by itself.
- prusalink: the PrusaLink hosts of the user's printer presets, with their credentials. Only ever offered; add() copies
  the credentials from the preset to the database, so they never pass through the page.

A serial the user removed or cleared is kept in ignored_printer: that printer is offered, never added by itself.
held_printer has the serials that may belong to a printer removed without one: offered as well, but still asked about.
"""
import logging
import re
import time

from . import inventory as inv
from .prusalink import DEFAULT_USER, base_url

log = logging.getLogger(__name__)
SETTLE_S = 10.0  # see _settled()
clock = time.monotonic
NOTHING = {"bambu": [], "prusalink": []}


def _clean(text):
    return text.strip()[:200] if isinstance(text, str) else ""


# --- the host ---

def _preset_text(preset, key):
    """A text setting: config_value gives it with backslash escapes (escape_string_cstyle in Config.cpp)."""
    return re.sub(r"\\(.)", lambda m: {"n": "\n", "r": "\r"}.get(m[1], m[1]), preset.config_value(key) or "")


def _preset_host(p):
    """The PrusaLink printer a printer preset describes, or None."""
    if p.is_default or p.is_system or p.config_value("host_type") != "prusalink":
        return None  # a system preset cannot hold an address
    host = _preset_text(p, "print_host").strip()
    if not host or "@" in host or len(host) > 180:
        return None  # an address with a login in it is not shown to the page
    creds = {}
    if p.config_value("printhost_authorization_type") == "user":
        if _preset_text(p, "printhost_user") in ("", DEFAULT_USER):  # the driver signs in as maker only
            creds = {"password": _preset_text(p, "printhost_password")}
    else:
        creds = {"api_key": _preset_text(p, "printhost_apikey")}
    return {"host": host, "name": _clean(p.name.rsplit("/", 1)[-1]) or host,
            **{k: v for k, v in creds.items() if v and len(v) <= 200 and v.isprintable()}}


def _preset_hosts(printers):
    out = {}
    for i in range(printers.size()):
        try:
            p = _preset_host(printers.preset(i))
        except Exception as e:  # one odd preset must not hide the others
            log.debug("Spools: printer preset %s skipped: %s", i, type(e).__name__)
            continue
        if p:
            out.setdefault(base_url(p["host"]).lower(), p)  # one printer has a preset per nozzle
    return list(out.values())


def read_host(host, kinds=("bambu", "prusalink")):
    """{"bambu": [...], "prusalink": [...]} from orca.host. A function that is missing (stock OrcaSlicer) or raises
    (presets still loading) counts as nothing found; the page reads again later."""
    out = dict(NOTHING)
    read = {"bambu": lambda: list(host.printers()),
            "prusalink": lambda: _preset_hosts(host.preset_bundle().printers)}
    for kind in kinds:
        try:
            out[kind] = read[kind]()
        except Exception as e:  # also AttributeError; the message may quote a setting, so only the type is logged
            log.debug("Spools: no %s printers from the host: %s", kind, type(e).__name__)
    return out


# --- against the inventory ---

def _name(text):
    return (text or "").strip().casefold()


def _devices(devices):
    """Bambu devices by serial key, malformed ones dropped."""
    out = {}
    for d in devices:
        if not isinstance(d, dict):
            continue
        serial = _clean(d.get("dev_id"))
        if serial:
            model = _clean(d.get("model"))
            out.setdefault(inv.serial_key(serial), {
                "serial": serial, "name": _clean(d.get("name")) or model or "Bambu printer", "model": model,
                "online": bool(d.get("online")), "selected": bool(d.get("selected"))})
    return out


def _bambu(conn):
    return [p for p in inv.list_printers(conn) if p["driver"] == "bambu"]


def _unknown(conn, devices):
    """(devices no printer here has the serial of, the Bambu printers without a serial)."""
    known = {inv.serial_key(p["serial"]) for p in inv.list_printers(conn)}
    return [d for s, d in _devices(devices).items() if s not in known], [p for p in _bambu(conn) if not p["serial"]]


def _held_back(conn):
    """(serial keys the user removed or cleared, names of printers removed without a known serial)."""
    names = conn.execute("SELECT name FROM printer WHERE driver = 'bambu' AND archived = 1 AND serial IS NULL")
    return ({inv.serial_key(r["serial"]) for r in conn.execute("SELECT serial FROM ignored_printer")},
            {_name(r["name"]) for r in names})


def ignore(conn, serial):
    """The user removed this printer or cleared its serial. Does not commit: part of that change's transaction."""
    if inv.serial_key(serial):
        conn.execute("INSERT OR IGNORE INTO ignored_printer(serial) VALUES (?)", (inv.serial_key(serial),))


def ignore_unnamed(conn, name, devices):
    """A printer without a serial is being removed: ignores the unknown device of its name. Without one it
    may be any of them, so they stay offers. Does not commit."""
    unknown = _unknown(conn, devices)[0]
    same = [d for d in unknown if _name(d["name"]) == _name(name)]
    for d in same:
        ignore(conn, d["serial"])
    if not same:
        conn.executemany("INSERT OR IGNORE INTO held_printer VALUES (?)", [(inv.serial_key(d["serial"]),) for d in unknown])


def _forget(conn, serial):
    for table in ("ignored_printer", "held_printer"):
        conn.execute(f"DELETE FROM {table} WHERE UPPER(TRIM(serial)) = ?", (inv.serial_key(serial),))


def _link(conn, printer_id, serial):
    with conn:
        conn.execute("UPDATE printer SET serial = ? WHERE id = ?", (serial, printer_id))
        _forget(conn, serial)


def _insert(conn, device):
    with conn:
        _forget(conn, device["serial"])
        return inv._insert(conn, "printer", dict(name=device["name"], driver="bambu", serial=device["serial"],
                                                 model=device["model"] or None))


def _settled(conn, matches):
    """The (printer id, serial) pairs that were already the only match SETTLE_S ago: the app's device list fills in
    steps, and a second device of the same name may still be coming."""
    now = clock()
    with conn:
        for r in conn.execute("SELECT printer_id, serial FROM name_match").fetchall():
            if (r["printer_id"], r["serial"]) not in matches:
                conn.execute("DELETE FROM name_match WHERE printer_id = ? AND serial = ?", tuple(r))
        conn.executemany("INSERT OR IGNORE INTO name_match VALUES (?, ?, ?)", [(*m, now) for m in matches])
    return [(r["printer_id"], r["serial"]) for r in
            conn.execute("SELECT * FROM name_match WHERE since <= ? ORDER BY printer_id", (now - SETTLE_S,))]


def sync(conn, devices):
    """Adds the Bambu printers that are certainly new and gives a printer typed in without a serial the serial of the
    one device of its name. Anything unclear is left to offers(). Returns [{"id", "name", "linked"}]."""
    done, listed = [], _devices(devices)
    for p in _bambu(conn):  # device_status() needs the serial as the app spells it
        d = listed.get(inv.serial_key(p["serial"]))
        if d and d["serial"] != p["serial"]:
            _link(conn, p["id"], d["serial"])
    (ignored, removed), (unknown, bare) = _held_back(conn), _unknown(conn, devices)
    names = [_name(d["name"]) for d in listed.values()]  # known and ignored devices too: they share the name
    unknown = [d for d in unknown if inv.serial_key(d["serial"]) not in ignored]
    matches = [(p["id"], d["serial"]) for p in bare for d in unknown if _name(p["name"]) == _name(d["name"])
               and names.count(_name(d["name"])) == 1 and sum(_name(q["name"]) == _name(p["name"]) for q in bare) == 1]
    for printer_id, serial in _settled(conn, matches):
        _link(conn, printer_id, serial)
        unknown = [d for d in unknown if d["serial"] != serial]
        done.append({"id": printer_id, "name": inv.get_printer(conn, printer_id)["name"], "linked": True})
    if len(bare) == len(done):  # a printer still without a serial could be any of them: the user says which
        # The name of a printer that has another serial: that serial may be a typing error.
        taken = removed | {_name(p["name"]) for p in _bambu(conn)}
        held = {r["serial"] for r in conn.execute("SELECT serial FROM held_printer")}
        done += [{"id": _insert(conn, d), "name": d["name"], "linked": False} for d in unknown
                 if _name(d["name"]) not in taken and inv.serial_key(d["serial"]) not in held]
    return done


def current_printer(conn, host):
    """The id of the printer a slice is probably for, None when that is not clear: the only one; else the one at the
    address in the edited printer preset; else the Bambu printer chosen in the device list. Only for the check whether
    the filament is enough: what a print is charged to never depends on it."""
    printers = inv.list_printers(conn)
    if len(printers) == 1:
        return printers[0]["id"]
    try:
        preset = host.preset_bundle().printers.edited_preset()
        address = _preset_text(preset, "print_host").strip()
        prusa = preset.config_value("host_type") == "prusalink"
    except Exception:
        address, prusa = "", False
    if address:  # sent to this address, so never to the Bambu printer
        url = base_url(address).lower()
        return next((p["id"] for p in printers if prusa and p["driver"] == "prusalink" and p["host"]
                     and base_url(p["host"]).lower() == url), None)
    chosen = next((d for d in _devices(read_host(host, ("bambu",))["bambu"]).values() if d["selected"]), None)
    printer = inv.printer_by_serial(conn, chosen["serial"]) if chosen else None
    return printer["id"] if printer else None


def offers(conn, found):
    """What the page lists under Add printer. No credentials: only whether the preset has one."""
    unknown, bare = _unknown(conn, found["bambu"])
    ignored, removed = _held_back(conn)
    listed = _devices(found["bambu"])

    def link_to(d):  # the printers it may be: one without a serial, or of its name with a serial no device has
        return [{"id": p["id"], "name": p["name"]} for p in _bambu(conn) if p in bare
                or _name(p["name"]) == _name(d["name"]) and inv.serial_key(p["serial"]) not in listed]
    out = [{"key": "bambu:" + d["serial"], "kind": "bambu", "name": d["name"], "detail": d["model"],
            "online": d["online"], "link_to": link_to(d),
            "removed": inv.serial_key(d["serial"]) in ignored or _name(d["name"]) in removed} for d in unknown]
    known = {base_url(p["host"]).lower() for p in inv.list_printers(conn) if p["driver"] == "prusalink" and p["host"]}
    return out + [{"key": "prusalink:" + p["host"], "kind": "prusalink", "name": p["name"], "detail": p["host"],
                   "sign_in": bool(p.get("password") or p.get("api_key")), "link_to": []}
                  for p in found["prusalink"] if base_url(p["host"]).lower() not in known]


def add(conn, found, key, printer_id=None):
    """Adds the offer with this key, or gives its serial to the printer printer_id. None: no longer on offer."""
    offer = next((o for o in offers(conn, found) if o["key"] == key), None)
    if offer is None or printer_id is not None and printer_id not in [p["id"] for p in offer["link_to"]]:
        return None
    ident = key.split(":", 1)[1]
    if offer["kind"] == "bambu":
        if printer_id is None:
            return _insert(conn, _devices(found["bambu"])[inv.serial_key(ident)])
        _link(conn, printer_id, ident)
        return printer_id
    p = next(p for p in found["prusalink"] if p["host"] == ident)
    creds = {k: p[k] for k in ("password", "api_key") if p.get(k)}
    return inv.add_printer(conn, name=p["name"], driver="prusalink", host=p["host"], **creds)
