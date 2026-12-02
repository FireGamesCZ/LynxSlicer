# Filament calibration

How to calibrate a new filament for the highest speed that still looks good, with the tests the
slicer already has (Calibration menu). It is also the reference for the calibration wizard
(PLAN.md): which tests, in what order, and what each one decides.

## Why this order

The speed a filament is sold for (for example "up to 300 mm/s") is not the limit. The limit is
how much plastic the hotend can melt: the max volumetric speed, in mm³/s. 300 mm/s at 0.2 mm
layers and 0.42 mm lines is about 25 mm³/s, more than most hotends melt for most materials. So
the procedure finds that limit, sets it in the filament preset, and lets the slicer slow down
wherever a feature would go over it. Only the outer wall is kept slower, because it decides the
look.

Each test builds on the previous one: temperature changes how much plastic melts, which changes
the flow, which changes pressure advance. Save each result into the filament preset before the
next test.

## Before the first test

- Make a filament preset from the closest system preset (for fast filaments, the "HF" one of the
  same type), with the manufacturer's temperatures.
- Dry the spool as the manufacturer says. Wet filament strings and bubbles, and no setting fixes
  it.
- Clean the plate. For every test choose the plate type actually used, turn timelapse off, and on
  printers with an AMS set the slot to the new preset in the Device tab.

## Steps

| # | Test | Settings to start from | Look for | Result goes to |
|---|---|---|---|---|
| 1 | Temperature | the manufacturer's range, ±10 °C at the top, step 5 °C | clean bridges and overhangs, layers that do not split by hand, little stringing; for speed, the upper end of what looks good | Filament: nozzle temperature, first layer usually +5 °C |
| 2 | Max flowrate | 10 → 30 mm³/s, step 0.5, at the step-1 temperature | the height where walls get gaps, rough matte patches or thin lines | Filament: max volumetric speed, about 90 % of the failing value |
| 3 | Flow ratio | Pass 1, then Pass 2 | the smoothest top surface: no gaps, no ridges | Filament: flow ratio |
| 4 | Pressure advance | Bambu printers: "Flow dynamics calibration" in the Print dialog or the Device tab (stored per slot on the printer). Others: PA pattern, 0 → 0.06 (direct drive) | sharp corners without bulge or gap | Printer per slot, or Filament: pressure advance |
| 5 | Retraction | 0.2 → 1.2 mm (direct drive), step 0.1 | the shortest length without strings | Filament: setting overrides, retraction length |
| 6 | Cooling | a 30–70° overhang model at full speed | drooping overhangs (more fan) or weak layers (less fan); PETG and ABS want less fan than PLA | Filament: cooling |
| 7 | Speed profile | inner walls and infill at the printer's top speed; outer wall about 200 mm/s on a fast printer | ringing or uneven lines on the outer wall | Process preset |
| 8 | Check print | a real part, plus a Benchy for comparison | surface, dimensions, strength | if the surface is not good enough: slower outer wall first, then max volumetric speed 1–2 mm³/s lower |

## Notes

- The Bambu P1 and A1 series have no chamber temperature sensor and no input for an external one.
  For PETG and PLA it matters little; if the hotend clogs on long slow prints (heat creep), open
  the top or the door.
- Manufacturer data is often inconsistent between shops and colours; temperatures outside what a
  material can be (a PETG bed at 120 °C) are typos, not settings.
