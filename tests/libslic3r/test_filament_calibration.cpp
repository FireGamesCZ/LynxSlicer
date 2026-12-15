#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "libslic3r/FilamentCalibration.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/calib.hpp"

using namespace Slic3r;
using Catch::Matchers::WithinAbs;

namespace {

DynamicPrintConfig config_with(std::initializer_list<std::pair<std::string, std::string>> values)
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    for (const auto& [key, value] : values)
        config.set_deserialize_strict(key, value);
    return config;
}

DynamicPrintConfig with_extruder(ExtruderType type)
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_key_value("extruder_type", new ConfigOptionEnumsGeneric{int(type)});
    return config;
}

std::map<std::string, std::string> as_map(const std::vector<std::pair<std::string, std::string>>& v) { return {v.begin(), v.end()}; }

double value_of(const std::vector<std::pair<std::string, std::string>>& v, const std::string& key)
{
    std::istringstream in(as_map(v).at(key));
    in.imbue(std::locale::classic());
    double d = 0;
    in >> d;
    return d;
}

} // namespace

TEST_CASE("Suggested temperature range runs from the filament's high plus 10 down to its low", "[FilamentCalibration]")
{
    const auto config = config_with({{"nozzle_temperature_range_high", "245"}, {"nozzle_temperature_range_low", "195"}});
    const auto p      = suggested_params(FilamentCalibStep::Temperature, config);
    CHECK(p.mode == CalibMode::Calib_Temp_Tower);
    CHECK_THAT(p.start, WithinAbs(255, 1e-9));
    CHECK_THAT(p.end, WithinAbs(195, 1e-9));
    CHECK_THAT(p.step, WithinAbs(kCalibTempBlock, 1e-9));
}

TEST_CASE("Suggested temperature range stays within the tower's limits", "[FilamentCalibration]")
{
    const auto config = config_with({{"nozzle_temperature_range_high", "495"}, {"nozzle_temperature_range_low", "100"}});
    const auto p      = suggested_params(FilamentCalibStep::Temperature, config);
    CHECK_THAT(p.start, WithinAbs(kCalibTempMax, 1e-9));
    CHECK_THAT(p.end, WithinAbs(kCalibTempMin, 1e-9));
}

TEST_CASE("Suggested temperature range with a filament low of 500 still passes the dialog's check", "[FilamentCalibration]")
{
    const auto config = config_with({{"nozzle_temperature_range_high", "500"}, {"nozzle_temperature_range_low", "500"}});
    const auto p      = suggested_params(FilamentCalibStep::Temperature, config);
    CHECK(p.start <= kCalibTempMax);
    CHECK(p.end <= p.start - kCalibTempBlock);
    CHECK(check_calib_params(p, config) == CalibParamsError::None);
}

TEST_CASE("Suggested parameters of every test step pass the dialogs' checks", "[FilamentCalibration]")
{
    const auto step = GENERATE(FilamentCalibStep::Temperature, FilamentCalibStep::MaxFlowrate, FilamentCalibStep::PressureAdvance,
                               FilamentCalibStep::Retraction);
    const auto extruder = GENERATE(etDirectDrive, etBowden);
    const auto config   = with_extruder(extruder);
    CHECK(check_calib_params(suggested_params(step, config), config) == CalibParamsError::None);
}

TEST_CASE("Suggested ranges of the other tests follow the calibration procedure", "[FilamentCalibration]")
{
    const auto direct = with_extruder(etDirectDrive);
    const auto bowden = with_extruder(etBowden);

    const auto flow = suggested_params(FilamentCalibStep::MaxFlowrate, direct);
    CHECK_THAT(flow.start, WithinAbs(10, 1e-9));
    CHECK_THAT(flow.end, WithinAbs(30, 1e-9));
    CHECK_THAT(flow.step, WithinAbs(0.5, 1e-9));

    const auto pa = suggested_params(FilamentCalibStep::PressureAdvance, direct);
    CHECK_THAT(pa.end, WithinAbs(0.06, 1e-9));
    CHECK_THAT(pa.step, WithinAbs(0.005, 1e-9));
    CHECK(suggested_params(FilamentCalibStep::PressureAdvance, bowden).end > 0.5);

    // A belt printer takes only the tower, which prints start..end whatever the step.
    const auto belt = config_with({{"belt_printer", "1"}});
    const auto tower = suggested_params(FilamentCalibStep::PressureAdvance, belt);
    CHECK(tower.mode == CalibMode::Calib_PA_Tower);
    CHECK(check_calib_params(tower, belt) == CalibParamsError::None);
    CHECK(check_calib_params(pa, belt) == CalibParamsError::BeltMethod);
    CHECK(!result_values(FilamentCalibStep::PressureAdvance, {tower.end}, tower, belt).empty());
    CHECK(result_values(FilamentCalibStep::PressureAdvance, {tower.end + 0.01}, tower, belt).empty());

    const auto retraction = suggested_params(FilamentCalibStep::Retraction, direct);
    CHECK_THAT(retraction.start, WithinAbs(0.2, 1e-9));
    CHECK_THAT(retraction.end, WithinAbs(1.2, 1e-9));
    CHECK_THAT(retraction.step, WithinAbs(0.1, 1e-9));
}

TEST_CASE("Temperature result sets the nozzle temperature and 5 degrees more for the first layer", "[FilamentCalibration]")
{
    const auto v = result_values(FilamentCalibStep::Temperature, {215}, Calib_Params(), DynamicPrintConfig());
    CHECK_THAT(value_of(v, "nozzle_temperature"), WithinAbs(215, 1e-9));
    CHECK_THAT(value_of(v, "nozzle_temperature_initial_layer"), WithinAbs(220, 1e-9));
}

TEST_CASE("Max flowrate result is 90 percent of the value at the failing height", "[FilamentCalibration]")
{
    Calib_Params used;
    used.start = 10, used.end = 30, used.step = 0.5; // the tower gains 0.5 mm³/s per mm of height
    const auto v = result_values(FilamentCalibStep::MaxFlowrate, {24.5}, used, DynamicPrintConfig());
    CHECK_THAT(value_of(v, "filament_max_volumetric_speed"), WithinAbs(0.9 * 22.25, 1e-9));
}

TEST_CASE("Flow ratio result adds the chosen block's offset to the current flow ratio", "[FilamentCalibration]")
{
    const auto config = config_with({{"filament_flow_ratio", "0.98"}});
    const auto up     = result_values(FilamentCalibStep::FlowRatio, {0.03}, Calib_Params(), config);
    CHECK_THAT(value_of(up, "filament_flow_ratio"), WithinAbs(1.01, 1e-9));
    const auto down = result_values(FilamentCalibStep::FlowRatio, {-0.05}, Calib_Params(), config);
    CHECK_THAT(value_of(down, "filament_flow_ratio"), WithinAbs(0.93, 1e-9));
}

TEST_CASE("Pressure advance, retraction and cooling results pass the entered values through", "[FilamentCalibration]")
{
    const auto pa = result_values(FilamentCalibStep::PressureAdvance, {0.035}, Calib_Params(), DynamicPrintConfig());
    CHECK(as_map(pa).at("enable_pressure_advance") == "1");
    CHECK_THAT(value_of(pa, "pressure_advance"), WithinAbs(0.035, 1e-9));

    const auto retraction = result_values(FilamentCalibStep::Retraction, {0.6}, Calib_Params(), DynamicPrintConfig());
    CHECK_THAT(value_of(retraction, "filament_retraction_length"), WithinAbs(0.6, 1e-9));

    const auto cooling = result_values(FilamentCalibStep::Cooling, {30, 80, 100}, Calib_Params(), DynamicPrintConfig());
    CHECK_THAT(value_of(cooling, "fan_min_speed"), WithinAbs(30, 1e-9));
    CHECK_THAT(value_of(cooling, "fan_max_speed"), WithinAbs(80, 1e-9));
    CHECK_THAT(value_of(cooling, "overhang_fan_speed"), WithinAbs(100, 1e-9));
    CHECK(as_map(cooling).at("overhang_fan_speed") == "100");

    const auto rounded = result_values(FilamentCalibStep::Cooling, {30, 80, 62.6}, Calib_Params(), DynamicPrintConfig());
    CHECK(as_map(rounded).at("overhang_fan_speed") == "63");
}

TEST_CASE("Result numbers are plain fixed-point decimals", "[FilamentCalibration]")
{
    const auto small = result_values(FilamentCalibStep::PressureAdvance, {0.00001}, Calib_Params(), DynamicPrintConfig());
    CHECK(as_map(small).at("pressure_advance") == "0.00001");
    const auto big = result_values(FilamentCalibStep::Temperature, {200}, Calib_Params(), DynamicPrintConfig());
    CHECK(as_map(big).at("nozzle_temperature") == "200");
}

TEST_CASE("A result without the expected input gives no values", "[FilamentCalibration]")
{
    CHECK(result_values(FilamentCalibStep::Temperature, {}, Calib_Params(), DynamicPrintConfig()).empty());
    CHECK(result_values(FilamentCalibStep::Cooling, {30}, Calib_Params(), DynamicPrintConfig()).empty());
    CHECK(result_values(FilamentCalibStep::Temperature, {200, 210}, Calib_Params(), DynamicPrintConfig()).empty());
}

TEST_CASE("A result with a NaN or infinite input gives no values", "[FilamentCalibration]")
{
    const double bad = GENERATE(std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity());
    Calib_Params used;
    used.start = 10, used.end = 30, used.step = 0.5;
    CHECK(result_values(FilamentCalibStep::Temperature, {bad}, Calib_Params(), DynamicPrintConfig()).empty());
    CHECK(result_values(FilamentCalibStep::MaxFlowrate, {bad}, used, DynamicPrintConfig()).empty());
    CHECK(result_values(FilamentCalibStep::FlowRatio, {bad}, Calib_Params(), DynamicPrintConfig()).empty());
    CHECK(result_values(FilamentCalibStep::PressureAdvance, {bad}, Calib_Params(), DynamicPrintConfig()).empty());
    CHECK(result_values(FilamentCalibStep::Retraction, {bad}, Calib_Params(), DynamicPrintConfig()).empty());
    CHECK(result_values(FilamentCalibStep::Cooling, {30, bad, 100}, Calib_Params(), DynamicPrintConfig()).empty());
}

TEST_CASE("A result outside the test's range gives no values", "[FilamentCalibration]")
{
    const DynamicPrintConfig none;
    CHECK(result_values(FilamentCalibStep::Temperature, {100}, Calib_Params(), none).empty());
    CHECK(result_values(FilamentCalibStep::Temperature, {600}, Calib_Params(), none).empty());

    Calib_Params flow;
    flow.start = 10, flow.end = 30, flow.step = 0.5;
    CHECK(result_values(FilamentCalibStep::MaxFlowrate, {-1}, flow, none).empty());
    CHECK(result_values(FilamentCalibStep::MaxFlowrate, {50}, flow, none).empty()); // 35 mm³/s is above the tower's end
    flow.step = 0;
    CHECK(result_values(FilamentCalibStep::MaxFlowrate, {5}, flow, none).empty());

    CHECK(result_values(FilamentCalibStep::FlowRatio, {0.2}, Calib_Params(), none).empty());
    CHECK(result_values(FilamentCalibStep::FlowRatio, {-0.06}, Calib_Params(), none).empty());

    Calib_Params pa;
    pa.mode = CalibMode::Calib_PA_Pattern, pa.start = 0, pa.end = 0.06, pa.step = 0.005;
    CHECK(result_values(FilamentCalibStep::PressureAdvance, {0.1}, pa, none).empty());
    CHECK(result_values(FilamentCalibStep::PressureAdvance, {-0.01}, Calib_Params(), none).empty());

    Calib_Params ret;
    ret.mode = CalibMode::Calib_Retraction_tower, ret.start = 0.2, ret.end = 1.2, ret.step = 0.1;
    CHECK(result_values(FilamentCalibStep::Retraction, {2}, ret, none).empty());
    CHECK(result_values(FilamentCalibStep::Retraction, {-0.5}, Calib_Params(), none).empty());

    CHECK(result_values(FilamentCalibStep::Cooling, {-1, 80, 100}, Calib_Params(), none).empty());
    CHECK(result_values(FilamentCalibStep::Cooling, {30, 101, 100}, Calib_Params(), none).empty());
    CHECK(result_values(FilamentCalibStep::Cooling, {90, 80, 100}, Calib_Params(), none).empty()); // min above max
}

TEST_CASE("Steps that start an Orca test list the settings it changes", "[FilamentCalibration]")
{
    using Step = FilamentCalibStep;
    const auto [step, print, filament, printer] = GENERATE(table<Step, std::string, std::string, std::string>({
        {Step::Temperature, "skirt_loops", "nozzle_temperature", "resonance_avoidance"},
        {Step::MaxFlowrate, "skirt_loops", "filament_max_volumetric_speed", "max_layer_height"},
        {Step::FlowRatio, "layer_height", "", "resonance_avoidance"},
        {Step::PressureAdvance, "skirt_loops", "filament_wipe", "wipe"},
        {Step::PressureAdvance, "max_volumetric_extrusion_rate_slope", "slow_down_layer_time", "wipe"},
        {Step::PressureAdvance, "inner_wall_speed", "slow_down_layer_time", "wipe"},
        {Step::Retraction, "skirt_loops", "", "use_firmware_retraction"},
    }));
    const auto keys = test_side_effect_keys(step);
    const auto has  = [](const std::vector<std::string>& v, const std::string& k) { return k.empty() || std::find(v.begin(), v.end(), k) != v.end(); };
    CHECK(has(keys.print, print));
    CHECK(has(keys.filament, filament));
    CHECK(has(keys.printer, printer));
}

TEST_CASE("Max flowrate accepts heights up to the extra millimeter the tower prints past its end", "[FilamentCalibration]")
{
    Calib_Params used;
    used.start = 10, used.end = 30, used.step = 0.5;
    CHECK_THAT(value_of(result_values(FilamentCalibStep::MaxFlowrate, {41}, used, DynamicPrintConfig()), "filament_max_volumetric_speed"), WithinAbs(0.9 * 30.5, 1e-9));
    CHECK_THAT(value_of(result_values(FilamentCalibStep::MaxFlowrate, {42}, used, DynamicPrintConfig()), "filament_max_volumetric_speed"), WithinAbs(0.9 * 31, 1e-9));
    CHECK(result_values(FilamentCalibStep::MaxFlowrate, {43}, used, DynamicPrintConfig()).empty());
}

TEST_CASE("Pressure advance accepts the last pattern even when it is above the range end", "[FilamentCalibration]")
{
    Calib_Params pa;
    pa.mode = CalibMode::Calib_PA_Pattern, pa.start = 0, pa.end = 0.07, pa.step = 0.02;
    CHECK(!result_values(FilamentCalibStep::PressureAdvance, {0.08}, pa, DynamicPrintConfig()).empty());
    CHECK(result_values(FilamentCalibStep::PressureAdvance, {0.10}, pa, DynamicPrintConfig()).empty());
}

TEST_CASE("Range checks tolerate floating-point error at the range end", "[FilamentCalibration]")
{
    Calib_Params ret;
    ret.mode = CalibMode::Calib_Retraction_tower, ret.start = 0.2, ret.end = 1.2, ret.step = 0.1;
    CHECK(!result_values(FilamentCalibStep::Retraction, {0.2 + 10 * 0.1}, ret, DynamicPrintConfig()).empty());
}

TEST_CASE("Retraction accepts the top tower segment even when it is above the range end", "[FilamentCalibration]")
{
    Calib_Params ret;
    ret.mode = CalibMode::Calib_Retraction_tower, ret.start = 0.2, ret.end = 1.25, ret.step = 0.1;
    CHECK(!result_values(FilamentCalibStep::Retraction, {1.3}, ret, DynamicPrintConfig()).empty());
    CHECK(result_values(FilamentCalibStep::Retraction, {1.4}, ret, DynamicPrintConfig()).empty());
    ret.end = 1.2;
    CHECK(!result_values(FilamentCalibStep::Retraction, {1.2}, ret, DynamicPrintConfig()).empty());
    CHECK(result_values(FilamentCalibStep::Retraction, {1.3}, ret, DynamicPrintConfig()).empty());
}

TEST_CASE("Temperature result is rounded because the options are integers", "[FilamentCalibration]")
{
    const auto v = result_values(FilamentCalibStep::Temperature, {212.4}, Calib_Params(), DynamicPrintConfig());
    CHECK(as_map(v).at("nozzle_temperature") == "212");
    CHECK(as_map(v).at("nozzle_temperature_initial_layer") == "217");
}
