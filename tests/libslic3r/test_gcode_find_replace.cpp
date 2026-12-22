///|/ Copyright (c) Prusa Research 2022 Vojtěch Bubník @bubnikv
///|/
///|/ PrusaSlicer is released under the terms of the AGPLv3 or higher
///|/
#include <catch2/catch_test_macros.hpp>

#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <map>
#include <string>
#include <vector>

#include "libslic3r/Config.hpp"
#include "libslic3r/Exception.hpp"
#include "libslic3r/GCode/FindReplace.hpp"
#include "libslic3r/PrintConfig.hpp"

#include "test_utils.hpp"

using namespace Slic3r;

SCENARIO("Find/Replace with plain text", "[GCodeFindReplace]") {
    GIVEN("G-code") {
        const std::string gcode =
            "G1 Z0; home\n"
            "G1 Z1; move up\n"
            "G1 X0 Y1 Z1; perimeter\n"
            "G1 X13 Y32 Z1; infill\n"
            "G1 X13 Y32 Z1; wipe\n";
        WHEN("Replace \"move up\" with \"move down\", case sensitive") {
            GCodeFindReplace find_replace({ "move up", "move down", "", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0; home\n"
                // substituted
                "G1 Z1; move down\n"
                "G1 X0 Y1 Z1; perimeter\n"
                "G1 X13 Y32 Z1; infill\n"
                "G1 X13 Y32 Z1; wipe\n");
        }
        WHEN("Replace \"move up\" with \"move down\", case insensitive") {
            GCodeFindReplace find_replace({ "move up", "move down", "i", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0; home\n"
                // substituted
                "G1 Z1; move down\n"
                "G1 X0 Y1 Z1; perimeter\n"
                "G1 X13 Y32 Z1; infill\n"
                "G1 X13 Y32 Z1; wipe\n");
        }
        WHEN("Replace \"move UP\" with \"move down\", case insensitive") {
            GCodeFindReplace find_replace({ "move UP", "move down", "i", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0; home\n"
                // substituted
                "G1 Z1; move down\n"
                "G1 X0 Y1 Z1; perimeter\n"
                "G1 X13 Y32 Z1; infill\n"
                "G1 X13 Y32 Z1; wipe\n");
        }
        WHEN("Replace \"move up\" with \"move down\", case sensitive") {
            GCodeFindReplace find_replace({ "move UP", "move down", "", "" });
            REQUIRE(find_replace.process_layer(gcode) == gcode);
        }

        // Whole word
        WHEN("Replace \"move up\" with \"move down\", whole word") {
            GCodeFindReplace find_replace({ "move up", "move down", "w", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0; home\n"
                // substituted
                "G1 Z1; move down\n"
                "G1 X0 Y1 Z1; perimeter\n"
                "G1 X13 Y32 Z1; infill\n"
                "G1 X13 Y32 Z1; wipe\n");
        }
        WHEN("Replace \"move u\" with \"move down\", whole word") {
            GCodeFindReplace find_replace({ "move u", "move down", "w", "" });
            REQUIRE(find_replace.process_layer(gcode) == gcode);
        }
        WHEN("Replace \"ove up\" with \"move down\", whole word") {
            GCodeFindReplace find_replace({ "move u", "move down", "w", "" });
            REQUIRE(find_replace.process_layer(gcode) == gcode);
        }

        // Multi-line replace
        WHEN("Replace \"move up\\nG1 X0 \" with \"move down\\nG0 X1 \"") {
            GCodeFindReplace find_replace({ "move up\\nG1 X0 ", "move down\\nG0 X1 ", "", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0; home\n"
                // substituted
                "G1 Z1; move down\n"
                "G0 X1 Y1 Z1; perimeter\n"
                "G1 X13 Y32 Z1; infill\n"
                "G1 X13 Y32 Z1; wipe\n");
        }
        // Multi-line replace, whole word.
        WHEN("Replace \"move up\\nG1 X0\" with \"move down\\nG0 X1\", whole word") {
            GCodeFindReplace find_replace({ "move up\\nG1 X0", "move down\\nG0 X1", "w", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0; home\n"
                // substituted
                "G1 Z1; move down\n"
                "G0 X1 Y1 Z1; perimeter\n"
                "G1 X13 Y32 Z1; infill\n"
                "G1 X13 Y32 Z1; wipe\n");
        }
        // Multi-line replace, whole word, fails.
        WHEN("Replace \"move up\\nG1 X\" with \"move down\\nG0 X\", whole word") {
            GCodeFindReplace find_replace({ "move up\\nG1 X", "move down\\nG0 X", "w", "" });
            REQUIRE(find_replace.process_layer(gcode) == gcode);
        }
    }

    GIVEN("G-code with decimals") {
        const std::string gcode =
            "G1 Z0.123; home\n"
            "G1 Z1.21; move up\n"
            "G1 X0 Y.33 Z.431 E1.2; perimeter\n";
        WHEN("Regular expression NOT processed in non-regex mode") {
            GCodeFindReplace find_replace({ "( [XYZEF]-?)\\.([0-9]+)", "\\10.\\2", "", "" });
            REQUIRE(find_replace.process_layer(gcode) == gcode);
        }
    }
}

SCENARIO("Find/Replace with regexp", "[GCodeFindReplace]") {
    GIVEN("G-code") {
        const std::string gcode =
            "G1 Z0; home\n"
            "G1 Z1; move up\n"
            "G1 X0 Y1 Z1; perimeter\n"
            "G1 X13 Y32 Z1; infill\n"
            "G1 X13 Y32 Z1; wipe\n";
        WHEN("Replace \"move up\" with \"move down\", case sensitive") {
            GCodeFindReplace find_replace({ "move up", "move down", "r", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0; home\n"
                // substituted
                "G1 Z1; move down\n"
                "G1 X0 Y1 Z1; perimeter\n"
                "G1 X13 Y32 Z1; infill\n"
                "G1 X13 Y32 Z1; wipe\n");
        }
        WHEN("Replace \"move up\" with \"move down\", case insensitive") {
            GCodeFindReplace find_replace({ "move up", "move down", "ri", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0; home\n"
                // substituted
                "G1 Z1; move down\n"
                "G1 X0 Y1 Z1; perimeter\n"
                "G1 X13 Y32 Z1; infill\n"
                "G1 X13 Y32 Z1; wipe\n");
        }
        WHEN("Replace \"move UP\" with \"move down\", case insensitive") {
            GCodeFindReplace find_replace({ "move UP", "move down", "ri", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0; home\n"
                // substituted
                "G1 Z1; move down\n"
                "G1 X0 Y1 Z1; perimeter\n"
                "G1 X13 Y32 Z1; infill\n"
                "G1 X13 Y32 Z1; wipe\n");
        }
        WHEN("Replace \"move up\" with \"move down\", case sensitive") {
            GCodeFindReplace find_replace({ "move UP", "move down", "r", "" });
            REQUIRE(find_replace.process_layer(gcode) == gcode);
        }

        // Whole word
        WHEN("Replace \"move up\" with \"move down\", whole word") {
            GCodeFindReplace find_replace({ "move up", "move down", "rw", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0; home\n"
                // substituted
                "G1 Z1; move down\n"
                "G1 X0 Y1 Z1; perimeter\n"
                "G1 X13 Y32 Z1; infill\n"
                "G1 X13 Y32 Z1; wipe\n");
        }
        WHEN("Replace \"move u\" with \"move down\", whole word") {
            GCodeFindReplace find_replace({ "move u", "move down", "rw", "" });
            REQUIRE(find_replace.process_layer(gcode) == gcode);
        }
        WHEN("Replace \"ove up\" with \"move down\", whole word") {
            GCodeFindReplace find_replace({ "move u", "move down", "rw", "" });
            REQUIRE(find_replace.process_layer(gcode) == gcode);
        }

        // Multi-line replace
        WHEN("Replace \"move up\\nG1 X0 \" with \"move down\\nG0 X1 \"") {
            GCodeFindReplace find_replace({ "move up\\nG1 X0 ", "move down\\nG0 X1 ", "r", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0; home\n"
                // substituted
                "G1 Z1; move down\n"
                "G0 X1 Y1 Z1; perimeter\n"
                "G1 X13 Y32 Z1; infill\n"
                "G1 X13 Y32 Z1; wipe\n");
        }
        // Multi-line replace, whole word.
        WHEN("Replace \"move up\\nG1 X0\" with \"move down\\nG0 X1\", whole word") {
            GCodeFindReplace find_replace({ "move up\\nG1 X0", "move down\\nG0 X1", "rw", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0; home\n"
                // substituted
                "G1 Z1; move down\n"
                "G0 X1 Y1 Z1; perimeter\n"
                "G1 X13 Y32 Z1; infill\n"
                "G1 X13 Y32 Z1; wipe\n");
        }
        // Multi-line replace, whole word, fails.
        WHEN("Replace \"move up\\nG1 X\" with \"move down\\nG0 X\", whole word") {
            GCodeFindReplace find_replace({ "move up\\nG1 X", "move down\\nG0 X", "rw", "" });
            REQUIRE(find_replace.process_layer(gcode) == gcode);
        }
    }

    GIVEN("G-code with decimals") {
        const std::string gcode =
            "G1 Z0.123; home\n"
            "G1 Z1.21; move up\n"
            "G1 X0 Y.33 Z.431 E1.2; perimeter\n";
        WHEN("Missing zeros before dot filled in") {
            GCodeFindReplace find_replace({ "( [XYZEF]-?)\\.([0-9]+)", "\\10.\\2", "r", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z0.123; home\n"
                "G1 Z1.21; move up\n"
                "G1 X0 Y0.33 Z0.431 E1.2; perimeter\n");
        }
    }

    GIVEN("Single layer G-code block with extrusion types") {
        const std::string gcode =
            // Start of a layer.
            "G1 Z1.21; move up\n"
            ";TYPE:Infill\n"
            "G1 X0 Y.33 Z.431 E1.2\n"
            ";TYPE:Solid infill\n"
            "G1 X1 Y.3 Z.431 E0.1\n"
            ";TYPE:Top solid infill\n"
            "G1 X1 Y.3 Z.431 E0.1\n"
            ";TYPE:Top solid infill\n"
            "G1 X1 Y.3 Z.431 E0.1\n"
            ";TYPE:Perimeter\n"
            "G1 X0 Y.2 Z.431 E0.2\n"
            ";TYPE:External perimeter\n"
            "G1 X1 Y.3 Z.431 E0.1\n"
            ";TYPE:Top solid infill\n"
            "G1 X1 Y.3 Z.431 E0.1\n"
            ";TYPE:External perimeter\n"
            "G1 X1 Y.3 Z.431 E0.1\n";
        WHEN("Change extrusion rate of top solid infill, single line modifier") {
            GCodeFindReplace find_replace({ "(;TYPE:Top solid infill\\n)(.*?)(;TYPE:[^T][^o][^p][^ ][^s]|$)", "${1}M221 S98\\n${2}M221 S95\\n${3}", "rs", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z1.21; move up\n"
                ";TYPE:Infill\n"
                "G1 X0 Y.33 Z.431 E1.2\n"
                ";TYPE:Solid infill\n"
                "G1 X1 Y.3 Z.431 E0.1\n"
                ";TYPE:Top solid infill\n"
                "M221 S98\n"
                "G1 X1 Y.3 Z.431 E0.1\n"
                ";TYPE:Top solid infill\n"
                "G1 X1 Y.3 Z.431 E0.1\n"
                "M221 S95\n"
                ";TYPE:Perimeter\n"
                "G1 X0 Y.2 Z.431 E0.2\n"
                ";TYPE:External perimeter\n"
                "G1 X1 Y.3 Z.431 E0.1\n"
                ";TYPE:Top solid infill\n"
                "M221 S98\n"
                "G1 X1 Y.3 Z.431 E0.1\n"
                "M221 S95\n"
                ";TYPE:External perimeter\n"
                "G1 X1 Y.3 Z.431 E0.1\n");
        }
        WHEN("Change extrusion rate of top solid infill, no single line modifier (incorrect)") {
            GCodeFindReplace find_replace({ "(;TYPE:Top solid infill\\n)(.*?)(;TYPE:[^T][^o][^p][^ ][^s]|$)", "${1}M221 S98\\n${2}\\nM221 S95${3}", "r", "" });
            REQUIRE(find_replace.process_layer(gcode) ==
                "G1 Z1.21; move up\n"
                ";TYPE:Infill\n"
                "G1 X0 Y.33 Z.431 E1.2\n"
                ";TYPE:Solid infill\n"
                "G1 X1 Y.3 Z.431 E0.1\n"
                ";TYPE:Top solid infill\n"
                "M221 S98\n"
                "G1 X1 Y.3 Z.431 E0.1\n"
                "M221 S95\n"
                ";TYPE:Top solid infill\n"
                "M221 S98\n"
                "G1 X1 Y.3 Z.431 E0.1\n"
                "M221 S95\n"
                ";TYPE:Perimeter\n"
                "G1 X0 Y.2 Z.431 E0.2\n"
                ";TYPE:External perimeter\n"
                "G1 X1 Y.3 Z.431 E0.1\n"
                ";TYPE:Top solid infill\n"
                "M221 S98\n"
                "G1 X1 Y.3 Z.431 E0.1\n"
                "M221 S95\n"
                ";TYPE:External perimeter\n"
                "G1 X1 Y.3 Z.431 E0.1\n");
        }
    }
}

TEST_CASE("A G-code substitution that is not valid names its number", "[GCodeFindReplace]")
{
    using Catch::Matchers::ContainsSubstring;
    const std::vector<std::string> rules = {"M104", "M109", "", "", "G1 (X", "", "r", ""};
    CHECK_THROWS_AS(GCodeFindReplace(rules), RuntimeError);
    CHECK_THROWS_WITH(GCodeFindReplace(rules), ContainsSubstring("substitution 2"));
    // Without the regular expression flag the same text is searched for as it is.
    CHECK(GCodeFindReplace({"G1 (X", "ok", "", ""}).process_layer("G1 (X") == "ok");
}

TEST_CASE("A G-code substitution list with an incomplete rule is refused", "[GCodeFindReplace]")
{
    const size_t size = GENERATE(1, 2, 3, 5);
    CHECK_THROWS_AS(GCodeFindReplace(std::vector<std::string>(size, "a")), RuntimeError);
}

TEST_CASE("A regular expression that backtracks without end fails with an error", "[GCodeFindReplace]")
{
    const GCodeFindReplace find_replace({"(a|aa|b?a)+$c", "", "rs", ""});
    CHECK_THROWS_AS(find_replace.process_layer(std::string(5000, 'a')), RuntimeError);
}

TEST_CASE("A G-code substitution with nothing to find changes nothing", "[GCodeFindReplace]")
{
    const std::string flags = GENERATE("", "r", "iw", "riws");
    CHECK(GCodeFindReplace({"", "X", flags, "note"}).process_layer("G1 X1\n") == "G1 X1\n");
}

TEST_CASE("A G-code substitution whose text to find is only a NUL character changes nothing", "[GCodeFindReplace]")
{
    const std::string flags = GENERATE("", "i", "w", "iw");
    CHECK(GCodeFindReplace({"\\0", "X", flags, ""}).process_layer("G1 X1\n") == "G1 X1\n");
}

TEST_CASE("Whole word holds for every alternative of a regular expression", "[GCodeFindReplace]")
{
    CHECK(GCodeFindReplace({"G1|G2", "G0", "rw", ""}).process_layer("G1 G2 G10 G17 G21 XG2\n") == "G0 G0 G10 G17 G21 XG2\n");
}

TEST_CASE("Plain whole words are found in any case", "[GCodeFindReplace]")
{
    CHECK(GCodeFindReplace({"m106", "M107", "iw", ""}).process_layer("M106 m106 M1060\n") == "M107 M107 M1060\n");
}

TEST_CASE("G-code substitutions run in the order of the list", "[GCodeFindReplace]")
{
    CHECK(GCodeFindReplace({"A", "B", "", "", "B", "C", "r", "", "C", "D", "i", ""}).process_layer("A c\n") == "D D\n");
}

TEST_CASE("A G-code substitution never writes a NUL character", "[GCodeFindReplace]")
{
    const std::string flags = GENERATE("", "r");
    const std::string out   = GCodeFindReplace({"M107", "\\0M106\\x00", flags, ""}).process_layer("M107\nG28\n");
    CHECK(out.find('\0') == std::string::npos);
    CHECK_THAT(out, Catch::Matchers::EndsWith("\nG28\n"));
}

TEST_CASE("G-code substitutions keep separators, quotes, backslashes and line breaks when saved", "[GCodeFindReplace][Config]")
{
    const std::vector<std::string> rules = {
        "G1 X0 ; \"home\"", "a;b\\n\\\\c", "", "first; \"note\"",
        "(;TYPE:.*\\n)\\s+", "${1}M117 'x', y\n; next line\r\n\t", "rs", "",
        "", "", "", "",
        "\\", "\"", "iw", "příliš",
    };
    DynamicPrintConfig config;
    config.set_key_value("gcode_substitutions", new ConfigOptionStrings(rules));

    DynamicPrintConfig text;
    text.set_deserialize_strict("gcode_substitutions", config.opt_serialize("gcode_substitutions"));
    CHECK(text.option<ConfigOptionStrings>("gcode_substitutions")->values == rules);

    // A process preset and the settings of a 3mf project are both written this way.
    const std::string from = GENERATE("User", "project");
    ScopedTemporaryFile file(".json");
    config.save_to_json(file.string(), "rules", from, "1.0.0.0");
    DynamicPrintConfig loaded;
    ConfigSubstitutionContext context(ForwardCompatibilitySubstitutionRule::Disable);
    std::map<std::string, std::string> key_values;
    std::string reason;
    REQUIRE(loaded.load_from_json(file.string(), context, true, key_values, reason) == 0);
    CHECK(loaded.option<ConfigOptionStrings>("gcode_substitutions")->values == rules);
}
