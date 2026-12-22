"""One prusalink.listen thread per PrusaLink printer. No SQLite and no `orca` here.

sync() is called on the UI thread with the printer rows; each listener gets a plain copy of its printer's address
and credentials and its own stop event. allow(host), if given, is asked on the UI thread before a listener starts
(the plug-in asks the host's permission prompt there); it returns None or why the printer may not be polled. A refused
printer is not asked again until it is edited (sync(retry=...)) or the plug-in restarts. stop() may be called from any
thread; after it the object starts nothing. deliver(printer_id, event) is called on the listener's thread: the caller
must hand the event to the UI thread before it touches the tracker. changed(printer_id), if given, is called
(on any thread) after live(printer_id) got a new value from a listener or a refusal. A printer whose address or credentials change
gets a new listener (and a new driver state); a removed one, or one that becomes a Bambu printer, is stopped.
"""
import logging
import threading

from . import prusalink

log = logging.getLogger(__name__)


def _config(p):
    """(host, credentials) of a printer row the driver can poll, else None."""
    if p["driver"] != "prusalink" or p["archived"] or not p["host"] or not (p["password"] or p["api_key"]):
        return None
    return p["host"], (("api_key", p["api_key"]),) if p["api_key"] else (("password", p["password"]),)


class Listeners:
    def __init__(self, deliver, interval=5.0, listen=prusalink.listen, allow=None, changed=None):
        self.deliver, self.interval, self._listen, self._allow = deliver, interval, listen, allow
        self._changed = changed
        self._lock = threading.Lock()  # guards everything below: stop() may run on another thread than sync()
        self._running = {}  # printer id -> (config, stop event)
        self._refused = {}  # printer id -> (config, reason): not started
        self._live = {}  # printer id -> {"online", "state", "percent", "error"}; written by the listener threads
        self._closed = False
        self._starting = set()  # printer ids being asked about or started by a sync() now
        self._rows, self._want = [], {}  # the latest printer rows a sync() was given, and the polled ones among them
        self._late_retry = set()  # retries a sync() nested in a prompt asked for printers being asked about

    def sync(self, printers, retry=()):
        """UI thread. retry: printer ids whose refusal is dropped, so they are asked again (an edited printer). A
        listener that has ended (a refused password, a revoked grant, an error) is started again. allow() may show a
        modal prompt, whose event loop can run a sync nested in this one: the nested one only records the latest
        rows (and retries) for a printer being asked about, and this one acts on them once the prompt is answered."""
        printers = list(printers)
        want = {p["id"]: c for p in printers if (c := _config(p))}
        with self._lock:
            if self._closed:
                return
            self._rows, self._want = printers, want
            self._late_retry.update(pid for pid in retry if pid in self._starting)
            for pid, (cfg, stop, thread) in list(self._running.items()):
                if want.get(pid) != cfg or not thread.is_alive():
                    stop.set()  # the wait in listen() ends at once; a poll in flight finishes, its events dropped
                    del self._running[pid]
                    if want.get(pid) != cfg:
                        self._live.pop(pid, None)  # an ended one keeps showing why until it polls again
            for pid in [pid for pid, (cfg, _) in self._refused.items() if want.get(pid) != cfg or pid in retry]:
                del self._refused[pid]
                self._live.pop(pid, None)
            todo = [(pid, cfg) for pid, cfg in want.items()
                    if pid not in self._running and pid not in self._refused and pid not in self._starting]
            self._starting.update(pid for pid, _ in todo)  # a sync nested in an allow() prompt skips them
        stale = False
        try:
            for pid, cfg in todo:
                stale = not self._start(pid, cfg) or stale
        finally:
            with self._lock:
                self._starting.difference_update(pid for pid, _ in todo)
                late = {pid for pid in self._late_retry if pid not in self._starting}
                self._late_retry -= late
                rows = self._rows
        if (stale or late) and not self._closed:
            self.sync(rows, retry=late)  # what a sync during a prompt asked for

    def _start(self, pid, cfg):
        """False when the printer was removed or changed while it was asked about: then nothing is started."""
        reason = self._allow(cfg[0]) if self._allow else None  # may show a modal prompt: not under the lock
        with self._lock:
            if self._closed:  # stopped while this printer was being asked about
                return True
            if self._want.get(pid) != cfg:
                return False
        stop = threading.Event()
        thread = threading.Thread(target=self._run, args=(pid, cfg, stop), name=f"prusalink-{pid}", daemon=True)
        if reason is None:
            try:
                thread.start()
            except (PermissionError, RuntimeError) as e:  # the plug-in may not start threads
                log.warning("PrusaLink printer %s: no listener thread: %s", pid, e)
                reason = "Status polling is off: the plug-in was not allowed to start a thread."
        with self._lock:
            if self._closed:  # stopped while the thread was starting
                stop.set()
            elif self._want.get(pid) != cfg:  # removed or edited by a sync nested in the thread prompt
                stop.set()
                return False
            elif reason is None:
                self._running[pid] = (cfg, stop, thread)
            else:
                self._refused[pid] = (cfg, reason)
        if reason is not None:
            self._set_live(pid, stop, {"online": False, "state": None, "percent": None, "error": reason})
        return True

    def stop(self):
        """Any thread (the plug-in's unload): every listener ends, and sync() starts none afterwards."""
        with self._lock:
            self._closed = True
            stops = [stop for _, stop, _ in self._running.values()]
            self._running, self._refused, self._live = {}, {}, {}
        for stop in stops:
            stop.set()

    def live(self, printer_id):
        """The last poll of a printer as the page shows it, or None when it is not polled."""
        with self._lock:
            return dict(self._live[printer_id]) if printer_id in self._live else None

    def _set_live(self, pid, stop, value):
        with self._lock:
            if stop.is_set() or self._closed or self._live.get(pid) == value:
                return
            self._live[pid] = value
        if self._changed:
            self._changed(pid)  # not under the lock: it calls into the host

    def _run(self, pid, cfg, stop):
        host, creds = cfg[0], dict(cfg[1])
        remaining = [None, None]  # the open job's time_remaining before this poll, and after it

        def on_state(state):
            job = (state.get("job") or {}) if state.get("open") else {}
            remaining[0], remaining[1] = remaining[1], job.get("time_remaining")
            percent = job.get("percent")
            # Whole percent (rounded down), no remaining time: the page is told of a print at most about 100 times.
            self._set_live(pid, stop, {"online": state.get("online", False), "state": state.get("state"),
                                       "percent": None if percent is None else int(percent), "error": None})

        def on_event(ev):
            if stop.is_set():
                return  # the printer was changed or removed meanwhile
            if ev["type"] == "job_lost":  # how close to done it was: the tracker may ask instead of charging
                ev = {**ev, "time_remaining": remaining[0]}
            self.deliver(pid, ev)

        try:
            self._listen(host, creds, on_event, on_state, interval=self.interval, stop=stop)
        except (prusalink.AuthError, prusalink.Unsupported) as e:  # the user has to fix it; never logs the secret
            log.warning("PrusaLink printer %s: %s", pid, e)
            self._set_live(pid, stop, {"online": True, "state": None, "percent": None, "error": str(e)})
        except PermissionError as e:  # the plug-in's network access to the printer was taken away meanwhile
            log.warning("PrusaLink printer %s: %s", pid, e)
            self._set_live(pid, stop, {"online": False, "state": None, "percent": None,
                                       "error": "Network access to the printer is not allowed."})
        except Exception:
            log.exception("PrusaLink printer %s: listener stopped", pid)
            self._set_live(pid, stop, {"online": False, "state": None, "percent": None,
                                       "error": "Status polling stopped; see the log."})
