# Progress notes

Working log for the Lynx fork: what is done, how it was checked, what is open. Newest
state first; update it whenever a piece of work lands. The plan and the reasons behind it
are in [../PLAN.md](../PLAN.md).

Last updated: 2026-12-31.

## Where things stand

| Area | State | Checked how |
|---|---|---|
| Fork builds on Fedora 45 (GCC 16, CMake 4.3) | done | built; CLI slices a cube identically to stock 2.5 |
| GUI of our build, Bambu network plug-in, P1P connects | works | by hand (user), 2026-11-11, before the layout change |
| `lynx/core` inventory, preset export | done, reviewed | unit tests; exported preset sliced with the real CLI |
| Bambu LAN listener (`bambu.py`) | done, reviewed | unit tests on synthetic fixtures only |
| Spools plug-in: inventory tab | works in the app | by hand (user): tab shows, a filament was added |
| Spools: no silent eviction (server asks, Replace names the spool), remove a printer (hidden, history kept) | done, reviewed in 8 rounds | unit tests; Replace and Remove anyway clicked through in headless Chromium 2026-12-22 |
| Spools page, redesigned: tabs Spools, Filaments, Printers, Activity; spools as cards grouped by printer, with search and sorting; one Add spool form that can create the filament with the spool; weighing asks for a missing empty spool weight; archive with Undo and Restore; status messages; prints that need input shown as a badge and a notice | done, not reviewed | unit tests; main flows driven by mouse and keyboard in headless Chromium 2026-12-22 (dark and light, 600 to 1600 px, text contrast measured); not yet seen in the app (WebKitGTK) |
| Printers from the app (`found.py`): the app's Bambu printers (`orca.host.printers()`, C++, ours) are added by themselves; PrusaLink hosts of the printer presets are offered under Add printer | done, not reviewed | unit tests with a stub host; the page driven in headless Chromium with fake printers; not yet run against the real host |
| Per-layer statistics split by filament (C++) | done | Catch2 tests, CLI check |
| Slice plan + "enough filament?" check | done, reviewed | unit tests; not yet seen in the app |
| Print tracking through the host (deduct on finish, estimate on fail) | works | real P1S prints: deducted on finish (2026-12-03); a print cancelled at about layer 65 of 350 (2026-12-04) was charged an estimate of 42 g of 180 g |
| PrusaLink status driver (`prusalink.py`): read-only polling of `/api/v1/status` and `/api/v1/job` (Digest user `maker` or `X-Api-Key`, no proxy), the same events as `bambu.py`; recorder `tools/prusalink_record.py` | done, reviewed (6 rounds) | unit tests on synthetic replies built from the OpenAPI spec and Buddy/PrusaLink sources; no Prusa printer to test on |
| PrusaLink tracking: printer kind is the existing `printer.driver`; `password` / `api_key` columns (added on connect to older databases), write-only on the page (`auth` says which is set; cleared on removal or a switch to Bambu); `watch.Listeners` runs one `prusalink.listen` thread per printer with an address and a credential, restarted on change, stopped on removal; `Tracker.prusalink_event` starts, finishes and estimates; the printer editor has kind, address and sign-in. The plug-in starts the listeners from `on_load` through `orca.host.ui.call_after` (C++, ours), syncs them after each printer edit, stops them on unload, and hands each event to the tracker on the UI thread with `call_after` | done, not reviewed | unit tests: estimate math, migration, ui_api ops and that no secret comes back, tracker flows through the real driver with a scripted poller (finish, cancel at 40 %, lost at 99 %, late end, offline gap, restart), listener permission refusals; Catch2: `call_after` from a worker runs on the main thread as the plug-in, once, not after unload; runtime network approval saved per host; headless run 2026-12-18 against a fake PrusaLink server (Digest `maker`): on start the app asked once for `http://127.0.0.1/*` (requests only) and once for threads (rerun 2026-12-18 after review round 1: same result), then polled status and job without another prompt, and the tracker recorded `cube.bgcode` as finished (no plan: manual entry); after a restart, no prompt and polling resumed |
| Host API `device_status`, `slice_statistics`; plate index in events | done, reviewed | builds; not exercised in the app |
| Plug-in shipped with the app, installed at start-up | done, reviewed | Catch2 tests; headless run 2026-11-26: installed into a fresh datadir, enabled, Spools tab renders |
| AMS: filament -> tray mapping of a sent job reaches the plug-in (`slot_mapping` on `PrintJobStarted`) | works | real P1S + AMS print 2026-12-03, two filaments (`ams0-0`, `ams0-1`): plan had `slot_mapping`, each spool charged its own grams; job name from the printer matched the sent name |
| Filaments as a top-level tab (layout prototype) | works | headless screenshot 2026-11-26: tab shows the preset and its pages; **test script steps 2-11 not run** |
| Layout: merged Prepare tab — Preview's tab button hidden (a hidden button never takes the highlight, `Notebook::SetSelection`), a 3D \| Preview switch next to Slice on those two pages, Ctrl+Tab skips the hidden tab | done, reviewed (3 rounds) | headless run 2026-12-16: start on Home without the switch; preview, preview again, print settings, preview, prepare, filaments keep the right tab highlighted; the switch was not clicked (no click tool) |
| Layout: sidebar docked on the right on its own AUI layer; a sidebar saved on the left or floating is moved there once (`lynx_sidebar_right`, set when the layout is saved). Known gap: the CAD Design form's saved layout is not migrated | done, reviewed (3 rounds) | headless run 2026-12-16: default layout on the right; a saved left layout came back on the right after a restart |
| Layout: Print settings tab (TabPrint) and a process preset row under the sidebar's Process header; the sidebar keeps only per-object settings (no Global/Objects switch); option jumps go to the object page only when aimed at an object (`ParamsPanel::objects_intent`, reset after each jump); double-click on the empty canvas opens Print settings | done, reviewed (4 rounds) | headless run 2026-12-16: tabs switch, sidebar shows the row and the object list, idle CPU 0 %; search/jump routing and the edit button checked by reading only |
| Layout: Filaments and Printers as top-level tabs in `LynxSettingsTabs`; `ParamsDialog` no longer created (files kept identical to upstream) | done, reviewed (4 rounds) | `[LynxLayout]` unit tests; headless run 2026-12-15: tabs switch, leaving Filaments with unsafe temperature pairs warns and Back keeps the tab. Leave/enter hooks were dead before this (Plater's PAGE_CHANGING handler swallowed the event); fixed by binding after the Plater |
| Filament calibration wizard (Calibration menu; guided steps, Orca's tests, results into the filament preset, test settings restored) | done, reviewed (4 steps, 4–6 rounds each) | `[FilamentCalibration]` unit tests; GUI **not opened yet** (the MCP harness does not list the title bar's Calibration menu, and KWin's virtual display drops XTest input) |
| G-code substitutions (`gcode_substitutions`, ported from PrusaSlicer): find/replace rules on the generated G-code, edited in a dialog from Print settings > Others | done, reviewed | Catch2 tests; without rules the CLI writes the same G-code as before; headless run 2026-12-22: rules added, sliced, exported, reverted, kept by a preset and a 3mf |
| Dynamic fan speeds for overhangs (`enable_dynamic_fan_speeds`, `overhang_fan_speed_0..3`, ported from PrusaSlicer) | done, reviewed (2 rounds) | Catch2 tests; off, the CLI writes the same G-code as before (Marlin, P1S, MK4S); headless run 2026-12-22: fields, greying, dirty marks, saved preset, fan speeds in the exported G-code |
| Consistent surface slowdown (`cooling_slowdown_logic`, `cooling_perimeter_transition_distance`, ported from PrusaSlicer) | done, reviewed (2 rounds) | Catch2 tests; with uniform cooling the CLI writes the same G-code as before (Marlin, P1S, MK4S); headless run 2026-12-22 as above. |
| Layer cooling with arc fitting: the time estimate moved every arc by the `G92` offset once more, so short layers looked long enough and were not slowed down (`GCodeProcessor::process_G2_G3`) | done, reviewed | Catch2 tests, failing without the fix; CLI slices of a cylinder on a P1S |
| Upstream sync | merged upstream `098cfccad8` (80 commits) on 2026-12-22, all C++ and Python tests rerun and passing, OrcaSlicer's new in-app updater switched off (`offer_orca_releases`, docs/HLSD/updater.md); `23ae328e75` (9 commits) on 2026-12-15; `4d70f35586` (10 commits) and `db8237ecc7` (15) on 2026-12-14; before that `44305b1178`, `f11840579d` | app rebuilt on each side before the merge; Python and C++ tests not rerun after the merge |

## Commits on `lynx` (on top of upstream `3538f239c2`)

| Commit | What |
|---|---|
| `2a2ed8f0e8` | plan, settings map, `lynx/core`, first Spools plug-in |
| `47818599da` | plug-in review fixes (host passes a dict; dev server hardening; theme, focus) |
| `cce272292c` | per-layer statistics split by filament |
| `49143182b1` | `plan.py`, remaining-filament check in the page |
| `7b538ad657` | prototype: Filaments top-level tab |
| `9fb4da692d` | host functions, bundled plug-in, print tracker |
| `c1f0817007`, `57624e2d79` | AMS filament-to-tray mapping on `PrintJobStarted`; only for project plates |
| `11b56206b4` | merge of upstream main (460 commits) |
| `67f297f267` | general calibration procedure (`calibration.md`) |
| `d679c75d53`, `1476ecf80a` | Spools: no external-spool guess with an AMS; slot dropdown from what the printer reports, Bambu slot names |
| `7860570b51` | merge of upstream main (153 commits; new header-only dep AsyncMqtt) |
| `7576316295`, `7f7f96cabd` | merges of upstream main (109 and 15 commits) |
| `2bbac1a305` … `35a4cc3299` | statistics: per-layer split scaled to the billed filament on cooling-tube printers |
| `7d249585f1` … `f261505612` | Spools: offline printers, two filaments on one tray, slot picker rework, eviction guard, remove a printer |

## How to build, run, test

- Build: `./build_linux.sh -s -j 12` (add `t` for tests; owner's choice, 16 threads, 31 GB). Unlimited parallelism ran out of
  memory once. Never run two builds at the same time; they share `build/`.
- Run: `build/package/orca-slicer` from the repo root. `build/orca-slicer` one level up is
  a different script and does not work.
- Install for daily use: `lynx/install-local.sh` copies `build/package` to
  `~/.local/opt/LynxSlicer`, adds a "LynxSlicer" menu entry and a `lynxslicer` command. Rerun
  after each build; the copy keeps a build in progress from breaking the installed app.
- First start shows a small "Do you want to continue?" dialog about the TLS certificate
  store before the splash screen; it can hide behind other windows. Tick "Remember my
  choice".
- Our build's data folder is `~/.config/LynxSlicer`; the first start copies `~/.config/OrcaSlicer` into it
  (`migrate_orca_datadir` in `GUI_App.cpp`; logs, cache and locks stay behind, `OrcaSlicer.conf` becomes
  `LynxSlicer.conf`). To redo it, delete `~/.config/LynxSlicer`.
- Python tests: `cd lynx/core && uv run -q --with paho-mqtt python3 -m unittest discover -s tests`.
- C++ tests: `ctest --test-dir build/tests/<suite>`; ours are in `fff_print`
  (`-L GCodeStatistics`) and `slic3rutils` (`[PluginFsUtils]`).
- Page without the app: `cd lynx/core && uv run python ../plugin/dev_server.py`.
- The CLI writes `result.json` into its working directory; run it from a scratch folder.
- GUI checks without touching the desktop: upstream's MCP harness. With `ORCA_MCP_SESSION`
  pointing at a scratch file, `python3 tools/mcp/orca_mcp.py launch --headless kwin --vendor BBL
  --printer "Bambu Lab P1P@0.4" --datadir <scratch> --bin build/package/orca-slicer`, then
  `call view_set '{"tab":"filaments"}'`, `screenshot out.png`, `call plugin_list`, and `stop`.
  The Spools page id is `plugin.lynx_spools.Spools`. See `tools/mcp/README.md`.
- Syncing upstream: `git fetch upstream main`, `git merge upstream/main` (merge, never rebase:
  `lynx` is public). When upstream changes a dependency's patch, delete that dependency's
  `deps/build/dep_<Name>-prefix` before `./build_linux.sh -d`, or the patch step fails.
  `remote.upstream.promisor` must stay `true`: the clone started partial and some old
  objects are fetched on demand.

## Things learned that are easy to forget

- NVIDIA on Wayland runs on Mesa's zink (the launcher forces it, from upstream). With an empty Mesa shader cache,
  as after each Mesa update, zink's shader-object path draws no toolpaths in Preview until the app is restarted
  (2026-12-30, Mesa 26.3.3). The launcher sets `ZINK_DEBUG=noshobj`, which fixes it. Reproduce with
  `MESA_SHADER_CACHE_DISABLE=true` and the harness on headless KWin with `GDK_BACKEND=wayland`; through XWayland,
  the harness's default, zink draws an empty canvas. `ZINK_DISABLE_OVERRIDE=1` runs on NVIDIA's own GL.
- Window identity on Linux: `SetClassName("lynxslicer")` (`GUI_App::init_app_config`) sets the Wayland app id, and
  the entry `install-local.sh` writes is named after it (`lynxslicer.desktop`). The default was the binary's name,
  `orca-slicer`, the same as OrcaSlicer's, so KDE showed the Flatpak OrcaSlicer's name and icon. KDE also matches the
  program's file name, so that entry keeps `StartupWMClass=orca-slicer`; with `lynxslicer` there OrcaSlicer's still won
  (checked with KDE's own TasksModel in a nested KWin). The packaged entries have the window id. The program name stays `orca-slicer`: WebKit
  keeps the web pages' data under it (`~/.local/share/orca-slicer`).
- Main tab events: wx calls the last bound handler first, and Plater's PAGE_CHANGING handler does not pass
  the event on, so ours is bound after `new Plater` and only validates there (it can veto); what leaving a
  settings page does runs on PAGE_CHANGED, so a switch Plater vetoes (Device without the network plug-in)
  leaves the edit alone. `LynxSettingsTabs` copies what `ParamsDialog`'s Popup and close handler did: on
  each upstream merge, diff upstream's `ParamsDialog.cpp` against it, since git will not flag the drift.
- GUI tests (curve editor, MCP dialogs) open real windows: run ctest under `xvfb-run` with
  `WAYLAND_DISPLAY` unset. Under Xvfb one MCP dialog test (`[x] Remember my choice`) fails on layout.
- The rename (2026-12-14): `SLIC3R_APP_NAME` and `SLIC3R_APP_KEY` are `LynxSlicer` (`version.inc`), so the
  data folder, the app config file, window titles and the G-code header say LynxSlicer. Kept on purpose:
  the gettext catalog (`SLIC3R_TRANSLATION_DOMAIN`, `OrcaSlicer.mo`), the 3MF identity tags
  (`BambuStudio-…` and `OrcaSlicer`, which Orca and Bambu Studio use to read projects), the binary name
  `orca-slicer`, the macOS bundle name, user agents and client ids sent to other services, and messages
  meant for developers (MCP, Python API). Translated strings are renamed at run time by
  `I18N::rebrand`, which leaves "Orca Cloud", "Orca Cube" and other capitalised "Orca …" names, file
  names and URLs alone; so neither the msgids nor the catalogs differ from upstream's. Text about
  OrcaSlicer itself (its history, origin and copyright in the About dialog) skips the rename
  (`translate_about_orca`), so LynxSlicer never claims Orca's record. `SLIC3R_APP_FULL_NAME` and
  `GCODEVIEWER_APP_NAME` (`libslic3r.h`) follow `SLIC3R_APP_NAME`. The plug-in audit denies
  `OrcaSlicer.conf` as well as `LynxSlicer.conf`, since upstream's folder keeps its copy.
- The logos are generated: `python3 lynx/branding/generate.py` writes every logo file over upstream's,
  under the same names, from `lynx/branding/mark.svg`. Rerun it if an upstream merge brings a logo back.

- The plug-in host hands `on_message` a parsed dict, not a JSON string.
- Page handlers run on the UI thread; lifecycle events run on the thread that fired them
  (`PrintJobStarted` and `UploadStarted` on a worker). SQLite only from the UI thread (the plug-in's one
  connection). `post_message` itself is thread-safe in the host (`PagesPluginCapability` takes a mutex and the
  page `CallAfter`s), but before the tab is first shown there is no page and the message is dropped.
- `orca.host.ui.call_after(fn)` (ours, `PluginHostUi.cpp`) is how a plug-in thread reaches the UI thread: it queues
  `fn` with `wxTheApp->CallAfter` and returns True, or False when the plug-in is unloading or the app is closing. `fn`
  runs once under the GIL, in the plug-in's audit scope (plug-in key and capability of the caller), exceptions logged.
  Its lifetime is the "call_after lifetime" bullet below. Stock OrcaSlicer has no `call_after`: there the plug-in logs one
  line and does not poll PrusaLink printers.
- Permissions: the plug-in declares none (a declared `threading` would prompt every Bambu-only user and a No would
  stop the plug-in loading). For a PrusaLink printer with an address and a credential, `Listeners.sync` (UI thread)
  first raises the poll's own audit event (`sys.audit("urllib.Request", ...)`) so the host asks there, modally, and
  then starts the thread (the threading prompt, once). Our `PluginAuditManager` change asks for and saves an http(s)
  request as the request grant `scheme://host/*`: requests to every path and port of that host, but no raw socket
  (a declared `scheme://host` keeps covering sockets); upstream saves the exact URL, which would have asked once per
  path. The prompt has its own wording for it. A No is shown on the printer ("not allowed") and asked again after the
  printer is edited and saved (`sync(retry=...)`) or the app restarts. A grant removed later ends that printer's
  listener with the same message (the driver ends on any `PermissionError` instead of treating it as offline).
- `call_after` lifetime: each call records its plug-in instance (a generation per key, moved on by
  `PluginHostUi::plugin_unloading`, which `PluginManager::unload_plugin` calls at once, and by a load that does not
  commit); a call of an earlier instance is dropped when it would run. The retirement and the unload mark are taken
  inside the `PluginManager` lock that clears the loaded state, and the owner's state is read in one query
  (`plugin_load_phase`), so neither an overlapping load nor a load committing between two queries loses a call. Calls queued while the plug-in loads are
  parked and posted by the load worker (`PluginHostUi::plugin_load_finished`, before it releases the load slot), so
  nothing polls. Unload (`plugin_unloading`) disables the calls bound so far and marks the point a later UI teardown of that key
  stops at, so a reload's calls survive the old instance's posted teardown. Not covered: a thread of the old
  instance still running after its `on_unload` and calling during the next load is taken for the new instance.
- Listeners: `sync` marks printers being asked about; a sync nested in the modal prompt records the latest rows and
  retries, and once the prompt is answered a printer removed or changed meanwhile is not started with its old
  settings (the latest rows are synced again). A listener whose thread has ended (wrong password, revoked grant, an
  error) is restarted on the next sync.
- The Plugins dialog's Permissions tab accepts and keeps `scheme://host/*` (request-only) network entries, and its
  guidance says which entries cover sockets.
- Print host uploads: `UploadStarted`/`UploadFinished` carry `upload_name` (ours), the file's name on the printer. The
  tracker pends the plan for exactly that file: a PrusaLink job takes it only when its file name is the same
  (extension and case aside); an unknown name never matches. The pending upload is not bound to a printer (the
  upload names none): the first matching PrusaLink job on any printer within 30 minutes takes it. With "slice all"
  on a multi-plate project the pending plan is the plate sliced last, not necessarily the uploaded one. A job
  cancelled or lost at 0 % (heating) is charged nothing.
- PrusaLink's percent is of the print time (M73 P): plans keep `layer_time_s` (cumulative layer times from the
  statistics), and a cancel or loss is read off the layers at that share of the time; plans from before fall back
  to the share of the grams.
- Orca's print host upload (PrusaLink, OctoPrint, ...) fires `UploadStarted` with the temporary file's name
  (`.LynxSlicer.upload.xxxx`), no printer and no plate; `upload_name` is the name on the printer. The tracker pends
  the plan of the plate sliced last, and a print whose file name equals `upload_name` (extension and case aside)
  takes it.
- `PrintStateChanged` fires on state changes (and on a new job id), not per layer. The
  layer is read with `device_status` at that moment; when the printer gives none, the
  plug-in asks for manual entry instead of guessing.
- Bambu AMS mapping: the send dialog builds `PrintParams::ams_mapping2` (`SelectMachine.cpp`
  `get_ams_mapping_result`), one `{ams_id, slot_id}` per filament preset, 0-based (statistics
  id = index + 1). External spool: ams_id 255 (254 = second nozzle's), slot_id 0. Not mapped:
  255/255 (the old `ams_mapping` array uses -1 for both unmapped and external, so it cannot
  be used). AMS and AMS HT: ams_id and tray id as in `device_status` (`ams<a>-<t>`). The
  naming lives in `DevMappingUtil::slot_name`, shared with `device_status`. The printer also
  reports `print.mapping` (uint16 `ams_id << 8 | slot_id`, 0xFFFF unmapped) into
  `MachineObject::print_job_filament_mapping`; nothing uses it yet, and it is firmware
  dependent. A print of a file from the printer's storage, or a calibration job, is not
  one of the project's plates: `PrintJobStarted` then carries plate index -1 and no
  mapping, so the tracker attaches no plan and asks for manual entry. On firmware
  without AMS-mapping support the dialog may leave a stale tray in `ams_mapping2`
  (`SelectMachine.cpp` ~1342); unconfirmed, not handled.
- Found printers (`found.py`), on the UI thread: `sync` runs when the page reads its data and before the tracker looks at a
  slice or a print state, so the first print of a new printer is tracked. Serials are compared trimmed and without case
  (`inventory.serial_key`); a stored one is rewritten only to the app's spelling, which `device_status` needs. An unknown
  device is added by itself unless it could be a printer that is already here: some Bambu printer has no serial, or one
  of the same name has another serial or was removed. Then the page asks (Link to / Add as new / Ignore). The one device
  with the name of the one printer without a serial is linked by itself, but only if two reads at least 10 s apart agree,
  since the device list fills in steps. A removed printer's serial, or one the user cleared, goes into the table
  `ignored_printer`: offered, never added by itself. `held_printer`: may be a printer removed without a serial, still asked about. PrusaLink presets are only offered; on a click Python copies the
  credential from the preset into the database, and it never reaches the page. A preset whose user is not `maker` gives
  no password.
- The "enough filament?" check with several printers is for the one at the edited printer preset's address, else the Bambu
  printer selected in the device list (`found.current_printer`); unclear means no check, and the page's box is cleared.
  What a print is charged to never depends on that choice.
- The page's edit forms send only what the user changed; untouched fields follow the stored data while a form is open.
- The page's `render()` may run at any time (a push, a search): a card's face is repainted only when its data changed, and
  an open panel is one DOM node that stays until it is closed, so drafts, focus and an open question need no restoring.
  The host styles bare elements after the page's own sheet, hence the `body` prefix in its rules; `dev_server.py?theme=`
  emulates that.
- Spools never evicts a spool from a slot without asking: `add_spool`/`assign_spool` raise a
  `Conflict` (reply `conflict: true`, `held_id`); the page resends with `replace = held_id` and the server evicts
  only that spool. Removing a printer with a job stuck as running works the same way (`end_running`).
  A removed printer is `archived` with its serial cleared; `inv.list_printers` hides it, `_live_printer`
  refuses it, jobs keep its name.
- Since upstream #18260 the processor bills only filament pushed past the nozzle on printers that park
  it in a cooling tube (non-Bambu single-extruder multi-material, Type 2 tower, ramming): the moves'
  E there is about 3x the plastic. `GCodeStatistics.cpp` scales each filament's layers to the bill.
  The summary's and layers' "features" are still the raw moves (upstream's).
- Statistics `layers[i]` is printer layer `i + 1` (`M73 L`). Flush at filament changes has
  no layer in the data; `plan.py` spreads it in proportion to extrusion.
- A user filament preset needs its `.info` sidecar and must inherit from an existing
  system preset. A plug-in cannot create presets through the API.
- The bundled plug-in is synced into `orca_plugins/lynx_spools` using a manifest
  (`.bundled_files`). A folder without that manifest is treated as the user's own and
  never touched, so a hand-made copy there blocks updates.
- Stock OrcaSlicer 2.5 lacks our host functions: there the plug-in is an inventory only.
- GitHub: a fork of a public repository cannot be private. `origin` is the public fork;
  `upstream` has its push URL disabled on purpose. The old private repository is
  `LynxSlicer-old`.
- A code graph of `src`, `lynx` and `tests` (not `resources`, `deps_src`: 19 000 profile and
  library files) is in `graphify-out/` (ignored by git); ask it with `graphify query "..."`.
  Rebuild with `/graphify` and choose that scope; the graph needs Python 3.13 (the uv tool
  was reinstalled on it because the system Python 3.15 has no tree-sitter wheels).

## Open

The general calibration procedure (basis for the wizard) is in [calibration.md](calibration.md).
The owner's own results are kept outside the repository.

To check by hand:
- Filaments tab (main risk: which filament slot edits go to with two or more filaments):
  1. Tabs read Home, Prepare, Preview, Filaments, Device; Filaments shows the page tree
     and settings, without a Global/Objects bar.
  2. Change the nozzle temperature: preset shows as modified and can be saved.
  3. With two or more filaments: edit in the tab, change filament 1's preset in Prepare,
     return. No crash; note which slot later edits go to.
  4. The edit button next to filament 2 opens the tab on that filament; picking another
     preset there shows up in slot 2.
  5. First-layer temperature 40 °C away from the other layers, then click Prepare: the
     temperature check appears; "Back" stays, "Continue" leaves; Ctrl+Tab warns once.
  6. Search "Nozzle temperature" in Prepare opens the Filaments tab on that option.
  7. The printer edit button still opens the printer dialog.
  8. Switching the mode changes the options shown in the tab.
  9. Dark mode: the tab is dark.
  10. A changed nozzle temperature appears in the sliced G-code.
  11. Filament manager → edit a preset → Edit opens the tab with the combo disabled;
      leaving the tab reopens the edit dialog.
- AMS print (two filaments checked 2026-12-03). Still to check: one tray without a spool is
  listed as unassigned; cancel with two or more spools gives per-spool estimates (single-spool
  cancel checked 2026-12-04). Also check: external spool only (`ext`), AMS HT
  (slot name `ams128-0`?), a filament left unmapped, a print started from the SD card (must
  not take the project's plan), the job's `plan_json` has `slot_mapping`.
- Record real traffic with `lynx/core/tools/bambu_record.py` to replace synthetic fixtures.

Create Filament dialog bugs (seen 2026-12-02) fixed 2026-12-14 in `CreatePresetsDialog.cpp`, upstream has them
too: printer list background in dark mode (checkboxes were the colour of the panel), clickable printer
names, one entry per printer with the most specific preset as its base (one naming the printer before a
generic template), hidden system presets offered as bases when they name a visible printer. Not seen in the
app yet. The Create Printer dialog uses the same #EEEEEE list panel and probably has the same dark-mode issue.

## Handoff 2026-12-17 (owner continues on a laptop)

State on `lynx` after this push:
- Installed on the desktop: `1b360f62b6` (layout steps 1-6). `install-local.sh` now repackages
  (`build/src/build_linux_image.sh`) before copying; before 2026-12-16 every install silently copied
  a stale package from 2026-12-15 12:25. The legend commit and the canvas view buttons are NOT installed
  yet (the app was running).
- Committed and reviewed: preview legend on the top left, right of the plate list (`8a8af4a8f1`).
- 3D | Preview switch in the canvas, bottom-left above the navigator (`GLCanvas3D::_render_view_switch`,
  icons `resources/images/canvas_view_*.svg`, `LynxSettingsTabs::select_view`): reviewed in four rounds
  and fixed (`c3bf12a0b8`, 2026-12-18); clicked both ways headless on the laptop. Dark mode icons
  looked at on 2026-12-22. Not checked: Windows DPI. Not installed on the desktop yet.
- Owner feedback 2026-12-17 on the build: 3D|Preview location should be PrusaSlicer's (done above);
  legend on the left (done); preset edit button, option search, Edit Filament flow all work; the Bambu
  "debugger found" dialog did not come back.

Multi-account Bambu (owner wants printers from two cloud accounts at once; LAN mode and two windows
rejected; Handy device sharing not available):
- Orca hard-wires one plugin agent (`BBLNetworkPlugin` singleton, one DeviceManager/UserManager).
- Test program `lynx/tools/bambu_two_sessions/` (build.sh; g++ only, not part of the app). Smoke result:
  one loaded .so gives the SAME agent twice; two file copies of the .so loaded from different paths give
  two independent agents (create/start/destroy clean, no anti-debug refusal). Not yet run logged in.
- Signed in, 2026-12-30: passed. `lynx/tools/bambu_two_sessions/test.sh login`, then `run` (10 minutes): both accounts
  signed in and connected to the cloud in one process, each listed and followed its own printer (about
  298 messages each), `wrong_agent` 0 for both, clean shutdown. The plug-in needs `SSL_CERT_FILE` for HTTPS (`rc=-11,
  http=0` without it); the app sets it. The sign-in page's cookies are shared between data folders, so account B signs
  in with its own `XDG_DATA_HOME`; the app will need the same separation. Not tested: hours of running and token
  refresh, sending a print, the camera, signing out of one account.
- Next: design. Orca's side is still one agent (`BBLNetworkPlugin` singleton); one library copy and one agent per
  account, calls routed by the printer's id. Fragile across plug-in updates. Never patch the closed plugin.
- Step 1b (read-only extra accounts, `LynxBambu*` in `src/slic3r/Utils/`; plan in
  `docs/superpowers/multi-account-plan.md`): done; the owner sees both real printers in the app (2026-12-30).
- Step 2 (control and camera): commands, device certificate, camera and file URLs, error snapshots, rename and task
  lookup go through the printer's own account; reviewed (2 rounds), tests pass against the fake plug-in; light,
  signed query and camera work on account B's real printer, but see the next point.
- Step 3 (printing): `start_print` and `start_sdcard_print` go through the account the printer belongs to; for an extra
  that is its helper process. A print is never repeated by itself, also when the helper dies. Send to Printer uses the
  cloud tunnel. Still refused for an extra's printer: LAN printing and upload, bind, unbind, model ratings (they would
  be sent as the main account). By hand on 2026-12-31: a print through account B's printer, stopping it and cancelling
  an upload work, and a print on the main account's printer too. Found then, fixed, and confirmed by the owner the same day:
  - selecting an extra's printer again left its page empty (`select()` now reports the printer as connected, so the app
    asks for its status);
  - a click made while a cancelled upload was ending landed on Send and started the print again (Orca's own bug, it hit
    the real printer): Send is ignored for 1 s after a cancel, and closing the dialog while the file is prepared acts as Cancel;
  - the send dialog preselects a printer of the preset's model when the selected one is of another model.

- Two agents in one process do not work fully (2026-12-30): only the agent created last can ask for a camera address or
  send accepted signed commands; `create_agent` in the second library copy is enough to break the first (camera 403,
  signed commands `0502-400C`), in either order, also when both are created before either starts, and destroying the
  second does not help. Status, light and device lists keep working, which is why step 1 looked fine. Not the cause:
  `X-BBL-Device-ID`, the working directory, the server. Two processes work (checked by the owner, both cameras).
  Reproduce with `lynx/tools/bambu_two_sessions/test.sh signed`; the test needs `pushall` and `get_access_code` after
  connecting, else the plug-in only says `wait_info`. In the test tool signed queries fail even alone (`0502-400A`),
  so only its camera result counts.
- Step 2b: each extra account's plug-in runs in a hidden helper process, `LynxBambuHelper` (the app's own binary with
  `--lynx-bambu-account`, CBOR over stdin/stdout). It fills a `BBLNetworkPlugin`'s function table, so the agents and the
  routing are unchanged. A dead or hung helper is replaced; it ends with the app's pipe. Reviewed (2 rounds). By hand on
  2026-12-30 with both accounts: both cameras, light and the signed `extrusion_cali_get` work on both printers. Not run
  on Windows or macOS.

Working rules learned this session: builds as `nice -n 19 ionice -c3 cmake --build build --config
Release --target OrcaSlicer -- -j 8`, one at a time (a -j 12 + LTO build froze the desktop); GUI tests
under `env -u WAYLAND_DISPLAY xvfb-run -a ctest ...`; the MCP harness (`tools/mcp/orca_mcp.py`, `--xvfb`)
can slice (`object_add_handy_model`, `plate_slice --wait`) and click ImGui items (`widget_click`).

Not done yet:
- Re-check by hand after the rename: the Bambu network plug-in loads and the P1P connects; the data
  folder was copied (presets, login, Spools database); Moonraker still reads thumbnails and metadata
  from our G-code (it now says "generated by LynxSlicer").
- Layout: done (docs/HLSD/lynx-layout.md); the optional tree-left / page-right arrangement in the tabs is not.
- PrusaLink, as built: finished = the full plan; cancelled or lost = `finish_job(last_percent=)`, the middle of
  the band up to the next whole percent, as a share of the print time along `layer_time_s`, each filament read off
  its `by_layer_g` there (an older plan without layer times: as a share of all the plan's grams, where the summed
  cumulative `by_layer_g` reaches it); a `job_lost` at 99 % or more with at most 5 minutes left (or unknown) charges
  nothing and asks "did it finish?" with the full use per slot (with no plan: "usage unknown"); a percent unknown
  (app restarted before the end) asks. A late end with a job id ends only a running job stored with that id. Ends that are not late follow the driver's open job
  (MK3 id changes); a late end with no job id ends the printer's only running job, with an id only that job.
  One spool holder per PrusaLink printer (`ext`); MMU3 and XL tools are not modelled. Credentials are stored in
  `spools.sqlite3` in the plug-in's storage: the host has no secret store, and every plug-in can read the data
  folder. The page follows a printer's live state: `watch.Listeners(changed=)` -> `call_after` ->
  `ui_api.live_push`, only when it changes (whole percent), updating just that row's text. Clicked through
  in the app headless on 2026-12-22 against a fake server: add (both prompts), 12 to 47 to 80 %, paused, offline, rename,
  the question before deleting a printer with a job running. Not done: a real Prusa
  printer.
- Multi-account Bambu (see the handoff above).
- macOS packaging rule for the plug-in is written but untested.

Idea, waiting for the owner's CMYW spools (Bambu PLA Basic bundle): colour mixing is already in
upstream (Add Mixed Filament, `MixedFilamentDialog.cpp`; measured recipes in
`resources/filament_mixing/standard_color_recipes.json`, 2-3 components, 5 % steps, min 20 %).
First print a swatch plate from the existing recipes; then maybe 4-component mixes (dialog caps at
3, slicing looks generic, unverified) and a swatch-photo calibration for the owner's spools.

Before publishing a Windows installer: `packaging/windows/orca-slicer.nsi` uses OrcaSlicer's name and registry
key and removes the install recorded there, so it would replace a user's OrcaSlicer. Rename both first.

Decisions waiting for the owner:
- Default branch of the fork: `main` (plain OrcaSlicer) or `lynx`.
- Commit author e-mail is visible in the public repository.
- Which of the 32 settings still missing to port next (settings-map.md).
