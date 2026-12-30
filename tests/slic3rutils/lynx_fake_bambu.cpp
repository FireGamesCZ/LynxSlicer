// LynxSlicer: a stand-in for the Bambu network plug-in. Every call is recorded in memory and read back
// through lynx_fake_calls(). The device list is <config dir>/devices.json; no file means the request fails.

#include "slic3r/Utils/bambu_networking.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <ios>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define FAKE extern "C" __declspec(dllexport)
#pragma warning(disable : 4190) // C linkage returning std::string, as the real plug-in does
#else
#define FAKE extern "C" __attribute__((visibility("default")))
#endif

namespace {
std::mutex                        g_mutex; // the calls below come from several threads
std::vector<std::string>          g_calls;
std::string                       g_config_dir;
std::string                       g_selected;
std::function<void(int, int)>     g_server_connected;
std::function<void(std::string, std::string)> g_message;
std::function<void(std::string)>  g_printer_connected;
std::function<void(std::string)>  g_subscribe_failure;
std::function<std::string()>      g_country_code;
std::function<void(std::string)>  g_camera_url;
int                               g_agent;
int                               g_list_requests;
// Read when the library is loaded, so a copy loaded later can report another version than the first.
const std::string                 g_version = std::getenv("LYNX_FAKE_VERSION") ? std::getenv("LYNX_FAKE_VERSION") : "02.08.04.00";

// <config dir>/calls, when it exists, gets every call too: for a test that is in another process.
int record(const std::string& call)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_calls.push_back(call);
    if (std::ifstream(g_config_dir + "/calls"))
        std::ofstream(g_config_dir + "/calls", std::ios::app) << call << std::endl;
    return 0;
}

std::string join(const std::vector<std::string>& list)
{
    std::string joined;
    for (const auto& item : list)
        joined += (joined.empty() ? "" : ",") + item;
    return joined;
}
} // namespace

FAKE void lynx_fake_calls(std::vector<std::string>* out)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    *out = g_calls;
}
FAKE int lynx_fake_list_requests()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_list_requests;
}
FAKE void lynx_fake_clear()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_calls.clear();
}
FAKE void lynx_fake_server_connected(int return_code)
{
    if (g_server_connected)
        g_server_connected(return_code, 0);
}
FAKE void lynx_fake_message(const std::string& dev_id, const std::string& msg);

FAKE int bambu_network_set_on_printer_connected_fn(void*, std::function<void(std::string)> fn) { g_printer_connected = fn; return 0; }
FAKE int bambu_network_set_on_subscribe_failure_fn(void*, std::function<void(std::string)> fn) { g_subscribe_failure = fn; return 0; }
FAKE int bambu_network_set_get_country_code_fn(void*, std::function<std::string()> fn) { g_country_code = fn; return 0; }
FAKE void lynx_fake_printer_connected(const std::string& dev_id)
{
    if (g_printer_connected)
        g_printer_connected(dev_id);
}
FAKE void lynx_fake_subscribe_failure(const std::string& dev_id)
{
    if (g_subscribe_failure)
        g_subscribe_failure(dev_id);
}
FAKE void lynx_fake_country_code(std::string* out)
{
    if (g_country_code)
        *out = g_country_code();
}
// <config dir>/throw makes the requests below throw.
static void maybe_throw()
{
    if (std::ifstream(g_config_dir + "/throw"))
        throw std::runtime_error("fake plug-in failure");
}
FAKE int bambu_network_refresh_connection(void*)
{
    record("refresh_connection");
    maybe_throw();
    return 0;
}

FAKE std::string bambu_network_get_version() { return g_version; }
FAKE void* bambu_network_create_agent(std::string)
{
    std::cout << "use_count = 4" << std::endl; // as the real one
    return &g_agent;
}
FAKE int bambu_network_destroy_agent(void*)
{
    if (std::ifstream(g_config_dir + "/hang_exit"))
        std::this_thread::sleep_for(std::chrono::hours(1));
    return 0;
}
// <config dir>/hang_start, once: the next start works.
FAKE int bambu_network_start(void*)
{
    if (std::remove((g_config_dir + "/hang_start").c_str()) == 0)
        std::this_thread::sleep_for(std::chrono::hours(1));
    return 0;
}
FAKE int bambu_network_set_config_dir(void*, std::string dir) { g_config_dir = dir; return 0; }
FAKE int bambu_network_set_on_server_connected_fn(void*, std::function<void(int, int)> fn) { g_server_connected = fn; return 0; }
FAKE int bambu_network_connect_server(void*)
{
    record("connect_server");
    // <config dir>/auto_connect connects at once.
    if (std::ifstream(g_config_dir + "/auto_connect") && g_server_connected)
        g_server_connected(0, 0);
    return 0;
}
FAKE int bambu_network_start_subscribe(void*, std::string module)
{
    // <config dir>/slow_subscribe keeps the caller here before the call counts.
    if (std::ifstream(g_config_dir + "/slow_subscribe"))
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    return record("start_subscribe " + module);
}
FAKE int bambu_network_stop_subscribe(void*, std::string module) { return record("stop_subscribe " + module); }
FAKE int bambu_network_add_subscribe(void*, std::vector<std::string> list) { return record("add_subscribe " + join(list)); }
FAKE int bambu_network_del_subscribe(void*, std::vector<std::string> list) { return record("del_subscribe " + join(list)); }
FAKE void bambu_network_enable_multi_machine(void*, bool) { record("enable_multi_machine"); }
FAKE int bambu_network_send_message(void*, std::string dev_id, std::string json, int qos, int flag)
{
    record("send_message " + dev_id + " " + json + (qos || flag ? " " + std::to_string(qos) + "/" + std::to_string(flag) : ""));
    if (json == "crash")
        std::_Exit(3);
    if (json == "hang")
        std::this_thread::sleep_for(std::chrono::hours(1));
    if (json == "echo" && g_message)
        g_message(dev_id, std::string("bytes \xff\x00 kept", 13));
    return 0;
}
FAKE int bambu_network_send_message_to_printer(void*, std::string dev_id, std::string, int, int) { return record("send_message_to_printer " + dev_id); }
FAKE int bambu_network_set_on_message_fn(void*, std::function<void(std::string, std::string)> fn) { g_message = fn; return 0; }
FAKE void lynx_fake_message(const std::string& dev_id, const std::string& msg)
{
    if (g_message)
        g_message(dev_id, msg);
}
FAKE std::string bambu_network_get_user_selected_machine(void*)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_selected;
}
FAKE int bambu_network_set_user_selected_machine(void*, std::string dev_id)
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_selected = dev_id;
    }
    return record("select " + dev_id);
}
FAKE int bambu_network_get_user_print_info(void*, unsigned int* http_code, std::string* body)
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        ++g_list_requests;
    }
    // <config dir>/delay_ms makes the request slow.
    int delay = 0;
    if (std::ifstream(g_config_dir + "/delay_ms") >> delay)
        std::this_thread::sleep_for(std::chrono::milliseconds(delay));
    maybe_throw();
    std::ifstream file(g_config_dir + "/devices.json");
    if (!file) {
        *http_code = 500;
        return -1;
    }
    std::ostringstream content;
    content << file.rdbuf();
    *http_code = 200;
    *body      = content.str();
    return 0;
}

// Calls that follow the printer to its account.
FAKE void bambu_network_install_device_cert(void*, std::string dev_id, bool lan_only) { record("install_device_cert " + dev_id + (lan_only ? " lan" : "")); }
FAKE int bambu_network_modify_printer_name(void*, std::string dev_id, std::string name) { return record("modify_printer_name " + dev_id + " " + name); }
FAKE int bambu_network_get_camera_url(void*, std::string dev_id, std::function<void(std::string)> callback)
{
    record("get_camera_url " + dev_id);
    callback("bambu:///" + dev_id);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_camera_url = callback;
    return 0;
}
FAKE void lynx_fake_late_camera_url() { g_camera_url("late"); }
FAKE int bambu_network_get_printer_firmware(void*, std::string dev_id, unsigned*, std::string*) { return record("get_printer_firmware " + dev_id); }
FAKE int bambu_network_get_hms_snapshot(void*, std::string& dev_id, std::string& file, std::function<void(std::string, int)> callback)
{
    record("get_hms_snapshot " + dev_id + " " + file);
    if (file == "refused")
        return -1;
    if (file == "image" && callback)
        callback(std::string("\x89\x00\xff", 3), 200);
    return 0;
}
FAKE int bambu_network_get_subtask_info(void*, std::string id, std::string*, unsigned int*, std::string*) { return record("get_subtask_info " + id); }

// What a print does is its project_name.
FAKE int bambu_network_start_print(void*, Slic3r::PrintParams params, Slic3r::OnUpdateStatusFn update, Slic3r::WasCancelledFn cancel, Slic3r::OnWaitFn wait)
{
    record("start_print " + params.dev_id);
    if (params.project_name == "all fields")
        record(params.queue_plate_id + (params.try_emmc_print ? " emmc " : " ") + std::to_string(params.extruder_cali_manual_mode) + " " + params.filename);
    if (params.project_name == "report") {
        update(1, 50, "half");
        const bool go_on = wait(3, "job");
        update(5, 0, cancel() ? "cancelled" : go_on ? "go on" : "stop");
    }
    if (params.project_name == "until cancelled") {
        update(1, 1, "");
        while (!cancel())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return BAMBU_NETWORK_ERR_CANCELED;
    }
    if (params.project_name == "hang")
        std::this_thread::sleep_for(std::chrono::hours(1));
    if (params.project_name == "crash")
        std::_Exit(3);
    return 0;
}
FAKE int bambu_network_start_sdcard_print(void*, Slic3r::PrintParams params, Slic3r::OnUpdateStatusFn, Slic3r::WasCancelledFn)
{
    return record("start_sdcard_print " + params.dev_id);
}

// The calls an extra account must never receive. Their arguments are not looked at, so the parameter
// lists are left out; a call that gets through is still recorded.
FAKE int bambu_network_start_local_print_with_record(void*) { return record("start_local_print_with_record"); }
FAKE int bambu_network_start_send_gcode_to_sdcard(void*) { return record("start_send_gcode_to_sdcard"); }
FAKE int bambu_network_start_local_print(void*) { return record("start_local_print"); }
FAKE int bambu_network_connect_printer(void*) { return record("connect_printer"); }
FAKE int bambu_network_bind(void*) { return record("bind"); }
FAKE int bambu_network_unbind(void*, std::string) { return record("unbind"); }
