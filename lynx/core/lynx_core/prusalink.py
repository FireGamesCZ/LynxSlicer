"""Read-only status poller for Prusa printers running PrusaLink (MK4, MK3.9, XL, MINI, CORE One; MK3 with
the Python PrusaLink). Only GETs; the job endpoints that pause, resume or stop are never called.

Documented, PrusaLink OpenAPI spec 1.0.0-draft
(https://raw.githubusercontent.com/prusa3d/Prusa-Link-Web/master/spec/openapi.yaml):
- GET /api/v1/status: printer.state (required), one of IDLE BUSY PRINTING PAUSED FINISHED STOPPED ERROR
  ATTENTION READY; job.id (int), job.progress (percent, number), job.time_printing / job.time_remaining
  (seconds); all but printer optional. No layer number anywhere.
- GET /api/v1/job: 200 with id, state (PRINTING PAUSED FINISHED STOPPED ERROR), progress, time_printing,
  file.name / file.display_name; 204 when there is no job. There is no GET /api/v1/job/{id} (only DELETE,
  PUT .../pause, .../resume, .../continue), so a job that has gone cannot be asked about afterwards.
- GET /api/version: api, version, printer, text, firmware. Security scheme: HTTP Digest only.

Read from the firmware sources (not in the spec):
- Prusa-Firmware-Buddy src/state/printer_state.cpp: aborting a print is still PRINTING, then Aborted ->
  STOPPED; Finished -> FINISHED; crash recovery and power panic -> BUSY, mid-print; preview questions and
  crash failures -> ATTENTION. ERROR is never produced there. has_job() is true only for PRINTING, PAUSED and
  ATTENTION during a print or a print preview, and gates the job object in /api/v1/status
  (lib/WUI/nhttp/status_renderer.cpp) and /api/v1/job (lib/WUI/link_content/prusa_link_api_v1.cpp; the
  reply itself is rendered in basic_gets.cpp): in FINISHED
  and STOPPED the job is already gone (204), so its last values come from the previous poll.
- Buddy lib/WUI/nhttp/req_parser.cpp checks either an X-Api-Key header or Digest; Python PrusaLink
  (prusa/link/web/lib/auth.py) takes X-Api-Key when one is configured, else Digest. Both are supported.
  The Digest user is "maker": PRUSA_LINK_USERNAME in Buddy lib/WUI/wui_api.h, used by req_parser.cpp.
- Python PrusaLink (MK3) reports ERROR for a serial / link fault (state_manager.py), resolved back to IDLE.
  It drops its job in ERROR, IDLE and BUSY (const.py JOB_DESTROYING_STATES, job.py), so a print that goes
  on after one of them may come back under a new job id; while it is ENDING, FINISHED / STOPPED can still
  carry the job id.

State rules: only PRINTING and PAUSED open a job. ATTENTION, BUSY and ERROR hold: they keep an open job
open with its last values but never open or end one, because ATTENTION also asks print-preview questions
before a print runs (with a job object, of the new or the previous print). Right after a hold, a new job id with
the held job's file name and a progress that did not go back (and was past 1 %) is the same print (MK3 above): the open job
takes the new id, no event. Otherwise a new id (also one named by a hold reply, or one a terminal state
carries) is job_lost + job_started, or job_lost + a late end. FINISHED and STOPPED end the job; one that
really died during a hold ends as job_lost at the next IDLE / READY. What ended is kept (state and job id),
so the same end polled again, also across a hold or an offline gap, is reported once.

Inferred, not verified: which firmware versions still use an API key; how long FINISHED / STOPPED
last before IDLE (no timeout in printer_state.cpp; presumably until the screen is confirmed or the next print).
Firmware without /api/v1 (Buddy 4.x, PrusaLink < 0.7, the OctoPrint-style /api/job only) is not supported.
"""
import http.client
import json
import logging
import time
import urllib.error
import urllib.request

log = logging.getLogger(__name__)

ACTIVE = {"PRINTING", "PAUSED"}
HOLD = {"BUSY", "ATTENTION", "ERROR"}
TERMINAL = {"FINISHED", "STOPPED"}
END_EVENT = {"FINISHED": "job_finished", "STOPPED": "job_cancelled"}
DEFAULT_USER = "maker"


class AuthError(PermissionError):
    """401/403: wrong password or API key. Not retried: the user has to fix it."""


class Unsupported(RuntimeError):
    """No /api/v1/status: firmware too old for this driver."""


def normalise(status: dict, job: dict | None = None) -> dict:
    """One poll -> {"state", "job": {...} or None, "error"}; `job` is GET /api/v1/job (None on 204)."""
    printer = status.get("printer") or {}
    sj = status.get("job") or None
    out = {"state": printer.get("state"), "job": None,
           "error": (printer.get("status_printer") or {}).get("message") if printer.get("state") == "ERROR" else None}
    if sj and sj.get("id") is not None:
        info = {"job_id": sj["id"], "percent": sj.get("progress"),
                "time_printing": sj.get("time_printing"), "time_remaining": sj.get("time_remaining"), "name": None}
        if job and job.get("id") == sj["id"]:  # the job reply of another (newer) job must not lend its name
            f = job.get("file") or {}
            info["name"] = f.get("display_name") or f.get("name") or None
        out["job"] = info
    return out


def step(state: dict, status: dict | None, job: dict | None = None) -> tuple[dict, list[dict]]:
    """state + one poll -> (new state, events). status None means the printer did not answer."""
    if status is None:
        return {**state, "online": False}, []  # offline is not the end of a job: keep everything
    new = {**normalise(status, job), "online": True}
    s, was_open, ended = new["state"], state.get("open", False), state.get("ended")
    # A hold never changes which job is open or ended. FINISHED/STOPPED (and PRINTING, rarely) can come
    # without a job object: keep the last one, but never lend an ended job to a different end.
    if s in HOLD and was_open:
        # A hold reply naming another job than the open one: whatever comes next is not the same print.
        rid, oid = (new["job"] or {}).get("job_id"), (state.get("job") or {}).get("job_id")
        new["hold_foreign"] = state.get("hold_foreign", False) or rid is not None and rid != oid
    keep = was_open or ended and (s in HOLD or s == ended["state"])
    if keep and (s in HOLD or new["job"] is None and s not in ("IDLE", "READY")):
        new["job"] = state.get("job")
    new["open"] = s in ACTIVE or s in HOLD and was_open
    if s in TERMINAL:
        new["ended"] = {"state": s, "job_id": (new["job"] or {}).get("job_id")}
    elif s in HOLD and ended:
        new["ended"] = ended
    return new, events(state, new)


PROGRESS_SLACK = 1.0  # percent: rounding between two replies of one print


def _same_print(prev, old, job):
    """MK3 PrusaLink drops the job in ERROR/BUSY and gives the continuing print a new id. Taken as the same
    print only right after a hold that named no other job, with the same file and progress not reset: the
    same file printed again after a missed end starts near 0. So when either reading is at or below the slack,
    a continuing print cannot be told from a restart and is never adopted: a print that really went on is then split into
    job_lost + job_started, which costs a question to the user rather than a merged, wrong charge."""
    p, q = old.get("percent"), job.get("percent")
    return (prev.get("state") in HOLD and not prev.get("hold_foreign") and old.get("name") is not None
            and old["name"] == job.get("name") and None not in (p, q) and min(p, q) > PROGRESS_SLACK and q >= p - PROGRESS_SLACK)


def _other_job(prev, old, job):
    ids = old.get("job_id"), job.get("job_id")
    return None not in ids and ids[0] != ids[1] and not _same_print(prev, old, job)


def _already_ended(ended, s, job):
    # Equal ids only (both None included: Buddy's FINISHED repeated with no job); a new id is a new end.
    return bool(ended) and ended["state"] == s and ended["job_id"] == job.get("job_id")


def _end(kind, job, **extra):
    job = job or {}
    ev = {"type": kind, "name": job.get("name"), "layer": None, "total_layers": None, "percent": job.get("percent")}
    if job.get("job_id") is not None:
        ev["job_id"] = job["job_id"]
    return {**ev, **extra}


def events(prev: dict, new: dict) -> list[dict]:
    """Same event shapes as bambu.events; layer and total_layers are always None (PrusaLink has no layer)."""
    was, now = prev.get("open", False), new.get("open", False)
    old, job = prev.get("job") or {}, new.get("job") or {}
    s, out = new.get("state"), []
    if not new.get("online", True):
        return out
    if was and now and _other_job(prev, old, job):
        # The end of the old job fell between two polls (or a reboot): what it was is not known.
        out.append(_end("job_lost", old))
        was = False
    if now:
        if not was:
            started = {"type": "job_started", "name": job.get("name"), "total_layers": None}
            out.append({**started, "job_id": job["job_id"]} if job.get("job_id") is not None else started)
        elif job.get("percent") != old.get("percent"):
            out.append({"type": "progress", "layer": None, "percent": job.get("percent")})
        return out
    if was:
        if s in TERMINAL and _other_job(prev, old, job):
            # The open job's end was missed and another job has ended since.
            out += [_end("job_lost", old), _end(END_EVENT[s], job, late=True)]
        elif s in TERMINAL:
            out.append(_end(END_EVENT[s], job or old))
        else:
            # Gone from active to IDLE/READY: FINISHED or STOPPED was missed between polls, and the API keeps
            # no record of it (no GET /api/v1/job/{id}). Reported as lost with the last progress; not guessed.
            out.append(_end("job_lost", old))
    elif s in TERMINAL and not _already_ended(prev.get("ended"), s, job):
        out.append(_end(END_EVENT[s], job, late=True))
    return out


# Printers are on the LAN: an http_proxy from the environment must never see the API key or the polls.
NO_PROXY = urllib.request.ProxyHandler({})


class NoRedirect(urllib.request.HTTPRedirectHandler):
    """A printer does not redirect a poll; following one would hand the API key to another host."""

    def redirect_request(self, *args, **kwargs):
        return None  # the 3xx surfaces as an HTTPError


def base_url(host):
    """The URL a printer address is polled at: http:// unless the address names a scheme, no trailing slash."""
    return (host if "://" in host else "http://" + host).rstrip("/")


class Poller:
    """GETs against one printer. credentials: {"api_key": ...} or {"password": ..., "user": "maker"}."""

    def __init__(self, host, credentials, timeout=5.0):
        self.base = base_url(host)
        self.timeout, self.headers = timeout, {"Accept": "application/json"}
        if credentials.get("api_key"):
            self.headers["X-Api-Key"] = credentials["api_key"]
            self.opener = urllib.request.build_opener(NO_PROXY, NoRedirect)
        else:
            mgr = urllib.request.HTTPPasswordMgrWithDefaultRealm()  # the realm differs between firmwares
            mgr.add_password(None, self.base, credentials.get("user") or DEFAULT_USER, credentials["password"])
            self.opener = urllib.request.build_opener(NO_PROXY, NoRedirect, urllib.request.HTTPDigestAuthHandler(mgr))
        self._job = None  # last /api/v1/job reply, reused while its id is the status job id

    def get(self, path):
        """Parsed JSON, or None on 204. Raises AuthError, Unsupported, OSError (offline)."""
        req = urllib.request.Request(self.base + path, headers=self.headers, method="GET")
        try:
            with self.opener.open(req, timeout=self.timeout) as r:
                body = r.read()
                return json.loads(body) if r.status != 204 and body else None
        except http.client.HTTPException as e:  # truncated body, bad status line: a printer mid-reboot
            raise OSError(f"bad HTTP reply for {path}: {e!r}") from None
        except urllib.error.HTTPError as e:
            e.close()
            if e.code in (401, 403):
                raise AuthError(f"PrusaLink refused the credentials ({e.code})") from None
            if e.code == 404 and path == "/api/v1/status":
                raise Unsupported("no /api/v1/status: firmware too old for this driver") from None
            raise OSError(f"HTTP {e.code} for {path}") from None  # 5xx, a rebooting printer: try again later

    def poll(self):
        """(status, job) or raises. /api/v1/job is fetched while the status job id differs from the id of the
        last job reply (a new job, or a 204 / another job's reply last time), else the last reply is reused."""
        status = self.get("/api/v1/status")
        # printer.state is required by the spec: a reply without it says nothing, it is not IDLE.
        printer = status.get("printer") if isinstance(status, dict) else None
        if not isinstance(printer, dict) or not isinstance(printer.get("state"), str) \
                or not isinstance(status.get("job") or {}, dict):
            raise OSError("/api/v1/status sent no valid status object")
        jid = (status.get("job") or {}).get("id")
        if jid is not None and (self._job or {}).get("id") != jid:
            job = self.get("/api/v1/job")
            self._job = job if isinstance(job, dict) else None
        return status, self._job


def listen(host, credentials, on_event, on_state=None, interval=5.0, stop=None, poller=None, sleep=None):
    """Blocking until stop (a threading.Event) is set. on_event(event) per event, on_state(state) per poll.
    Offline polls leave the job open; AuthError, Unsupported and any other PermissionError (the plug-in host
    denying network access) end the loop."""
    poller = poller or Poller(host, credentials)
    sleep = sleep or (stop.wait if stop else time.sleep)  # stop.wait: a stop request ends the wait at once
    state, offline = {}, False
    while not (stop and stop.is_set()):
        try:
            status, job = poller.poll()
            offline = False
        except (PermissionError, Unsupported):  # AuthError, or the host refusing the plug-in network access
            raise
        except (OSError, ValueError) as e:  # URLError, timeout, refused, bad JSON
            if not offline:
                log.warning("PrusaLink %s not reachable: %s", host, e)
            status, job, offline = None, None, True
        try:
            state, evs = step(state, status, job)
        except Exception:  # an unforeseen reply shape: treat the poll as unanswered, keep tracking
            log.exception("PrusaLink %s: could not read a status reply", host)
            state, evs = step(state, None)
        if on_state:
            try:
                on_state(state)
            except Exception:  # a display bug must not stop tracking
                log.exception("on_state failed")
        for ev in evs:
            try:
                on_event(ev)
            except Exception:  # the state is already advanced: keep the rest of the batch
                log.exception("on_event failed for %s", ev.get("type"))
        sleep(interval)
