# Filament calibration wizard

Calibration → Filament calibration wizard… leads through the steps of
[lynx/docs/calibration.md](../../lynx/docs/calibration.md) for one filament slot: temperature, max
volumetric speed, flow ratio (YOLO), pressure advance, retraction, cooling, speed profile and a check
print. For each test step it starts Orca's own calibration test with a suggested range, the user reads
the best result off the print, and the wizard writes it into the filament preset. Nothing is measured
automatically.

## Parts

- `libslic3r/FilamentCalibration.{hpp,cpp}` holds the logic and is unit tested
  (`tests/libslic3r/test_filament_calibration.cpp`):
  - `suggested_params` gives the test range for a step from the filament and printer config;
  - `result_values` turns the reading into filament preset values. It mirrors how Orca prints each
    test (tower heights, the last printed pattern or segment), so a reading outside what was printed
    gives no values;
  - `test_side_effect_keys` lists the print, filament and printer keys each Orca test overwrites.
- `slic3r/GUI/FilamentCalibrationWizard.{hpp,cpp}` is a modeless dialog, one instance, hidden on
  close and reused. It refreshes on activation, so it follows preset, theme and DPI changes made while
  it is open.

## Test values and the user's presets

Orca's `Plater::calib_*` write test-only values into the edited presets (layer heights, skirt, wall
speeds, resonance avoidance…). The wizard keeps the user's presets free of them:

- Start test first restores what earlier tests changed, then asks about the open project itself
  (`new_project(Ask)`; Cancel does nothing), then records the current values of the test's keys and
  runs the test with `Prompts::Skip`. Restoring first means Orca's "presets are modified" prompt never
  offers to save test values.
- The recorded originals are keyed by preset type, preset name and key; the first value recorded
  for a key wins until it is restored. A test that did not load (the model stays empty) says so.
- Apply restores the originals of the edited presets, except keys of another test that is still on
  the plate, then writes the result into the filament preset of the slot the test ran for.
  Restore test settings does the same without a result. Save preset saves the slot Apply wrote to and
  is refused while that preset, or the one open in the Filament tab, still holds another test's values.
- Writes go through `Tab::apply_preset_config_values`, so they validate and mark the preset as
  modified as a manual edit does; Orca's own change prompts can appear.
- Orca keeps unsaved edits for one filament preset at a time, so only the preset open in the Filament
  tab is restored; originals of other presets are dropped once their saved values already match.

## Printer differences

Bambu printers measure pressure advance themselves (Flow dynamics, stored per slot on the printer);
there the pressure advance page points to the Calibration tab instead of starting a test. Belt printers
use the pressure advance tower, since the pattern is not available on them.
