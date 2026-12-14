#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "libslic3r/Config.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "libslic3r/GCode/GCodeStatistics.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Utils.hpp"

#include "test_helpers.hpp"
#include "test_utils.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace Slic3r;

TEST_CASE("The statistics of a sliced plate add up per layer, feature and object instance", "[GCodeStatistics]")
{
    // A 20 mm cube at 0.2 mm layers prints 100 of them; without skirt or brim all its filament goes to its instances.
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({ { "layer_height", 0.2 },
                                    { "initial_layer_print_height", 0.2 },
                                    { "skirt_loops", 0 },
                                    { "brim_type", "no_brim" },
                                    { "filament_density", 1.25 } });
    Print print;
    Model model;
    Test::init_print({ Test::cube(20) }, print, model, config, nullptr, true, 2);
    GCodeProcessorResult result;
    Test::gcode(print, &result);

    ScopedTemporaryFile file(".json");
    export_gcode_statistics(result, file.string());
    std::string text;
    load_string_file(file.path(), text);
    const nlohmann::json statistics = nlohmann::json::parse(text);

    const nlohmann::json &summary = statistics["summary"];
    const nlohmann::json &layers  = statistics["layers"];
    REQUIRE(layers.size() == 100);
    CHECK(summary["layer_count"] == 100);
    CHECK_THAT(layers.front()["z"].get<double>(), Catch::Matchers::WithinAbs(0.2, 1e-3));
    CHECK_THAT(layers.back()["z"].get<double>(), Catch::Matchers::WithinAbs(20., 1e-3));

    double time = 0., volume = 0.;
    for (const nlohmann::json &layer : layers) {
        time += layer["time"].get<double>();
        volume += layer["volume"].get<double>();
        // One filament: its extrusions are all of the layer's.
        REQUIRE(layer["filaments"].size() == 1);
        CHECK(layer["filaments"].front()["id"] == 1);
        CHECK_THAT(layer["filaments"].front()["weight"].get<double>(), Catch::Matchers::WithinAbs(layer["weight"].get<double>(), 1e-4));
        double features_time = 0.;
        for (const auto &[name, feature] : layer["features"].items())
            features_time += feature["time"].get<double>();
        CHECK(features_time <= layer["time"].get<double>() + 1e-3);
    }
    // Each value is rounded to the millisecond and the cubic millimeter.
    CHECK_THAT(time, Catch::Matchers::WithinAbs(summary["time"].get<double>(), 0.1));
    CHECK_THAT(volume, Catch::Matchers::WithinAbs(summary["volume"].get<double>(), 0.1));
    CHECK_THAT(summary["weight"].get<double>(), Catch::Matchers::WithinRel(summary["volume"].get<double>() * 1.25 / 1000., 1e-4));
    CHECK(summary.contains("filament_cost"));

    // Nothing is flushed here, so the layers' filament volumes are the summary's.
    double layers_filament_volume = 0.;
    for (const nlohmann::json &layer : layers)
        layers_filament_volume += layer["filaments"].front()["volume"].get<double>();
    CHECK_THAT(layers_filament_volume, Catch::Matchers::WithinAbs(summary["filaments"].front()["volume"].get<double>(), 0.1));

    // The filament splits by use as the preview's table does.
    REQUIRE(summary["filaments"].size() == 1);
    const nlohmann::json &filament = summary["filaments"].front();
    double used = 0.;
    for (const char *use : { "model", "support", "prime_tower", "flush" })
        used += filament[use]["volume"].get<double>();
    CHECK_THAT(used, Catch::Matchers::WithinAbs(filament["volume"].get<double>(), 0.01));

    const nlohmann::json &features = summary["features"];
    CHECK(features.contains("Outer wall"));
    CHECK(features.contains("Sparse infill"));
    double model_volume = 0.;
    for (const auto &[name, feature] : features.items())
        if (name != "Custom")
            model_volume += feature["volume"].get<double>();

    const nlohmann::json &objects = statistics["objects"];
    REQUIRE(objects.size() == 2);
    double objects_volume = 0.;
    for (size_t i = 0; i < objects.size(); ++i) {
        CHECK(objects[i]["name"] == model.objects.front()->name);
        CHECK(objects[i]["instance"] == int(i));
        CHECK(objects[i]["support_volume"].get<double>() == 0.);
        objects_volume += objects[i]["volume"].get<double>();
    }
    CHECK_THAT(objects_volume, Catch::Matchers::WithinAbs(model_volume, 0.1));
}

TEST_CASE("The layers of a two-filament plate list the filaments they extrude, the prime tower included", "[GCodeStatistics]")
{
    // The walls print with the second filament and the rest with the first, so each layer changes tool.
    DynamicPrintConfig config = Test::multifilament_config(2, { { "sparse_infill_filament_id", 1 },
                                                                { "internal_solid_filament_id", 1 },
                                                                { "top_surface_filament_id", 1 },
                                                                { "bottom_surface_filament_id", 1 },
                                                                { "outer_wall_filament_id", 2 },
                                                                { "inner_wall_filament_id", 2 },
                                                                { "enable_prime_tower", true },
                                                                { "wipe_tower_x", 50 },
                                                                { "wipe_tower_y", 50 },
                                                                { "layer_height", 0.3 } });
    Print print;
    Model model;
    Test::init_print({ Test::cube(10) }, print, model, config);
    // The first apply of a new Print counts one filament and clears the prime tower; see test_wipe_tower.cpp.
    print.apply(model, config);
    GCodeProcessorResult result;
    Test::gcode(print, &result);

    const nlohmann::json statistics = nlohmann::json::parse(gcode_statistics_json(result));
    const nlohmann::json &summary   = statistics["summary"];
    REQUIRE(summary["filaments"].size() == 2);
    std::map<int, double> layers_volume;
    for (const nlohmann::json &layer : statistics["layers"]) {
        double weight = 0.;
        for (const nlohmann::json &filament : layer["filaments"]) {
            layers_volume[filament["id"].get<int>()] += filament["volume"].get<double>();
            weight += filament["weight"].get<double>();
        }
        CHECK_THAT(weight, Catch::Matchers::WithinAbs(layer["weight"].get<double>(), 1e-3));
        double features_volume = 0., features_weight = 0.;
        for (const auto &feature : layer["features"]) {
            features_volume += feature["volume"].get<double>();
            features_weight += feature["weight"].get<double>();
        }
        CHECK_THAT(features_weight, Catch::Matchers::WithinAbs(layer["weight"].get<double>(), 1e-3));
        CHECK_THAT(features_volume, Catch::Matchers::WithinAbs(layer["volume"].get<double>(), 1e-2));
    }
    // Both filaments print in the layers above the first, whatever the first layer does.
    CHECK(statistics["layers"].back()["filaments"].size() == 2);
    // The tower's extrusions are in the layers; only flush that the G-code does not extrude (the nozzle volume
    // flushed as Unretracts between FLUSH_START and FLUSH_END tags) is in "flush" and has no layer. This
    // plain G-code has none, so the sums agree up to rounding. The test printer parks the filament in a cooling
    // tube, so the moves' E is about three times the plastic billed; the layers must still add up to the bill.
    for (const nlohmann::json &filament : summary["filaments"]) {
        CAPTURE(filament["id"]);
        CHECK(filament["flush"]["volume"].get<double>() == 0.);
        CHECK_THAT(layers_volume[filament["id"].get<int>()], Catch::Matchers::WithinAbs(filament["volume"].get<double>(), 0.2));
    }
}

TEST_CASE("Copies sliced as objects of their own keep their number in the model object", "[GCodeStatistics]")
{
    // A copy of another scale slices as a print object of its own.
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({ { "skirt_loops", 0 }, { "brim_type", "no_brim" } });
    Print print;
    Model model;
    Test::init_print({ Test::cube(20) }, print, model, config, nullptr, true, 2);
    model.objects.front()->instances.back()->set_scaling_factor(Vec3d(0.5, 0.5, 0.5));
    model.objects.front()->ensure_on_bed();
    print.apply(model, config);
    REQUIRE(print.objects().size() == 2);
    GCodeProcessorResult result;
    Test::gcode(print, &result);

    const nlohmann::json objects = nlohmann::json::parse(gcode_statistics_json(result))["objects"];
    std::set<int>        instances;
    for (const nlohmann::json &object : objects)
        instances.insert(object["instance"].get<int>());
    CHECK(instances == std::set<int>{ 0, 1 });
}

TEST_CASE("The statistics file takes the G-code's name with the statistics extension", "[GCodeStatistics]")
{
    CHECK(gcode_statistics_path("plate_1.gcode") == "plate_1.statistics.json");
    CHECK(gcode_statistics_path("out/Cube_PLA_1h.gcode") == "out/Cube_PLA_1h.statistics.json");
}
