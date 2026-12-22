"""The Spools page: one self-contained HTML document. Talks to ui_api through
orca.postMessage / orca.onMessage. Database text is only ever set with textContent.

How it renders: render() may run at any moment (a push, a search), so it never touches what the user is working in. A
card's face is rebuilt only when its data changed; an open panel is built once and stays the same DOM node until it is
closed, which keeps its drafts, focus and open question. See card(), openPanel() and render()."""

PAGE = r"""<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Spools</title>
<style>
  /* Inside OrcaSlicer the host injects --orca-* variables, data-orca-theme and color-scheme; the fallbacks
     (and prefers-color-scheme) only apply when they are absent, e.g. in the dev server. The host also styles bare
     elements (button, input, td, ...), possibly after this sheet, so rules for elements start with "body". */
  :root { --bg:var(--orca-bg,#fff); --fg:var(--orca-fg,#1d1d1f); --accent:var(--orca-accent,#2b6fd6);
          --muted:color-mix(in srgb, var(--orca-muted,#6a6a70), var(--fg) 30%); --line:var(--orca-border,#d5d5da);
          --btn:color-mix(in srgb, var(--accent), #000 22%); --btn-fg:var(--orca-accent-fg,#fff);
          --mark:color-mix(in srgb, var(--accent), var(--fg) 45%);  /* focus ring, active tab: 3:1 in both themes */
          --card:color-mix(in srgb, var(--bg), var(--fg) 4%); --ctl:color-mix(in srgb, var(--bg), var(--fg) 55%);
          --bar:#dcdce2; --ok:#2f9e5b; --low:#d98a00; --out:#c4372b; --warn:#7d4a00; --bad:#a32015; --errbg:#fdeaea; --warnbg:#fff4dd; }
  :root:not([data-orca-theme]) { color-scheme: light dark; }
  @media (prefers-color-scheme: dark) {
    :root:not([data-orca-theme]) { --bg:#1c1c1f; --fg:#ececef; --line:#3d4043; --muted:#b3b3bb; --bar:#3f3f46; --ok:#4cc27f;
            --low:#f0b13a; --out:#ff8a8a; --warn:#f5c264; --bad:#ffa3a3; --errbg:#4a2323; --warnbg:#3d3118; } }
  :root[data-orca-theme=dark] { --bar:#45484c; --ok:#4cc27f; --low:#f0b13a; --out:#ff8a8a; --warn:#f5c264; --bad:#ffa3a3;
            --errbg:#4a2323; --warnbg:#3d3118; }
  * { box-sizing:border-box; }
  [hidden] { display:none !important; }  /* the display of field, form and .menu would win otherwise */
  html body { margin:0; padding:20px 20px 88px; background:var(--bg); color:var(--fg); font-size:14px; line-height:1.4;
              font-family:var(--orca-font, system-ui, sans-serif); overflow-wrap:anywhere; }
  main { max-width:1240px; margin:0 auto; }
  body h1 { font-size:22px; margin:0; } body h2 { font-size:15px; margin:0; } body h3 { font-size:14px; margin:0; }
  body p { margin:0; } body ul { list-style:none; margin:0; padding:0; }
  body button, body input, body select { font:inherit; color:var(--fg); border:1px solid var(--ctl); border-radius:6px; min-height:32px; }
  body button { background:var(--card); padding:4px 12px; cursor:pointer; }
  body button:hover:not(:disabled) { filter:none; background:color-mix(in srgb, var(--bg), var(--fg) 12%); }
  body button:disabled { opacity:.55; cursor:default; }
  body button.primary { background:var(--btn); color:var(--btn-fg); border-color:var(--btn); font-weight:600; }
  body button.primary:hover:not(:disabled) { background:color-mix(in srgb, var(--btn), #000 15%); }
  body input, body select { background:var(--bg); padding:4px 8px; width:100%; min-width:0; }
  body input[aria-invalid=true] { border-color:var(--bad); }
  body input::placeholder { color:var(--muted); opacity:1; }
  body :focus-visible, body input:focus-visible, body select:focus-visible { outline:2px solid var(--mark); outline-offset:2px; }
  body h1:focus, .toast:focus { outline:none; }
  body summary { cursor:pointer; padding:4px 0; font-weight:600; }
  .vh { position:absolute; width:1px; height:1px; overflow:hidden; clip-path:inset(50%); white-space:nowrap; }
  .sub { color:var(--muted); font-size:12.5px; } .strong { font-weight:600; } .grow { flex:1; min-width:0; }
  .row { display:flex; flex-wrap:wrap; gap:8px; align-items:center; }
  .top { display:flex; gap:16px; align-items:center; margin-bottom:12px; }

  .tabs { display:flex; gap:4px; border-bottom:1px solid var(--line); margin-bottom:16px; }
  body .tabs button { border:0; border-bottom:3px solid transparent; border-radius:6px 6px 0 0; background:none; padding:8px 14px; color:var(--muted); }
  body .tabs button[aria-selected=true] { border-bottom-color:var(--mark); color:var(--fg); font-weight:600; }
  body .tabs button:focus-visible { outline-offset:-2px; }
  .badge { display:inline-block; min-width:20px; padding:0 6px; margin-left:6px; border-radius:10px; background:var(--warn); color:var(--bg); font-size:12px; font-weight:600; text-align:center; }

  .box { background:var(--card); border:1px solid var(--line); border-radius:8px; padding:12px 14px; margin-bottom:12px; }
    .box.row { justify-content:space-between; }
  .error { background:var(--errbg); color:var(--bad); border:1px solid var(--bad); border-radius:6px; padding:8px 12px; margin-top:10px; }
  .ask { background:var(--warnbg); border:1px solid var(--low); border-radius:6px; padding:8px 12px; margin-top:10px; }
  .ask .row { margin-top:8px; }
  #error { margin:0 0 12px; }
  .start { text-align:center; padding:36px 20px; } .start p { max-width:460px; margin:6px auto 16px; } .start .row { justify-content:center; }

  .tools { display:flex; gap:10px; align-items:end; margin-bottom:14px; } .tools .field:first-child { flex:1; }
  .tools .field:last-child { width:190px; }
  #groups { display:grid; grid-template-columns:repeat(auto-fill, minmax(min(100%, 272px), 1fr)); gap:22px 12px; margin-bottom:22px; }
  .group.wide { grid-column:1 / -1; }  /* printers with one spool stand side by side */ .group > .row { margin-bottom:8px; min-height:24px; }
  .cards { display:grid; grid-template-columns:repeat(auto-fill, minmax(min(100%, 272px), 1fr)); gap:12px; align-items:start; }
  .cards > li, .list > li { background:var(--card); border:1px solid var(--line); border-radius:8px; padding:12px; }
  .box.warn, .list > li.warn { background:var(--warnbg); border-color:var(--low); }
  .list { display:grid; gap:8px; } .list > li:empty { display:none; }
  .head { display:flex; gap:12px; align-items:center; } .cards .head { align-items:flex-start; min-height:62px; }
  /* A spool seen from the side of its hub: the filament's colour around a hole. */
  .swatch { width:42px; height:42px; border-radius:50%; border:1px solid var(--ctl); flex:none; position:relative; background:var(--bg); }
  .swatch::after { content:""; position:absolute; inset:34%; border-radius:50%; background:var(--card); border:1px solid var(--ctl); }
  .swatch.none { background:repeating-linear-gradient(45deg, var(--bg) 0 4px, var(--bar) 4px 8px); }
  .swatch.small { width:28px; height:28px; }
  .name { font-weight:600; display:-webkit-box; -webkit-line-clamp:2; -webkit-box-orient:vertical; overflow:hidden; }
  .chip { flex:none; border:1px solid var(--ctl); border-radius:6px; padding:1px 7px; font-size:12.5px; font-weight:600; }
  .amount { display:flex; align-items:baseline; gap:8px; margin-top:10px; font-variant-numeric:tabular-nums; } .amount b { font-size:18px; }
  .tag { font-size:12px; font-weight:600; color:var(--warn); border:1px solid currentColor; border-radius:10px; padding:0 8px; } .tag.out { color:var(--bad); }
  progress { display:block; width:100%; height:8px; margin:6px 0 12px; appearance:none; border:0; border-radius:4px; overflow:hidden; background:var(--bar); color:var(--ok); }
  progress.low { color:var(--low); } progress.out { color:var(--out); }
  progress::-webkit-progress-bar { background:var(--bar); }
  progress::-webkit-progress-value { background:currentColor; } progress::-moz-progress-bar { background:currentColor; }
  .actions { display:flex; gap:6px; position:relative; } .actions button { white-space:nowrap; } .cards .actions > button { flex:1 1 auto; }
  .menuwrap { flex:1; } .menuwrap > button { width:100%; }
  .menu { position:absolute; right:0; top:calc(100% + 4px); z-index:5; min-width:170px; padding:4px; display:grid; background:var(--bg);
          border:1px solid var(--ctl); border-radius:8px; box-shadow:0 6px 20px rgb(0 0 0 / .3); }
  body .menu button { border-color:transparent; background:none; text-align:left; }

  .panel { margin-top:12px; padding-top:12px; border-top:1px solid var(--line); }
  .box > .panel { margin:0; padding:0; border:0; } li > .panel:first-child, li > .face:empty + .panel { margin:0; padding:0; border:0; }
  form { display:grid; max-width:780px; grid-template-columns:repeat(auto-fit, minmax(min(100%, 200px), 1fr)); gap:12px; align-items:start; }
  form > .row, form > .wide, form > details, form > .error, form > .ask { grid-column:1 / -1; } form > .error, form > .ask { margin-top:0; }
  .cards form { grid-template-columns:1fr; }
  .field label { display:grid; gap:3px; font-size:12.5px; color:var(--muted); } .field .sub { display:block; margin-top:3px; }
  .picks { display:flex; flex-wrap:wrap; gap:6px; margin-top:6px; }
  body .picks button { min-height:26px; padding:1px 9px; } body .picks button[aria-pressed=true] { border-color:var(--mark); box-shadow:inset 0 0 0 1px var(--mark); font-weight:600; }
  body .picks button.colour { width:28px; min-height:28px; padding:0; border-radius:50%; }
  body .picks button.colour[aria-pressed=true] { outline:2px solid var(--mark); outline-offset:2px; }
  body .picks button.colour.none { background:repeating-linear-gradient(45deg, var(--bg) 0 4px, var(--bar) 4px 8px); }
  body .picks input[type=color] { width:46px; min-height:28px; height:28px; padding:2px; }
  .more-fields { display:grid; grid-template-columns:repeat(auto-fit, minmax(min(100%, 150px), 1fr)); gap:12px; margin-top:6px; } .more-fields > .wide { grid-column:1 / -1; }
  .net { font-weight:600; min-height:20px; }
  .entries { display:grid; gap:8px; } .entries li { display:flex; gap:10px; align-items:center; } .entries .num { min-width:74px; text-align:right; font-weight:600; font-variant-numeric:tabular-nums; }
  .events .row + .row, .events p + .row { margin-top:8px; } .events li p { margin-top:4px; }
  .scroll { overflow-x:auto; margin-top:22px; }
  body table { width:100%; border-collapse:collapse; } body th, body td { text-align:left; padding:6px 12px 6px 0; border-bottom:1px solid var(--line); font-size:13px; }
  body th { color:var(--muted); font-weight:600; } body td:nth-child(n+3) { white-space:nowrap; } body td:first-child { min-width:150px; }
  @media (max-width:700px) { #jobs tr > :nth-child(5) { display:none; } }

  #status { position:fixed; left:16px; right:16px; bottom:16px; display:flex; justify-content:center; pointer-events:none; z-index:10; }
  .toast { pointer-events:auto; max-width:640px; display:flex; flex-wrap:wrap; gap:10px; align-items:center; padding:10px 16px; border-radius:8px;
           background:var(--fg); color:var(--bg); box-shadow:0 4px 16px rgb(0 0 0 / .35); }
  body .toast button { background:none; color:var(--bg); border-color:currentColor; }
  body .toast button:hover:not(:disabled) { background:color-mix(in srgb, var(--fg), var(--bg) 20%); } body .toast button:focus-visible { outline-color:var(--bg); }
  @media (prefers-reduced-motion: no-preference) {
    .toast { animation:rise .18s ease-out; } @keyframes rise { from { transform:translateY(12px); opacity:0; } } }
</style></head>
<body><main>
<div class="top"><div class="grow"><h1 tabindex="-1">Spools</h1><p id="summary" class="sub"></p></div>
<button type="button" id="add" class="primary" hidden>Add spool</button></div>
<div id="status" role="status"></div>
<div id="error" class="error" role="alert" hidden></div>
<div id="lastslice" class="box row" role="status" hidden></div>
<div class="tabs" role="tablist" aria-label="Spool manager">
<button type="button" role="tab" id="tab-spools" aria-controls="spools">Spools</button>
<button type="button" role="tab" id="tab-filaments" aria-controls="filaments">Filaments</button>
<button type="button" role="tab" id="tab-printers" aria-controls="printers">Printers</button>
<button type="button" role="tab" id="tab-activity" aria-controls="activity">Activity<span id="badge" class="badge" hidden></span></button>
</div>
<div id="spools" role="tabpanel" aria-labelledby="tab-spools">
  <div id="notices"></div>
  <div id="newspool" class="box" hidden></div>
  <div id="start" class="box start" hidden></div>
  <div id="tools" class="tools" hidden></div>
  <div id="groups"></div>
  <p id="nomatch" class="row" hidden></p>
  <details id="archived" hidden><summary></summary><p class="sub">Used up or given away. A restored spool comes back as not loaded.</p><ul class="cards" aria-label="Archived spools"></ul></details>
</div>
<div id="filaments" role="tabpanel" aria-labelledby="tab-filaments" hidden></div>
<div id="printers" role="tabpanel" aria-labelledby="tab-printers" hidden></div>
<div id="activity" role="tabpanel" aria-labelledby="tab-activity" hidden>
  <p id="tracking" class="box warn" hidden></p>
  <div id="noevents" class="box start" hidden></div>
  <ul id="events" class="list events" aria-label="Print activity"></ul>
  <div id="jobs" class="scroll" hidden><h2>Recent prints</h2><table><thead><tr><th>Print</th><th>Printer</th><th>Result</th><th>Started</th><th>Ended</th></tr></thead><tbody></tbody></table></div>
</div>
<datalist id="materials"></datalist><datalist id="vendors"></datalist>
</main>
<script>
(function () {
  "use strict";
  // open: list name -> its one open panel (spool, filament, printer, add); then: run after the next complete refresh
  var S = { filaments: [], printers: [], spools: [], jobs: [], events: [], offers: [], open: {}, then: [], menu: null,
            tab: "spools", query: "", sort: "location", loaded: false, foundError: "", note: "", finds: true };  // note: why prints are not tracked; finds: the app lists its printers
  var pending = {}, nextId = 1, evSeq = 0, uid = 0;

  // --- requests ---
  function call(op, args, done, fail) {
    var id = nextId++;
    pending[id] = { ok: done || function () {}, fail: fail || showError };
    orca.postMessage({ id: id, op: op, args: args || {} });
  }
  orca.onMessage(function (m) {
    if (m && m.push === "plan_check") return showPlanCheck(m.result);
    if (m && m.push === "activity") return addEvents(m.events || []);
    if (m && m.push === "printer_live") return showLive(m);
    if (m && m.push === "printers_added") { sayAdded(m.added || []); return refresh(); }
    var p = m && pending[m.id];
    if (!p) return;
    delete pending[m.id];
    if (m.ok) p.ok(m.result); else p.fail(plain(m.error), m);
  });
  // The server names its arguments; the page names its fields.
  var FIELDS = { initial_g: "amount", gross_g: "weight on the scale", tare_g: "empty spool weight", spool_tare_g: "empty spool weight", grams: "amount used",
                 density_g_cm3: "density", price_per_kg: "price", diameter_mm: "diameter", color_hex: "colour", api_key: "API key", host: "address" };
  function plain(err) {
    err = String(err || "Unknown error").replace(/\b[a-z]+(_[a-z0-9]+)+\b|\bgrams (?=must|is)|\bhost (?=must|is)/g, function (w) {
      var t = w.trim(); return FIELDS[t] ? FIELDS[t] + w.slice(t.length) : w; });
    return err.charAt(0).toUpperCase() + err.slice(1);
  }
  function showError(text) { var e = $("error"); e.textContent = text; e.hidden = !text; }

  var gen = 0;
  // Reads everything again, then renders. A newer refresh replaces one under way; what waits in S.then runs either way.
  function refresh(then) {
    var mine = ++gen, steps = [
      ["found_printers", {}, function (r) { S.offers = r.offers; S.foundError = ""; sayAdded(r.added); },
        function (err) { S.offers = []; S.foundError = "The app's printers could not be read: " + err; }],  // the rest is shown all the same
      ["list_filaments", {}, function (r) { S.filaments = r; }], ["list_printers", {}, function (r) { S.printers = r; }],
      ["list_spools", { include_archived: true }, function (r) { S.spools = r; }], ["list_jobs", {}, function (r) { S.jobs = r; }]];
    if (then) S.then.push(then);
    (function next(i) {
      if (mine !== gen) return;
      if (i < steps.length) return call(steps[i][0], steps[i][1], function (r) { steps[i][2](r); next(i + 1); },
        function (err) {
          if (steps[i][3]) { steps[i][3](err); return next(i + 1); }
          S.failed = true; showError(err); });
      S.loaded = true;
      if (S.failed) { S.failed = false; showError(""); }
      render(true);
      S.then.splice(0).forEach(function (f) { f(); });
    })(0);
  }

  // --- small helpers ---
  function $(id) { return document.getElementById(id); }
  // el("button", {type: "button", onclick: fn}, "label", childNode, ...) -- strings become text nodes.
  function el(tag, props) {
    var node = document.createElement(tag);
    Object.keys(props || {}).forEach(function (k) {
      if (k.slice(0, 2) === "on") node.addEventListener(k.slice(2), props[k]);
      else if (k in node && k !== "list") node[k] = props[k]; else node.setAttribute(k, props[k]);
    });
    for (var i = 2; i < arguments.length; i++) {
      var c = arguments[i];
      if (c != null) node.appendChild(typeof c === "object" ? c : document.createTextNode(String(c)));
    }
    return node;
  }
  function button(label, onclick, primary, key) {
    return el("button", { type: "button", className: primary ? "primary" : "", "data-key": key || "", onclick: onclick }, label);
  }
  function option(value, text) { return el("option", { value: value }, text); }
  function byId(list, id) { return list.filter(function (x) { return x.id === id; })[0]; }
  // Fills node with build()'s children, but only when sig (any JSON value) changed since the last time.
  function paint(node, sig, build) {
    sig = JSON.stringify(sig);
    if (node._sig === sig) return;
    node._sig = sig;
    node.textContent = "";
    build().forEach(function (c) { if (c) node.appendChild(c); });
  }
  // Makes nodes the children of parent without detaching one that already is in the right place (it may hold focus).
  function place(parent, nodes) {
    Array.prototype.slice.call(parent.childNodes).forEach(function (c) { if (nodes.indexOf(c) < 0) c.remove(); });
    nodes.forEach(function (n, i) { if (parent.childNodes[i] !== n) parent.insertBefore(n, parent.childNodes[i] || null); });
  }
  function num(v) { v = v.trim(); return v === "" ? null : Number(v); }
  function str(v) { v = v.trim(); return v === "" ? null : v; }
  function g(n) { return (Math.abs(n) >= 100 ? Math.round(n) : Math.round(n * 10) / 10).toLocaleString() + " g"; }
  function kg(n) { return n < 1000 ? g(n) : (Math.round(n / 100) / 10).toLocaleString() + " kg"; }
  function count(n, one, many) { return n + " " + (n === 1 ? one : many); }
  function active() { return S.spools.filter(function (s) { return !s.archived; }); }
  function when(iso) {  // stored in UTC, shown in the user's time
    if (!iso) return "";
    var d = new Date(/(Z|[+-]\d\d:?\d\d)$/.test(iso) ? iso : iso + "Z"), f = { month: "short", day: "numeric", hour: "numeric", minute: "2-digit" };
    if (d.getFullYear() !== new Date().getFullYear()) f.year = "numeric";
    return d.toLocaleString([], f);
  }
  function shortSlot(label) { return (label || "").replace(/ \(.*/, ""); }  // "A2 (AMS-1, slot 2)" -> "A2"
  function where(s) { var p = byId(S.printers, s.printer_id); return p ? shortSlot(s.slot_label) + " on " + p.name : ""; }
  function spoolName(id) { var s = byId(S.spools, id); return s ? s.label : "spool #" + id; }
  function state(s) { return s.remaining_g <= 0 ? "out" : s.percent < 15 ? "low" : ""; }
  function swatch(hex, small) {
    var sw = el("span", { className: "swatch" + (hex ? "" : " none") + (small ? " small" : ""), "aria-hidden": "true" });
    if (hex) sw.style.background = hex;
    return sw;
  }

  // --- messages ---
  var toastTimer = null, undoing = false;
  function say(text, undo) {  // undo: {run: function (button)}; such a message stays until it is used or dismissed
    var box = $("status"), t = el("div", { className: "toast", tabIndex: -1 }, el("span", {}, text));
    clearTimeout(toastTimer);
    undoing = !!undo;
    if (undo) {
      t.appendChild(button("Undo", function (e) { undo.run(e.currentTarget); }));
      t.appendChild(button("Dismiss", function () { hush(); $("add").focus({ preventScroll: true }); }));
    } else toastTimer = setTimeout(hush, 7000);
    place(box, [t]);
    if (undo) t.focus({ preventScroll: true });  // the archived card is gone; Undo is the next Tab stop
  }
  function hush() { undoing = false; $("status").textContent = ""; }
  function tell(text) { if (!undoing) say(text); }  // for news the user did not ask for: it must not take away an Undo
  function sayAdded(added) {
    if (!added.length) return;
    tell(added.map(function (a) { return a.linked ? a.name + " is now linked to your connected printer." : "Added " + a.name + " from your connected printers."; }).join(" "));
  }

  // A form's one note: an error, or a question with its answer buttons.
  function clearNote(btn) { if (btn._note) btn._note.remove(); btn._note = null; }
  function putNote(btn, note) {
    clearNote(btn);
    btn._note = note;
    (btn.closest("form, .panel, .face, li") || btn.parentNode).appendChild(note);
    note.scrollIntoView({ block: "nearest" });
  }
  function errorNote(btn, text) { putNote(btn, el("div", { className: "error", role: "alert" }, text)); }
  // Like call(), but the button stays disabled until the reply arrives and after a success (whoever renders next replaces
  // it), so a double click cannot repeat the request. A conflict (the slot holds another spool) asks below the form and
  // resends with the held id on yes. Any change in the form withdraws the question, see form().
  function send(btn, op, args, done) {
    if (btn.disabled) return;
    clearNote(btn); showError("");
    btn.disabled = true;
    call(op, args, done, function (err, m) {
      btn.disabled = false;
      if (!btn.isConnected) return showError(err);  // the panel was closed meanwhile
      if (document.activeElement === document.body) btn.focus();
      if (!m.conflict) return errorNote(btn, err);
      var yes = button(m.action || "Replace", function () {
        var a = {}; a[m.arg || "replace"] = m.held_id; btn.focus(); send(btn, op, Object.assign({}, args, a), done); }, true);
      putNote(btn, el("div", { className: "ask", role: "alert" }, err,
        el("div", { className: "row" }, yes, button("Cancel", function () { clearNote(btn); btn.focus(); }))));
    });
  }

  // --- forms ---
  function field(label, input, hint) {
    input._label = label;
    var h = typeof hint === "string" ? el("span", { className: "sub" }, hint) : hint;
    if (h) { h.id = h.id || "h" + (++uid); input.setAttribute("aria-describedby", h.id); }
    return el("div", { className: "field" }, el("label", {}, label, input), h);
  }
  function text(value, props) { return el("input", Object.assign({ type: "text", maxLength: 200, value: value || "" }, props)); }
  function number(value, props) {
    return el("input", Object.assign({ type: "number", min: "0", step: "any", inputMode: "decimal", value: value == null ? "" : value }, props)); }
  // The first field that is not right gets the focus, its details open, and the reason below the form.
  function check(f, btn) {
    return Array.prototype.every.call(f.querySelectorAll("input, select"), function (i) {
      if (i.disabled || i.closest("[hidden]")) return true;
      var v = i.value.trim(), n = i.type === "number" && v !== "" ? Number(v) : null, why =
        i.validity.badInput ? " is not a number." : i.required && !v ? " is needed." : n < 0 ? " must not be negative." :
        n === 0 && i._positive ? " must be more than 0." : "";
      if (!why) return true;
      var d = i.closest("details");
      if (d) d.open = true;
      i.setAttribute("aria-invalid", "true");
      errorNote(btn, i._need && !v ? i._need : i._label + why);
      i.focus();
      return false;
    });
  }
  // o: the panel this form is in; its Cancel closes it. submit(btn) runs when every field is right.
  function form(o, label, kids, submit) {
    var btn = el("button", { type: "submit", className: "primary" }, label);
    function touched(e) { e.target.removeAttribute("aria-invalid"); clearNote(btn); }
    var f = el("form", { noValidate: true, onsubmit: function (e) { e.preventDefault(); if (!btn.disabled && check(f, btn)) submit(btn); },
      oninput: touched, onchange: touched });
    kids.concat(el("div", { className: "row" }, btn, button("Cancel", function () { closePanel(o); }))).forEach(function (k) { f.appendChild(k); });
    return f;
  }
  // Buttons that fill input with a value; the matching one is marked.
  function picks(input, values) {
    var row = el("div", { className: "picks" });
    values.forEach(function (v) { row.appendChild(button(v, function () { input.value = v; input.dispatchEvent(new Event("input", { bubbles: true })); })); });
    function mark() { Array.prototype.forEach.call(row.children, function (b, i) { b.setAttribute("aria-pressed", String(Number(input.value) === values[i])); }); }
    input.addEventListener("input", mark); mark();
    return row;
  }
  var COLOURS = [["No colour", null], ["Black", "#1A1A1A"], ["White", "#FFFFFF"], ["Grey", "#8E9089"], ["Red", "#D32F2F"], ["Orange", "#F57C00"],
                 ["Yellow", "#FBC02D"], ["Green", "#388E3C"], ["Blue", "#1976D2"], ["Purple", "#7B1FA2"], ["Pink", "#EC6FA0"], ["Brown", "#6D4C41"]];
  function colourField(value) {
    var row = el("div", { className: "picks", role: "group", "aria-label": "Colour" }), any = el("input", { type: "color", "aria-label": "Another colour", title: "Another colour" });
    function set(v) {
      value = v; if (v) any.value = v;
      Array.prototype.forEach.call(row.querySelectorAll("button"), function (b) { b.setAttribute("aria-pressed", String((b.value || "") === (v || "").toUpperCase())); });
    }
    COLOURS.forEach(function (c) {
      var b = el("button", { type: "button", className: "colour" + (c[1] ? "" : " none"), title: c[0], "aria-label": c[0], value: c[1] || "", onclick: function () {
        set(c[1]); row.dispatchEvent(new Event("input", { bubbles: true })); } });  // like typing: withdraws a question or an error
      if (c[1]) b.style.background = c[1];
      row.appendChild(b);
    });
    any.addEventListener("input", function () { set(any.value); });
    row.appendChild(any);
    any.value = "#808080"; set(value || null);
    return { node: el("div", { className: "field wide" }, el("span", { className: "sub" }, "Colour"), row), get: function () { return value; }, raw: function () { return value; }, set: set };
  }
  // An input as a value of a form: get() for the request, set(v) from the stored data, raw() exactly as typed.
  function raw(i) { return function () { return i.validity.badInput ? "not a number" : i.value; }; }
  function textValue(i) { return { raw: raw(i), get: function () { return str(i.value); }, set: function (v) { i.value = v || ""; } }; }
  function numValue(i) { return { raw: raw(i), get: function () { return num(i.value); }, set: function (v) { i.value = v == null ? "" : v; } }; }
  // values: {argument: {get, set}}. An edit form sends only what the user changed, and what he did not touch follows the
  // stored data, which may change while the form is open.
  function edits(values) {
    var keys = Object.keys(values), base = {}, typed = {};
    function keep(k) { base[k] = values[k].get(); typed[k] = values[k].raw(); }
    keys.forEach(keep);
    return {
      all: function () { var a = {}; keys.forEach(function (k) { a[k] = values[k].get(); }); return a; },
      changed: function () { var a = {}; keys.forEach(function (k) { if (values[k].get() !== base[k]) a[k] = values[k].get(); }); return a; },
      follow: function (now) { keys.forEach(function (k) { if (values[k].raw() === typed[k]) { values[k].set(now[k]); keep(k); } }); }
    };
  }
  // The fields of a filament; f null: a new one. An empty one is null.
  function filamentFields(f, brief) {
    var v = f || {}, mat = text(v.material, { required: true, placeholder: "PLA", list: "materials", autocomplete: "off" }),
        ven = text(v.vendor, { list: "vendors", autocomplete: "off" }), name = text(v.name, { placeholder: "for example Galaxy Black" }),
        col = colourField(v.color_hex), tare = number(v.spool_tare_g), dens = number(v.density_g_cm3), price = number(v.price_per_kg),
        dia = number(f ? v.diameter_mm : 1.75, { required: true });
    dens._positive = dia._positive = true;
    var nodes = [field("Material", mat), field("Vendor", ven), field("Name", name), field("Empty spool weight (g)", tare, "Optional. Needed for weighing, you can add it then."), col.node],
        values = { material: textValue(mat), vendor: textValue(ven), name: textValue(name), color_hex: col, spool_tare_g: numValue(tare) };
    if (!brief) {
      nodes.push(el("details", {}, el("summary", {}, "More details"), el("div", { className: "more-fields" },
        field("Density (g/cm³)", dens), field("Price per kg", price), field("Diameter (mm)", dia))));
      Object.assign(values, { density_g_cm3: numValue(dens), price_per_kg: numValue(price), diameter_mm: numValue(dia) });
    }
    return { nodes: nodes, values: edits(values) };
  }

  // Slot choices come from the printer (printer_slots), named as on its screen; the hint says where the slot is.
  function slotPicker(prSel, sel, hint, initial, own) {
    var asked = null, token = 0, done = true, sig = null, chosen = initial || "";  // chosen survives a re-read of the same printer
    function placeholder() { return option("", "Choose a slot"); }
    function showHint(extra) { var o = sel.options[sel.selectedIndex]; hint.textContent = ((extra || "") + " " + (o ? o.title : "")).trim(); }
    var offline = "";
    function load(force) {
      var same = asked === prSel.value;
      if (same && !force) return;  // a refresh (force) re-reads the slots of the same printer
      if (!same) {  // a newly chosen printer: only the first load starts on the spool's own slot
        if (asked !== null) chosen = "";
        sel.textContent = ""; hint.textContent = ""; sig = null;
        sel.disabled = true;
        done = prSel.value === "";
        if (!done) sel.appendChild(option("", "Loading the slots"));
      }
      asked = prSel.value;
      var mine = ++token;
      if (prSel.value === "") return;
      call("printer_slots", { printer_id: Number(prSel.value) }, function (r) {
        if (mine !== token) return;  // the printer was changed while this reply was on its way
        done = true;
        var names = r.slots.map(function (x) { return x.spool_id == null ? "" : x.spool_id === own ? ": this spool" : ": " + spoolName(x.spool_id); });
        if (sig !== (sig = JSON.stringify([r, names]))) {
          var focused = document.activeElement === sel, before = chosen;
          sel.textContent = "";
          sel.appendChild(placeholder());
          r.slots.forEach(function (x, i) { sel.appendChild(el("option", { value: x.slot, title: x.hint }, x.label + names[i])); });
          sel.value = chosen || (r.slots.length === 1 ? r.slots[0].slot : "");
          if (sel.selectedIndex < 0) sel.selectedIndex = 0;  // the slot is gone
          chosen = sel.value;
          sel.disabled = false;
          if (focused) sel.focus();
          offline = r.connected || r.fixed ? "" : "Not connected: showing the external spool and one AMS.";
          showHint(offline);
          if (before && before !== chosen) sel.dispatchEvent(new Event("change", { bubbles: true }));  // withdraws a question about it
        }
      }, function (err) {
        if (mine !== token || done && same) return;  // a failed re-read after a completed load keeps the old options
        done = true;
        sel.disabled = false;
        sel.textContent = ""; sel.appendChild(placeholder());
        hint.textContent = "Could not load the slots: " + err + " ";
        hint.appendChild(button("Try again", function () { sig = null; load(true); }));
      });
    }
    prSel.addEventListener("change", function () { load(); });
    sel.addEventListener("change", function () { chosen = sel.value; showHint(offline); });
    load();
    return { load: load, ready: function () { return done; } };  // ready: false while the slots of a new printer load
  }
  // Printer and slot of a spool; own: the id of the spool being moved.
  function placeFields(printerId, slot, own) {
    var pr = el("select"), sel = el("select"), hint = el("span", { className: "sub" }), slotField = field("Slot", sel, hint);
    function fill() {
      var v = pr.value;
      paint(pr, S.printers.map(function (p) { return [p.id, p.name]; }), function () {
        return [option("", "Not loaded")].concat(S.printers.map(function (p) { return option(p.id, p.name); })); });
      pr.value = v;
      if (pr.selectedIndex < 0) { pr.selectedIndex = 0; pr.dispatchEvent(new Event("change", { bubbles: true })); }  // that printer was removed
    }
    function show() { slotField.hidden = pr.value === ""; }
    fill();
    pr.value = printerId == null ? "" : String(printerId);
    pr.addEventListener("change", show);
    var p = slotPicker(pr, sel, hint, slot, own);
    show();
    return { nodes: [field("Printer", pr), slotField],
      pick: function (id) { pr.value = String(id); pr.dispatchEvent(new Event("change", { bubbles: true })); },
      update: function (fresh) { fill(); if (fresh) p.load(true); },  // slots may have changed elsewhere
      problem: function () { return !p.ready() ? "The slots are still loading. Try again in a moment." :
        pr.value !== "" && sel.value === "" ? "Choose a slot, or set the printer to Not loaded." : ""; },
      value: function () { return pr.value === "" ? { printer_id: null, slot: null } : { printer_id: Number(pr.value), slot: sel.value }; } };
  }

  // --- panels: S.open[list] = {list, id, mode, node, update, back}. id "new" for a form that adds something. ---
  function itemOf(o) { return o.id === "new" ? {} : byId(o.list === "spool" ? S.spools : o.list === "filament" ? S.filaments : S.printers, o.id); }
  function isOpen(list, id, mode) { var o = S.open[list]; return !!o && o.id === id && o.mode === mode; }
  // back: the data-key of the button that gets the focus when the panel closes.
  function openPanel(list, id, mode, back, opts) {
    if (isOpen(list, id, mode) && !opts) return closePanel(S.open[list]);
    var o = { list: list, id: id, mode: mode, back: back, opts: opts || {} }, built = PANELS[mode](o, itemOf(o));
    o.node = el("div", { className: "panel" }, built.node); o.update = built.update; o.choose = built.choose;
    S.open[list] = o;
    render();
    focusIn(o.node);
    o.node.scrollIntoView({ block: "nearest" });
  }
  function focusIn(node) { Array.prototype.filter.call(node.querySelectorAll("input, select, button, summary"), function (x) { return x.offsetParent; })[0].focus(); }
  function closePanel(o) {  // a reply for a closed panel must not close the one open now
    if (S.open[o.list] !== o) return;
    S.open[o.list] = null;
    render();
    focusKey(o.back);
  }
  function focusKey(key) {
    var t = key && Array.prototype.filter.call(document.querySelectorAll("[data-key]"), function (x) { return x.offsetParent && x.getAttribute("data-key") === key; })[0];
    if (t) t.focus(); else document.querySelector("h1").focus({ preventScroll: true });
  }
  // The usual end of a panel's request: close it, read everything again, then say what happened.
  function finish(o, message) { return function (r) { closePanel(o); refresh(function () { var t = message(r); if (t) say(t); }); }; }

  var PANELS = {
    addspool: function (o) {
      var sel = el("select", { required: true }), brief = filamentFields(null, true), amount = number(1000, { required: true }), loc = placeFields();
      sel._need = "Choose a filament."; amount._positive = true;
      var pick = field("Filament", sel), box = el("div", { className: "wide" }, el("h3", {}, "New filament"));
      var inner = el("div", { className: "more-fields" }); brief.nodes.forEach(function (n) { inner.appendChild(n); }); box.appendChild(inner);
      function fill() {
        var v = sel.value;
        paint(sel, S.filaments.map(function (f) { return [f.id, f.label]; }), function () {
          var byName = S.filaments.slice().sort(function (a, b) { return a.label.localeCompare(b.label); });
          return [option("", "Choose a filament"), option("new", "New filament")].concat(byName.map(function (f) { return option(f.id, f.label); })); });
        sel.value = v;
        if (sel.selectedIndex < 0) sel.value = "";
        if (!S.filaments.length) sel.value = "new";
        show();
      }
      function show() { pick.hidden = !S.filaments.length; box.hidden = sel.value !== "new"; }
      sel.addEventListener("change", show);
      fill();
      var amountField = field("Filament on the spool (g)", amount, "For a started spool enter what is left.");
      amountField.insertBefore(picks(amount, [250, 500, 750, 1000]), amountField.lastChild);
      var f = form(o, "Add spool", [pick, box, amountField].concat(loc.nodes), function (btn) {
        if (loc.problem()) return errorNote(btn, loc.problem());
        var fresh = sel.value === "new", a = Object.assign({ initial_g: num(amount.value) }, loc.value());
        send(btn, fresh ? "add_spool_with_filament" : "add_spool", Object.assign(a, fresh ? brief.values.all() : { filament_id: Number(sel.value) }),
          function (r) {
            closePanel(o);
            clearSearch();
            refresh(function () {
              var s = byId(S.spools, r.id);
              focusKey("spool" + r.id + "-move");
              if (s) say(s.label + " added" + (where(s) ? " and loaded in " + where(s) : "") + ".");
            });
          });
      });
      return { node: el("div", {}, el("h2", { style: "margin-bottom:10px" }, "Add a spool"), f), update: function (_, fresh) { fill(); loc.update(fresh); },
        choose: function (id) { sel.value = String(id); sel.dispatchEvent(new Event("change", { bubbles: true })); sel.focus(); } };
    },
    move: function (o, s) {
      var first = s.printer_id == null && S.printers.length === 1 ? S.printers[0].id : s.printer_id, loc = placeFields(first, s.slot, s.id);
      var f = form(o, s.printer_id == null ? "Load" : "Move", loc.nodes, function (btn) {
        if (loc.problem()) return errorNote(btn, loc.problem());
        move(btn, loc.value());
      });
      function move(btn, to) {
        var out = to.slot && S.spools.filter(function (x) { return x.id !== s.id && x.printer_id === to.printer_id && x.slot === to.slot; })[0];
        send(btn, "assign_spool", Object.assign({ spool_id: s.id }, to), finish(o, function () {
          var now = byId(S.spools, s.id);
          return !now ? "" : (where(now) ? now.label + " loaded in " + where(now) + "." : now.label + " is no longer loaded.") + (out ? " " + out.label + " is now not loaded." : "");
        }));
      }
      if (s.printer_id != null) f.lastChild.insertBefore(button("Unload", function (e) { move(e.currentTarget, { printer_id: null, slot: null }); }), f.lastChild.lastChild);
      var none = el("div", {}, el("p", {}, "Add a printer first, then load this spool in it."),
        el("div", { className: "row", style: "margin-top:10px" }, button("Add a printer", function () { closePanel(o); addPrinter(); }, true), button("Cancel", function () { closePanel(o); })));
      function show() {
        if (f.hidden && S.printers.length === 1) loc.pick(S.printers[0].id);  // the first printer came while this was open
        f.hidden = !S.printers.length; none.hidden = !f.hidden;
      }
      f.hidden = !S.printers.length; show();
      return { node: el("div", {}, f, none), update: function (_, fresh) { loc.update(fresh); show(); } };
    },
    weigh: function (o, s) {
      var gross = number(null, { required: true }), tare = number(null, { required: true }), net = el("p", { className: "net", role: "status" }),
          known = el("p", { className: "sub" }), tareField = field("Empty spool weight (g)", tare, "It is not known yet. Weigh an empty spool of this kind or look it up; most weigh 150 to 250 g. It is saved for next time.");
      gross._positive = true;
      function show() {
        tareField.hidden = s.tare_g != null;
        known.textContent = s.tare_g == null ? "" : "The empty spool weighs " + g(s.tare_g) + ".";
        var a = num(gross.value), b = s.tare_g == null ? num(tare.value) : s.tare_g;
        net.textContent = a == null || b == null ? "" : a < b ? "That is less than the empty spool weighs." : "= " + g(a - b) + " of filament left";
      }
      gross.addEventListener("input", show); tare.addEventListener("input", show); show();
      return { node: form(o, "Save weight", [field("Weight on the scale, with the spool (g)", gross), tareField, known, net], function (btn) {
        var a = { spool_id: s.id, gross_g: num(gross.value) };
        if (s.tare_g == null) a.tare_g = num(tare.value);
        send(btn, "weigh_spool", a, finish(o, function () { var n = byId(S.spools, s.id); return n && n.label + " weighed: " + g(n.remaining_g) + " left."; }));
      }), update: function (now) { s = now; show(); } };
    },
    use: function (o, s) {
      var used = number(null, { required: true }), note = text(o.opts.note);
      used._positive = true;
      return { node: form(o, "Log usage", [field("Filament used (g)", used), field("Note (optional)", note)], function (btn) {
        send(btn, "log_manual_usage", { spool_id: s.id, grams: num(used.value), note: str(note.value) }, function (r) {
          var e = o.opts.event;
          if (e) logged(e, s.id);
          finish(o, function () { var n = byId(S.spools, s.id); return n && g(num(used.value)) + " logged for " + n.label + ", " + g(n.remaining_g) + " left."; })(r);
        });
      }) };
    },
    history: function (o, s) {
      var list = el("ul", { className: "entries" }), asked = 0, SOURCE = { slicer: "Used by print", estimate: "Estimated", manual: "Entered by hand", weighed: "Weighed" };
      function load() {
        var mine = ++asked;
        call("list_usage", { spool_id: s.id }, function (rows) {
          if (mine !== asked) return;
          paint(list, rows, function () {
            if (!rows.length) return [el("li", { className: "sub" }, "Nothing used yet.")];
            return rows.map(function (u) {
              var scale = /^gross ([\d.]+) g$/.exec(u.note || ""), change = (u.grams > 0 ? "−" : "+") + g(Math.abs(u.grams));
              return el("li", {}, el("span", { className: "num" }, change),
                el("div", { className: "grow" }, el("div", {}, SOURCE[u.source] || u.source, u.job ? ": " + u.job : ""),
                  el("div", { className: "sub" }, [scale ? g(Number(scale[1])) + " on the scale" : u.note, when(u.created_at)].filter(Boolean).join(", "))),
                el("button", { type: "button", "aria-label": "Undo " + change + ", " + (SOURCE[u.source] || u.source), onclick: function (e) {
                  send(e.currentTarget, "undo_usage", { usage_id: u.id }, function () { shut.focus(); refresh(function () {
                    var n = byId(S.spools, s.id); if (n) say("Entry removed, " + g(n.remaining_g) + " left on " + n.label + "."); }); });
                } }, "Undo"));
            });
          });
        });
      }
      var shut = button("Close", function () { closePanel(o); });
      load();
      return { node: el("div", {}, el("h3", { style: "margin-bottom:8px" }, "History"), list, el("div", { className: "row", style: "margin-top:10px" }, shut)),
        update: function (_, fresh) { if (fresh) load(); } };
    },
    filament: function (o, it) {  // in the Filaments list, or in a spool's card (it is then the spool)
      var f = o.list === "spool" ? byId(S.filaments, it.filament_id) : o.id === "new" ? null : it, fields = filamentFields(f), n = f ? spoolsOf(f.id).length : 0;
      if (o.list === "spool" && n > 1) fields.nodes.unshift(el("p", { className: "sub wide" }, "This changes the filament for all " + n + " of its spools."));
      return { node: form(o, f ? "Save" : "Add filament", fields.nodes, function (btn) {
        var a = f ? fields.values.changed() : fields.values.all();  // update_filament takes null as "clear"
        if (!Object.keys(a).length) return closePanel(o);
        send(btn, f ? "update_filament" : "add_filament", Object.assign(f ? { filament_id: f.id } : {}, a),
          finish(o, function (r) { var now = byId(S.filaments, r.id); return now && now.label + (f ? " saved." : " added."); }));
      }), update: function () { var now = f && byId(S.filaments, f.id); if (now) fields.values.follow(now); } };
    },
    dropfilament: function (o, f) {
      var all = spoolsOf(f.id), kept = all.filter(function (s) { return s.archived; }).length;
      if (all.length) return { node: el("div", {}, el("p", {}, f.label + " still has " + count(all.length, "spool", "spools") + (kept ? " (" + kept + " archived)" : "") +
        ", and their history needs it. It cannot be deleted."), el("div", { className: "row", style: "margin-top:10px" }, button("Close", function () { closePanel(o); }))) };
      return confirmDrop(o, "Delete " + f.label + "? Its calibration values go with it.", "Delete", "delete_filament", { filament_id: f.id }, f.label + " deleted.");
    },
    dropprinter: function (o, p) {
      return confirmDrop(o, "Remove " + p.name + "? Its spools become not loaded. Finished prints stay in the history.", "Remove", "remove_printer", { printer_id: p.id }, p.name + " removed.");
    },
    printer: function (o, p) { return printerForm(o, p); },
    addprinter: function (o) {
      var list = el("ul", { className: "list" }), none = el("p", { className: "sub" }, !S.finds ? "Printers cannot be read from the app in this build." : "No other printers found in the app. A Bambu printer appears here when it is on the Device tab, a PrusaLink printer when its address is in one of your printer presets."),
          manual = el("details", { open: !S.offers.length, style: "margin-top:10px" }, el("summary", {}, "Enter manually"), printerForm(o, null).node);
      function show() {
        none.hidden = S.offers.length > 0;
        paint(list, S.offers, function () { return S.offers.map(function (x) {
          function add(e, link) {
            send(e.currentTarget, "add_found_printer", Object.assign({ key: x.key }, link ? { printer_id: link.id } : {}), function (r) {
              closePanel(o);
              refresh(function () { focusKey("printer" + r.id + "-printer"); say(link ? link.name + " is now linked to " + x.name + "." : x.name + " added."); });
            });
          }
          var info = [x.kind === "bambu" ? "Bambu" : "PrusaLink", x.detail !== x.name && x.detail, x.kind === "bambu" && (x.online ? "online" : "offline"),
            x.removed && "removed or ignored earlier", x.sign_in === false && "no password in the preset, add it under Edit"].filter(Boolean).join(", ");
          var row = el("div", { className: "row" });
          x.link_to.forEach(function (l) { row.appendChild(button("Link to " + l.name, function (e) { add(e, l); }, true, "offer-" + x.key + "-" + l.id)); });
          row.appendChild(el("button", { type: "button", className: x.link_to.length ? "" : "primary", "data-key": "offer-" + x.key, "aria-label": (x.link_to.length ? "Add as new: " : "Add ") + x.name, onclick: function (e) { add(e); } },
            x.link_to.length ? "Add as new" : "Add"));
          return el("li", {}, el("div", { className: "head" }, el("div", { className: "grow" }, el("div", { className: "strong" }, x.name), el("div", { className: "sub" }, info)), row));
        }); });
      }
      show();
      return { node: el("div", {}, el("h2", { style: "margin-bottom:8px" }, "Add a printer"), list, none, manual,
        el("div", { className: "row", style: "margin-top:10px" }, button("Close", function () { closePanel(o); }))), update: show };
    }
  };
  function confirmDrop(o, question, label, op, args, said) {
    var b = button(label, function () { send(b, op, args, finish(o, function () { return said; })); }, true);
    return { node: el("div", {}, el("p", {}, question), el("div", { className: "row", style: "margin-top:10px" }, b, button("Cancel", function () { closePanel(o); }))) };
  }
  // Kind and sign-in of a printer. The password or API key is write-only: the page only learns which one is set.
  function printerForm(o, p) {
    var v = p || { driver: "bambu" }, name = text(v.name, { required: true }), kind = el("select", {}, option("bambu", "Bambu"), option("prusalink", "Prusa (PrusaLink)")),
        ser = text(v.serial, { autocomplete: "off" }), host = text(v.host, { placeholder: "IP address or host name", autocomplete: "off" }),
        auth = el("select", {}, option("password", "Password (user maker)"), option("api_key", "API key")), key = el("input", { type: "password", autocomplete: "off", maxLength: 200 });
    kind.value = v.driver;
    if (v.auth) auth.value = v.auth;
    var bambu = [field("Serial number", ser, "Shown on the printer's screen, in its settings. Without it prints are not tracked.")],
        values = edits({ name: textValue(name), driver: textValue(kind), serial: textValue(ser), host: textValue(host) }), way = edits({ auth: textValue(auth) }),
        prusa = [field("Address", host), field("Sign in with", auth), field("Password or API key", key, "On the printer's screen under Settings, Network, PrusaLink.")];
    function show() {
      var is = kind.value === "prusalink";
      bambu.forEach(function (n) { n.hidden = is; }); prusa.forEach(function (n) { n.hidden = !is; });
      key.placeholder = p && p.auth && auth.value === p.auth ? "saved, leave empty to keep it" : "";
    }
    kind.addEventListener("change", show); auth.addEventListener("change", show); show();
    var f = form(o, p ? "Save" : "Add printer", [field("Name", name), field("Kind", kind)].concat(bambu, prusa), function (btn) {
      var a = p ? values.changed() : values.all(), is = kind.value === "prusalink", said = name.value.trim() + (p ? " saved." : " added.");
      delete a[is ? "serial" : "host"];
      Object.keys(a).forEach(function (k) { if (a[k] === null) a[k] = ""; });  // update_printer: an empty text clears the field
      if (is && key.value) a[auth.value] = key.value;  // an empty one keeps the stored one
      if (is && p && p.auth && auth.value !== p.auth && !key.value)
        return errorNote(btn, "Enter the new " + (auth.value === "api_key" ? "API key" : "password") + ", or set Sign in with back to keep the saved " + (p.auth === "api_key" ? "API key." : "password."));
      if (!Object.keys(a).length) return closePanel(o);
      if (p) a.printer_id = p.id;
      send(btn, p ? "update_printer" : "add_printer", a, finish(o, function () { return said; }));
    });
    return { node: f, update: function (now) { if (p) { p = now; values.follow(now); way.follow({ auth: now.auth || auth.value }); show(); } } };
  }

  // --- cards: one list item per spool, filament or printer, kept across renders ---
  var cards = {};
  // sig: everything build() shows. The face is replaced when it changed, the open panel never.
  function card(list, id, sig, build) {
    var c = cards[list + id] || (cards[list + id] = {}), o = S.open[list], want = o && o.id === id ? o.node : null;
    if (!c.li) { c.face = el("div", { className: "face" }); c.li = el("li", {}, c.face); }
    paint(c.face, sig, build);
    if (c.panel !== want) { if (c.panel) c.panel.remove(); if (want) c.li.appendChild(want); c.panel = want; }
    return c.li;
  }
  function trigger(list, id, mode, label, back) {
    var b = button(label, function () { closeMenu(); openPanel(list, id, mode, back || list + id + "-" + mode); }, false, list + id + "-" + mode);
    var it = itemOf({ list: list, id: id });
    b.setAttribute("aria-expanded", String(isOpen(list, id, mode))); b.setAttribute("aria-label", label + ": " + (it.label || it.name));
    return b;
  }
  function openMode(list, id) { var o = S.open[list]; return o && o.id === id ? o.mode : ""; }
  function spoolsOf(fid) { return S.spools.filter(function (s) { return s.filament_id === fid; }); }
  function loadedOn(pid) { return active().filter(function (s) { return s.printer_id === pid; }); }

  function closeMenu() {
    if (S.menu == null) return;
    S.menu = null;
    Array.prototype.forEach.call(document.querySelectorAll(".menu"), function (m) { m.hidden = true; m.previousSibling.setAttribute("aria-expanded", "false"); });
  }
  document.addEventListener("click", function (e) { if (!e.target.closest(".menuwrap")) closeMenu(); });
  document.addEventListener("focusin", function (e) { if (!e.target.closest(".menuwrap")) closeMenu(); });
  document.addEventListener("keydown", function (e) {
    if (e.key === "Escape" && S.menu != null) { var id = S.menu; closeMenu(); focusKey("spool" + id + "-more"); }
  });

  function spoolCard(s, flat) {
    return card("spool", s.id, [s, flat, openMode("spool", s.id)], function () {
      var slot = shortSlot(s.slot_label), chip = !flat && slot && slot.length <= 4, st = state(s), more = "spool" + s.id + "-more", menu, moreBtn;
      var bar = el("progress", { max: 100, value: Math.max(0, Math.min(100, s.percent)), className: st, "aria-label": "Filament left" });
      moreBtn = button("More", function () {
        var opening = S.menu !== s.id;
        closeMenu();
        if (opening) { S.menu = s.id; menu.hidden = false; moreBtn.setAttribute("aria-expanded", "true"); menu.scrollIntoView({ block: "nearest" }); }
      }, false, more);
      moreBtn.setAttribute("aria-expanded", String(S.menu === s.id)); moreBtn.setAttribute("aria-label", "More: " + s.label);
      menu = el("div", { className: "menu", hidden: S.menu !== s.id }, trigger("spool", s.id, "use", "Log usage", more), trigger("spool", s.id, "history", "History", more),
        trigger("spool", s.id, "filament", "Edit filament", more), button("Archive", function (e) { archive(e.currentTarget, s); }));
      return [
        el("div", { className: "head" }, swatch(s.color_hex),
          el("div", { className: "grow" }, el("div", { className: "name", title: s.label }, s.label), el("div", { className: "sub" }, "#" + s.id + (flat ? ", " + (where(s) || "not loaded") : slot && !chip ? ", " + slot : ""))),
          chip ? el("span", { className: "chip", title: s.slot_label }, slot) : null),
        el("div", { className: "amount" }, el("b", {}, g(Math.max(0, s.remaining_g))), el("span", { className: "sub grow" }, "left, " + Math.max(0, Math.round(s.percent)) + " % of " + g(s.initial_g)),
          st ? el("span", { className: "tag " + st }, st === "low" ? "Low" : "Empty") : null),
        bar,
        el("div", { className: "actions" }, trigger("spool", s.id, "move", s.printer_id == null ? "Load" : "Move"), trigger("spool", s.id, "weigh", "Weigh"),
          el("div", { className: "menuwrap" }, moreBtn, menu)),
        s.remaining_g < -0.05 ? el("p", { className: "sub", style: "margin-top:8px" }, g(-s.remaining_g) + " more was used than the spool held. Weigh it to set it right.") : null];
    });
  }
  function archivedCard(s) {
    return card("spool", s.id, [s, "archived", openMode("spool", s.id)], function () {
      return [el("div", { className: "head" }, swatch(s.color_hex, true), el("div", { className: "grow" }, el("div", { className: "name", title: s.label }, s.label),
          el("div", { className: "sub" }, "#" + s.id + ", " + g(Math.max(0, s.remaining_g)) + " left"))),
        el("div", { className: "actions", style: "margin-top:10px" }, button("Restore", function (e) { restore(e.currentTarget, s, {}); }), trigger("spool", s.id, "history", "History"))];
    });
  }
  function archive(btn, s) {
    send(btn, "archive_spool", { spool_id: s.id }, function () {
      closeMenu();
      if (S.open.spool && S.open.spool.id === s.id) S.open.spool = null;
      // Undo puts it back where it was, if that slot is still free.
      refresh(function () { say(s.label + " archived.", { run: function (b) { restore(b, s, { printer_id: s.printer_id, slot: s.slot }); } }); });
    });
  }
  function restore(btn, s, at) {
    send(btn, "restore_spool", Object.assign({ spool_id: s.id }, at), function () {
      hush();
      if (S.open.spool && S.open.spool.id === s.id) S.open.spool = null;
      refresh(function () { var n = byId(S.spools, s.id); focusKey("spool" + s.id + "-move"); if (n) say(n.label + " is back, " + (where(n) ? "loaded in " + where(n) : "not loaded") + "."); });
    });
  }

  // --- the Spools tab ---
  var search = el("input", { type: "search", placeholder: "Vendor, material, name or printer", oninput: function () { S.query = search.value; render(); } }),
      sort = el("select", { onchange: function () { S.sort = sort.value; render(); } }, option("location", "Location"), option("left", "Least left"), option("name", "Name"));
  $("tools").appendChild(field("Search", search)); $("tools").appendChild(field("Sort by", sort));
  function clearSearch() { S.query = search.value = ""; }
  function matches(s) {
    var hay = [s.label, s.vendor, s.material, s.location, "#" + s.id].join(" ").toLowerCase();
    return S.query.toLowerCase().split(/\s+/).every(function (w) { return hay.indexOf(w) >= 0; });
  }
  function slotOrder(a, b) {  // the external spool first, then the AMS units, as the slot picker lists them
    function k(s) { return (/^ext/.test(s.slot) ? "0" : "1") + s.slot; }
    return k(a).localeCompare(k(b), undefined, { numeric: true });
  }
  var groups = {};
  function group(key, title, printer, spools, none) {
    var gr = groups[key];
    if (!gr) {
      gr = groups[key] = { h: el("h2"), n: el("span", { className: "sub" }), live: el("span", { className: "sub" }), ul: el("ul", { className: "cards" }), none: el("p", { className: "sub" }) };
      gr.node = el("section", { className: "group" }, el("div", { className: "row" }, gr.h, gr.live, gr.n), gr.none, gr.ul);
    }
    gr.node.className = spools.length > 1 || !printer ? "group wide" : "group";
    gr.h.textContent = title; gr.n.textContent = spools.length ? count(spools.length, "spool", "spools") : "";
    gr.ul.setAttribute("aria-label", title);
    if (printer) gr.live.setAttribute("data-live", printer.id);
    gr.none.textContent = none || ""; gr.none.hidden = !none; gr.ul.hidden = !spools.length;
    place(gr.ul, spools.map(function (s) { return spoolCard(s, key === "all"); }));
    return gr.node;
  }
  function renderSpools() {
    var act = active(), arch = S.spools.filter(function (s) { return s.archived; }), low = act.filter(function (s) { return state(s) === "low"; }).length,
        out = act.filter(function (s) { return state(s) === "out"; }).length, left = act.reduce(function (n, s) { return n + Math.max(0, s.remaining_g); }, 0);
    $("summary").textContent = !act.length ? "" : [count(act.length, "spool", "spools"), kg(left) + " left", low && low + " running low", out && out + " empty"].filter(Boolean).join(", ");
    $("add").hidden = !act.length;  // before that the start box holds the button
    $("start").hidden = act.length > 0 || !!S.open.add;
    paint($("start"), [arch.length > 0, S.printers.length > 0, S.note], function () {
      return [el("h2", {}, arch.length ? "All your spools are archived" : "Keep track of your filament"),
        el("p", {}, arch.length ? "Add a new spool, or restore one from the archive below." :
          "Add the spools you have and see how much is left on each." + (S.note ? "" : " Once a printer is added too, every print is taken off its spool.")),
        el("div", { className: "row" }, button(arch.length ? "Add a spool" : "Add your first spool", addSpool, true, "start-add"), S.printers.length ? null : button("Add a printer", addPrinter))];
    });
    $("newspool").hidden = !S.open.add;
    place($("newspool"), S.open.add ? [S.open.add.node] : []);
    $("tools").hidden = act.length <= 5 && !S.query;
    var shown = act.filter(matches), nodes = [];
    if (S.sort !== "location" && !$("tools").hidden) {
      shown.sort(S.sort === "left" ? function (a, b) { return a.remaining_g - b.remaining_g; } : function (a, b) { return a.label.localeCompare(b.label); });
      if (shown.length) nodes.push(group("all", S.sort === "left" ? "Least left first" : "By name", null, shown));
    } else if (act.length) {
      S.printers.forEach(function (p) {
        var here = shown.filter(function (s) { return s.printer_id === p.id; }).sort(slotOrder);
        if (here.length || !S.query) nodes.push(group("p" + p.id, p.name, p, here, here.length ? "" : "Nothing loaded. Use Load on a spool to put it in this printer."));
      });
      var rest = shown.filter(function (s) { return s.printer_id == null; });
      if (rest.length) nodes.push(group("none", "Not loaded", null, rest));
    }
    place($("groups"), nodes);
    $("nomatch").hidden = !S.query || shown.length > 0;
    paint($("nomatch"), S.query, function () { return [el("span", {}, "No spool matches \u201c" + S.query + "\u201d."), button("Clear search", function () { clearSearch(); render(); search.focus(); })]; });
    var hits = arch.filter(matches);
    $("archived").hidden = !hits.length;
    $("archived").querySelector("summary").textContent = "Archived (" + hits.length + ")";
    place($("archived").querySelector("ul"), hits.map(archivedCard));
  }

  // --- the Filaments and Printers tabs ---
  function managed(tab, list, title, about, addLabel, add, mode, rows) {
    var box = $(tab);
    if (!box.firstChild) {
      box._new = el("div", { className: "box", hidden: true }); box._none = el("p"); box._ul = el("ul", { className: tab === "filaments" ? "cards" : "list", "aria-label": title });
      box._extra = el("div");
      box._about = el("p", { className: "sub grow" });
      box.appendChild(el("div", { className: "top" }, box._about, button(addLabel, add, true, list + "new-" + mode)));
      [box._new, box._extra, box._none, box._ul].forEach(function (n) { box.appendChild(n); });
    }
    box._about.textContent = about;
    var o = S.open[list], fresh = o && o.id === "new" ? o.node : null;
    box._new.hidden = !fresh;
    place(box._new, fresh ? [fresh] : []);
    box._none.hidden = rows.length > 0 || !!fresh;
    place(box._ul, rows);
    return box;
  }
  function addSpool(filament) {
    selectTab("spools");
    var had = !!S.open.add;  // then what is typed stays
    if (!had) openPanel("add", "new", "addspool", active().length ? "add" : "start-add");
    if (typeof filament === "number") S.open.add.choose(filament);
    else if (had) focusIn(S.open.add.node);
  }
  function addPrinter() { selectTab("printers"); if (!isOpen("printer", "new", "addprinter")) openPanel("printer", "new", "addprinter", "printernew-addprinter"); }
  function renderFilaments() {
    var box = managed("filaments", "filament", "Filaments", "The kinds of filament you use. Each spool is of one of them.", "Add filament",
      function () { openPanel("filament", "new", "filament", "filamentnew-filament"); }, "filament", S.filaments.map(function (f) {
        var on = spoolsOf(f.id).filter(function (s) { return !s.archived; }), left = on.reduce(function (n, s) { return n + Math.max(0, s.remaining_g); }, 0);
        return card("filament", f.id, [f, on.length, left, openMode("filament", f.id)], function () {
          return [el("div", { className: "head" }, swatch(f.color_hex, true), el("div", { className: "grow" }, el("div", { className: "name", title: f.label }, f.label),
              el("div", { className: "sub" }, on.length ? count(on.length, "spool", "spools") + ", " + kg(left) + " left" : "No spool"))),
            el("div", { className: "actions", style: "margin-top:10px" }, button("Add spool", function () { addSpool(f.id); }), trigger("filament", f.id, "filament", "Edit"), trigger("filament", f.id, "dropfilament", "Delete"))];
        });
      }));
    box._none.textContent = "No filaments yet. They are also added on their own when you add a spool.";
  }
  function printerSub(p) {
    if (S.note) return p.driver === "bambu" ? "Bambu" : "PrusaLink, " + (p.host || "no address");
    if (p.driver === "bambu") return "Bambu, " + (p.serial ? "prints are tracked" : "prints are not tracked: it is not linked to a printer in the app");
    return "PrusaLink, " + (p.host || "no address") + (p.host && p.auth ? "" : ", prints are not tracked: " + (p.host ? "the password or API key" : "the address") + " is missing");
  }
  // Bambu printers of the app that were not added on their own, since they may be one that is listed.
  function unclearOffers() { return S.offers.filter(function (x) { return x.kind === "bambu" && !x.removed; }); }
  function unclearNotice(x, tab) {
    return el("div", { className: "box row warn" }, el("p", { className: "grow" }, x.name + " is connected in the app. Is it one of your printers here, or a new one?"),
      button("Choose", addPrinter, false, tab + "-choose-" + x.key), button("Ignore", function (e) { send(e.currentTarget, "ignore_found_printer", { key: x.key }, function () {
        refresh(function () { focusKey("tab-" + S.tab); say(x.name + " ignored. It stays under Add printer."); }); }); }, false, tab + "-ignore-" + x.key));
  }
  function renderPrinters() {
    var box = managed("printers", "printer", "Printers", S.note ? "The printers your spools are loaded in." : "Prints on these printers are taken off the loaded spools.", "Add printer", addPrinter, "addprinter", S.printers.map(function (p) {
      return card("printer", p.id, [p.name, printerSub(p), openMode("printer", p.id)], function () {
        return [el("div", { className: "head" }, el("div", { className: "grow" }, el("div", { className: "strong" }, p.name), el("div", { className: "sub" }, printerSub(p)),
            p.driver === "prusalink" ? el("div", { className: "sub", "data-live": p.id }) : null),
          el("div", { className: "actions" }, trigger("printer", p.id, "printer", "Edit"), trigger("printer", p.id, "dropprinter", "Remove")))];
      });
    }));
    box._none.textContent = "No printers yet." + (S.finds ? " Bambu printers signed in to the app are added on their own." : "");
    var unclear = unclearOffers();
    var off = [S.note, S.foundError, S.finds ? "" : "This build cannot read the printers of the app. Add them by hand."].filter(Boolean).join(" ");
    paint(box._extra, [unclear, off, isOpen("printer", "new", "addprinter")], function () {
      return [off ? el("p", { className: "box warn" }, off) : null].concat(isOpen("printer", "new", "addprinter") ? [] : unclear.map(function (x) { return unclearNotice(x, "printers"); }));
    });
  }
  var LIVE = { IDLE: "Ready", READY: "Ready", BUSY: "Busy", PRINTING: "Printing", PAUSED: "Paused", FINISHED: "Print finished", STOPPED: "Print stopped", ERROR: "Error", ATTENTION: "Needs attention" };
  var HELD = { PAUSED: "Paused", ATTENTION: "Paused", ERROR: "Error" };  // an open job that is not moving
  function liveText(p) {
    var l = p.live;
    if (p.driver !== "prusalink" || !p.host || !p.auth || !l) return "";
    return l.error || (!l.online ? "Offline" : l.percent != null ? (HELD[l.state] || "Printing") + ", " + l.percent + " %" : LIVE[l.state] || "Online");
  }
  function paintLive() {
    Array.prototype.forEach.call(document.querySelectorAll("[data-live]"), function (n) {
      var p = byId(S.printers, Number(n.getAttribute("data-live"))), t = p ? liveText(p) : "";
      if (n.textContent !== t) n.textContent = t;
    });
  }
  // ui_api.live_push: only the state texts change; a later render() shows it too.
  function showLive(m) { var p = byId(S.printers, m.printer_id); if (p) { p.live = m.live; paintLive(); } }

  // --- the Activity tab ---
  var EVENT = { job_started: "Started", job_finished: "Finished", job_failed: "Failed", job_cancelled: "Cancelled", job_lost: "Ended unseen", unknown_printer: "Not tracked" };
  var JOB = { running: "Printing", finished: "Finished", failed: "Failed", cancelled: "Cancelled" };
  // A print that only started asks nothing yet: its end comes as an event of its own.
  function needs(e) { return !e.done && e.event !== "job_started" && e.event !== "unknown_printer" && (e.manual || (e.unassigned || []).length > 0); }
  // The spools a print may still be charged to: loaded in its printer and not charged by it. When the slots it could not
  // charge are known, only what is in those now.
  function candidates(e) {
    var slots = e.unassigned || [], known = !e.manual && slots.length && !slots.some(function (x) { return /^\d+$/.test(x); });
    return loadedOn(e.printer_id).filter(function (s) {
      return !(e.deducted || []).some(function (d) { return d.spool_id === s.id; }) && (!known || slots.indexOf(s.slot) >= 0);
    });
  }
  function slotsOf(e) { return (e.slot_names || e.unassigned || []).map(shortSlot).join(", "); }
  // What a manual event used is unknown for every slot, so it asks about all loaded spools and names no slot.
  function question(e) { return "how much filament did it use" + (slotsOf(e) && !e.manual ? " from " + slotsOf(e) : "") + "?"; }
  function missing(e) {  // of a manual event: its slots that still have no spool
    var names = !e.manual ? [] : (e.unassigned || []).filter(function (x) {
      return !/^\d+$/.test(x) && !loadedOn(e.printer_id).some(function (s) { return s.slot === x; }); }).map(function (x) {
      return shortSlot((e.slot_names || e.unassigned)[e.unassigned.indexOf(x)]); });
    return names.length ? " No spool is loaded in " + names.join(", ") + "." : "";
  }
  function logged(e, id) {
    if (e.logged.indexOf(id) < 0) e.logged.push(id);
    var left = candidates(e).some(function (s) { return e.logged.indexOf(s.id) < 0; });
    e.done = e.manual ? !left && !missing(e) : e.logged.length >= Math.max(1, (e.unassigned || []).length);
  }
  function eventName(e) { return (e.job || "A print") + " on " + (e.printer || "a printer"); }
  function addEvents(evs) {
    evs.forEach(function (e) { e.seq = ++evSeq; e.at = new Date().toISOString(); e.logged = []; S.events.unshift(e); });
    S.events = S.events.filter(function (e, i) { return i < 30 || needs(e); });
    if (evs.length) tell(evs.map(function (e) { return eventName(e) + ": " + (EVENT[e.event] || e.event).toLowerCase() + "."; }).join(" "));
    refresh();  // spool amounts changed
  }
  function openCard(id, mode, opts) { clearSearch(); selectTab("spools"); if (byId(S.spools, id).archived) $("archived").open = true; render(); openPanel("spool", id, mode, "spool" + id + "-more", opts); }
  function openUse(id, e) { openCard(id, "use", { event: e, note: e.job }); }
  function settle(e) { e.done = true; render(); focusKey("tab-activity"); }
  function renderActivity() {
    var open = S.events.filter(needs), badge = $("badge");
    badge.hidden = !open.length;
    paint(badge, open.length, function () { return [document.createTextNode(open.length), el("span", { className: "vh" }, open.length === 1 ? " print needs your input" : " prints need your input")]; });
    var many = open.length > 3;
    var unclear = unclearOffers();
    paint($("notices"), [open.map(function (e) { return [e.seq, candidates(e).map(function (s) { return s.id; })]; }), unclear], function () {
      return unclear.map(function (x) { return unclearNotice(x, "spools"); }).concat((many ? [open] : open.map(function (e) { return [e]; })).map(function (es) {
        var e = es[0], on = candidates(e), direct = !many && on.length === 1 && !missing(e);
        return el("div", { className: "box row warn" }, el("p", { className: "grow" }, many ? open.length + " prints need your input: how much filament did they use?" : eventName(e) + ": " + question(e) + missing(e)),
          button(direct ? "Enter usage" : "Show", function () { if (direct) openUse(on[0].id, e); else { selectTab("activity"); focusKey("event" + e.seq); } }, false, "notice" + e.seq));
      }));
    });
    var none = !S.events.length && !S.jobs.length;
    $("noevents").hidden = !none;
    paint($("noevents"), [S.printers.length > 0, S.note], function () {
      return [el("h2", {}, "No prints yet"), S.note ? null : el("p", {}, S.printers.length ? "Prints started from this app appear here, with the filament they used." : "Add your printer, and the prints you start from this app appear here with the filament they used."),
        S.printers.length ? null : button("Add a printer", addPrinter, true)];
    });
    var names = S.spools.map(function (s) { return [s.id, s.label, s.printer_id, s.slot, s.archived]; });
    paint($("events"), [S.events, names], function () { return S.events.map(function (e) {
      var li = el("li", { className: needs(e) ? "warn" : "" }, el("div", { className: "row" }, el("span", { className: "strong grow" }, eventName(e)), el("span", {}, EVENT[e.event] || e.event), el("span", { className: "sub" }, when(e.at))));
      (e.deducted || []).forEach(function (d) {
        li.appendChild(el("div", { className: "row" }, el("span", {}, g(d.grams) + " of " + spoolName(d.spool_id) + (d.source === "estimate" ? ", estimated" : "")),
          byId(S.spools, d.spool_id) ? button("Check or undo", function () { openCard(d.spool_id, "history", {}); }, false, "event" + e.seq + "-" + d.spool_id) : null));
      });
      if (e.note) li.appendChild(el("p", { className: "sub" }, e.note));
      if (e.event === "unknown_printer") li.appendChild(el("div", { className: "row" }, button("Add printer", addPrinter)));
      if (!needs(e)) return li;
      var on = candidates(e), ask = question(e), row = el("div", { className: "row" });
      li.appendChild(el("p", {}, ask.charAt(0).toUpperCase() + ask.slice(1) + (on.length ? missing(e) : (missing(e) || " No spool is loaded there now.") + " Load the one it used on the Spools tab first.")));
      on.forEach(function (s, i) { row.appendChild(button((e.logged.indexOf(s.id) < 0 ? "Enter usage of " : "Enter more of ") + s.label + " (" + shortSlot(s.slot_label) + ")",
        function () { openUse(s.id, e); }, false, i ? "" : "event" + e.seq)); });
      row.appendChild(button("Nothing to enter", function () { settle(e); }, false, on.length ? "" : "event" + e.seq));
      li.appendChild(row);
      return li;
    }); });
    $("jobs").hidden = !S.jobs.length;
    paint(document.querySelector("#jobs tbody"), S.jobs, function () { return S.jobs.map(function (j) {
      return el("tr", {}, el("td", {}, j.name || ""), el("td", {}, j.printer), el("td", {}, JOB[j.state] || j.state), el("td", {}, when(j.started_at)), el("td", {}, when(j.ended_at))); }); });
  }
  // Python pushes {"push": "plan_check", "result": ...} (ui_api.plan_push) after a slice.
  function showPlanCheck(r) {
    var box = $("lastslice"), bad = false;
    if (!r) { box.hidden = true; return; }  // this slice could not be checked: the one before says nothing about it
    var list = el("ul", { className: "grow" }, el("li", { className: "strong" }, "Last slice" + (S.printers.length > 1 && r.printer ? ", on " + r.printer : "")));
    (r.slots || []).forEach(function (s) {
      var need = s.needed_g.toFixed(1) + " g", t;
      // A key of digits is a filament id: its printer slot is picked when the print is sent.
      if (/^\d+$/.test(s.slot)) t = "Filament " + s.slot + " needs " + need + ". Its slot is chosen when you send the print.";
      else if (s.spool_id == null) { bad = true; t = (s.label || s.slot) + " needs " + need + ", but no spool is loaded there."; }
      else if (!s.enough) { bad = true; t = "Not enough: " + s.spool + " needs " + need + ", only " + s.remaining_g.toFixed(1) + " g left."; }
      else t = s.spool + " needs " + need + ", " + s.remaining_g.toFixed(1) + " g left.";
      list.appendChild(el("li", {}, t));
    });
    place(box, [list, button("Dismiss", function () { box.hidden = true; document.querySelector("h1").focus({ preventScroll: true }); })]);
    box.className = "box row" + (bad ? " warn" : ""); box.hidden = false;
  }

  // --- tabs ---
  var TABS = ["spools", "filaments", "printers", "activity"];
  function selectTab(name) {
    S.tab = name;
    TABS.forEach(function (t) {
      var b = $("tab-" + t), on = t === name;
      b.setAttribute("aria-selected", String(on)); b.tabIndex = on ? 0 : -1; $(t).hidden = !on;
    });
  }
  TABS.forEach(function (t, i) {
    var b = $("tab-" + t);
    b.setAttribute("data-key", "tab-" + t);
    b.addEventListener("click", function () { selectTab(t); refresh(); });  // also reads the app's printers again
    b.addEventListener("keydown", function (e) {
      var to = { ArrowRight: (i + 1) % 4, ArrowLeft: (i + 3) % 4, Home: 0, End: 3 }[e.key];
      if (to === undefined) return;
      e.preventDefault(); $("tab-" + TABS[to]).focus(); $("tab-" + TABS[to]).click();
    });
  });

  // fresh: the data was just read again, so panels re-read what they show.
  function render(fresh) {
    if (!S.loaded) return;
    var had = document.activeElement, key = had && had.getAttribute("data-key");
    Object.keys(S.open).forEach(function (l) { var o = S.open[l]; if (o && !itemOf(o)) S.open[l] = null; });  // its item is gone
    Object.keys(S.open).forEach(function (l) { var o = S.open[l]; if (o && o.update) o.update(itemOf(o), fresh === true); });
    var vendors = ["Bambu Lab", "Prusament", "eSUN", "Polymaker", "SUNLU", "Fiberlogy"];
    S.filaments.forEach(function (f) { if (f.vendor && vendors.indexOf(f.vendor) < 0) vendors.unshift(f.vendor); });
    paint($("vendors"), vendors, function () { return vendors.map(function (v) { return option(v); }); });
    renderSpools(); renderFilaments(); renderPrinters(); renderActivity(); paintLive();
    if (had && had !== document.body && document.activeElement !== had) {  // rebuilt or moved: focus goes back
      if (had.isConnected) had.focus({ preventScroll: true }); else if (key) focusKey(key);
    }
  }

  ["PLA", "PETG", "ABS", "ASA", "TPU", "PA", "PC", "PVA"].forEach(function (m) { $("materials").appendChild(option(m)); });
  $("add").setAttribute("data-key", "add");
  $("add").addEventListener("click", addSpool);
  selectTab("spools");
  call("tracking_status", {}, function (r) {
    S.note = r.note || ""; S.finds = r.finds_printers !== false;
    $("tracking").textContent = S.note; $("tracking").hidden = !S.note;
    render();
  });
  refresh();
  // The app's own printer list is empty for the first seconds after its start.
  [5000, 20000].forEach(function (ms) { setTimeout(function () { refresh(); }, ms); });
})();
</script></body></html>
"""
