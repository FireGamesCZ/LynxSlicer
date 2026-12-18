# LynxSlicer Layout: High Level Design

## Why it exists

LynxSlicer arranges the main window like PrusaSlicer: the print, filament and printer
settings are pages of the main window, and the Prepare sidebar is a narrow panel on the
right. Upstream OrcaSlicer puts filament and printer settings in a blocking dialog
(`ParamsDialog`) and print settings in the left sidebar. The tab classes (`TabPrint`,
`TabFilament`, `TabPrinter`) draw into a `ParamsPanel`, so the work is to give them
panels that live in the tab book and to move the dialog's duties to a new owner.

## Settings tabs: `LynxSettingsTabs`

`src/slic3r/GUI/LynxSettingsTabs.{hpp,cpp}` is a controller owned by `MainFrame` (a
`unique_ptr` plus one-line hooks). It owns three `ParamsPanel`s, which are the pages
`print_settings`, `filaments` and `printers`, in that order after Prepare. Each hosts its
tab with no top bar: a panel is built on the frame and reparented into the book, because a
`Notebook` parent would give it the sidebar's Process top bar.

What it took over from `ParamsDialog`:

- the editing filament id and `finish_filament_edit()`, which reopens the Edit Filament
  dialog when a tab edit was started from it;
- the filament slot an edit applies to (`Sidebar::begin_filament_edit()` on entering Filaments);
- the temperature-pair check when leaving Filaments;
- on leaving Printers, bed-type normalisation if the multi-bed-type capability changed
  while on the page;
- ending the sidebar's edit (`finish_param_edit()`) when any settings page is left.

`ParamsDialog.{cpp,hpp}` are kept identical to upstream and the dialog is never
constructed (`GUI_App::params_dialog()` returns null; callers are null-safe). Nothing is
deleted, so a merge produces no modify/delete conflict.

Per-object settings stay in the sidebar's `ParamsPanel`, under the object list. It has no
`TabPrint`, so it runs objects only: no Global/Objects switch, and an option jump opens an
object's page only when the jump is aimed at an object (`objects_intent`, consumed by
`Sidebar::jump_to_option`).

### Tab event order

- `PAGE_CHANGING` only validates (the Filaments temperature check) and may veto. It is
  bound after the Plater's handler, which swallows the event; bound earlier it would never run.
- Everything else runs on `PAGE_CHANGED`: ending the edit of the page left and starting
  the edit of the page entered. A switch vetoed by another handler (Device without the
  network plug-in) therefore leaves the edit as it was.
- Ctrl+Tab steps over hidden tab buttons and does not retry a tab when the leave itself was vetoed.

## Sidebar on the right

The Prepare sidebar docks right on its own AUI layer, so other right-docked panes keep
their own column. A saved layout with the sidebar on the left or floating is moved to the
right once; `lynx_sidebar_right` in the app config marks that a layout was saved with the
sidebar where the user left it, and from then on their placement is kept. The sidebar's
Process row is a preset selector with an edit button (`create_print_preset_row`) that opens
the Print settings tab; the full print settings are no longer in the sidebar.

## Merged Prepare tab

The Preview page keeps its id and page (many callers, and the MCP tools, use
`prepare`/`preview`), but its tab button is hidden. Prepare's button stands for both and a
`3D | Preview` switch in the canvas, bottom-left above the 3D navigator (or the canvas
toolbar when the navigator is off), as PrusaSlicer has it, changes the view. It is two
round ImGui buttons drawn by `GLCanvas3D::_render_view_switch`; the lit one is the view on
screen. A click posts the tab bar's own selection event (`LynxSettingsTabs::select_view`),
so leaving a G-code-only project asks as the Prepare button does. A click is handled after the
frame, as it may open a modal. A refused Preview switch from Prepare still selects the Preview
page, so the tab bar keeps Prepare lit (`on_view_changed`) and only the canvas stays 3D. `get_canvas_corner_height()` includes the switch, so the legend and the
plate toolbar stay clear of it; with the navigator off, the section-view panel, which opens upward
from the canvas toolbar, starts above the switch. It is hidden outside Prepare and Preview, on the CAD canvas, in the Assemble view and in
G-code viewer mode. Assemble is left by its own toolbar button, and the way on to Preview is
Assemble -> 3D -> Preview, since neither switch button would be lit there. A click on the
button of the page already selected (the canvas can differ after a refused Preview or a
declined slice) sets the canvas as entering that page does (`MainFrame::show_plater_view`), after
the checks a Prepare click makes (`MainFrame::prepare_entry_allowed`). The lit button also acts
while the selected page differs from the canvas, so the 3D view of a declined slice returns to
Prepare (whose entry re-enables Undo and Redo).

Rules that hold the trick together:

- A hidden tab button never takes the highlight. The Notebook highlights the clicked
  button after `PAGE_CHANGED`, so on Preview the highlight is moved to Prepare afterwards.
- `fit_tab_labels` skips hidden buttons.
- Ctrl+Tab skips hidden buttons.

## Mode switch

The Simple / Advanced / Expert switch stays where Orca has it: in the sidebar's Process header and in
the header of each settings page (`Tab`), so no extra control is needed in the top bar.

## Re-check on upstream merges

- `ParamsDialog` close and `Popup` handlers: diff them against `LynxSettingsTabs`
  (`on_page_changing`, `on_page_changed`, `on_page_left`).
- `MainFrame`: `init_tabpanel` (PAGE_CHANGED/CHANGING), `create_preset_tabs`,
  `create_side_tools`, `fit_tab_labels`, the Ctrl+Tab handler; `Notebook::SetSelection` (hidden buttons).
- `GLCanvas3D`: `_render_view_switch`, `get_canvas_corner_height` and the preview legend cap in `GCodeViewer::render_legend`.
- `ParamsPanel`: objects-only mode without a `TabPrint`, `update_mode`.
- Sidebar: `update_presets` for the process row, `begin_filament_edit`, `jump_to_option`.
- Any new caller of `params_dialog()`.
