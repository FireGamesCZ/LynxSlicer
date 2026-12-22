# /// script
# requires-python = ">=3.12"
#
# [tool.orcaslicer.plugin]
# name = "Spools"
# description = "Spool inventory: filaments, spools, remaining grams, manual usage and weighing."
# author = "LynxSlicer"
# version = "0.1.0"
# ///
"""Spools tab. Needs the lynx_core package in the same folder as this file (see README.md).

Everything touching SQLite or the page runs on the UI thread: the page's messages arrive there and each request is
a handful of tiny SQLite statements. The one sqlite3 connection is opened lazily on that same thread. No permissions
are declared, so a Bambu-only user is never asked for any.

Bambu prints are tracked through OrcaSlicer's own events (no MQTT, no access code): slicing result, job sent, printer
state. That needs orca.host.device_status and orca.host.slice_statistics; without them the plug-in is an inventory.

PrusaLink printers are polled by watch.Listeners, one thread per printer. Their events reach the tracker on the UI
thread through orca.host.ui.call_after (LynxSlicer's host; without it PrusaLink printers are not tracked). Network
access and threads are asked for at run time, on the UI thread, only for a PrusaLink printer with an address and a
credential: the host's prompt saves a Yes as a request grant for the printer's host (scheme://host/*: web requests
to every path and port of it, no other connection), so each printer asks once.
"""
import json
import logging
import os
import sys

import orca

from lynx_core import found, inventory, prusalink, spools_page, tracker, ui_api, watch

log = logging.getLogger(__name__)
PRINTER_OPS = ("add_printer", "add_found_printer", "update_printer", "remove_printer")
NO_CALL_AFTER = "Spools: this OrcaSlicer build has no orca.host.ui.call_after; PrusaLink printers are not tracked."
NO_TRACKING = ("Print tracking is off: this OrcaSlicer build does not provide device_status and slice_statistics. "
               "Spools are not deducted automatically; log usage by hand.")


def _name(member):
    # enum members print as "LifecycleEvent.X" or "X" depending on the binding; .name is the stable part
    return getattr(member, "name", str(member)).rsplit(".", 1)[-1]


def _call_after():
    return getattr(getattr(orca.host, "ui", None), "call_after", None)


def _allow_network(host):
    """UI thread: raises the audit event the printer's polls raise, so the host asks now (a modal Yes/No) instead of
    refusing the first poll on the listener's thread. None when allowed, else why not."""
    try:
        sys.audit("urllib.Request", prusalink.base_url(host) + "/api/v1/status", None, {}, "GET")
    except PermissionError:
        return "Network access to the printer was not allowed. Edit and save the printer to be asked again."
    return None


class SpoolsPage(orca.pages.PagesPluginCapabilityBase):
    conn = None
    tracker = None
    listeners = None

    def get_name(self):
        return "Spools"

    def on_load(self):  # the loading thread: no SQLite here; the listeners start on the UI thread
        call_after = _call_after()
        if call_after is None:
            log.info(NO_CALL_AFTER)
            return
        self.listeners = watch.Listeners(self._deliver, allow=_allow_network, changed=self._live_changed)
        call_after(self._sync_printers)

    def on_unload(self):
        if self.listeners is not None:
            self.listeners.stop()  # a poll in flight finishes; its events are dropped, and call_after refuses them

    def _sync_printers(self, retry=()):  # UI thread
        if self.listeners is not None:
            try:
                self.listeners.sync(inventory.list_printers(self._db()), retry)
            except Exception:
                log.exception("Spools: could not start the PrusaLink listeners")

    def _deliver(self, printer_id, event):  # a listener's thread
        _call_after()(lambda: self._prusalink_event(printer_id, event))

    def _live_changed(self, printer_id):  # a listener's thread, or the UI thread (a refusal)
        _call_after()(lambda: self._push_live(printer_id))

    def _push_live(self, printer_id):  # UI thread
        # Read now, not when the change happened: a printer edited or removed meanwhile gets no old state back.
        self.post_message(ui_api.live_push(printer_id, self.listeners.live(printer_id)))

    def _prusalink_event(self, printer_id, event):  # UI thread
        try:
            if self.tracker is None:
                self.tracker = tracker.Tracker(self._db())
            events = self.tracker.prusalink_event(printer_id, event)
            if events:
                self.post_message(ui_api.activity_push(events))
        except Exception:
            log.exception("Spools: could not handle PrusaLink event %s", event.get("type"))

    @staticmethod
    def _found():  # UI thread: the printers the app knows
        return found.read_host(orca.host)

    def _sync_found(self):  # UI thread
        """Adds the app's Bambu printers that are new here, before the tracker looks one up. Never stops the tracking."""
        try:
            added = found.sync(self._db(), found.read_host(orca.host, ("bambu",))["bambu"])
            if added:
                self.post_message(ui_api.printers_push(added))
        except Exception:
            log.exception("Spools: could not take over the app's printers")

    def _current_printer(self):  # UI thread
        try:
            return found.current_printer(self._db(), orca.host)
        except Exception:
            log.exception("Spools: could not tell which printer the slice is for")
            return None

    def get_ui(self):
        return spools_page.PAGE

    def on_message(self, message):
        # The host parses the page's JSON first, so this is normally a dict (a str only if it was not valid JSON).
        request = message
        try:
            if isinstance(message, str):
                request = json.loads(message)
            if isinstance(request, dict) and request.get("op") == "tracking_status":
                reply = {"id": request.get("id"), "ok": True, "result": {
                    "note": None if self._can_track() else NO_TRACKING,
                    "finds_printers": callable(getattr(orca.host, "printers", None))}}
            else:
                live = self.listeners.live if self.listeners is not None else None
                reply = ui_api.handle(self._db(), request, orca.host.device_status if self._can_track() else None,
                                      live, self._found)
                if reply.get("ok") and isinstance(request, dict) and request.get("op") in PRINTER_OPS:
                    # A new, changed or removed PrusaLink printer; an edited one that was refused is asked again.
                    edited = (request.get("args") or {}).get("printer_id") if request["op"] == "update_printer" else None
                    self._sync_printers(retry=(edited,) if edited is not None else ())
        except Exception as error:  # the page must always get an answer
            rid = request.get("id") if isinstance(request, dict) else None
            reply = {"id": rid, "ok": False, "error": f"Spools could not handle the request: {error}"}
        self.post_message(reply)

    def _db(self):
        if self.conn is None:  # storage() only works inside a plug-in callback, so not at import time
            self.conn = inventory.connect(os.path.join(orca.host.plugin.storage(), "spools.sqlite3"))
        return self.conn

    @staticmethod
    def _can_track():
        return all(getattr(orca.host, f, None) for f in ("device_status", "slice_statistics"))

    def on_lifecycle_event(self, event, ctx):
        try:
            self._lifecycle(_name(event), ctx)
        except Exception:  # an event handler must never raise into the host
            log.exception("Spools: could not handle %s", _name(event))

    def _lifecycle(self, event, ctx):
        if event in ("NewProject", "ProjectOpened", "ProjectClosed"):
            if self.tracker is not None:
                self.tracker.clear()  # the old project's plans must not be attached to a print of the new one
            return
        if event == "PrintJobStarted":  # not SendJobStarted: an upload alone is not a print
            # worker thread: memory only, and only if a plate was sliced (so the tracker exists)
            if self.tracker is not None:
                # slot_mapping: JSON {filament id: slot name}, "" when none; older hosts lack the attribute
                mapping = json.loads(getattr(ctx, "slot_mapping", "") or "{}")
                self.tracker.job_sent(ctx.device_id, ctx.name, getattr(ctx, "index", -1), mapping)
            return
        if event == "UploadStarted":  # a print host upload (PrusaLink): worker thread, memory only
            if self.tracker is not None:
                # ctx.name is the temporary file's name; upload_name (LynxSlicer) the file's name on the printer
                self.tracker.upload_sent(getattr(ctx, "upload_name", "") or "")
            return
        if event not in ("SlicingJobComplete", "PrintStateChanged") or not self._can_track():
            return
        if self.tracker is None:
            self.tracker = tracker.Tracker(self._db())
        if event == "SlicingJobComplete":
            if _name(ctx.code) != "Ok":
                return
            self._sync_found()
            plate = max(getattr(ctx, "index", -1), -1)  # below 0: unknown, the host then means "all plates"
            result = None
            try:
                stats = orca.host.slice_statistics(plate)
                if stats:
                    result = self.tracker.sliced(json.loads(stats), plate, orca.host.device_status,
                                                 self._current_printer())
            finally:  # also without a result: the page must not keep showing the slice before
                self.post_message(ui_api.plan_push(result))
            return
        self._sync_found()
        events = self.tracker.state_changed(ctx.name, orca.host.device_status(ctx.name), ctx.msg)
        if events:
            self.post_message(ui_api.activity_push(events))


@orca.plugin
class SpoolsPlugin(orca.base):
    def register_capabilities(self):
        orca.register_capability(SpoolsPage)
