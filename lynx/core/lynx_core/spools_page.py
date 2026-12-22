"""The Spools page: one self-contained HTML document. Talks to ui_api through
orca.postMessage / orca.onMessage. Database text is only ever set with textContent."""

PAGE = r"""<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Spools</title>
<style>
  /* Inside OrcaSlicer the host injects --orca-* variables, data-orca-theme and color-scheme; the fallbacks
     (and prefers-color-scheme) only apply when they are absent, e.g. in the dev server. */
  :root { --bg:var(--orca-bg,#f6f6f7); --fg:var(--orca-fg,#1d1d1f); --muted:var(--orca-muted,#6a6a70);
          --line:var(--orca-border,#d5d5da); --accent:var(--orca-accent,#2b6fd6); --accent-fg:var(--orca-accent-fg,#fff);
          --card:color-mix(in srgb, var(--bg), var(--fg) 4%); --ctl:color-mix(in srgb, var(--bg), var(--fg) 55%);
          --bar:#e3e3e8; --ok:#2f9e5b; --warn:#d98a00; --bad:#b42318; --errbg:#fde8e8; }
  :root:not([data-orca-theme]) { color-scheme: light dark; }
  @media (prefers-color-scheme: dark) {
    :root:not([data-orca-theme]) { --bg:#1c1c1f; --fg:#ececef; --muted:#9a9aa3; --line:#3d4043; --accent:#5b9bff;
            --accent-fg:#0b0b0d; --bar:#3a3a40; --ok:#4cc27f; --warn:#f0b13a; --bad:#ff8a8a; --errbg:#4a2323; } }
  :root[data-orca-theme=dark] { --bar:#3a3a40; --ok:#4cc27f; --warn:#f0b13a; --bad:#ff8a8a; --errbg:#4a2323; }
  * { box-sizing: border-box; }
  body { margin:0; padding:16px; background:var(--bg); color:var(--fg); font:14px/1.4 system-ui, sans-serif; }
  h1 { font-size:18px; margin:0 0 12px; } h2 { font-size:14px; margin:0 0 8px; }
  main { max-width: 900px; margin: 0 auto; }
  button, input, select { font:inherit; color:inherit; }
  button { background:var(--card); border:1px solid var(--ctl); border-radius:6px; padding:4px 10px; cursor:pointer; }
  button.primary { background:var(--accent); color:var(--accent-fg); border-color:var(--accent); }
  button:focus-visible, input:focus-visible, select:focus-visible, summary:focus-visible { outline:2px solid var(--accent); outline-offset:2px; }
  input, select { background:var(--bg); border:1px solid var(--ctl); border-radius:6px; padding:4px 8px; }
  label { display:flex; flex-direction:column; gap:2px; font-size:12px; color:var(--muted); }
  [hidden] { display:none !important; }  /* the display of label, form and #error would win otherwise */
  form { display:flex; flex-wrap:wrap; gap:8px; align-items:flex-end; }
  details { background:var(--card); border:1px solid var(--line); border-radius:8px; padding:8px 12px; margin-bottom:8px; }
  summary { cursor:pointer; font-weight:600; }
  details form { margin-top:8px; }
  #error { background:var(--errbg); color:var(--bad); border:1px solid var(--bad); border-radius:6px; padding:8px 12px; margin-bottom:12px; }
  ul { list-style:none; margin:12px 0 0; padding:0; display:grid; gap:8px; }
  li.item { border:1px solid var(--line); border-radius:6px; padding:6px 10px; }
  li.item .head { gap:8px; } .swatch.small { width:16px; height:16px; }
  li.spool { background:var(--card); border:1px solid var(--line); border-radius:8px; padding:10px 12px; }
  .head { display:flex; gap:10px; align-items:center; }
  .swatch { width:28px; height:28px; border-radius:50%; border:1px solid var(--line); flex:none; }
  .title { font-weight:600; } .sub { color:var(--muted); font-size:12px; }
  .grow { flex:1; min-width:0; }
  .amount { text-align:right; white-space:nowrap; font-variant-numeric:tabular-nums; }
  progress { width:100%; height:8px; margin:8px 0; appearance:none; border:0; border-radius:4px; background:var(--bar); }
  progress::-webkit-progress-bar { background:var(--bar); border-radius:4px; }
  progress::-webkit-progress-value { background:var(--ok); border-radius:4px; }
  progress::-moz-progress-bar { background:var(--ok); border-radius:4px; }
  progress.low::-webkit-progress-value { background:var(--warn); } progress.low::-moz-progress-bar { background:var(--warn); }
  progress.empty::-webkit-progress-value { background:var(--bad); } progress.empty::-moz-progress-bar { background:var(--bad); }
  .actions { display:flex; flex-wrap:wrap; gap:6px; }
  .panel { margin-top:8px; padding-top:8px; border-top:1px solid var(--line); }
  table { width:100%; border-collapse:collapse; } td, th { text-align:left; padding:2px 6px 2px 0; font-size:12px; }
  td.num { text-align:right; font-variant-numeric:tabular-nums; }
  #lastslice { border:1px solid var(--line); border-radius:6px; padding:8px 12px; margin-bottom:12px; }
  #lastslice.bad { border-color:var(--warn); }
  .empty-note { color:var(--muted); }
  #activity ul { margin:8px 0; } li.event { border:1px solid var(--line); border-radius:6px; padding:6px 10px; }
  li.event.manual { border-color:var(--warn); } .tag { font-weight:600; } .est { color:var(--warn); }
</style></head>
<body><main>
<h1 tabindex="-1">Spools</h1>
<div id="error" role="alert" hidden></div>
<div id="lastslice" role="status" hidden></div>
<div id="forms"></div>
<details id="filaments"><summary>Filaments</summary><ul id="filament-list" aria-label="Filaments"></ul>
<p id="nofilaments" class="empty-note">No filaments yet.</p></details>
<details id="printers"><summary>Printers</summary>
<p class="sub">Bambu prints are matched to a printer by its serial number (OrcaSlicer's device id); clear the serial to stop tracking it. PrusaLink printers are asked for their status at their address, with the password of user maker or an API key.</p>
<ul id="printer-list" aria-label="Printers"></ul><p id="noprinters" class="empty-note">No printers yet.</p></details>
<details id="activity" open><summary>Activity</summary>
<p id="tracking" class="empty-note" role="status" hidden></p>
<ul id="events" aria-label="Print activity" aria-live="polite"></ul>
<p id="noevents" class="empty-note">No prints tracked yet.</p>
<table id="jobs" aria-label="Recent prints"><thead><tr><th>Print</th><th>Printer</th><th>State</th><th>Started</th><th>Ended</th></tr></thead><tbody></tbody></table>
</details>
<ul id="spools" aria-label="Spools"></ul>
<p id="none" class="empty-note" hidden>No spools yet. Add a filament, then a spool.</p>
</main>
<script>
(function () {
  "use strict";
  var S = { filaments: [], printers: [], spools: [], jobs: [], events: [], open: null, usage: [], focus: null, edit: null };
  var evSeq = 0;
  var pending = {}, nextId = 1;

  function call(op, args, done, fail) {
    var id = nextId++;
    pending[id] = { ok: done || function () {}, fail: fail };
    orca.postMessage({ id: id, op: op, args: args || {} });
  }
  // Python pushes {"push": "plan_check", "result": ...} (ui_api.plan_push), without a request id.
  function showPlanCheck(r) {
    var box = document.getElementById("lastslice"), lines = [], bad = false;
    (r.slots || []).forEach(function (s) {
      var need = s.needed_g.toFixed(1) + " g";
      // A key of digits is a filament id: its printer slot is picked when the print is sent.
      if (/^\d+$/.test(s.slot)) lines.push("Filament " + s.slot + " needs " + need + "; its slot is chosen when you send the print.");
      else if (s.spool_id == null) { bad = true; lines.push("Slot " + (s.label || s.slot) + " needs " + need + " but has no spool assigned."); }
      else if (!s.enough) { bad = true; lines.push("Not enough: spool " + s.spool + " needs " + need + ", only " + s.remaining_g.toFixed(1) + " g left."); }
      else lines.push("Spool " + s.spool + " needs " + need + ", " + s.remaining_g.toFixed(1) + " g left.");
    });
    box.textContent = "Last slice: " + lines.join(" ");
    box.className = bad ? "bad" : ""; box.hidden = false;
  }
  // ui_api.live_push: only that row's text changes, so an open editor, focus and a pending question stay as they are.
  function showLive(m) {
    var p = S.printers.filter(function (x) { return x.id === m.printer_id; })[0];
    if (!p || p.driver !== "prusalink") return;
    p.live = m.live;  // a later render() shows it too
    var sub = document.querySelector('#printer-list [data-printer="' + p.id + '"]');
    if (sub) sub.textContent = printerSub(p);
  }
  orca.onMessage(function (m) {
    if (m && m.push === "plan_check") return showPlanCheck(m.result);
    if (m && m.push === "activity") return addEvents(m.events || []);
    if (m && m.push === "printer_live") return showLive(m);
    var p = m && pending[m.id];
    if (!p) return;
    delete pending[m.id];
    if (m.ok) { showError(""); p.ok(m.result); } else { showError(m.conflict ? "" : m.error); if (p.fail) p.fail(m.error, m); }
  });

  function showError(text) {
    var e = document.getElementById("error");
    e.textContent = text; e.hidden = !text;
  }

  // el("button", {type: "button", onclick: fn}, "label", childNode, ...) -- strings become text nodes.
  function el(tag, props) {
    var node = document.createElement(tag);
    Object.keys(props || {}).forEach(function (k) {
      if (k.slice(0, 2) === "on") node.addEventListener(k.slice(2), props[k]);
      else if (k in node) node[k] = props[k]; else node.setAttribute(k, props[k]);
    });
    for (var i = 2; i < arguments.length; i++) {
      var c = arguments[i];
      if (c != null) node.appendChild(typeof c === "object" ? c : document.createTextNode(String(c)));
    }
    return node;
  }
  // The Replace / Cancel prompt of a button; at most one per button. st (the Move panel's S.open) keeps it across re-renders.
  function clearAsk(btn, st) { if (btn._ask) btn._ask.remove(); btn._ask = null; if (st) st.ask = null; }
  function askReplace(btn, err, held, resend, st, label) {
    clearAsk(btn);
    var ask = el("span", { className: "sub", role: "alert" }, err + " ");
    ask.appendChild(el("button", { type: "button", className: "primary", onclick: function () {
      clearAsk(btn, st); btn.focus(); resend(held); } }, label || "Replace"));
    ask.appendChild(el("button", { type: "button", onclick: function () { clearAsk(btn, st); btn.focus(); } }, "Cancel"));
    btn._ask = ask;
    btn.parentNode.appendChild(ask);
  }
  // Like call() but the button stays disabled until the reply arrives, so a double click cannot repeat the request.
  // A conflict (the slot holds another spool) asks next to the button and resends with replace=<that spool's id> on yes.
  function send(btn, op, args, done, st) {
    if (btn.disabled) return;
    clearAsk(btn, st);
    btn.disabled = true;
    call(op, args, function (r) { btn.disabled = false; clearAsk(btn, st); done(r); }, function (err, m) {
      btn.disabled = false;
      if (!(m && m.conflict)) return;
      function resend(held) { var a = {}; a[m.arg || "replace"] = held; send(btn, op, Object.assign({}, args, a), done, st); }
      if (btn.isConnected) { if (st) st.ask = { err: err, held: m.held_id, args: args, arg: m.arg, action: m.action }; askReplace(btn, err, m.held_id, resend, st, m.action); }
      else if (st && (S.open === st || S.edit === st)) { st.ask = { err: err, held: m.held_id, args: args, arg: m.arg, action: m.action }; render(); }  // the panel was rebuilt meanwhile
      else showError(err);
    });
  }
  function field(label, input) { return el("label", {}, label, input); }
  function num(v) { v = v.trim(); if (v === "") return null; var n = Number(v); return isNaN(n) ? v : n; }
  function str(v) { v = v.trim(); return v === "" ? null : v; }
  function g(n) { return (Math.round(n * 10) / 10).toLocaleString() + " g"; }

  function refresh() {
    call("list_filaments", {}, function (f) { S.filaments = f;
      call("list_printers", {}, function (p) { S.printers = p;
        call("list_spools", {}, function (s) { S.spools = s;
          call("list_jobs", {}, function (j) { S.jobs = j;
            if (S.open && S.open.kind === "history")
              call("list_usage", { spool_id: S.open.id }, function (u) { S.usage = u; render(); });
            else render();
          }); }); }); });
  }

  var LABEL = { job_started: "Started", job_finished: "Finished", job_failed: "Failed", job_cancelled: "Cancelled", job_lost: "Ended unseen", unknown_printer: "Not tracked" };
  function spoolName(id) {
    var s = S.spools.filter(function (x) { return x.id === id; })[0];
    return s ? [s.vendor, s.material, s.name].filter(Boolean).join(" ") : "spool #" + id;
  }
  function addEvents(evs) {
    evs.forEach(function (e) { e.seq = ++evSeq; S.events.unshift(e); });
    S.events.length = Math.min(S.events.length, 30);
    refresh(); // spool amounts changed
  }
  function openUse(id) {
    S.open = { id: id, kind: "use" }; S.focus = { key: key(id, "use"), panel: true }; refresh();
  }
  function renderActivity() {
    var list = document.getElementById("events"), had = document.activeElement && document.activeElement.getAttribute("data-ek");
    list.textContent = "";
    document.getElementById("noevents").hidden = S.events.length > 0;
    S.events.forEach(function (e) {
      var lines = [];
      (e.deducted || []).forEach(function (d) {
        var est = d.source === "estimate";
        lines.push(el("div", {}, g(d.grams) + " from " + spoolName(d.spool_id) + " ",
          el("span", { className: est ? "est" : "sub" }, est ? "(estimate)" : "(" + d.source + ")"), " ",
          el("button", { type: "button", "data-ek": e.seq + "-" + d.spool_id, onclick: function () { openUse(d.spool_id); } }, "Correct usage")));
      });
      if (e.note) lines.push(el("div", { className: "sub" }, e.note));
      if (e.manual || (e.unassigned || []).length) {
        var loaded = S.spools.filter(function (s) { return s.printer_id === e.printer_id; });
        var row = el("div", {}, "Needs your input: ");
        loaded.forEach(function (s) {
          row.appendChild(el("button", { type: "button", "data-ek": e.seq + "-u" + s.id, onclick: function () { openUse(s.id); } },
            "Log usage for " + spoolName(s.id)));
          row.appendChild(document.createTextNode(" "));
        });
        if (!loaded.length) row.appendChild(document.createTextNode("assign a spool to this printer, then log the usage."));
        lines.push(row);
      }
      list.appendChild(el("li", { className: "event" + (e.manual ? " manual" : "") },
        el("span", { className: "tag" }, LABEL[e.event] || e.event), " ", (e.job || "") + " on " + (e.printer || ""), ...lines));
    });
    var back = had && list.querySelector('[data-ek="' + had + '"]');
    if (back) back.focus();
    var tb = document.querySelector("#jobs tbody");
    tb.textContent = "";
    S.jobs.forEach(function (j) {
      function t(v) { return (v || "").replace("T", " ").slice(0, 16); }
      tb.appendChild(el("tr", {}, el("td", {}, j.name || ""), el("td", {}, j.printer), el("td", {}, j.state),
        el("td", {}, t(j.started_at)), el("td", {}, t(j.ended_at))));
    });
    document.getElementById("jobs").hidden = S.jobs.length === 0;
  }
  function key(id, kind) { return "s" + id + "-" + kind; }
  // Run an op from a panel button, close the panel, return focus to the control that opened it.
  function act(btn, op, args, st) {
    var k = key(S.open.id, S.open.kind);
    send(btn, op, args, function () { S.open = null; S.focus = { key: k }; refresh(); }, st);
  }
  function toggle(id, kind) {
    var opening = !(S.open && S.open.id === id && S.open.kind === kind);
    S.open = opening ? { id: id, kind: kind } : null;
    S.focus = { key: key(id, kind), panel: opening };
    refresh();
  }

  function option(value, text) { return el("option", { value: value }, text); }
  function fillPrinters(sel) {
    var v = sel.value;
    sel.textContent = "";
    sel.appendChild(option("", "Not loaded"));
    S.printers.forEach(function (p) { sel.appendChild(option(p.id, p.name)); });
    sel.value = v;
    if (sel.selectedIndex < 0) sel.selectedIndex = 0;  // the chosen printer was removed: back to "Not loaded"
  }
  function printerSelect() { var sel = el("select"); fillPrinters(sel); return sel; }
  // Slot choices come from the printer (printer_slots), named as on its screen; the hint says where the slot is.
  function slotPicker(prSel, initial) {
    var sel = el("select"), hint = el("span", { className: "sub" }), asked = null, token = 0, first = true, done = true,
        chosen = initial || "";  // the user's slot choice; survives a re-read of the same printer
    function showHint() { var o = sel.options[sel.selectedIndex]; hint.textContent = o ? o.title : ""; }
    function notLoaded() { return el("option", { value: "" }, "Not loaded"); }  // first and default: nothing is evicted
    function load(force) {
      var same = asked === prSel.value;
      if (same && force !== true) return;  // a refill of the printer list keeps the loaded slots; a refresh (force) re-reads them
      asked = prSel.value;
      var mine = ++token;
      if (!same) {  // a newly chosen printer: only the first load starts on the spool's own slot
        chosen = first ? chosen : "";
        sel.textContent = ""; hint.textContent = "";
        sel.disabled = true;
        done = prSel.value === "";
        if (!done) sel.appendChild(notLoaded());
      }
      first = false;
      if (prSel.value === "") return;
      call("printer_slots", { printer_id: Number(prSel.value) }, function (r) {
        if (mine !== token) return;  // the printer was changed while this reply was on its way
        var focused = document.activeElement === sel;
        done = true;
        sel.textContent = "";
        sel.appendChild(notLoaded());
        r.slots.forEach(function (x) {
          sel.appendChild(el("option", { value: x.slot, title: x.hint }, x.label + (x.spool_id != null ? " (has a spool)" : "")));
        });
        sel.value = chosen;
        if (sel.selectedIndex < 0) sel.selectedIndex = 0;  // the slot is gone
        chosen = sel.value;
        sel.disabled = false;
        if (focused) sel.focus();
        showHint();
        if (!r.connected && !r.fixed) hint.textContent = "Printer not connected: showing the external spool and one AMS. " + hint.textContent;
      }, function (err) {
        if (mine !== token) return;
        var kept = done && same;  // a failed re-read after a completed load keeps the old options
        done = true;
        sel.disabled = false;
        if (kept) return;
        if (!sel.options.length) sel.appendChild(notLoaded());
        asked = null;  // only "Not loaded" is on offer, so a submit saves the spool as not loaded (the hint says so)
        hint.textContent = "Could not load the slots: " + (err || "unknown error") + "; the spool will be saved as not loaded.";
      });
    }
    prSel.addEventListener("change", function () { load(); });
    sel.addEventListener("change", function () { chosen = sel.value; showHint(); });
    load();
    // ready(): false only while the slots of a newly chosen printer are loading, so a submit must wait.
    return { sel: sel, hint: hint, load: load, ready: function () { return done; } };
  }
  // The printer and slot to send: the slot is meaningless without a printer, and a printer without a slot means not loaded.
  function place(pr, p) {
    var on = pr.value !== "" && p.sel.value !== "";
    return { printer_id: on ? Number(pr.value) : null, slot: on ? p.sel.value : null };
  }
  function slotField(p) { return el("label", {}, "Slot", p.sel, p.hint); }

  // The three "add" forms are built once and only their selects are refilled, so typed text and focus survive re-renders.
  var F = {};
  function buildForms() {
    var box = document.getElementById("forms");
    var fMat = el("input", { required: true, placeholder: "PLA" }), fVen = el("input"), fName = el("input"),
        fCol = el("input", { type: "color", value: "#888888" }), fUseCol = el("input", { type: "checkbox" }),
        fTare = el("input", { type: "number", min: "0", step: "any", placeholder: "e.g. 200" });
    fCol.addEventListener("input", function () { fUseCol.checked = true; }); // picking a colour is an explicit act
    var addFil = el("button", { type: "submit", className: "primary" }, "Add filament");
    box.appendChild(el("details", {}, el("summary", {}, "Add filament"),
      el("form", { onsubmit: function (e) {
        e.preventDefault();
        var form = e.target;
        send(addFil, "add_filament", { material: str(fMat.value), vendor: str(fVen.value), name: str(fName.value),
          color_hex: fUseCol.checked ? fCol.value : null, spool_tare_g: num(fTare.value) },
          function () { form.reset(); refresh(); });
      } },
        field("Material", fMat), field("Vendor", fVen), field("Name", fName), field("Colour", fCol),
        field("Use this colour (otherwise none)", fUseCol), field("Empty spool weight (g)", fTare), addFil)));

    var sFil = el("select", { required: true }), sG = el("input", { type: "number", min: "0", step: "any", required: true, value: "1000" }),
        sPr = printerSelect(), sSlot = slotPicker(sPr);
    var addSpool = el("button", { type: "submit", className: "primary" }, "Add spool");
    var spoolForm = el("form", { onsubmit: function (e) {
        e.preventDefault();
        if (!sSlot.ready()) return;
        var form = e.target;
        send(addSpool, "add_spool", Object.assign({ filament_id: Number(sFil.value), initial_g: num(sG.value) }, place(sPr, sSlot)),
          function () { form.reset(); sSlot.load(); refresh(); });
      }, onreset: function () { clearAsk(addSpool); },
        onchange: function () { clearAsk(addSpool); }, oninput: function () { clearAsk(addSpool); } },
        field("Filament", sFil), field("Filament on spool (g)", sG), field("Printer", sPr), slotField(sSlot), addSpool);
    var spoolNote = el("p", { className: "empty-note" }, "Add a filament first.");
    box.appendChild(el("details", {}, el("summary", {}, "Add spool"), spoolNote, spoolForm));

    var pName = el("input", { required: true }), pSer = el("input"), pDrv = kindSelect(),
        pHost = el("input", { placeholder: "IP address or host name" }), pAuth = authSelect(), pKey = el("input", { type: "password", autocomplete: "off" });
    var addPrinter = el("button", { type: "submit", className: "primary" }, "Add printer");
    var pFields = { ser: field("Serial (optional)", pSer), host: field("Address", pHost), auth: field("Sign in with", pAuth), key: field("Password or API key", pKey) };
    showKind(pDrv, pFields);
    box.appendChild(el("details", {}, el("summary", {}, "Add printer"),
      el("form", { onsubmit: function (e) {
        e.preventDefault();
        var form = e.target, prusa = pDrv.value === "prusalink", a = { name: str(pName.value), driver: pDrv.value };
        if (prusa) { a.host = str(pHost.value); a[pAuth.value] = pKey.value || null; } else a.serial = str(pSer.value);
        send(addPrinter, "add_printer", a, function () { form.reset(); pDrv.dispatchEvent(new Event("change")); refresh(); });
      } }, field("Name", pName), field("Kind", pDrv), pFields.ser, pFields.host, pFields.auth, pFields.key, addPrinter)));
    F = { sFil: sFil, sPr: sPr, sSlot: sSlot, addSpool: addSpool, spoolForm: spoolForm, spoolNote: spoolNote };
  }

  function updateForms() {
    var v = F.sFil.value;
    F.sFil.textContent = "";
    S.filaments.forEach(function (f) {
      F.sFil.appendChild(option(f.id, [f.vendor, f.material, f.name].filter(Boolean).join(" ")));
    });
    F.sFil.value = v;
    if (F.sFil.selectedIndex < 0 && S.filaments.length) F.sFil.selectedIndex = 0;
    var pr0 = F.sPr.value;
    fillPrinters(F.sPr);
    if (F.sPr.value !== pr0) clearAsk(F.addSpool);  // the printer it was asked for is gone
    F.sSlot.load(true);  // slot assignments may have changed elsewhere on the page
    F.spoolForm.hidden = S.filaments.length === 0;
    F.spoolNote.hidden = S.filaments.length > 0;
  }

  function panel(s) {
    var o = S.open;
    if (!o || o.id !== s.id) return null;
    var input, form;
    function numInput() { return el("input", { type: "number", min: "0", step: "any", required: true }); }
    if (o.kind === "weigh") {
      input = numInput();
      var wb = el("button", { type: "submit", className: "primary" }, "Save weight");
      form = el("form", { onsubmit: function (e) { e.preventDefault(); act(wb, "weigh_spool", { spool_id: s.id, gross_g: num(input.value) }); } },
        field("Gross weight, spool included (g)", input), wb);
      if (s.tare_g == null) form.appendChild(el("span", { className: "sub" }, "This filament has no empty spool weight, so weighing will be refused."));
    } else if (o.kind === "use") {
      input = numInput();
      var note = el("input");
      var ub = el("button", { type: "submit", className: "primary" }, "Log usage");
      form = el("form", { onsubmit: function (e) { e.preventDefault(); act(ub, "log_manual_usage", { spool_id: s.id, grams: num(input.value), note: str(note.value) }); } },
        field("Used (g)", input), field("Note", note), ub);
    } else if (o.kind === "move") {
      // the draft printer and slot live in S.open, so a refresh that rebuilds the panel keeps them
      var pr = printerSelect();
      if (o.pr === undefined) { o.pr = s.printer_id == null ? "" : String(s.printer_id); o.slot = s.slot || ""; }
      pr.value = o.pr;
      if (pr.selectedIndex < 0) { pr.selectedIndex = 0; o.pr = ""; o.slot = ""; o.ask = null; }  // that printer was removed
      var slot = slotPicker(pr, o.slot);
      pr.addEventListener("change", function () { o.pr = pr.value; o.slot = ""; clearAsk(mb, o); });
      slot.sel.addEventListener("change", function () { o.slot = slot.sel.value; clearAsk(mb, o); });
      var mb = el("button", { type: "submit", className: "primary" }, "Assign");
      form = el("form", { onsubmit: function (e) {
        e.preventDefault();
        if (!slot.ready()) return;
        act(mb, "assign_spool", Object.assign({ spool_id: s.id }, place(pr, slot)), o);
      } }, field("Printer", pr), slotField(slot), mb);
      if (o.ask) {  // a conflict is pending: show its prompt again on the rebuilt form
        var q = o.ask;
        setTimeout(function () { if (mb.isConnected && S.open === o && o.ask === q) askReplace(mb, q.err, q.held,
          function (h) { act(mb, "assign_spool", Object.assign({}, q.args, { replace: h }), o); }, o); }, 0);
      }
    } else if (o.kind === "archive") {
      form = el("div", {}, "Archive this spool? It leaves the list and frees its slot; its usage history is kept. ",
        el("button", { type: "button", className: "primary", onclick: function (e) { act(e.currentTarget, "archive_spool", { spool_id: s.id }); } }, "Archive"));
    } else {
      var tbody = el("tbody");
      S.usage.forEach(function (u) {
        tbody.appendChild(el("tr", {}, el("td", {}, (u.created_at || "").replace("T", " ").slice(0, 16)),
          el("td", {}, u.source), el("td", { className: "num" }, g(u.grams)), el("td", {}, u.note || ""),
          el("td", {}, el("button", { type: "button", "aria-label": "Undo usage of " + g(u.grams),
            onclick: function (e) { act2(e.currentTarget, "undo_usage", { usage_id: u.id }); } }, "Undo"))));
      });
      form = S.usage.length ? el("table", {}, el("thead", {}, el("tr", {}, el("th", {}, "When"), el("th", {}, "Source"),
        el("th", { className: "num" }, "Grams"), el("th", {}, "Note"), el("th"))), tbody)
        : el("p", { className: "empty-note" }, "No usage recorded.");
    }
    return el("div", { className: "panel" }, form);
  }
  // Like act() but keeps the history panel open.
  function act2(btn, op, args) {
    send(btn, op, args, function () { S.focus = { key: key(S.open.id, "history") }; refresh(); });
  }

  // Filament and printer rows: Edit opens a form in the row, Delete asks first. S.edit = {kind, id, mode}.
  function ekey(kind, id, mode) { return kind + id + "-" + mode; }
  function editBtn(kind, id, mode, label) {
    var open = !!S.edit && S.edit.kind === kind && S.edit.id === id && S.edit.mode === mode;
    return el("button", { type: "button", "aria-expanded": String(open), "data-key": ekey(kind, id, mode), onclick: function () {
      S.edit = open ? null : { kind: kind, id: id, mode: mode };
      S.focus = { key: ekey(kind, id, mode), panel: !open, list: kind };
      render();
    } }, label);
  }
  function editDone(btn, op, args) {
    var e = S.edit;
    if (!e) return;  // a second click or Enter after a successful save, before the re-render
    var k = ekey(e.kind, e.id, e.mode), list = e.kind;
    send(btn, op, args, function () { if (S.edit === e) { S.edit = null; S.focus = { key: k, list: list }; } refresh(); }, e);  // a reply for a closed editor must not close the one open now
  }
  // Keep an Edit-form field's value in S.edit.d so a re-render that rebuilds the form restores them.
  function draft(name, input) {
    var d = S.edit.d || (S.edit.d = {}), e = S.edit, prop = input.type === "checkbox" ? "checked" : "value";
    if (name in d) input[prop] = d[name];
    function save() { d[name] = input[prop]; }
    input.addEventListener("input", save); input.addEventListener("change", save);
    input.setAttribute("data-draft", name);
    if (e.f === name) setTimeout(function () { if (input.isConnected && S.edit === e && document.activeElement === document.body) input.focus(); }, 0);
    return input;
  }
  function filamentName(f) { return [f.vendor, f.material, f.name].filter(Boolean).join(" "); }
  function filamentEditor(f) {
    var mat = draft("material", el("input", { required: true, value: f.material || "" })), ven = draft("vendor", el("input", { value: f.vendor || "" })),
        name = draft("name", el("input", { value: f.name || "" })), col = el("input", { type: "color", value: f.color_hex || "#888888" }),
        useCol = el("input", { type: "checkbox", checked: !!f.color_hex });
    function n(k, v) { return draft(k, el("input", { type: "number", min: "0", step: "any", value: v == null ? "" : v })); }
    var tare = n("tare", f.spool_tare_g), dens = n("dens", f.density_g_cm3), price = n("price", f.price_per_kg), dia = n("dia", f.diameter_mm);
    dia.required = true;
    draft("color", col); draft("useCol", useCol);
    var d = S.edit.d;  // not S.edit at event time: a saved editor is already closed
    col.addEventListener("input", function () { useCol.checked = true; d.useCol = true; });
    var b = el("button", { type: "submit", className: "primary" }, "Save");
    return el("form", { onsubmit: function (e) {
      e.preventDefault();
      // Every field shown is sent; an empty one clears the value (update_filament takes null as "clear").
      editDone(b, "update_filament", { filament_id: f.id, material: str(mat.value), vendor: str(ven.value), name: str(name.value),
        color_hex: useCol.checked ? col.value : null, spool_tare_g: num(tare.value), density_g_cm3: num(dens.value),
        price_per_kg: num(price.value), diameter_mm: num(dia.value) });
    } }, field("Material", mat), field("Vendor", ven), field("Name", name), field("Colour", col),
      field("Use this colour (otherwise none)", useCol), field("Empty spool weight (g)", tare), field("Density (g/cm³)", dens),
      field("Price per kg", price), field("Diameter (mm)", dia), b);
  }
  // Printer kind and PrusaLink sign-in. The password or API key is write-only: the page only learns which one is set.
  function kindSelect() { return el("select", {}, option("bambu", "Bambu"), option("prusalink", "PrusaLink")); }
  function authSelect() { return el("select", {}, option("password", "Password (user maker)"), option("api_key", "API key")); }
  function showKind(kind, f) {
    function upd() { var prusa = kind.value === "prusalink"; f.ser.hidden = prusa; f.auth.hidden = f.key.hidden = !prusa; if (f.host) f.host.hidden = !prusa; }
    kind.addEventListener("change", upd); upd();
  }
  var AUTH = { password: "password set", api_key: "API key set" };
  var HELD = { PAUSED: "paused", ATTENTION: "paused", ERROR: "error" };  // an open job that is not moving
  function printerSub(p) {
    if (p.driver === "bambu") return "Bambu" + (p.serial ? ", serial " + p.serial : ", not tracked");
    var parts = ["PrusaLink", p.host || "no address", AUTH[p.auth] || "no password or API key"], l = p.live;
    if (!p.host || !p.auth) parts.push("not tracked");
    else if (l && l.error) parts.push(l.error);
    else if (l) parts.push(!l.online ? "offline" : l.percent != null ? (HELD[l.state] || "printing") + ", " + l.percent + " %" : "online, " + String(l.state || "").toLowerCase());
    return parts.join(", ");
  }
  function printerEditor(p) {
    var name = draft("name", el("input", { required: true, value: p.name || "" })),
        kind = draft("kind", kindSelect()),
        ser = draft("serial", el("input", { value: p.serial || "", placeholder: "serial number" })),
        host = draft("host", el("input", { value: p.host || "", placeholder: "IP address or host name" })),
        auth = authSelect(), key = el("input", { type: "password", autocomplete: "off" });
    if (!("kind" in S.edit.d)) kind.value = p.driver;
    if (p.auth) auth.value = p.auth;
    draft("auth", auth); draft("key", key);
    function hint() { key.placeholder = auth.value === p.auth ? "set; leave empty to keep it" : "not set"; }
    auth.addEventListener("change", hint); hint();
    var f = { ser: field("Serial", ser), auth: field("Sign in with", auth), key: field("Password or API key", key) };
    showKind(kind, f);
    var b = el("button", { type: "submit", className: "primary" }, "Save");
    return el("form", { onsubmit: function (e) {
      e.preventDefault();
      // update_printer: an empty text clears that field; an empty password or API key keeps the stored one.
      var a = { printer_id: p.id, name: name.value.trim(), driver: kind.value, host: host.value.trim() };
      if (kind.value === "prusalink") { if (key.value) a[auth.value] = key.value; } else a.serial = ser.value.trim();
      editDone(b, "update_printer", a);
    } }, field("Name", name), field("Kind", kind), f.ser, field("Address", host), f.auth, f.key, b);
  }
  function confirmDelete(kind, id, what, note) {
    var op = kind === "filament" ? "delete_filament" : "remove_printer", args = {};
    args[kind + "_id"] = id;
    var db = el("button", { type: "button", className: "primary", onclick: function (e) { editDone(e.currentTarget, op, args); } }, "Delete"),
        o = S.edit, q = o.ask;
    if (q) {  // a conflict is pending: show its prompt again on the rebuilt confirmation
      setTimeout(function () { if (db.isConnected && S.edit === o && o.ask === q) askReplace(db, q.err, q.held,
        function (h) { var a = {}; a[q.arg || "replace"] = h; editDone(db, op, Object.assign({}, q.args, a)); }, o, q.action); }, 0);
    }
    return el("div", {}, "Delete " + what + "? " + note + " ", db);
  }
  function renderManage() {
    var fl = document.getElementById("filament-list"), pl = document.getElementById("printer-list");
    fl.textContent = ""; pl.textContent = "";
    document.getElementById("nofilaments").hidden = S.filaments.length > 0;
    document.getElementById("noprinters").hidden = S.printers.length > 0;
    S.filaments.forEach(function (f) {
      var sw = el("span", { className: "swatch small", "aria-hidden": "true" });
      if (f.color_hex) sw.style.background = f.color_hex;
      var e = S.edit && S.edit.kind === "filament" && S.edit.id === f.id ? S.edit.mode : null;
      fl.appendChild(el("li", { className: "item" },
        el("div", { className: "head" }, sw, el("div", { className: "grow" }, filamentName(f)),
          el("div", { className: "actions" }, editBtn("filament", f.id, "edit", "Edit"), editBtn("filament", f.id, "delete", "Delete"))),
        e === "edit" ? el("div", { className: "panel" }, filamentEditor(f)) : null,
        e === "delete" ? el("div", { className: "panel" }, confirmDelete("filament", f.id, filamentName(f),
          "Only a filament without spools can be deleted; its calibration values go with it.")) : null));
    });
    S.printers.forEach(function (p) {
      var e = S.edit && S.edit.kind === "printer" && S.edit.id === p.id ? S.edit.mode : null;
      pl.appendChild(el("li", { className: "item" },
        el("div", { className: "head" }, el("div", { className: "grow" }, p.name,
          el("div", { className: "sub", "data-printer": p.id }, printerSub(p))),
          el("div", { className: "actions" }, editBtn("printer", p.id, "edit", "Edit"), editBtn("printer", p.id, "delete", "Delete"))),
        e === "edit" ? el("div", { className: "panel" }, printerEditor(p)) : null,
        e === "delete" ? el("div", { className: "panel" }, confirmDelete("printer", p.id, p.name,
          "Its spools become not loaded; its print history is kept.")) : null));
    });
  }

  function render() {
    var a = document.activeElement;
    if (S.edit) S.edit.f = a && a.getAttribute && a.getAttribute("data-draft") || null;  // only focus that was in the editor is restored
    updateForms();
    renderManage();
    renderActivity();
    var list = document.getElementById("spools");
    list.textContent = "";
    document.getElementById("none").hidden = S.spools.length > 0;
    S.spools.forEach(function (s) {
      var title = [s.vendor, s.material, s.name].filter(Boolean).join(" ");
      var swatch = el("span", { className: "swatch", "aria-hidden": "true" });
      if (s.color_hex) swatch.style.background = s.color_hex;
      var bar = el("progress", { max: 100, value: Math.max(0, Math.min(100, s.percent)),
        className: s.remaining_g <= 0 ? "empty" : s.percent < 15 ? "low" : "" });
      bar.setAttribute("aria-label", "Remaining " + s.percent + " percent");
      function btn(kind, label) {
        return el("button", { type: "button", "aria-expanded": String(!!S.open && S.open.id === s.id && S.open.kind === kind),
          "data-key": key(s.id, kind), onclick: function () { toggle(s.id, kind); } }, label);
      }
      list.appendChild(el("li", { className: "spool" },
        el("div", { className: "head" }, swatch,
          el("div", { className: "grow" }, el("div", { className: "title" }, title), el("div", { className: "sub" }, s.location)),
          el("div", { className: "amount" }, el("div", { className: "title" }, g(s.remaining_g)),
            el("div", { className: "sub" }, s.percent + "% of " + g(s.initial_g)))),
        bar,
        el("div", { className: "actions" }, btn("weigh", "Weigh"), btn("use", "Manual usage"), btn("move", "Move"),
          btn("history", "History"), btn("archive", "Archive")),
        panel(s)));
    });
    // Every action rebuilds the list: put keyboard focus back (first field of a freshly opened panel, else the trigger).
    var f = S.focus; S.focus = null;
    if (f) {
      var where = f.list ? document.getElementById(f.list + "-list") : list;
      var t = (f.panel && where.querySelector(".panel input, .panel select, .panel button")) ||
              where.querySelector('[data-key="' + f.key + '"]') || document.querySelector("h1");
      t.focus();
    }
  }

  buildForms();
  call("tracking_status", {}, function (r) {
    var t = document.getElementById("tracking"); t.textContent = r.note || ""; t.hidden = !r.note;
  });
  refresh();
})();
</script></body></html>
"""
