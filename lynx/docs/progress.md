# Progress notes

Working log for the Lynx fork: what is done, how it was checked, what is open. Newest
state first; update it whenever a piece of work lands. The plan and the reasons behind it
are in [../PLAN.md](../PLAN.md).

Last updated: 2026-12-15.

## Where things stand

| Area | State | Checked how |
|---|---|---|
| Fork builds on Fedora 45 (GCC 16, CMake 4.3) | done | built; CLI slices a cube identically to stock 2.5 |
| GUI of our build, Bambu network plug-in, P1P connects | works | by hand (user), 2026-11-11, before the layout change |
| `lynx/core` inventory, preset export | done, reviewed | unit tests; exported preset sliced with the real CLI |
| Bambu LAN listener (`bambu.py`) | done, reviewed | unit tests on synthetic fixtures only |
| Spools plug-in: inventory tab | works in the app | by hand (user): tab shows, a filament was added |
| Spools: no silent eviction (server asks, Replace names the spool), remove a printer (hidden, history kept) | done, reviewed in 8 rounds | unit tests; page JS only `node --check`ed, **not clicked through** |
| Spools page: edit and delete filaments, edit and remove printers (one Printers list; no history = deleted, history = hidden) | done | unit tests; their half driven in headless Chromium 2026-12-14; merged page only `node --check`ed; not yet seen in the app |
| Per-layer statistics split by filament (C++) | done | Catch2 tests, CLI check |
| Slice plan + "enough filament?" check | done, reviewed | unit tests; not yet seen in the app |
| Print tracking through the host (deduct on finish, estimate on fail) | works | real P1S prints: deducted on finish (2026-12-03); a print cancelled at about layer 65 of 350 (2026-12-04) was charged an estimate of 42 g of 180 g |
| PrusaLink status driver (`prusalink.py`): read-only polling of `/api/v1/status` and `/api/v1/job` (Digest user `maker` or `X-Api-Key`, no proxy), the same events as `bambu.py`; recorder `tools/prusalink_record.py`. Not wired into the tracker or the page yet | done, reviewed (6 rounds) | unit tests on synthetic replies built from the OpenAPI spec and Buddy/PrusaLink sources; no Prusa printer to test on |
| Host API `device_status`, `slice_statistics`; plate index in events | done, reviewed | builds; not exercised in the app |
| Plug-in shipped with the app, installed at start-up | done, reviewed | Catch2 tests; headless run 2026-11-26: installed into a fresh datadir, enabled, Spools tab renders |
| AMS: filament -> tray mapping of a sent job reaches the plug-in (`slot_mapping` on `PrintJobStarted`) | works | real P1S + AMS print 2026-12-03, two filaments (`ams0-0`, `ams0-1`): plan had `slot_mapping`, each spool charged its own grams; job name from the printer matched the sent name |
| Filaments as a top-level tab (layout prototype) | works | headless screenshot 2026-11-26: tab shows the preset and its pages; **test script steps 2-11 not run** |
| Layout: merged Prepare tab — Preview's tab button hidden (a hidden button never takes the highlight, `Notebook::SetSelection`), a 3D \| Preview switch next to Slice on those two pages, Ctrl+Tab skips the hidden tab | done, reviewed (3 rounds) | headless run 2026-12-16: start on Home without the switch; preview, preview again, print settings, preview, prepare, filaments keep the right tab highlighted; the switch was not clicked (no click tool) |
| Layout: sidebar docked on the right on its own AUI layer; a sidebar saved on the left or floating is moved there once (`lynx_sidebar_right`, set when the layout is saved). Known gap: the CAD Design form's saved layout is not migrated | done, reviewed (3 rounds) | headless run 2026-12-16: default layout on the right; a saved left layout came back on the right after a restart |
| Layout: Print settings tab (TabPrint) and a process preset row under the sidebar's Process header; the sidebar keeps only per-object settings (no Global/Objects switch); option jumps go to the object page only when aimed at an object (`ParamsPanel::objects_intent`, reset after each jump); double-click on the empty canvas opens Print settings | done, reviewed (4 rounds) | headless run 2026-12-16: tabs switch, sidebar shows the row and the object list, idle CPU 0 %; search/jump routing and the edit button checked by reading only |
| Layout: Filaments and Printers as top-level tabs in `LynxSettingsTabs`; `ParamsDialog` no longer created (files kept identical to upstream) | done, reviewed (4 rounds) | `[LynxLayout]` unit tests; headless run 2026-12-15: tabs switch, leaving Filaments with unsafe temperature pairs warns and Back keeps the tab. Leave/enter hooks were dead before this (Plater's PAGE_CHANGING handler swallowed the event); fixed by binding after the Plater |
| Filament calibration wizard (Calibration menu; guided steps, Orca's tests, results into the filament preset, test settings restored) | done, reviewed (4 steps, 4–6 rounds each) | `[FilamentCalibration]` unit tests; GUI **not opened yet** (the MCP harness cannot reach the main menu) |
| Upstream sync | merged upstream `23ae328e75` (9 commits) on 2026-12-15; `4d70f35586` (10 commits) and `db8237ecc7` (15) on 2026-12-14; before that `44305b1178`, `f11840579d` | app rebuilt on each side before the merge; Python and C++ tests not rerun after the merge |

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
  (`PrintJobStarted` on a worker). SQLite and `post_message` only from the UI thread.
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
- Committed, review NOT finished: the 3D | Preview switch moved from the top bar into the canvas,
  bottom-left above the navigator (`GLCanvas3D::_render_view_switch`, icons
  `resources/images/canvas_view_*.svg`, `LynxSettingsTabs::select_view`). Built and checked headless:
  `widget_click` on Preview/3D switches pages, Prepare stays highlighted. Next: run the three reviews
  (Opus, Sonnet, Haiku) on that commit, fix, then install. Not checked: dark mode icons, Windows DPI.
  Sonnet's review (done) found: with the 3D navigator hidden, the section-view panel opens upward from
  x=10 and covers the switch (fix: raise `section_panel_pos.y` by the switch height + spacing when
  `view_switch_shown()` and the navigator is off); and `_u8L("3D")` in `_render_view_switch` lost its
  `// TRN 3D view of the plate, as opposed to the sliced preview` comment. Opus and Haiku reviews were
  stopped (weekly limit) and still need to run.
- Owner feedback 2026-12-17 on the build: 3D|Preview location should be PrusaSlicer's (done above);
  legend on the left (done); preset edit button, option search, Edit Filament flow all work; the Bambu
  "debugger found" dialog did not come back.

Multi-account Bambu (owner wants printers from two cloud accounts at once; LAN mode and two windows
rejected; Handy device sharing not available):
- Orca hard-wires one plugin agent (`BBLNetworkPlugin` singleton, one DeviceManager/UserManager).
- Test program `lynx/tools/bambu_two_sessions/` (build.sh; g++ only, not part of the app). Smoke result:
  one loaded .so gives the SAME agent twice; two file copies of the .so loaded from different paths give
  two independent agents (create/start/destroy clean, no anti-debug refusal). Not yet run logged in.
- Next step needs the owner: create `~/.config/LynxSlicer-B` (copy `plugins/` from the main data dir),
  start `lynxslicer --datadir ~/.config/LynxSlicer-B` once, log in to account B, close; then with the app
  closed run `bambu_two_sessions run --config-a ~/.config/LynxSlicer --config-b ~/.config/LynxSlicer-B
  --minutes 10 --plugin <copy1>/libbambu_networking_02.08.04.so --plugin-b <copy2>/libbambu_networking_02.08.04.so`
  (copies of `~/.config/LynxSlicer/plugins/libbambu_networking_02.08.04.so` in two different folders).
  It only listens (no commands); read `RESULT wrong_agent` and the per-minute counts.
- If it passes: about 4-6 weeks to turn the singleton into one agent per account (wrappers, DeviceManager
  keyed by account, multi-account login UI, Monitor/SendJob routing); fragile across plugin updates.
  Never patch the closed plugin.

Working rules learned this session: builds as `nice -n 19 ionice -c3 cmake --build build --config
Release --target OrcaSlicer -- -j 8`, one at a time (a -j 12 + LTO build froze the desktop); GUI tests
under `env -u WAYLAND_DISPLAY xvfb-run -a ctest ...`; the MCP harness (`tools/mcp/orca_mcp.py`, `--xvfb`)
can slice (`object_add_handy_model`, `plate_slice --wait`) and click ImGui items (`widget_click`).

Not done yet:
- Re-check by hand after the rename: the Bambu network plug-in loads and the P1P connects; the data
  folder was copied (presets, login, Spools database); Moonraker still reads thumbnails and metadata
  from our G-code (it now says "generated by LynxSlicer").
- Layout: done (docs/HLSD/lynx-layout.md); the optional tree-left / page-right arrangement in the tabs is not.
- PrusaLink: wire `prusalink.py` into the tracker and the Spools page (printer address and password per printer;
  charge a cancelled or lost print from its last percent). Proposal from the driver's author: give
  `inventory.finish_job` a `last_percent`; turn it into grams along the plan's cumulative `by_layer_g` (early
  layers are heavy, so percent of grams beats percent of layers; fallback `percent/100 * total`), charging the
  middle of the band up to the next whole percent, source `estimate`; a `job_lost` at 99 % or more with little
  time left asks "finished?" instead of charging; follow the driver's events, not raw job ids (MK3 changes the
  id within one print).
- Multi-account Bambu (see the handoff above).
- macOS packaging rule for the plug-in is written but untested.

Idea, waiting for the owner's CMYW spools (Bambu PLA Basic bundle): colour mixing is already in
upstream (Add Mixed Filament, `MixedFilamentDialog.cpp`; measured recipes in
`resources/filament_mixing/standard_color_recipes.json`, 2-3 components, 5 % steps, min 20 %).
First print a swatch plate from the existing recipes; then maybe 4-component mixes (dialog caps at
3, slicing looks generic, unverified) and a swatch-photo calibration for the owner's spools.

Decisions waiting for the owner:
- Default branch of the fork: `main` (plain OrcaSlicer) or `lynx`.
- Commit author e-mail is visible in the public repository.
- Which of the 39 settings missing in OrcaSlicer to port (settings-map.md).
