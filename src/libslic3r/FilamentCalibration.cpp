#include "FilamentCalibration.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>

namespace Slic3r {

namespace {

std::string num(double v)
{
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::fixed << std::setprecision(6) << v; // fixed point, never 1e-05; 6 digits hide 0.9 * 22.5 = 20.250000000000004
    std::string r = s.str();
    r.erase(r.find_last_not_of('0') + 1);
    if (r.back() == '.')
        r.pop_back();
    return r == "-0" ? "0" : r;
}

// First element of a per-extruder option, or `fallback` when the config lacks it.
template<class Opt> auto first_value(const DynamicPrintConfig& c, const char* key, typename decltype(Opt::values)::value_type fallback)
{
    const auto* o = c.option<Opt>(key);
    return o != nullptr && !o->values.empty() ? o->values.front() : fallback;
}

} // namespace

Calib_Params suggested_params(FilamentCalibStep step, const DynamicPrintConfig& config)
{
    switch (step) {
    case FilamentCalibStep::Temperature: {
        Calib_Params p = calib_default_params(CalibMode::Calib_Temp_Tower, config);
        p.start        = round_calib_temp(clamp_calib_temp(first_value<ConfigOptionInts>(config, "nozzle_temperature_range_high", 240) + 10));
        p.end          = round_calib_temp(clamp_calib_temp(first_value<ConfigOptionInts>(config, "nozzle_temperature_range_low", 190)));
        p.end          = std::min(p.end, kCalibTempMax - kCalibTempBlock); // a range_low at the top still leaves room for a block
        p.start        = std::min(std::max(p.start, p.end + kCalibTempBlock), kCalibTempMax); // a degenerate range still makes a tower
        p.step         = kCalibTempBlock; // the tower prints fixed blocks
        return p;
    }
    case FilamentCalibStep::MaxFlowrate: {
        Calib_Params p = calib_default_params(CalibMode::Calib_Vol_speed_Tower, config);
        p.start = 10, p.end = 30, p.step = 0.5;
        return p;
    }
    case FilamentCalibStep::PressureAdvance: {
        const bool bowden = first_value<ConfigOptionEnumsGeneric>(config, "extruder_type", etDirectDrive) == etBowden;
        const auto* belt  = config.option<ConfigOptionBool>("belt_printer");
        // A belt printer takes only the tower (check_calib_params).
        const bool tower  = belt != nullptr && belt->value;
        Calib_Params p = calib_default_params(tower ? CalibMode::Calib_PA_Tower : CalibMode::Calib_PA_Pattern, config, bowden);
        if (!bowden && !tower)
            p.end = 0.06; // the pattern's own default is 0.08
        return p;
    }
    case FilamentCalibStep::Retraction: {
        Calib_Params p = calib_default_params(CalibMode::Calib_Retraction_tower, config);
        p.start = 0.2, p.end = 1.2, p.step = 0.1;
        return p;
    }
    default: return Calib_Params();
    }
}

std::vector<std::pair<std::string, std::string>> result_values(FilamentCalibStep         step,
                                                               const std::vector<double>& in,
                                                               const Calib_Params&        used,
                                                               const DynamicPrintConfig&  current_filament)
{
    const size_t wanted = step == FilamentCalibStep::Cooling ? 3 : 1;
    if (in.size() != wanted || !std::all_of(in.begin(), in.end(), [](double v) { return std::isfinite(v); }))
        return {};
    const double tol   = 1e-9 * used.step; // start + n * step at the range end is off by floating-point error
    const auto   in_used = [&](double v, double hi) { return v >= used.start - tol && v <= hi + tol; };
    switch (step) {
    case FilamentCalibStep::Temperature:
        if (in[0] < kCalibTempMin || in[0] > kCalibTempMax)
            return {};
        // both are integer options
        return {{"nozzle_temperature", num(std::round(in[0]))}, {"nozzle_temperature_initial_layer", num(std::round(in[0]) + 5)}};
    case FilamentCalibStep::MaxFlowrate: {
        const double tower = used.start + in[0] * used.step;
        // Orca cuts the tower at (end - start + 1) / step mm and prints start + z * step unclamped, so the top mm runs past `end`.
        if (in[0] < 0 || used.step <= 0 || tower <= 0 || in[0] > (used.end - used.start + 1) / used.step + 1e-9)
            return {};
        // The tower's value rises by `step` per mm of height: GCode.cpp Calib_Vol_speed_Tower, start + z * step.
        return {{"filament_max_volumetric_speed", num(0.9 * tower)}};
    }
    case FilamentCalibStep::FlowRatio: {
        const double ratio = first_value<ConfigOptionFloats>(current_filament, "filament_flow_ratio", 1.) + in[0];
        if (std::abs(in[0]) > 0.05 + 1e-9 || ratio <= 0)
            return {};
        // YOLO blocks print at print_flow_ratio = (current + label) / current (Plater.cpp adjust_settings_for_flowrate_calib),
        // so the block that looked best was printed with a flow ratio of current + label.
        return {{"filament_flow_ratio", num(ratio)}};
    }
    case FilamentCalibStep::PressureAdvance: {
        const bool pa_test = used.mode == CalibMode::Calib_PA_Tower || used.mode == CalibMode::Calib_PA_Line || used.mode == CalibMode::Calib_PA_Pattern;
        // The pattern prints ceil((end - start) / step + 1) lines (CalibPressureAdvancePattern::get_num_patterns), the last may pass `end`.
        // The tower interpolates start..end.
        const double last = used.mode == CalibMode::Calib_PA_Tower ? used.end : used.step > 0 ? used.start + (std::ceil((used.end - used.start) / used.step + 1) - 1) * used.step : used.end;
        if (in[0] < 0 || (pa_test && !in_used(in[0], std::max(last, used.end))))
            return {};
        return {{"enable_pressure_advance", "1"}, {"pressure_advance", num(in[0])}};
    }
    case FilamentCalibStep::Retraction: {
        // Orca cuts the tower at 1.4 + n - EPSILON (n = (end - start) / step) and labels segments floor(z - 0.4), so the top one may pass `end`.
        const double top = used.step > 0 ? used.start + std::floor((used.end - used.start) / used.step + 1 - 1e-4) * used.step : used.end;
        if (in[0] < 0 || (used.mode == CalibMode::Calib_Retraction_tower && !in_used(in[0], top)))
            return {};
        return {{"filament_retraction_length", num(in[0])}};
    }
    case FilamentCalibStep::Cooling:
        for (double v : in)
            if (v < 0 || v > 100)
                return {};
        if (in[0] > in[1])
            return {};
        // overhang_fan_speed is a coInts option, the two others are floats
        return {{"fan_min_speed", num(in[0])}, {"fan_max_speed", num(in[1])}, {"overhang_fan_speed", num(std::round(in[2]))}};
    default: return {};
    }
}

// Lists follow Plater.cpp: calib_temp, calib_max_vol_speed, adjust_settings_for_flowrate_calib / calib_flowrate,
// calib_pa + _calib_pa_pattern, calib_retraction.
CalibSideEffectKeys test_side_effect_keys(FilamentCalibStep step)
{
    switch (step) {
    case FilamentCalibStep::Temperature:
        return {{"enable_wrapping_detection", "initial_layer_print_height", "skirt_loops"},
                {"nozzle_temperature", "nozzle_temperature_initial_layer"},
                {"resonance_avoidance"}};
    case FilamentCalibStep::MaxFlowrate:
        return {{"timelapse_type", "spiral_mode", "spiral_starting_flow_ratio", "max_volumetric_extrusion_rate_slope", "enable_wrapping_detection", "skirt_loops"},
                {"filament_max_volumetric_speed", "slow_down_layer_time"},
                {"max_layer_height", "resonance_avoidance"}};
    case FilamentCalibStep::FlowRatio:
        return {{"layer_height", "alternate_extra_wall", "initial_layer_print_height", "reduce_crossing_wall", "enable_wrapping_detection",
                 "max_volumetric_extrusion_rate_slope", "enable_volumetric_speeds", "skirt_loops"},
                {},
                {"resonance_avoidance"}};
    case FilamentCalibStep::PressureAdvance:
        return {{"overhang_reverse", "precise_z_height", "wipe_inward", "retract_after_outer_wall", "outer_wall_acceleration", "print_sequence",
                 "default_jerk", "outer_wall_jerk", "inner_wall_jerk", "top_surface_jerk", "infill_jerk", "travel_jerk", "default_junction_deviation",
                 "initial_layer_speed", "line_width", "initial_layer_line_width", "skirt_loops", "wall_loops", "brim_type", "enable_wrapping_detection",
                 "outer_wall_speed", "inner_wall_speed", "max_volumetric_extrusion_rate_slope"},
                {"filament_retract_when_changing_layer", "filament_wipe", "slow_down_layer_time"},
                {"resonance_avoidance", "wipe", "retract_when_changing_layer"}};
    case FilamentCalibStep::Retraction:
        return {{"enable_wrapping_detection", "wipe_inward", "retract_after_outer_wall", "initial_layer_print_height", "skirt_loops"},
                {},
                {"max_layer_height", "resonance_avoidance", "use_firmware_retraction"}};
    default: return {};
    }
}

} // namespace Slic3r
