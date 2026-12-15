#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace Slic3r { namespace GUI {

// The filament slot the Filaments tab writes to: `last_idx` while it still holds `open_preset`,
// else the first of the first `count` slots that does. -1 when none does.
inline int pick_filament_slot(const std::vector<std::string>& slots, std::size_t count, const std::string& open_preset, int last_idx)
{
    count = std::min(count, slots.size());
    auto holds = [&](int idx) { return idx >= 0 && std::size_t(idx) < count && slots[std::size_t(idx)] == open_preset; };
    if (holds(last_idx))
        return last_idx;
    const auto end = slots.begin() + std::ptrdiff_t(count);
    const int  idx = int(std::find(slots.begin(), end, open_preset) - slots.begin());
    return holds(idx) ? idx : -1;
}

}} // namespace Slic3r::GUI
