#include <catch2/catch_test_macros.hpp>

#include "slic3r/GUI/LynxLayout.hpp"

#include <string>
#include <vector>

using namespace Slic3r::GUI;

TEST_CASE("The filament slot last edited is kept while it still holds the open preset", "[LynxLayout]")
{
    const std::vector<std::string> slots{"PLA", "PETG", "PLA"};
    CHECK(pick_filament_slot(slots, slots.size(), "PLA", 2) == 2);
}

TEST_CASE("The first slot holding the open preset is used when the last one no longer does", "[LynxLayout]")
{
    const std::vector<std::string> slots{"ABS", "PETG", "PETG"};
    CHECK(pick_filament_slot(slots, slots.size(), "PETG", 0) == 1);
}

TEST_CASE("No filament slot is picked when none holds the open preset", "[LynxLayout]")
{
    const std::vector<std::string> slots{"ABS", "PETG"};
    CHECK(pick_filament_slot(slots, slots.size(), "PLA", 1) == -1);
}

TEST_CASE("An out of range last slot falls back to a search", "[LynxLayout]")
{
    const std::vector<std::string> slots{"ABS", "PETG"};
    CHECK(pick_filament_slot(slots, slots.size(), "PETG", 5) == 1);
    CHECK(pick_filament_slot(slots, slots.size(), "PETG", -1) == 1);
}

TEST_CASE("Slots beyond the count are ignored", "[LynxLayout]")
{
    const std::vector<std::string> slots{"ABS", "PETG", "PLA"};
    CHECK(pick_filament_slot(slots, 2, "PLA", 2) == -1);
    CHECK(pick_filament_slot(slots, 2, "PETG", 2) == 1);
    CHECK(pick_filament_slot({"PETG"}, 5, "PETG", 0) == 0); // a count above the slot count is clamped
}
