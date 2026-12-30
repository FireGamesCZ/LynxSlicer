#pragma once

// LynxSlicer: pure logic of the extra Bambu cloud accounts. The caller does any locking.

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include <nlohmann/json.hpp>

namespace Slic3r { namespace LynxBambu {

// dev_id -> index (> 0) of the extra account it belongs to. A dev_id that is absent is the primary's.
using Owners = std::map<std::string, int>;

inline int owner_of(const Owners& owners, const std::string& dev_id)
{
    const auto it = owners.find(dev_id);
    return it == owners.end() ? 0 : it->second;
}

// The dev_ids of a get_user_print_info body, in order. False when the body holds no device list.
inline bool device_ids(const std::string& body, std::vector<std::string>& ids)
{
    const auto json = nlohmann::json::parse(body, nullptr, false);
    if (!json.is_object() || !json.contains("devices") || !json["devices"].is_array())
        return false;
    for (const auto& device : json["devices"])
        if (device.is_object() && device.contains("dev_id") && device["dev_id"].is_string())
            ids.push_back(device["dev_id"].get<std::string>());
    return true;
}

// Appends the extras' printers to the primary's list and records who owns them. A printer the primary
// lists stays the primary's. An owner is only forgotten when the primary claims the printer, so a
// failed or shortened list never hands an extra's printer to the primary. A printer the app uses
// over LAN (lan) is the primary's in the same way, but is not listed.
// Without a device list of the primary's own the body stays as it is: adding one would make the
// device manager erase the primary's machines.
inline std::string merge_print_info(const std::string& primary,
                                    const std::vector<std::pair<int, std::string>>& extras,
                                    Owners& owners,
                                    const std::set<std::string>& lan = {})
{
    auto merged = nlohmann::json::parse(primary, nullptr, false);
    if (!merged.is_object() || !merged.contains("devices") || !merged["devices"].is_array())
        return primary;

    std::vector<std::string> primary_ids;
    device_ids(primary, primary_ids);
    std::set<std::string> listed(primary_ids.begin(), primary_ids.end());
    for (const std::string& id : primary_ids)
        owners.erase(id);
    for (const std::string& id : lan)
        owners.erase(id);

    bool added = false;
    for (const auto& [account, body] : extras) {
        const auto json = nlohmann::json::parse(body, nullptr, false);
        if (!json.is_object() || !json.contains("devices") || !json["devices"].is_array())
            continue;
        for (auto device : json["devices"]) {
            if (!device.is_object() || !device.contains("dev_id") || !device["dev_id"].is_string())
                continue;
            const std::string id = device["dev_id"].get<std::string>();
            if (id.empty() || lan.count(id) || !listed.insert(id).second)
                continue;
            // The device manager reads these keys on every entry.
            for (const char* key : {"dev_name", "dev_online", "task_status"})
                if (!device.contains(key))
                    device[key] = nullptr;
            device.erase("dev_access_code"); // without it nothing can open the printer's direct channels
            merged["devices"].push_back(std::move(device));
            owners[id] = account;
            added = true;
        }
    }
    return added ? merged.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) : primary;
}

// Splits a subscribe list by owner; key 0 is the primary.
inline std::map<int, std::vector<std::string>> split_by_owner(const std::vector<std::string>& dev_ids, const Owners& owners)
{
    std::map<int, std::vector<std::string>> split;
    for (const std::string& id : dev_ids)
        split[owner_of(owners, id)].push_back(id);
    return split;
}

// The read-only gate: exactly one top-level object, asking for status. Everything else is refused.
inline bool is_read_only_message(const std::string& message)
{
    if (message.find('\0') != std::string::npos) // the plug-in might read only up to it
        return false;
    const auto json = nlohmann::json::parse(message, nullptr, false);
    if (!json.is_object() || json.size() != 1)
        return false;
    const auto it = json.begin();
    if (!it.value().is_object() || !it.value().contains("command") || !it.value()["command"].is_string())
        return false;
    const std::string command = it.value()["command"].get<std::string>();
    if (it.key() == "info")
        return command == "get_version";
    return it.key() == "pushing" && (command == "pushall" || command == "start" || command == "stop");
}

}} // namespace Slic3r::LynxBambu
