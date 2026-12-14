#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <string>
#include <utility>

#include <wx/string.h>

#include "libslic3r_version.h"
#include "slic3r/GUI/I18N.hpp"

using Slic3r::GUI::I18N::rebrand;

namespace {
std::string branded(const char *s) { return rebrand(wxString::FromUTF8(s)).ToStdString(); }
const std::string NAME = SLIC3R_APP_NAME;
} // namespace

TEST_CASE("Upstream's name for the application shows the fork's name", "[Rebrand]")
{
    auto [in, out] = GENERATE(table<std::string, std::string>({
        {"Welcome to Orca Slicer", "Welcome to " + NAME},
        {"Restart OrcaSlicer.", "Restart " + NAME + "."},
        {"OrcaSlicer's window", NAME + "'s window"},
        {"If enabled, Orca will remember", "If enabled, " + NAME + " will remember"},
        {"the printer and Orca.", "the printer and " + NAME + "."},
        {"Willkommen bei Orca Slicer", "Willkommen bei " + NAME},
    }));
    CAPTURE(in);
    CHECK(branded(in.c_str()) == out);
}

TEST_CASE("Upstream's services, assets, files and links keep the Orca name", "[Rebrand]")
{
    auto in = GENERATE(as<std::string>{}, "Sync through Orca Cloud", "Orca Cube", "Orca Tolerance Test",
                       "Orca Preset Bundle (*.orca_bundle)|*.orca_bundle", "github.com/OrcaSlicer/OrcaSlicer",
                       "OrcaSlicer.conf", "OrcaSlicer-2.3.0", "OrcaCloud", "Orcas swim");
    CAPTURE(in);
    CHECK(branded(in.c_str()) == in);
}
