#include <catch2/catch_all.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "test_helpers.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <map>
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Config.hpp"
#include "libslic3r/ExtrusionEntity.hpp"
#include "libslic3r/GCode/ExtrusionProcessor.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/GCodeReader.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/libslic3r.h"
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace Slic3r;
using namespace Slic3r::Test;

// The fan is held off for the first close_fan_the_first_x_layers layers, so an explicit
// fan-off command is emitted.
TEST_CASE("Fan is held off for the initial layers", "[Cooling]")
{
    const std::string gcode = slice({ cube(20) }, {
        { "cooling",                      true },
        { "close_fan_the_first_x_layers", 5 },
    });
    CHECK(gcode.find("M106 S0") != std::string::npos);
}

// The cooling pass resolves and strips its internal speed placeholders; none leak into
// the final G-code.
TEST_CASE("Cooling consumes its internal speed markers", "[Cooling]")
{
    const std::string gcode = slice({ cube(20) }, { { "layer_height", 0.2 } });
    CHECK(gcode.find(";_EXTRUDE_SET_SPEED") == std::string::npos);
}

// A raft prints support interface while the fan is held off, which ignores the interface fan.
TEST_CASE("Cooling consumes the support interface fan markers while the fan is held off", "[Cooling][Regression]")
{
    const std::string gcode = slice({ cube(20) }, {
        { "layer_height",                        0.2 },
        { "enable_support",                      true },
        { "raft_layers",                         3 },
        { "support_material_interface_fan_speed", 50 },
        { "cooling",                             true },
        { "close_fan_the_first_x_layers",        5 },
    });
    REQUIRE(gcode.find(GCodeProcessor::reserved_tag(GCodeProcessor::ETags::Role, false) + ExtrusionEntity::role_to_string(erSupportMaterialInterface)) !=
            std::string::npos);
    CHECK(gcode.find(";_SUPP_INTERFACE_FAN") == std::string::npos);
}

TEST_CASE("Arc fitting remains active with overhang fan control", "[Cooling][Regression]")
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "enable_arc_fitting",             "enabled" },
        { "enable_overhang_bridge_fan",     true },
        { "enable_overhang_speed",          true },
        { "initial_layer_print_height",     0.2 },
        { "layer_height",                   0.2 },
        { "slow_down_for_layer_cooling",    false },
    });
    config.set_key_value("fan_max_speed", new ConfigOptionFloats{20.0});
    config.set_key_value("fan_min_speed", new ConfigOptionFloats{20.0});
    config.set_key_value("overhang_fan_speed", new ConfigOptionInts{100});
    config.set_key_value("overhang_fan_threshold", new ConfigOptionEnumsGeneric{Overhang_threshold_2_4});
    config.set_key_value("layer_change_gcode", new ConfigOptionString{";TEST_LAYER=[layer_num]"});

    const auto has_arc_after_first_layer = [](const std::string &gcode) {
        std::istringstream input(gcode);
        std::string line;
        size_t layers_seen = 0;
        while (std::getline(input, line)) {
            if (line.rfind(";TEST_LAYER=", 0) == 0)
                ++layers_seen;
            else if (layers_seen > 1 && (line.rfind("G2 ", 0) == 0 || line.rfind("G3 ", 0) == 0))
                return true;
        }
        return false;
    };
    const auto has_arc_with_overhang_fan = [](const std::string &gcode) {
        std::istringstream input(gcode);
        std::string line;
        bool overhang_fan_active = false;
        bool outer_wall = false;
        while (std::getline(input, line)) {
            if (line.rfind("M106 S255", 0) == 0)
                overhang_fan_active = true;
            else if (line.rfind("M106 S0", 0) == 0 || line.rfind("M107", 0) == 0)
                overhang_fan_active = false;
            else if (line.rfind(";TYPE:", 0) == 0)
                outer_wall = line == ";TYPE:Outer wall";
            else if (overhang_fan_active && outer_wall && (line.rfind("G2 ", 0) == 0 || line.rfind("G3 ", 0) == 0))
                return true;
        }
        return false;
    };

    const std::string with_overhang_speed = slice({ make_cylinder(25.0, 10.0, 2.0 * PI / 72.0) }, config);
    CHECK(has_arc_after_first_layer(with_overhang_speed));

    config.set_deserialize_strict({ { "enable_overhang_speed", false } });
    const std::string without_overhang_speed = slice({ make_cylinder(25.0, 10.0, 2.0 * PI / 72.0) }, config);
    CHECK(has_arc_after_first_layer(without_overhang_speed));

    const std::string uniform_overhang_gcode = slice({ make_sphere(50.0, 2.0 * PI / 72.0) }, config);
    CHECK(has_arc_with_overhang_fan(uniform_overhang_gcode));
}

TEST_CASE("Overhang fan transitions do not depend on overhang speed", "[Cooling][Regression]")
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "bridge_speed",                   2.0 },
        { "enable_arc_fitting",             "disabled" },
        { "enable_overhang_bridge_fan",     true },
        { "enable_overhang_speed",          false },
        { "initial_layer_print_height",     0.3 },
        { "inner_wall_speed",              30.0 },
        { "layer_height",                   0.3 },
        { "outer_wall_speed",              30.0 },
        { "overhang_1_4_speed",            "30" },
        { "overhang_2_4_speed",            "29" },
        { "overhang_3_4_speed",             "6" },
        { "overhang_4_4_speed",             "3" },
        { "slow_down_for_layer_cooling",    false },
        { "slowdown_for_curled_perimeters", false },
    });
    config.set_key_value("fan_max_speed", new ConfigOptionFloats{20.0});
    config.set_key_value("fan_min_speed", new ConfigOptionFloats{20.0});
    config.set_key_value("overhang_fan_speed", new ConfigOptionInts{100});
    config.set_key_value("overhang_fan_threshold", new ConfigOptionEnumsGeneric{Overhang_threshold_2_4});
    config.set_key_value("layer_change_gcode", new ConfigOptionString{";TEST_LAYER_Z=[layer_z]"});

    const auto fan_commands = [](const std::string &gcode) {
        std::vector<std::pair<std::string, std::string>> commands;
        std::istringstream input(gcode);
        std::string layer;
        std::string line;
        while (std::getline(input, line)) {
            if (line.rfind(";TEST_LAYER_Z=", 0) == 0)
                layer = line;
            else if (!layer.empty() && (line.rfind("M106", 0) == 0 || line.rfind("M107", 0) == 0))
                commands.emplace_back(layer, line);
        }
        return commands;
    };
    const auto feedrates = [](const std::string &gcode) {
        std::vector<std::string> values;
        std::istringstream input(gcode);
        std::string word;
        while (input >> word)
            if (!word.empty() && word.front() == 'F')
                values.push_back(word);
        return values;
    };

    constexpr double sphere_radius = 50.0; // 100 mm diameter.
    const std::string without_speed_gcode = slice({make_sphere(sphere_radius, PI / 24.0)}, config);
    config.set_deserialize_strict({{"enable_overhang_speed", true}});
    const std::string with_speed_gcode = slice({make_sphere(sphere_radius, PI / 24.0)}, config);

    const auto without_speed_fan = fan_commands(without_speed_gcode);
    const auto with_speed_fan = fan_commands(with_speed_gcode);
    const auto without_speed_feedrates = feedrates(without_speed_gcode);
    const auto with_speed_feedrates = feedrates(with_speed_gcode);

    REQUIRE_FALSE(without_speed_fan.empty());
    REQUIRE(std::any_of(without_speed_fan.begin(), without_speed_fan.end(),
                        [](const auto &command) { return command.second.find("S255") != std::string::npos; }));
    REQUIRE(with_speed_feedrates != without_speed_feedrates);
    CHECK(with_speed_fan == without_speed_fan);
}

// Speeds of the extruding moves, in mm/s, in print order.
static std::vector<double> extrusion_speeds(const std::string &gcode, const DynamicPrintConfig &config)
{
    std::vector<double> speeds;
    GCodeReader parser;
    parser.apply_config(config);
    parser.parse_buffer(gcode, [&speeds](GCodeReader &self, const GCodeReader::GCodeLine &line) {
        if (line.extruding(self) && line.dist_XY(self) > 0.)
            speeds.push_back(line.new_F(self) / MM_PER_MIN);
    });
    return speeds;
}

// A line that only sets the feed rate takes no time, however the extrusion distances are written.
TEST_CASE("Layer cooling slowdown does not depend on relative extrusion distances", "[Cooling][Regression]")
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        // High enough that the defaults print at their own speeds.
        { "filament_max_volumetric_speed", 100 },
        { "initial_layer_print_height",    0.3 },
        { "layer_height",                  0.3 },
        { "slow_down_for_layer_cooling",   true },
        // Longer than the cube's layers take, so they are slowed down.
        { "slow_down_layer_time",          10 },
        { "slow_down_min_speed",           1 },
    });
    config.set_deserialize_strict({ { "use_relative_e_distances", false } });
    const std::vector<double> absolute = extrusion_speeds(slice({ cube(20) }, config), config);
    config.set_deserialize_strict({ { "use_relative_e_distances", true } });
    const std::vector<double> relative = extrusion_speeds(slice({ cube(20) }, config), config);

    REQUIRE(relative.size() == absolute.size());
    double largest_difference = 0.;
    for (size_t i = 0; i < relative.size(); ++i)
        largest_difference = std::max(largest_difference, std::abs(relative[i] - absolute[i]));
    // Feed rates are written in whole mm/min.
    CHECK_THAT(largest_difference, Catch::Matchers::WithinAbs(0., 1. / MM_PER_MIN));
}

// Per layer: its time as the G-code preview estimates it, with acceleration, and the part cooling fan speed of its first
// extrusion, in percent.
struct EstimatedLayer
{
    double time = 0.;
    float  fan  = -1.f;
};

static std::vector<EstimatedLayer> estimated_layers(const TriangleMesh &mesh, const DynamicPrintConfig &config,
                                                    std::string *gcode_text = nullptr)
{
    Print print;
    Model model;
    init_print({ mesh }, print, model, config);
    GCodeProcessorResult result;
    std::string text = gcode(print, &result);
    if (gcode_text)
        *gcode_text = std::move(text);
    std::vector<EstimatedLayer> layers;
    for (const GCodeProcessorResult::MoveVertex &move : result.moves) {
        if (move.layer_id >= layers.size())
            layers.resize(move.layer_id + 1);
        EstimatedLayer &layer = layers[move.layer_id];
        layer.time += move.time[static_cast<size_t>(PrintEstimatedStatistics::ETimeMode::Normal)];
        if (layer.fan < 0.f && move.type == EMoveType::Extrude)
            layer.fan = move.fan_speed;
    }
    return layers;
}

// Print speeds that a low acceleration never reaches on a small part, so its layers take several times their time at the feed rates.
static DynamicPrintConfig slowly_accelerating_config()
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "filament_max_volumetric_speed",      100 },
        { "initial_layer_print_height",         0.3 },
        { "inner_wall_speed",                   200 },
        { "internal_solid_infill_speed",        200 },
        { "layer_height",                       0.3 },
        { "machine_max_acceleration_extruding", "300,300" },
        { "outer_wall_speed",                   200 },
        { "sparse_infill_speed",                200 },
        { "top_surface_speed",                  200 },
    });
    return config;
}

TEST_CASE("Layer cooling slowdown reaches the minimum layer time with acceleration", "[Cooling]")
{
    // A little longer than most layers of the cube take, so they slow down just a little and still accelerate a lot.
    constexpr double minimum_layer_time = 8.;
    DynamicPrintConfig config = slowly_accelerating_config();
    config.set_deserialize_strict({
        { "slow_down_for_layer_cooling", false },
        { "slow_down_layer_time",        minimum_layer_time },
        { "slow_down_min_speed",         1 },
    });
    const std::vector<EstimatedLayer> unslowed = estimated_layers(cube(10), config);
    config.set_deserialize_strict({ { "slow_down_for_layer_cooling", true } });
    const std::vector<EstimatedLayer> slowed = estimated_layers(cube(10), config);
    REQUIRE(slowed.size() == unslowed.size());

    // Layer 0 holds the start G-code, and the last layer the end G-code.
    const size_t quick = std::count_if(unslowed.begin() + 1, unslowed.end() - 1,
                                       [](const EstimatedLayer &layer) { return layer.time < minimum_layer_time; });
    REQUIRE(quick > 10);
    for (size_t i = 1; i + 1 < slowed.size(); ++i) {
        if (unslowed[i].time < minimum_layer_time) {
            CHECK(slowed[i].time > 0.99 * minimum_layer_time);
            CHECK(slowed[i].time < 1.03 * minimum_layer_time);
        } else
            CHECK_THAT(slowed[i].time, Catch::Matchers::WithinRel(unslowed[i].time, 0.001));
    }
}

TEST_CASE("Layer cooling slowdown reaches the minimum layer time with arc fitting", "[Cooling][Regression]")
{
    constexpr double minimum_layer_time = 40.;
    const bool   relative_e = GENERATE(false, true);
    const char  *flavor     = GENERATE("marlin", "marlin2", "klipper");
    CAPTURE(relative_e, flavor);
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "enable_arc_fitting",            "enabled" },
        // High enough that the defaults print at their own speeds.
        { "filament_max_volumetric_speed", 100 },
        { "gcode_flavor",                  flavor },
        { "initial_layer_print_height",    0.3 },
        { "layer_height",                  0.3 },
        { "slow_down_for_layer_cooling",   false },
        { "slow_down_layer_time",          minimum_layer_time },
        { "slow_down_min_speed",           1 },
        { "use_relative_e_distances",      relative_e },
    });
    const TriangleMesh cylinder = make_cylinder(10., 3., 2. * PI / 180.);
    const std::vector<EstimatedLayer> unslowed = estimated_layers(cylinder, config);
    config.set_deserialize_strict({ { "slow_down_for_layer_cooling", true } });
    std::string text;
    const std::vector<EstimatedLayer> layers = estimated_layers(cylinder, config, &text);
    REQUIRE(text.find("\nG3 ") != std::string::npos);
    REQUIRE(layers.size() > 8);
    REQUIRE(unslowed.size() == layers.size());
    // Layer 0 holds the start G-code, and the last layer the end G-code.
    for (size_t i = 1; i + 1 < layers.size(); ++i) {
        CAPTURE(i);
        REQUIRE(unslowed[i].time < 0.9 * minimum_layer_time);
        CHECK(layers[i].time > 0.99 * minimum_layer_time);
        CHECK(layers[i].time < 1.03 * minimum_layer_time);
    }
}

TEST_CASE("Fan speed follows the layer time with acceleration", "[Cooling]")
{
    constexpr double full_fan_time    = 2.;
    constexpr double minimum_fan_time = 100.;
    constexpr double full_fan         = 100.;
    constexpr double minimum_fan      = 20.;
    DynamicPrintConfig config = slowly_accelerating_config();
    config.set_deserialize_strict({
        { "close_fan_the_first_x_layers", 0 },
        { "fan_cooling_layer_time",       minimum_fan_time },
        { "fan_max_speed",                full_fan },
        { "fan_min_speed",                minimum_fan },
        { "full_fan_speed_layer",         0 },
        // A pause before the first extrusion of each layer, which counts as in the Preview.
        { "layer_change_gcode",           "G4 S3" },
        { "slow_down_for_layer_cooling",  false },
        { "slow_down_layer_time",         full_fan_time },
    });
    // The low acceleration is the machine limit, or the one the start G-code sets when the layers set none of their own.
    if (GENERATE(false, true))
        config.set_deserialize_strict({
            { "default_acceleration",               0 },
            { "machine_max_acceleration_extruding", "20000,20000" },
            { "machine_start_gcode",                "G90\n  M204 S300 ; indented\nG92 E0" },
        });
    const std::vector<EstimatedLayer> layers = estimated_layers(cube(20), config);
    REQUIRE(layers.size() > 4);
    for (size_t i = 1; i + 1 < layers.size(); ++i) {
        REQUIRE(layers[i].time > full_fan_time);
        REQUIRE(layers[i].time < minimum_fan_time);
        const double t = (layers[i].time - full_fan_time) / (minimum_fan_time - full_fan_time);
        // The cooling rounds the speed down to a whole percent, and M106 takes it in 1/255 steps.
        CHECK_THAT(layers[i].fan, Catch::Matchers::WithinAbs(t * minimum_fan + (1. - t) * full_fan, 1.5));
    }
}

// The speeds of the outer wall extrusions, in mm/s.
static std::vector<double> outer_wall_speeds(const std::string &gcode, const DynamicPrintConfig &config)
{
    std::vector<double> speeds;
    bool outer_wall = false;
    GCodeReader parser;
    parser.apply_config(config);
    parser.parse_buffer(gcode, [&speeds, &outer_wall](GCodeReader &self, const GCodeReader::GCodeLine &line) {
        const std::string_view comment = line.comment();
        if (comment.rfind("TYPE:", 0) == 0)
            outer_wall = comment == "TYPE:Outer wall";
        if (outer_wall && line.extruding(self) && line.dist_XY(self) > 0.)
            speeds.push_back(line.new_F(self) / MM_PER_MIN);
    });
    return speeds;
}

TEST_CASE("Layer cooling slowdown keeps outer walls out of the resonance avoidance range", "[Cooling]")
{
    constexpr double min_speed = 40.;
    constexpr double max_speed = 90.;
    // With inner walls and infill to slow down instead, the outer walls stay at the top of the range. A lone outer
    // wall cannot pass its time on, so it drops to the bottom; its layers are quick, hence the shorter layer time.
    const bool   lone_wall          = GENERATE(false, true);
    const double held_speed         = lone_wall ? min_speed : max_speed;
    const double minimum_layer_time = lone_wall ? 2. : 10.;
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "bottom_shell_layers",           lone_wall ? 0 : 3 },
        { "dont_slow_down_outer_wall",     false },
        { "enable_arc_fitting",            "disabled" },
        { "enable_overhang_speed",         false },
        { "filament_max_volumetric_speed", 100 },
        { "initial_layer_print_height",    0.3 },
        // Below the range, so resonance avoidance leaves it alone.
        { "initial_layer_speed",           30 },
        { "layer_height",                  0.3 },
        { "max_resonance_avoidance_speed", max_speed },
        { "min_resonance_avoidance_speed", min_speed },
        { "outer_wall_speed",              200 },
        { "slow_down_for_layer_cooling",   true },
        { "slow_down_layer_time",          minimum_layer_time },
        { "slow_down_layers",              0 },
        { "slow_down_min_speed",           10 },
        { "sparse_infill_density",         lone_wall ? "0%" : "15%" },
        { "top_shell_layers",              lone_wall ? 0 : 3 },
        { "wall_loops",                    lone_wall ? 1 : 3 },
    });

    // A cone's layers shrink upwards, so the slowdown deepens through the range.
    std::string without_gcode;
    std::string with_gcode;
    config.set_deserialize_strict({ { "resonance_avoidance", false } });
    const std::vector<EstimatedLayer> without = estimated_layers(make_cone(15., 15.), config, &without_gcode);
    config.set_deserialize_strict({ { "resonance_avoidance", true } });
    const std::vector<EstimatedLayer> with = estimated_layers(make_cone(15., 15.), config, &with_gcode);

    std::vector<double> without_in_range;
    std::vector<double> with_in_range;
    bool                held = false;
    for (double speed : outer_wall_speeds(without_gcode, config))
        if (speed > min_speed + 0.5 && speed < max_speed - 0.5)
            without_in_range.push_back(speed);
    for (double speed : outer_wall_speeds(with_gcode, config)) {
        if (speed > min_speed + 0.5 && speed < max_speed - 0.5)
            with_in_range.push_back(speed);
        held |= std::abs(speed - held_speed) < 0.1;
    }
    REQUIRE_FALSE(without_in_range.empty());
    CHECK(with_in_range.empty());
    CHECK(held);

    // No layer gets shorter than the slowdown made it without resonance avoidance, within the slowdown's tolerance.
    REQUIRE(with.size() == without.size());
    for (size_t i = 0; i < with.size(); ++i)
        CHECK(with[i].time > 0.99 * std::min(without[i].time, minimum_layer_time));
}

// A prism, 20 mm wide and deep at the bottom, whose +X, +Y, -X and -Y sides lean outwards by slopes mm per mm of height.
static TriangleMesh leaning_prism(const std::array<double, 4> &slopes, double height)
{
    const float h = float(height), x1 = float(20. + slopes[0] * height), y1 = float(20. + slopes[1] * height), x0 = float(-slopes[2] * height),
                y0 = float(-slopes[3] * height);
    return TriangleMesh(std::vector<Vec3f>{ { 0, 0, 0 }, { 20, 0, 0 }, { 20, 20, 0 }, { 0, 20, 0 }, { x0, y0, h }, { x1, y0, h }, { x1, y1, h }, { x0, y1, h } },
                        std::vector<Vec3i32>{ { 0, 2, 1 }, { 0, 3, 2 }, { 4, 5, 6 }, { 4, 6, 7 }, { 0, 1, 5 }, { 0, 5, 4 },
                                              { 1, 2, 6 }, { 1, 6, 5 }, { 2, 3, 7 }, { 2, 7, 6 }, { 3, 0, 4 }, { 3, 4, 7 } });
}

// Only the +X side leans.
static TriangleMesh leaning_prism(double slope, double height = 10.) { return leaning_prism({ slope, 0., 0., 0. }, height); }

static constexpr double prism_layer_height = 0.2;
static constexpr double prism_wall_width   = 0.5;
static constexpr int    prism_normal_fan   = 10;

// One outer wall per layer, the same normal fan speed on every layer, and dynamic fan speeds of 100, 80, 60 and 40%.
static DynamicPrintConfig dynamic_fan_config(DynamicPrintConfig config = DynamicPrintConfig::full_print_config())
{
    config.set_deserialize_strict({
        { "bottom_shell_layers",            0 },
        { "brim_type",                      "no_brim" },
        { "close_fan_the_first_x_layers",   0 },
        { "enable_dynamic_fan_speeds",      true },
        { "enable_overhang_bridge_fan",     true },
        { "enable_overhang_speed",          false },
        { "fan_max_speed",                  prism_normal_fan },
        { "fan_min_speed",                  prism_normal_fan },
        { "full_fan_speed_layer",           0 },
        { "initial_layer_print_height",     prism_layer_height },
        { "layer_height",                   prism_layer_height },
        { "outer_wall_line_width",          prism_wall_width },
        { "overhang_fan_speed",             70 },
        { "overhang_fan_speed_0",           100 },
        { "overhang_fan_speed_1",           80 },
        { "overhang_fan_speed_2",           60 },
        { "overhang_fan_speed_3",           40 },
        { "overhang_fan_threshold",         "0%" },
        { "reduce_fan_stop_start_freq",     true },
        { "skirt_loops",                    0 },
        { "slow_down_for_layer_cooling",    false },
        { "sparse_infill_density",          "0%" },
        { "top_shell_layers",               0 },
        { "wall_loops",                     1 },
    });
    return config;
}

// Per layer, the fan speeds in percent of the long extrusions along the leaning side, and along the side opposite.
struct PrismFans
{
    std::vector<double> leaning;
    std::vector<double> vertical;
};

static std::vector<PrismFans> prism_fans(const TriangleMesh &mesh, const DynamicPrintConfig &config)
{
    Print print;
    Model model;
    init_print({ mesh }, print, model, config);
    GCodeProcessorResult result;
    gcode(print, &result);
    struct Side { double x; double fan; };
    std::vector<std::vector<Side>> layers;
    for (size_t i = 1; i < result.moves.size(); ++i) {
        const GCodeProcessorResult::MoveVertex &from = result.moves[i - 1], &to = result.moves[i];
        if (to.type != EMoveType::Extrude || !is_perimeter(to.extrusion_role) || std::abs(from.position.x() - to.position.x()) > 0.01 ||
            std::abs(from.position.y() - to.position.y()) < 5.)
            continue;
        if (to.layer_id >= layers.size())
            layers.resize(to.layer_id + 1);
        layers[to.layer_id].push_back({ to.position.x(), to.fan_speed });
    }
    std::vector<PrismFans> fans(layers.size());
    for (size_t i = 0; i < layers.size(); ++i) {
        const auto [low, high] = std::minmax_element(layers[i].begin(), layers[i].end(), [](const Side &a, const Side &b) { return a.x < b.x; });
        for (const Side &side : layers[i])
            (side.x - low->x > high->x - side.x ? fans[i].leaning : fans[i].vertical).push_back(side.fan);
    }
    return fans;
}

TEST_CASE("Dynamic fan speed is interpolated between the speeds set for each overlap", "[Cooling]")
{
    constexpr std::array<int, 4> speeds{ 100, 80, 50, 30 };
    const auto [overlap, expected] = GENERATE(table<float, float>({
        { -1.f, 100.f }, { 0.f, 100.f }, { 0.125f, 90.f }, { 0.25f, 80.f }, { 0.375f, 65.f }, { 0.5f, 50.f }, { 0.625f, 40.f },
        { 0.75f, 30.f }, { 0.875f, 15.f }, { 1.f, 0.f }, { 1.5f, 0.f },
    }));
    CHECK_THAT(dynamic_fan_speed(speeds, overlap), Catch::Matchers::WithinAbs(expected, 1e-4));
    // A supported wall that reads as a small overhang keeps the normal fan speed, and the set speeds hold.
    CHECK_THAT(dynamic_fan_speed(speeds, 0.95f, 0.95f), Catch::Matchers::WithinAbs(0., 1e-4));
    CHECK_THAT(dynamic_fan_speed(speeds, 0.75f, 0.95f), Catch::Matchers::WithinAbs(30., 1e-4));
    CHECK_THAT(dynamic_fan_speed(speeds, 0.75f, 0.75f), Catch::Matchers::WithinAbs(0., 1e-4));
}

TEST_CASE("Dynamic fan speeds follow the overlap of a wall", "[Cooling]")
{
    const std::string generator      = GENERATE("classic", "arachne");
    const bool        overhang_speed = GENERATE(false, true);
    const auto [overlap, expected]   = GENERATE(table<double, double>({
        { -0.5, 100. }, { 0.25, 80. }, { 0.375, 70. }, { 0.5, 60. }, { 0.75, 40. },
        // Interpolated below the normal fan speed, which wins.
        { 0.95, prism_normal_fan }, { 1., prism_normal_fan },
    }));
    CAPTURE(generator, overhang_speed, overlap);
    DynamicPrintConfig config = dynamic_fan_config();
    config.set_deserialize_strict({ { "wall_generator", generator }, { "enable_overhang_speed", overhang_speed } });

    const std::vector<PrismFans> layers = prism_fans(leaning_prism((1. - overlap) * prism_wall_width / prism_layer_height, 4.), config);
    REQUIRE(layers.size() > 15);
    for (size_t i = 1; i < layers.size(); ++i) {
        CAPTURE(i);
        REQUIRE_FALSE(layers[i].leaning.empty());
        REQUIRE_FALSE(layers[i].vertical.empty());
        for (double fan : layers[i].leaning)
            CHECK_THAT(fan, Catch::Matchers::WithinAbs(expected, 2.));
        for (double fan : layers[i].vertical)
            CHECK_THAT(fan, Catch::Matchers::WithinAbs(prism_normal_fan, 0.5));
    }
}

// The moves and commands of a G-code, without its comments: the time it was generated and the settings.
static std::string without_comments(const std::string &gcode)
{
    std::istringstream input(gcode);
    std::string        line, out;
    while (std::getline(input, line))
        if (!line.empty() && line.front() != ';')
            out += line + '\n';
    return out;
}

TEST_CASE("Overhang fan speeds by overlap change nothing while dynamic fan speeds are off", "[Cooling]")
{
    // Dynamic fan speeds are off, or all cooling for overhangs and bridges is.
    const bool overhang_fan = GENERATE(false, true);
    DynamicPrintConfig config = dynamic_fan_config();
    config.set_deserialize_strict({ { "enable_overhang_bridge_fan", overhang_fan }, { "enable_dynamic_fan_speeds", !overhang_fan } });
    const std::string with_speeds = without_comments(slice({ leaning_prism(1.), mesh(TestMesh::bridge) }, config));
    config.set_deserialize_strict({ { "enable_dynamic_fan_speeds", false }, { "overhang_fan_speed_0", 0 }, { "overhang_fan_speed_1", 0 },
                                    { "overhang_fan_speed_2", 0 }, { "overhang_fan_speed_3", 0 } });
    const std::string without_speeds = without_comments(slice({ leaning_prism(1.), mesh(TestMesh::bridge) }, config));
    REQUIRE_FALSE(without_speeds.empty());
    CHECK((with_speeds == without_speeds));
}

TEST_CASE("Bridges keep the overhang fan speed with dynamic fan speeds", "[Cooling]")
{
    DynamicPrintConfig config = dynamic_fan_config();
    config.set_deserialize_strict({ { "bottom_shell_layers", 3 }, { "top_shell_layers", 3 }, { "sparse_infill_density", "15%" } });
    Print print;
    Model model;
    init_print({ mesh(TestMesh::bridge) }, print, model, config);
    GCodeProcessorResult result;
    CHECK(gcode(print, &result).find("_FAN_START") == std::string::npos);
    std::set<int> bridge_fans, infill_fans;
    for (const GCodeProcessorResult::MoveVertex &move : result.moves)
        if (move.type == EMoveType::Extrude) {
            if (move.extrusion_role == erBridgeInfill)
                bridge_fans.insert(int(std::lround(move.fan_speed)));
            else if (is_infill(move.extrusion_role) && !is_bridge(move.extrusion_role))
                infill_fans.insert(int(std::lround(move.fan_speed)));
        }
    CHECK(bridge_fans == std::set<int>{ 70 });
    CHECK(infill_fans == std::set<int>{ prism_normal_fan });
}

TEST_CASE("Dynamic fan speeds follow the settings for the first layers", "[Cooling]")
{
    constexpr int no_fan_layers  = 3;
    constexpr int full_fan_layer = 8;
    // The first layer without a fan, or with a fan of its own that the ramp starts from.
    const bool first_layer_fan = GENERATE(false, true);
    DynamicPrintConfig config = dynamic_fan_config();
    config.set_deserialize_strict({
        { "close_fan_the_first_x_layers", first_layer_fan ? 0 : no_fan_layers },
        { "full_fan_speed_layer",         full_fan_layer },
        { "initial_layer_fan_speed",      first_layer_fan ? 30 : -1 },
    });
    // Half a line width per layer.
    const std::vector<PrismFans> layers = prism_fans(leaning_prism(0.5 * prism_wall_width / prism_layer_height, 4.), config);
    REQUIRE(layers.size() > full_fan_layer);
    for (int i = 0; i < int(layers.size()); ++i) {
        CAPTURE(i);
        const double t = first_layer_fan ? double(i) / (full_fan_layer - 1) : double(i + 1 - no_fan_layers) / (full_fan_layer - no_fan_layers);
        const double full = i == 0 ? prism_normal_fan : 60.;
        const double expected = t >= 1.          ? full :
                                first_layer_fan  ? 30. + t * (full - 30.) :
                                i >= no_fan_layers ? t * full : 0.;
        REQUIRE_FALSE(layers[i].leaning.empty());
        for (double fan : layers[i].leaning)
            CHECK_THAT(fan, Catch::Matchers::WithinAbs(expected, 2.));
    }
}

TEST_CASE("Dynamic fan speeds do not flood the G-code of an evenly overhanging wall", "[Cooling]")
{
    DynamicPrintConfig config = dynamic_fan_config();
    config.set_deserialize_strict({ { "enable_arc_fitting", "enabled" }, { "layer_change_gcode", ";TEST_LAYER" } });
    // An upturned frustum that widens by half a line width per layer, all the way around.
    TriangleMesh frustum(its_make_frustum(40., 16.));
    frustum.rotate_x(float(PI));
    const std::string gcode = slice({ frustum }, config);
    std::istringstream input(gcode);
    std::string        line;
    std::vector<int>   commands;
    bool               arcs = false;
    while (std::getline(input, line)) {
        if (line == ";TEST_LAYER")
            commands.push_back(0);
        else if (commands.size() > 5 && line.rfind("M106 S", 0) == 0)
            ++commands.back();
        arcs |= commands.size() > 5 && (line.rfind("G2 ", 0) == 0 || line.rfind("G3 ", 0) == 0);
    }
    REQUIRE(commands.size() > 70);
    CHECK(std::regex_search(gcode, std::regex("\nM106 S153(?![0-9])"))); // 60% of 255
    CHECK(*std::max_element(commands.begin(), commands.end()) <= 3);
    CHECK(arcs);
}

TEST_CASE("The dynamic fan speed ignores small drops along a wall, but no rise and no larger drop", "[Cooling]")
{
    // The sides in print order ask for 78, 80, 78 and 60%: overlaps of 27.5, 25, 27.5 and 50%.
    std::array<double, 4> slopes{ 0.275, 0.25, 0.275, 0.5 };
    for (double &slope : slopes)
        slope = (1. - slope) * prism_wall_width / prism_layer_height;
    Print print;
    Model model;
    init_print({ leaning_prism(slopes, 3.) }, print, model, dynamic_fan_config());
    GCodeProcessorResult result;
    gcode(print, &result);
    // By layer, the fan speed of each wall move and the side it is on, or -1 for the short moves at the corners.
    std::map<size_t, std::vector<std::pair<int, double>>> layers;
    for (size_t i = 1; i < result.moves.size(); ++i) {
        const GCodeProcessorResult::MoveVertex &from = result.moves[i - 1], &to = result.moves[i];
        if (to.type != EMoveType::Extrude || !is_perimeter(to.extrusion_role) || to.layer_id < 2)
            continue;
        const Vec3f move = to.position - from.position;
        const int   side = move.head<2>().norm() < 5.f ? -1 : std::abs(move.x()) < std::abs(move.y()) ? (move.y() > 0.f ? 0 : 2) : (move.x() < 0.f ? 1 : 3);
        layers[to.layer_id].emplace_back(side, to.fan_speed);
    }
    REQUIRE(layers.size() > 10);
    constexpr std::array<double, 4> expected{ 78., 80., 80., 60. };
    for (const auto &[layer, moves] : layers) {
        CAPTURE(layer);
        std::set<int> sides;
        int           changes = 0;
        for (size_t i = 0; i < moves.size(); ++i) {
            const auto [side, fan] = moves[i];
            if (side >= 0) {
                CAPTURE(side);
                sides.insert(side);
                CHECK_THAT(fan, Catch::Matchers::WithinAbs(expected[side], 0.9));
            }
            changes += std::abs(fan - moves[(i + 1) % moves.size()].second) > 0.1;
        }
        CHECK(sides.size() == 4);
        // Around the loop, a large and a small rise and the large drop, but not the small one.
        CHECK(changes == 3);
    }
}

TEST_CASE("A dynamic fan speed ends with its filament", "[Cooling][MultiFilament]")
{
    // The second filament cools overhangs with its own dynamic speeds, by the threshold, or not at all.
    const auto [dynamic, overhang_fan, second_fan] = GENERATE(table<bool, bool, int>(
        { { true, true, 90 }, { true, true, 60 }, { false, true, 70 }, { false, false, prism_normal_fan } }));
    // The layers alternate the order of the filaments, so one of these irons the second object right after the first one's wall.
    const int shorter_by = GENERATE(0, 1);
    CAPTURE(dynamic, overhang_fan, second_fan, shorter_by);
    DynamicPrintConfig config = dynamic_fan_config(multifilament_config(2));
    const std::string normal = "10,10";
    config.set_deserialize_strict({ { "filament_self_index", "1,2" } });
    constexpr int ironing_fan = 30;
    const std::string speeds = "60," + std::to_string(dynamic ? second_fan : 90);
    config.set_deserialize_strict({
        { "close_fan_the_first_x_layers", "0,0" },
        { "enable_dynamic_fan_speeds",    dynamic ? "1,1" : "1,0" },
        { "enable_overhang_bridge_fan",   overhang_fan ? "1,1" : "1,0" },
        { "enable_prime_tower",           false },
        { "fan_max_speed",                normal },
        { "fan_min_speed",                normal },
        { "full_fan_speed_layer",         "0,0" },
        { "ironing_fan_speed",            "-1," + std::to_string(ironing_fan) },
        { "overhang_fan_speed",           "70,70" },
        { "overhang_fan_speed_0",         speeds },
        { "overhang_fan_speed_1",         speeds },
        { "overhang_fan_speed_2",         speeds },
        { "overhang_fan_speed_3",         speeds },
        { "overhang_fan_threshold",       "25%,25%" },
        { "reduce_fan_stop_start_freq",   "1,1" },
        { "slow_down_for_layer_cooling",  "0,0" },
    });
    Print print;
    Model model;
    // An upturned pyramid frustum whose sides all lean out by half a line width per layer, so that every filament change
    // comes while the fan runs at a dynamic speed.
    const auto frustum = [](double height) {
        const double growth = 0.5 * prism_wall_width / prism_layer_height * height;
        TriangleMesh mesh(its_make_frustum(2. * growth / std::cos(PI / 4.), height, PI / 2.));
        mesh.rotate_x(float(PI));
        return mesh;
    };
    const std::vector<std::vector<ConfigBase::SetDeserializeItem>> filaments{
        { { "extruder", 1 } }, { { "extruder", 2 }, { "ironing_type", "top" }, { "top_shell_layers", 1 } } };
    init_print(std::vector<TriangleMesh>{ frustum(5.), frustum(5. - shorter_by * prism_layer_height) }, print, model, config, &filaments);
    GCodeProcessorResult result;
    gcode(print, &result);
    std::array<std::set<int>, 2> fans;
    std::set<int> ironing_fans;
    for (size_t i = 1; i < result.moves.size(); ++i) {
        const GCodeProcessorResult::MoveVertex &from = result.moves[i - 1], &to = result.moves[i];
        if (to.layer_id > 1 && to.type == EMoveType::Extrude && is_perimeter(to.extrusion_role) && (from.position - to.position).norm() > 5.f)
            fans[to.extruder_id].insert(int(std::lround(to.fan_speed)));
        if (to.type == EMoveType::Extrude && to.extrusion_role == erIroning)
            ironing_fans.insert(int(std::lround(to.fan_speed)));
    }
    CHECK(ironing_fans == std::set<int>{ ironing_fan });
    CHECK(fans[0] == std::set<int>{ 60 });
    CHECK(fans[1] == std::set<int>{ second_fan });
}

static constexpr double kept_outer_speed = 60.;
static constexpr double kept_inner_speed = 120.;
static constexpr double other_speed      = 200.;
static constexpr double slowest_speed    = 10.;

// Three walls and infill on every layer, printed at the speeds above. The accelerations are high,
// so that the layers of a 20 mm cube take about 4 s.
static DynamicPrintConfig consistent_surface_config(double minimum_layer_time, DynamicPrintConfig config = DynamicPrintConfig::full_print_config())
{
    config.set_deserialize_strict({
        { "bottom_shell_layers",           0 },
        { "brim_type",                     "no_brim" },
        { "cooling_slowdown_logic",        "consistent_surface" },
        { "default_acceleration",          20000 },
        { "dont_slow_down_outer_wall",     false },
        { "enable_arc_fitting",            "disabled" },
        { "enable_overhang_speed",         false },
        { "filament_max_volumetric_speed", 100 },
        { "initial_layer_print_height",    0.2 },
        { "inner_wall_speed",              kept_inner_speed },
        { "layer_height",                  0.2 },
        { "machine_max_acceleration_extruding", "20000,20000" },
        { "machine_max_acceleration_x",    "20000,20000" },
        { "machine_max_acceleration_y",    "20000,20000" },
        { "outer_wall_acceleration",       20000 },
        { "outer_wall_speed",              kept_outer_speed },
        { "resonance_avoidance",           false },
        { "skirt_loops",                   0 },
        { "slow_down_for_layer_cooling",   true },
        { "slow_down_layer_time",          minimum_layer_time },
        { "slow_down_layers",              0 },
        { "slow_down_min_speed",           slowest_speed },
        { "sparse_infill_density",         "15%" },
        { "sparse_infill_speed",           other_speed },
        { "top_shell_layers",              0 },
        { "wall_loops",                    3 },
        { "wall_sequence",                 "inner wall/outer wall" },
    });
    return config;
}

// Speeds in mm/s and lengths in mm of a layer's extrusions, in print order. wall is 0 for the outer wall, then counts
// inwards; -1 is infill.
struct LayerExtrusion
{
    int    wall;
    double speed;
    double length;
    double x;
    int    filament;
};

// The walls of cubes, or of upright cylinders if round, one per filament, told apart by their distance from the outer wall.
static std::vector<std::vector<LayerExtrusion>> layer_extrusions(const std::vector<TriangleMesh> &meshes, const DynamicPrintConfig &config,
                                                                 std::vector<double> *times = nullptr, std::string *text = nullptr,
                                                                 const std::vector<std::vector<ConfigBase::SetDeserializeItem>> *overrides = nullptr,
                                                                 bool round = false)
{
    Print print;
    Model model;
    init_print(std::vector<TriangleMesh>(meshes), print, model, config, overrides);
    GCodeProcessorResult result;
    std::string out = gcode(print, &result);
    if (text)
        *text = std::move(out);
    std::vector<std::vector<LayerExtrusion>> layers;
    // By layer and filament.
    std::map<std::pair<size_t, int>, BoundingBoxf> outlines;
    for (const auto &move : result.moves)
        if (move.type == EMoveType::Extrude && move.extrusion_role == erExternalPerimeter)
            outlines[{ move.layer_id, move.extruder_id }].merge(move.position.head<2>().cast<double>());
    if (times)
        times->clear();
    for (size_t i = 1; i < result.moves.size(); ++i) {
        const auto &from = result.moves[i - 1], &to = result.moves[i];
        if (to.layer_id >= layers.size()) {
            layers.resize(to.layer_id + 1);
            if (times)
                times->resize(to.layer_id + 1, 0.);
        }
        if (times)
            (*times)[to.layer_id] += to.time[size_t(PrintEstimatedStatistics::ETimeMode::Normal)];
        if (to.type != EMoveType::Extrude)
            continue;
        int wall = -1;
        if (is_perimeter(to.extrusion_role)) {
            const BoundingBoxf &outline = outlines[{ to.layer_id, to.extruder_id }];
            const Vec2d middle = 0.5 * (from.position + to.position).head<2>().cast<double>();
            const double nearest = round ? 0.5 * outline.size().x() - (middle - outline.center()).norm() :
                                           std::min((middle - outline.min).minCoeff(), (outline.max - middle).minCoeff());
            // Walls are about 0.42 mm apart.
            wall = to.extrusion_role == erExternalPerimeter ? 0 : int(std::lround(nearest / 0.42));
        }
        layers[to.layer_id].push_back({ wall, to.feedrate, (to.position - from.position).head<2>().norm(), to.position.x(), to.extruder_id });
    }
    return layers;
}

static std::vector<double> speeds_of(const std::vector<LayerExtrusion> &layer, int wall, int filament = 0)
{
    std::vector<double> speeds;
    for (const LayerExtrusion &extrusion : layer)
        // Not the short pieces a corner is timed in.
        if (extrusion.wall == wall && extrusion.filament == filament && extrusion.length > 1.)
            speeds.push_back(extrusion.speed);
    return speeds;
}

static double first_speed(const std::vector<double> &speeds)
{
    REQUIRE_FALSE(speeds.empty());
    return speeds.front();
}

static void check_all_speeds(const std::vector<double> &speeds, double expected)
{
    REQUIRE_FALSE(speeds.empty());
    for (double speed : speeds)
        CHECK_THAT(speed, Catch::Matchers::WithinAbs(expected, 0.1));
}

TEST_CASE("Consistent surface slowdown keeps the speed of the outer and first inner wall", "[Cooling]")
{
    constexpr double minimum_layer_time = 9.;
    DynamicPrintConfig config = consistent_surface_config(minimum_layer_time);
    config.set_deserialize_strict({ { "wall_generator", GENERATE("classic", "arachne") } });
    std::vector<double> times;
    const auto layers = layer_extrusions({ cube(20) }, config, &times);
    config.set_deserialize_strict({ { "cooling_slowdown_logic", "uniform_cooling" } });
    std::vector<double> uniform_times;
    const auto uniform = layer_extrusions({ cube(20) }, config, &uniform_times);
    REQUIRE(layers.size() > 50);
    REQUIRE(uniform.size() == layers.size());

    // The first layer has its own speeds, and the last one the end G-code.
    for (size_t i = 1; i + 1 < layers.size(); ++i) {
        CAPTURE(i);
        check_all_speeds(speeds_of(layers[i], 0), kept_outer_speed);
        check_all_speeds(speeds_of(layers[i], 1), kept_inner_speed);
        // The rest shares one lower speed, above the minimum.
        const std::vector<double> infill = speeds_of(layers[i], -1);
        REQUIRE_FALSE(infill.empty());
        CHECK(infill.front() > slowest_speed + 1.);
        CHECK(infill.front() < kept_outer_speed);
        check_all_speeds(infill, infill.front());
        check_all_speeds(speeds_of(layers[i], 2), infill.front());
        CHECK(times[i] > 0.99 * minimum_layer_time);
        CHECK(times[i] < 1.03 * minimum_layer_time);
        // Uniform cooling reaches the same time with everything at one speed.
        for (int wall : { -1, 0, 1, 2 })
            check_all_speeds(speeds_of(uniform[i], wall), first_speed(speeds_of(uniform[i], 0)));
        CHECK(first_speed(speeds_of(uniform[i], 0)) < kept_outer_speed - 5.);
        CHECK(uniform_times[i] > 0.99 * minimum_layer_time);
    }
}

TEST_CASE("Consistent surface slowdown slows its walls once the rest is at the minimum speed", "[Cooling]")
{
    constexpr double minimum_layer_time = 28.;
    // The first inner wall takes the outer wall's share when that must not slow down.
    const bool keep_outer = GENERATE(false, true);
    // The transitions slow down too.
    const double transition = GENERATE(0., 10.);
    CAPTURE(keep_outer, transition);
    DynamicPrintConfig config = consistent_surface_config(minimum_layer_time);
    config.set_deserialize_strict({ { "cooling_perimeter_transition_distance", transition }, { "dont_slow_down_outer_wall", keep_outer } });
    std::vector<double> times;
    const auto layers = layer_extrusions({ cube(20) }, config, &times);
    for (size_t i = 1; i + 1 < layers.size(); ++i) {
        CAPTURE(i);
        const double inner = first_speed(speeds_of(layers[i], 1));
        CHECK(inner < kept_outer_speed);
        CHECK(inner > slowest_speed + 1.);
        check_all_speeds(speeds_of(layers[i], 0), keep_outer ? kept_outer_speed : inner);
        CHECK_THAT(first_speed(speeds_of(layers[i], -1)), Catch::Matchers::WithinAbs(slowest_speed, 0.1));
        CHECK_THAT(first_speed(speeds_of(layers[i], 2)), Catch::Matchers::WithinAbs(slowest_speed, 0.1));
        CHECK(times[i] > 0.99 * minimum_layer_time);
        CHECK(times[i] < 1.03 * minimum_layer_time);
    }
}

static std::map<double, double> extruded_by_height(const std::string &gcode, const DynamicPrintConfig &config)
{
    std::map<double, double> extruded;
    GCodeReader parser;
    parser.apply_config(config);
    parser.parse_buffer(gcode, [&extruded](GCodeReader &self, const GCodeReader::GCodeLine &line) {
        if (line.dist_XY(self) > 0.f)
            extruded[self.z()] += line.dist_E(self);
    });
    return extruded;
}

TEST_CASE("Slowed extrusions return to their speed at the transition distance before kept walls", "[Cooling]")
{
    constexpr double minimum_layer_time = 9.;
    constexpr double transition         = 12.;
    const bool relative_e = GENERATE(false, true);
    const bool arcs       = GENERATE(false, true);
    CAPTURE(relative_e, arcs);
    const TriangleMesh object = arcs ? make_cylinder(11., 4., 2. * PI / 180.) : cube(20);
    DynamicPrintConfig config = consistent_surface_config(minimum_layer_time);
    config.set_deserialize_strict({ { "enable_arc_fitting", arcs ? "enabled" : "disabled" }, { "use_relative_e_distances", relative_e } });
    std::string text_without;
    const auto without = layer_extrusions({ object }, config, nullptr, &text_without, nullptr, arcs);
    config.set_deserialize_strict({ { "cooling_perimeter_transition_distance", transition } });
    std::vector<double> times;
    std::string         text;
    const auto layers = layer_extrusions({ object }, config, &times, &text, nullptr, arcs);
    if (arcs)
        REQUIRE(text.find("\nG3 ") != std::string::npos);
    REQUIRE(layers.size() == without.size());

    for (size_t i = 1; i + 1 < layers.size(); ++i) {
        CAPTURE(i);
        CHECK(times[i] > 0.99 * minimum_layer_time);
        CHECK(times[i] < 1.03 * minimum_layer_time);
        // The lengths at the extrusions' own speeds that lead to the first inner wall and to the end of the layer.
        const auto length_at = [&layer = layers[i]](size_t end, double speed) {
            double length = 0.;
            for (size_t j = end; j-- > 0 && std::abs(layer[j].speed - speed) < 0.1;)
                length += layer[j].length;
            return length;
        };
        const size_t first_kept = std::find_if(layers[i].begin(), layers[i].end(), [](const LayerExtrusion &e) { return e.wall == 0; }) - layers[i].begin();
        REQUIRE(first_kept < layers[i].size());
        CHECK_THAT(length_at(layers[i].size(), other_speed), Catch::Matchers::WithinAbs(transition, 0.15));
        const size_t inner = std::find_if(layers[i].begin(), layers[i].end(), [](const LayerExtrusion &e) { return e.wall == 1; }) - layers[i].begin();
        REQUIRE(inner < layers[i].size());
        CHECK_THAT(length_at(inner, kept_inner_speed), Catch::Matchers::WithinAbs(transition, 0.6));
        // Cutting a move changes neither the path nor, below, what is extruded.
        double length = 0., length_without = 0.;
        for (const LayerExtrusion &extrusion : layers[i]) length += extrusion.length;
        for (const LayerExtrusion &extrusion : without[i]) length_without += extrusion.length;
        CHECK_THAT(length, Catch::Matchers::WithinAbs(length_without, 0.05));
    }
    const std::map<double, double> extruded = extruded_by_height(text, config), extruded_without = extruded_by_height(text_without, config);
    REQUIRE(extruded.size() == extruded_without.size());
    for (const auto &[z, e] : extruded)
        CHECK_THAT(e, Catch::Matchers::WithinAbs(extruded_without.at(z), 0.0005));
}

TEST_CASE("Filaments with different slowdown logics share a layer", "[Cooling][MultiFilament]")
{
    constexpr double minimum_layer_time = 18.;
    DynamicPrintConfig config = consistent_surface_config(minimum_layer_time, multifilament_config(2));
    const std::string time = std::to_string(int(minimum_layer_time));
    config.set_deserialize_strict({
        { "cooling_slowdown_logic",                "uniform_cooling,consistent_surface" },
        { "cooling_perimeter_transition_distance", "0,0" },
        { "dont_slow_down_outer_wall",             "0,0" },
        { "enable_prime_tower",                    false },
        { "filament_max_volumetric_speed",         "100,100" },
        { "filament_self_index",                   "1,2" },
        { "slow_down_for_layer_cooling",           "1,1" },
        { "slow_down_layer_time",                  time + "," + time },
        { "slow_down_min_speed",                   "10,10" },
    });
    std::vector<double> times;
    const std::vector<std::vector<ConfigBase::SetDeserializeItem>> filaments{ { { "extruder", 1 } }, { { "extruder", 2 } } };
    const auto layers = layer_extrusions({ cube(20), cube(20) }, config, &times, nullptr, &filaments);
    REQUIRE(layers.size() > 50);
    for (size_t i = 1; i + 1 < layers.size(); ++i) {
        CAPTURE(i);
        const double slowed = first_speed(speeds_of(layers[i], -1, 1));
        CHECK(slowed > slowest_speed + 1.);
        CHECK(slowed < kept_outer_speed - 5.);
        for (int wall : { -1, 0, 1, 2 })
            check_all_speeds(speeds_of(layers[i], wall, 0), slowed);
        check_all_speeds(speeds_of(layers[i], 0, 1), kept_outer_speed);
        check_all_speeds(speeds_of(layers[i], 1, 1), kept_inner_speed);
        check_all_speeds(speeds_of(layers[i], 2, 1), slowed);
        CHECK(times[i] > 0.99 * minimum_layer_time);
    }
}

TEST_CASE("Consistent surface slowdown works with extrusion rate smoothing", "[Cooling]")
{
    DynamicPrintConfig config = consistent_surface_config(9.);
    config.set_deserialize_strict({ { "max_volumetric_extrusion_rate_slope", 200 }, { "max_volumetric_extrusion_rate_slope_segment_length", 1 },
                                    { "cooling_perimeter_transition_distance", 5 } });
    std::string text;
    const auto layers = layer_extrusions({ cube(20) }, config, nullptr, &text);
    CHECK(text.find(";_") == std::string::npos);
    REQUIRE(layers.size() > 50);
    for (size_t i = 1; i + 1 < layers.size(); ++i) {
        // Smoothing ramps the speeds between the walls, but the slowdown leaves them alone.
        for (const auto &[wall, speed] : { std::pair{ 0, kept_outer_speed }, std::pair{ 1, kept_inner_speed } }) {
            const std::vector<double> speeds = speeds_of(layers[i], wall);
            REQUIRE_FALSE(speeds.empty());
            CHECK_THAT(*std::max_element(speeds.begin(), speeds.end()), Catch::Matchers::WithinAbs(speed, 1.));
            CHECK(*std::min_element(speeds.begin(), speeds.end()) > kept_outer_speed - 1.);
        }
    }
}

TEST_CASE("The wall transition distance changes nothing with uniform cooling", "[Cooling]")
{
    DynamicPrintConfig config = consistent_surface_config(9.);
    config.set_deserialize_strict({ { "cooling_slowdown_logic", "uniform_cooling" } });
    const std::string without = without_comments(slice({ cube(20) }, config));
    config.set_deserialize_strict({ { "cooling_perimeter_transition_distance", 10 } });
    REQUIRE_FALSE(without.empty());
    CHECK((without_comments(slice({ cube(20) }, config)) == without));
}

// The extrusions of a G-code with relative E distances, as a firmware runs them: an arc that ends where it starts is a full circle.
struct RunMove
{
    double length;
    double e;
    double feedrate;
};

static std::vector<RunMove> run_moves(const std::string &gcode)
{
    std::vector<RunMove>   moves;
    std::map<char, double> at;
    std::istringstream     input(gcode);
    std::string            line;
    while (std::getline(input, line)) {
        std::istringstream words(line.substr(0, line.find(';')));
        std::string        command, word;
        words >> command;
        if (command != "G1" && command != "G2" && command != "G3")
            continue;
        const Vec2d from(at['X'], at['Y']);
        at['E'] = at['I'] = at['J'] = 0.;
        bool extrudes = false;
        while (words >> word) {
            at[word.front()] = std::stod(word.substr(1));
            extrudes |= word.front() == 'E'; // even an amount that is written as 0
        }
        const Vec2d to(at['X'], at['Y']), radius(-at['I'], -at['J']);
        double length = (to - from).norm();
        if (command != "G1") {
            const Vec2d end   = to - (from - radius);
            double      angle = std::atan2(end.y(), end.x()) - std::atan2(radius.y(), radius.x());
            if (command == "G2")
                angle = -angle;
            if (angle <= 1e-9)
                angle += 2. * PI;
            length = angle * radius.norm();
        }
        if (extrudes)
            moves.push_back({ length, at['E'], at['F'] });
    }
    return moves;
}

TEST_CASE("A transition that starts next to the end of a move does not cut it", "[Cooling]")
{
    constexpr double transition = 5.;
    // The line behind the arc is this much shorter than the transition: 0.0002, 0.003, 0.009, 0.017 and 0 mm.
    const double tail_y       = GENERATE(3.999, 3.996, 3.989, 3.979, 4.);
    const double tail_x       = tail_y == 3.999 ? 3.001 : 3.;
    const bool   ccw          = GENERATE(false, true);
    const bool   short_arc    = GENERATE(false, true);
    CAPTURE(tail_x, tail_y, ccw, short_arc);
    const double radius = short_arc ? 0.012 : 3.;
    std::ostringstream block;
    block << std::fixed << std::setprecision(3) << "{if layer_num==5}\n;TEST_BLOCK\nG1 X60 Y60 F12000\nG1 F9000;_EXTRUDE_SET_SPEED\nG1 X70 Y60 E.33\n"
          << (ccw ? "G3" : "G2") << " X" << 70. + radius << " Y" << 60. + (ccw ? -radius : radius) << " I" << radius << " J0 E.1\n"
          << "G1 X" << 70. + radius + tail_x << " Y" << 60. + (ccw ? -radius : radius) + tail_y << " E.165\n;_EXTRUDE_END\n"
          << "G1 F1800;_EXTRUDE_SET_SPEED;_KEEP_SPEED\nG1 X80 Y80 E.5\n;_EXTRUDE_END\n;TEST_END\n{endif}";
    DynamicPrintConfig config = consistent_surface_config(20.);
    config.set_deserialize_strict({ { "use_relative_e_distances", true } });
    config.option<ConfigOptionString>("layer_change_gcode", true)->value = block.str();
    std::vector<std::vector<RunMove>> runs;
    for (const double distance : { 0., transition }) {
        config.set_deserialize_strict({ { "cooling_perimeter_transition_distance", distance } });
        const std::string gcode = slice({ cube(20) }, config);
        const size_t      start = gcode.find("\n;TEST_BLOCK\n"), end = gcode.find("\n;TEST_END\n");
        REQUIRE(start != std::string::npos);
        REQUIRE(end != std::string::npos);
        runs.push_back(run_moves(gcode.substr(start, end - start)));
    }
    double lengths[2] = {}, extruded[2] = {};
    for (int i = 0; i < 2; ++i)
        for (const RunMove &move : runs[i]) {
            CHECK(move.length > 0.005);
            lengths[i] += move.length;
            extruded[i] += move.e;
        }
    CHECK_THAT(lengths[1], Catch::Matchers::WithinAbs(lengths[0], 0.003));
    CHECK_THAT(extruded[1], Catch::Matchers::WithinAbs(extruded[0], 2e-5));
    double at_own_speed = 0.;
    for (size_t i = runs[1].size() - 1; i-- > 0 && runs[1][i].feedrate == 9000.;)
        at_own_speed += runs[1][i].length;
    CHECK_THAT(at_own_speed, Catch::Matchers::WithinAbs(transition, 0.0115));
}

TEST_CASE("Consistent surface slowdown without a minimum speed stops no extrusion", "[Cooling]")
{
    constexpr double minimum_layer_time = 15.;
    // Two walls, which keep their speed, and one tiny extrusion that slows down first.
    DynamicPrintConfig config = consistent_surface_config(minimum_layer_time);
    config.set_deserialize_strict({ { "slow_down_min_speed", 0 }, { "sparse_infill_density", "0%" }, { "wall_loops", 2 },
                                    { "use_relative_e_distances", true } });
    config.option<ConfigOptionString>("layer_change_gcode", true)->value =
        "G1 X60 Y60 F12000\nG1 F9000;_EXTRUDE_SET_SPEED\nG1 X60.05 Y60 E.002 ; tiny\n;_EXTRUDE_END";
    std::vector<double> times;
    std::string         text;
    const auto layers = layer_extrusions({ cube(20) }, config, &times, &text);
    CHECK_FALSE(std::regex_search(text, std::regex("\nG1 [^;\n]*F0(\\.0*)?[ ;\n]")));
    REQUIRE(layers.size() > 50);
    for (size_t i = 1; i + 1 < layers.size(); ++i) {
        CAPTURE(i);
        for (const LayerExtrusion &extrusion : layers[i])
            CHECK(extrusion.speed > 0.99);
        const double wall = first_speed(speeds_of(layers[i], 0));
        CHECK(wall < kept_outer_speed - 5.);
        check_all_speeds(speeds_of(layers[i], 1), wall);
        CHECK(times[i] > 0.99 * minimum_layer_time);
        CHECK(times[i] < 1.03 * minimum_layer_time);
    }
}
