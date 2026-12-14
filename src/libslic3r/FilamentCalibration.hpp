#pragma once
#include <string>
#include <utility>
#include <vector>

#include "PrintConfig.hpp"
#include "calib.hpp"

namespace Slic3r {

// The steps of the filament calibration wizard, in the order of lynx/docs/calibration.md.
enum class FilamentCalibStep { Temperature, MaxFlowrate, FlowRatio, PressureAdvance, Retraction, Cooling, SpeedProfile, CheckPrint };

// The values the wizard opens a step's Orca test with, from the filament's temperature range and the
// printer's extruder type. `config` holds both (e.g. the full config). Only Temperature, MaxFlowrate,
// PressureAdvance and Retraction have a Calib_Params test; the other steps return a default one (mode None).
// The flow ratio test (YOLO) takes no parameters.
Calib_Params suggested_params(FilamentCalibStep step, const DynamicPrintConfig& config);

// The preset values a step's result sets, as (key, value) pairs of plain numbers. `input` is what the user read
// off the test, `used` the params the test was started with, `current_filament` the filament being edited:
//   Temperature:     {T}                      -> nozzle_temperature = T, nozzle_temperature_initial_layer = T + 5
//   MaxFlowrate:     {height of the first failing spot, mm} -> filament_max_volumetric_speed = 0.9 * (start + height * step)
//   FlowRatio:       {label of the best block, e.g. -0.02}   -> filament_flow_ratio = current + label
//   PressureAdvance: {value}                  -> enable_pressure_advance = 1, pressure_advance
//   Retraction:      {length}                 -> filament_retraction_length
//   Cooling:         {min, max, overhang}     -> fan_min_speed, fan_max_speed, overhang_fan_speed
// Other steps, an `input` of the wrong size, or one that is not finite or out of range (temperature outside
// kCalibTempMin..Max, a MaxFlowrate height beyond the tower's last printed millimetre ((end - start + 1) / step), a
// PressureAdvance or Retraction value above the last printed pattern or tower segment (which may pass used.end when the
// range is not a whole number of steps) or below used.start, a flow ratio label beyond +-0.05, a negative length
// or PA, a fan speed outside 0-100, min > max) give no values. Serializing them into multi-variant options is
// the caller's job.
std::vector<std::pair<std::string, std::string>> result_values(FilamentCalibStep               step,
                                                               const std::vector<double>&      input,
                                                               const Calib_Params&             used,
                                                               const DynamicPrintConfig&       current_filament);

// Some result keys (nozzle_temperature*, filament_max_volumetric_speed) are also side-effect keys. The caller restores
// the test's side effects first and then applies the result values, so the result wins; the keys stay listed because
// they must be restored when the user applies no result.
//
// The keys Orca's calib_* for a step sets to test-only values in the edited presets, which the wizard restores
// afterwards. Keys set only on some printers (jerk, junction deviation) or on the project's objects are
// listed only for the presets.
struct CalibSideEffectKeys
{
    std::vector<std::string> print, filament, printer;
};
CalibSideEffectKeys test_side_effect_keys(FilamentCalibStep step);

} // namespace Slic3r
