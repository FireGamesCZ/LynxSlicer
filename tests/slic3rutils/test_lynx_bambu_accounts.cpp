// LynxSlicer: extra Bambu cloud accounts. The plug-in here is lynx_fake_bambu, never the real one.

#include <catch2/catch_all.hpp>

#include "slic3r/Utils/BBLCloudServiceAgent.hpp"
#include "slic3r/Utils/BBLNetworkPlugin.hpp"
#include "slic3r/Utils/ICameraSignalingChannel.hpp"
#include "slic3r/Utils/LynxBambuAccounts.hpp"
#include "slic3r/Utils/LynxBambuRouting.hpp"
#include "slic3r/Utils/NetworkAgent.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <boost/dll/runtime_symbol_info.hpp>
#include <boost/filesystem.hpp>
#include <boost/nowide/cstdlib.hpp>
#include <boost/nowide/fstream.hpp>
#include <nlohmann/json.hpp>

using namespace Slic3r;
using nlohmann::json;
namespace fs = boost::filesystem;

namespace {

std::string list_of(const std::vector<std::string>& ids)
{
    json devices = json::array();
    for (const auto& id : ids)
        devices.push_back({{"dev_id", id}, {"dev_name", id + " name"}, {"dev_access_code", "12345678"}});
    return json{{"message", "success"}, {"devices", devices}}.dump();
}

std::vector<std::string> ids_of(const std::string& body)
{
    std::vector<std::string> ids;
    LynxBambu::device_ids(body, ids);
    return ids;
}

using Ids = std::vector<std::string>;

} // namespace

TEST_CASE("Extra accounts' printers are appended and the primary's list is left alone", "[LynxBambu]")
{
    LynxBambu::Owners owners;
    const std::string primary = list_of({"A2", "A1"});

    const auto merged = json::parse(LynxBambu::merge_print_info(primary, {{1, list_of({"B1", "A1"})}, {2, list_of({"C1", "B1"})}}, owners));
    REQUIRE(ids_of(merged.dump()) == Ids{"A2", "A1", "B1", "C1"});
    CHECK(merged["devices"][0] == json::parse(primary)["devices"][0]);
    CHECK_FALSE(merged["devices"][2].contains("dev_access_code"));
    CHECK_FALSE(merged["devices"][3].contains("dev_access_code"));
    CHECK(owners == LynxBambu::Owners{{"B1", 1}, {"C1", 2}});

    SECTION("a failed or malformed extra list leaves the primary's body as it is")
    {
        for (const std::string& body : {std::string(), std::string("oops"), std::string("{\"devices\":1}"), list_of({})})
            CHECK(LynxBambu::merge_print_info(primary, {{1, body}}, owners) == primary);
        CHECK(LynxBambu::owner_of(owners, "B1") == 1); // still the extra's
    }
    SECTION("a primary body without a device list gets none")
    {
        CHECK(LynxBambu::merge_print_info("{\"message\":\"success\"}", {{1, list_of({"B1"})}}, owners) == "{\"message\":\"success\"}");
    }
    SECTION("a printer the primary claims is the primary's")
    {
        LynxBambu::merge_print_info(list_of({"B1"}), {{1, list_of({"B1"})}}, owners);
        CHECK(LynxBambu::owner_of(owners, "B1") == 0);
    }
}

TEST_CASE("A subscribe list is split by owner", "[LynxBambu]")
{
    const auto split = LynxBambu::split_by_owner({"A1", "B1", "A2"}, {{"B1", 1}});
    REQUIRE(split.size() == 2);
    CHECK(split.at(0) == Ids{"A1", "A2"});
    CHECK(split.at(1) == Ids{"B1"});
}

TEST_CASE("Commands pass the gate to an extra's printer, anything that starts a print does not", "[LynxBambu]")
{
    const char* passed = GENERATE(R"({"pushing":{"command":"pushall"}})", R"({"info":{"command":"get_version"}})",
                                  R"({"system":{"command":"ledctrl","led_node":"chamber_light"}})", R"({"print":{"command":"stop"}})",
                                  R"({"print":{"command":"gcode_line","param":"G28 \n"}})", R"({"print":{"command":"extrusion_cali_get"}})");
    CAPTURE(passed);
    CHECK(LynxBambu::is_control_message(passed));
    CHECK_FALSE(LynxBambu::is_control_message(std::string(passed) + '\0'));

    const char* refused = GENERATE(R"({"print":{"command":"project_file"}})", R"({"print":{"command":"gcode_file"}})",
                                   R"({"print":{"command":"extrusion_cali"}})", R"({"print":{"command":"flowrate_cali"}})",
                                   R"({"pushing":{"command":"pushall"},"print":{"command":"project_file"}})",
                                   R"({"print":{"command":1}})", R"({"print":{}})", R"({"print":"x"})", R"([{"print":{"command":"stop"}}])",
                                   R"({})", R"({"info":{"command":"get_version"}} {"print":{}})", "not json", "");
    CAPTURE(refused);
    CHECK_FALSE(LynxBambu::is_control_message(refused));
}

namespace {

fs::path fake_library() { return boost::dll::program_location().parent_path() / LYNX_FAKE_BAMBU; }

bool wait_for(const std::function<bool()>& done)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done()) {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return true;
}

// A temporary data dir with the primary's fake plug-in and, on request, account folders.
struct FakeSetup
{
    fs::path                       dir{fs::temp_directory_path() / fs::unique_path("lynx-bambu-%%%%-%%%%")};
    LynxBambuAccounts::PluginPtr   primary;
    std::shared_ptr<BBLCloudServiceAgent> primary_cloud;

    FakeSetup()
    {
        const fs::path built = fake_library();
        REQUIRE(fs::exists(built));
        fs::create_directories(dir / "primary");
        const fs::path library = dir / "primary" / built.filename();
        fs::copy_file(built, library);
        primary = LynxBambuAccounts::load_instance(library.string(), "02.08.04");
        REQUIRE(primary);
        primary->create_agent((dir / "primary").string());
        primary_cloud = std::make_shared<BBLCloudServiceAgent>(primary.get());
        primary_cloud->set_config_dir((dir / "primary").string());
    }
    ~FakeSetup()
    {
        primary_cloud.reset();
        primary.reset();
        boost::system::error_code ec;
        fs::remove_all(dir, ec);
    }

    void set_list(const fs::path& folder, const Ids& ids)
    {
        boost::nowide::ofstream((folder / "devices.json").string()) << list_of(ids);
    }
    fs::path add_account(int index, const Ids& ids)
    {
        const fs::path folder = dir / "bambu_accounts" / std::to_string(index);
        fs::create_directories(folder);
        boost::nowide::ofstream((folder / "BambuNetworkEngine.conf").string()) << "";
        set_list(folder, ids);
        return folder;
    }
    // No retries unless a test asks for them.
    LynxBambuAccounts::Config config() const
    {
        return {dir.string(), dir.string(), "US", {}, std::chrono::milliseconds(0), std::chrono::milliseconds(3000), {}, {}};
    }
};

std::vector<std::string> calls(BBLNetworkPlugin& plugin)
{
    using Fn = void (*)(std::vector<std::string>*);
    std::vector<std::string> out;
    reinterpret_cast<Fn>(plugin.get_function("lynx_fake_calls"))(&out);
    return out;
}

void clear_calls(BBLNetworkPlugin& plugin)
{
    reinterpret_cast<void (*)()>(plugin.get_function("lynx_fake_clear"))();
}

bool has(const std::vector<std::string>& calls, const std::string& call)
{
    return std::find(calls.begin(), calls.end(), call) != calls.end();
}

void server_connected(BBLNetworkPlugin& plugin)
{
    using Fn = void (*)(int);
    reinterpret_cast<Fn>(plugin.get_function("lynx_fake_server_connected"))(0);
}

// Merges until the background refreshes have delivered the expected printers.
bool merges_to(LynxBambuAccounts& accounts, const std::string& body, const Ids& ids)
{
    return wait_for([&] { return ids_of(accounts.merge(body)) == ids; });
}

void run_now(std::function<void()> fn) { fn(); }

struct FakeChannel : ICameraSignalingChannel
{
    void open() override {}
    void close() override {}
    void send_offer(std::string) override {}
    void send_ice(std::string, std::string) override {}
};

// The Bambu cloud agent has no signaling channel of its own to tell a refusal from.
struct CameraCloud : BBLCloudServiceAgent
{
    using BBLCloudServiceAgent::BBLCloudServiceAgent;
    std::unique_ptr<ICameraSignalingChannel> create_camera_signaling_channel(const std::string&) override
    {
        return std::make_unique<FakeChannel>();
    }
};

PrintParams params_for(const std::string& dev_id)
{
    PrintParams params{};
    params.dev_id = dev_id;
    return params;
}

} // namespace

TEST_CASE("Without an account folder nothing is loaded or created", "[LynxBambu]")
{
    FakeSetup setup;
    LynxBambuAccounts accounts;
    accounts.start(*setup.primary, setup.config());

    CHECK(accounts.accounts().empty());
    CHECK_FALSE(fs::exists(setup.dir / "bambu_accounts"));
    const std::string body = list_of({"A1"});
    CHECK(accounts.merge(body) == body);

    LynxBambuPrinterAgent router(accounts, setup.primary.get());
    router.send_message("A1", R"({"print":{}})", 0, 0);
    router.set_user_selected_machine("A1");
    router.add_subscribe({"A1"});
    CHECK(calls(*setup.primary) == Ids{R"(send_message A1 {"print":{}})", "select A1", "add_subscribe A1"});
}

TEST_CASE("Calls are routed by the printer's account and nothing prints on an extra", "[LynxBambu]")
{
    FakeSetup setup;
    setup.set_list(setup.dir / "primary", {"A1"});
    setup.add_account(1, {"B1"});
    const fs::path second = setup.add_account(2, {"C1"});

    LynxBambuAccounts accounts;
    accounts.set_queue_on_main_fn(run_now);
    accounts.start(*setup.primary, setup.config());
    REQUIRE(accounts.accounts().size() == 2);
    auto one = accounts.account(1), two = accounts.account(2);
    BBLNetworkPlugin& b = *one->plugin;
    BBLNetworkPlugin& c = *two->plugin;
    CHECK(b.get_function("lynx_fake_calls") != c.get_function("lynx_fake_calls")); // two copies, two states
    CHECK(b.get_function("lynx_fake_calls") != setup.primary->get_function("lynx_fake_calls"));

    LynxBambuPrinterAgent router(accounts, setup.primary.get());
    router.set_user_selected_machine("A1");

    std::string  body;
    unsigned int http_code;
    REQUIRE(setup.primary_cloud->get_user_print_info(&http_code, &body) == 0);
    REQUIRE(merges_to(accounts, body, {"A1", "B1", "C1"}));

    server_connected(b);
    server_connected(c);
    CHECK(has(calls(b), "start_subscribe app"));
    CHECK(has(calls(b), "select B1"));
    CHECK(has(calls(b), "add_subscribe B1"));
    CHECK(has(calls(c), "add_subscribe C1"));

    // An extra's failed request keeps its last list.
    fs::remove(second / "devices.json");
    CHECK(ids_of(accounts.merge(body)) == Ids{"A1", "B1", "C1"});
    CHECK(ids_of(accounts.merge(body)) == Ids{"A1", "B1", "C1"});

    clear_calls(*setup.primary);
    clear_calls(b);
    clear_calls(c);

    REQUIRE(wait_for([&] { return one.use_count() == 2 && two.use_count() == 2; })); // no refresh in flight
    clear_calls(b);
    clear_calls(c);
    CHECK(router.send_message("B1", R"({"pushing":{"command":"pushall"}})", 0, 0) == 0);
    CHECK(router.send_message("A1", R"({"print":{}})", 0, 0) == 0);
    CHECK(calls(b) == Ids{R"(send_message B1 {"pushing":{"command":"pushall"}})"});
    CHECK(calls(*setup.primary) == Ids{R"(send_message A1 {"print":{}})"});

    clear_calls(*setup.primary);
    clear_calls(b);
    CHECK(router.send_message("B1", R"({"print":{"command":"stop"}})", 0, 0) == 0);
    router.install_device_cert("B1", false);
    router.install_device_cert("A1", false);
    CHECK(router.get_hms_snapshot("B1", "file", nullptr) == 0);
    CHECK(router.get_hms_snapshot("A1", "file", nullptr) == 0);
    CHECK(calls(b) == Ids{R"(send_message B1 {"print":{"command":"stop"}})", "install_device_cert B1", "get_hms_snapshot B1 file"});
    CHECK(calls(*setup.primary) == Ids{"install_device_cert A1", "get_hms_snapshot A1 file"});
    CHECK(calls(c).empty());

    clear_calls(*setup.primary);
    clear_calls(b);
    const auto refuse_all = [&] {
        CHECK(router.send_message("B1", R"({"print":{"command":"project_file"}})", 0, 0) != 0);
        CHECK(router.send_message_to_printer("B1", R"({"pushing":{}})", 0, 0) != 0);
        PrinterConnectionParams lan{};
        lan.dev_id = "B1";
        CHECK(router.connect_printer(lan) != 0);
        CHECK(router.start_print(params_for("B1"), nullptr, nullptr, nullptr) != 0);
        CHECK(router.start_local_print_with_record(params_for("B1"), nullptr, nullptr, nullptr) != 0);
        CHECK(router.start_send_gcode_to_sdcard(params_for("B1"), nullptr, nullptr, nullptr) != 0);
        CHECK(router.start_local_print(params_for("B1"), nullptr, nullptr) != 0);
        CHECK(router.start_sdcard_print(params_for("B1"), nullptr, nullptr) != 0);
        CHECK(router.bind("ip", "B1", "model", "sec", "tz", false, nullptr) != 0);
        CHECK(router.unbind("B1") != 0);
        router.install_device_cert("B1", true);
    };
    refuse_all();
    CHECK(calls(*setup.primary).empty());
    CHECK(calls(b).empty());

    // Selecting an extra's printer keeps the primary's one followed.
    router.set_user_selected_machine("");
    router.set_user_selected_machine("B1");
    CHECK(router.get_user_selected_machine() == "B1");
    CHECK(calls(*setup.primary) == Ids{"select ", "select A1"});
    CHECK(calls(b) == Ids{"select B1"});

    clear_calls(*setup.primary);
    clear_calls(b);
    router.add_subscribe({"A1", "B1"});
    CHECK(calls(*setup.primary) == Ids{"add_subscribe A1"});
    CHECK(calls(b) == Ids{"add_subscribe B1"});

    // A stopped account's printer is refused, never handed to the primary.
    one.reset();
    two.reset();
    accounts.stop();
    clear_calls(*setup.primary);
    CHECK(router.send_message("B1", R"({"print":{"command":"stop"}})", 0, 0) != 0);
    CHECK(router.get_hms_snapshot("B1", "file", nullptr) != 0);
    router.install_device_cert("B1", false);
    CHECK(router.start_print(params_for("B1"), nullptr, nullptr, nullptr) != 0);
    CHECK(calls(*setup.primary).empty());
}

TEST_CASE("The network agent asks an extra's own account for camera, rename and tasks", "[LynxBambu]")
{
    FakeSetup setup;
    setup.add_account(1, {"NetB1", "NetB2"});
    // The only test that uses the singleton; NetworkAgent knows no other instance.
    auto& accounts = LynxBambuAccounts::instance();
    struct Stop { ~Stop() { LynxBambuAccounts::instance().stop(); } } stop_guard; // also when a check fails
    accounts.start(*setup.primary, setup.config());

    auto cloud = std::make_shared<CameraCloud>(setup.primary.get());
    cloud->set_config_dir((setup.dir / "primary").string());
    NetworkAgent agent(cloud, std::make_shared<LynxBambuPrinterAgent>(accounts, setup.primary.get()));
    setup.set_list(setup.dir / "primary", {"NetA1"});
    std::string  body;
    unsigned int http_code;
    int result = -1;
    REQUIRE(wait_for([&] {
        result = agent.get_user_print_info(&http_code, &body, BBL_CLOUD_PROVIDER);
        return ids_of(body) == Ids{"NetA1", "NetB1", "NetB2"};
    }));
    CHECK(result == 0);
    // The extra's own Bambu agent has no signaling channel; the primary's one here has.
    CHECK(agent.create_camera_signaling_channel("NetB1", BBL_CLOUD_PROVIDER) == nullptr);
    CHECK(agent.create_camera_signaling_channel("NetA1", BBL_CLOUD_PROVIDER) != nullptr);
    CHECK(agent.get_cloud_agent("bbl#1") != nullptr);
    auto extra = accounts.account(1);
    REQUIRE(extra);
    BBLNetworkPlugin& b = *extra->plugin;
    clear_calls(*setup.primary);
    clear_calls(b);

    std::string url;
    const auto  keep_url = [&url](std::string u) { url = std::move(u); };
    CHECK(agent.get_camera_url("NetB1|1.0|x", keep_url, BBL_CLOUD_PROVIDER) == 0);
    CHECK(url == "bambu:///NetB1|1.0|x");
    const auto requests = reinterpret_cast<int (*)()>(b.get_function("lynx_fake_list_requests"));
    REQUIRE(wait_for([&] { return extra.use_count() == 2; })); // no refresh in flight
    const int before = requests();
    CHECK(agent.modify_printer_name("NetB1", "name", BBL_CLOUD_PROVIDER) == 0);
    CHECK(wait_for([&] { return requests() > before; }));
    CHECK(accounts.provider_of("NetB1", BBL_CLOUD_PROVIDER) == "bbl#1");
    CHECK(accounts.provider_of("NetA1", BBL_CLOUD_PROVIDER) == BBL_CLOUD_PROVIDER);
    CHECK(agent.get_subtask_info("7", nullptr, nullptr, nullptr, accounts.provider_of("NetB1", BBL_CLOUD_PROVIDER)) == 0);
    CHECK(calls(b) == Ids{"get_camera_url NetB1|1.0|x", "modify_printer_name NetB1 name", "get_subtask_info 7"});
    CHECK(calls(*setup.primary).empty());

    CHECK(agent.get_camera_url("NetA1|1.0|x", keep_url, BBL_CLOUD_PROVIDER) == 0);
    CHECK(agent.modify_printer_name("NetA1", "name", BBL_CLOUD_PROVIDER) == 0);
    CHECK(calls(*setup.primary) == Ids{"get_camera_url NetA1|1.0|x", "modify_printer_name NetA1 name"});

    // A printer the user took over LAN gets no cloud call from either account.
    accounts.use_over_lan("NetB2");
    clear_calls(*setup.primary);
    clear_calls(b);
    CHECK(agent.get_camera_url("NetB2|1.0|x", keep_url, BBL_CLOUD_PROVIDER) != 0);
    CHECK(url.empty());
    CHECK(agent.modify_printer_name("NetB2", "name", BBL_CLOUD_PROVIDER) != 0);
    CHECK(agent.get_printer_firmware("NetB2", nullptr, nullptr, BBL_CLOUD_PROVIDER) != 0);
    CHECK(agent.create_camera_signaling_channel("NetB2", BBL_CLOUD_PROVIDER) == nullptr);
    CHECK(agent.get_subtask_info("7", nullptr, nullptr, nullptr, accounts.provider_of("NetB2", BBL_CLOUD_PROVIDER)) != 0);
    CHECK(calls(*setup.primary).empty());
    CHECK(calls(b).empty());
    CHECK(agent.get_printer_firmware("NetB1", nullptr, nullptr, BBL_CLOUD_PROVIDER) == 0);
    CHECK(calls(b) == Ids{"get_printer_firmware NetB1"});

    // An address that arrives after the account stopped does not reach the app.
    CHECK(agent.get_camera_url("NetB1|1.0|x", keep_url, BBL_CLOUD_PROVIDER) == 0);
    extra->link->stopped = true;
    reinterpret_cast<void (*)()>(b.get_function("lynx_fake_late_camera_url"))();
    CHECK(url == "bambu:///NetB1|1.0|x");

    // Without its account an extra's printer is refused, never handed to the primary.
    extra.reset();
    accounts.stop();
    clear_calls(*setup.primary);
    CHECK(agent.get_cloud_agent("bbl#1") == nullptr);
    url = "unset";
    CHECK(agent.get_camera_url("NetB1|1.0|x", keep_url, BBL_CLOUD_PROVIDER) != 0);
    CHECK(url.empty());
    CHECK(agent.modify_printer_name("NetB1", "name", BBL_CLOUD_PROVIDER) != 0);
    CHECK(agent.create_camera_signaling_channel("NetB1", BBL_CLOUD_PROVIDER) == nullptr);
    CHECK(calls(*setup.primary).empty());
}

TEST_CASE("A stale library copy is replaced, other folders and versions are ignored", "[LynxBambu]")
{
    FakeSetup      setup;
    const fs::path folder = setup.add_account(1, {"B1"});
    const fs::path copy   = folder / "plugin" / fake_library().filename();
    const fs::path temp   = copy.string() + ".tmp";
    fs::create_directories(copy.parent_path());
    boost::nowide::ofstream(copy.string()) << "stale";
    boost::nowide::ofstream(temp.string()) << "leftover";
    for (const char* name : {"0", "02", "-3", "4x", "12345"}) {
        fs::create_directories(setup.dir / "bambu_accounts" / name);
        boost::nowide::ofstream((setup.dir / "bambu_accounts" / name / "BambuNetworkEngine.conf").string()) << "";
    }
    fs::create_directories(setup.dir / "bambu_accounts" / "5"); // no login

    LynxBambuAccounts accounts;
    accounts.start(*setup.primary, setup.config());
    REQUIRE(accounts.accounts().size() == 1);
    CHECK(accounts.accounts().front()->index == 1);
    CHECK(fs::file_size(copy) == fs::file_size(fake_library()));
    CHECK_FALSE(fs::exists(temp));

    boost::nowide::setenv("LYNX_FAKE_VERSION", "02.09.00.00", 1);
    accounts.start(*setup.primary, setup.config()); // the copy is loaded anew and reads the version
    boost::nowide::unsetenv("LYNX_FAKE_VERSION");
    CHECK(accounts.accounts().empty());
}

TEST_CASE("A slow extra delays neither merge() nor the subscription order", "[LynxBambu]")
{
    FakeSetup      setup;
    const fs::path folder = setup.add_account(1, {"B1"});
    boost::nowide::ofstream((folder / "delay_ms").string()) << 2000;

    LynxBambuAccounts accounts;
    std::atomic<int>  changes{0};
    accounts.set_queue_on_main_fn(run_now);
    accounts.set_on_list_changed_fn([&changes] { ++changes; });
    accounts.start(*setup.primary, setup.config());
    BBLNetworkPlugin& b = *accounts.account(1)->plugin;
    server_connected(b); // no list yet: only a refresh is started

    const std::string body  = list_of({"A1"});
    const auto        begin = std::chrono::steady_clock::now();
    CHECK(accounts.merge(body) == body);
    CHECK(std::chrono::steady_clock::now() - begin < std::chrono::milliseconds(1500)); // did not wait for the extra
    // The primary's list was seen, so the finished refresh follows and reports the printers.
    REQUIRE(wait_for([&] { return changes == 1; }));
    CHECK(has(calls(b), "add_subscribe B1"));

    fs::remove(folder / "delay_ms");
    REQUIRE(merges_to(accounts, body, {"A1", "B1"}));
    const auto one = accounts.account(1);
    for (int i = 0; i < 3; ++i) {
        accounts.merge(body);
        REQUIRE(wait_for([&] { return one.use_count() == 2; })); // the request it started is done
    }
    CHECK(changes == 1); // the same printers are not a change
    setup.set_list(folder, {"B1", "B2"});
    CHECK(merges_to(accounts, body, {"A1", "B1", "B2"}));
    CHECK(wait_for([&] { return changes == 2; }));
}

TEST_CASE("Nothing of an extra is followed before the primary's list was seen", "[LynxBambu]")
{
    FakeSetup setup;
    setup.add_account(1, {"B1"});
    LynxBambuAccounts accounts;
    std::atomic<int>  changes{0};
    accounts.set_queue_on_main_fn(run_now);
    accounts.set_on_list_changed_fn([&changes] { ++changes; });
    accounts.start(*setup.primary, setup.config());
    BBLNetworkPlugin& b = *accounts.account(1)->plugin;

    server_connected(b);
    REQUIRE(wait_for([&] { return changes == 1; }));
    CHECK_FALSE(accounts.owns("B1"));
    CHECK_FALSE(has(calls(b), "add_subscribe B1"));
    accounts.merge(list_of({"A1"}));
    CHECK(accounts.owns("B1"));
    CHECK(has(calls(b), "add_subscribe B1"));
}

TEST_CASE("Without a UI queue a reconnect waits for the next merge", "[LynxBambu]")
{
    FakeSetup setup;
    setup.add_account(1, {"B1"});
    LynxBambuAccounts accounts;
    accounts.start(*setup.primary, setup.config());
    BBLNetworkPlugin& b    = *accounts.account(1)->plugin;
    const std::string body = list_of({"A1"});
    REQUIRE(merges_to(accounts, body, {"A1", "B1"}));

    server_connected(b);
    CHECK_FALSE(has(calls(b), "add_subscribe B1")); // nothing ran on the plug-in's thread
    accounts.merge(body);
    CHECK(has(calls(b), "add_subscribe B1"));
    clear_calls(b);
    server_connected(b);
    accounts.merge(body);
    CHECK(has(calls(b), "add_subscribe B1"));
}

TEST_CASE("Extras connect only through connect_server, and never offline", "[LynxBambu]")
{
    FakeSetup setup;
    setup.add_account(1, {"B1"});
    std::atomic<bool> online{true};
    std::atomic<int>  reads{0};
    auto              config = setup.config();
    config.online            = [&online, &reads] { ++reads; return online.load(); };
    LynxBambuAccounts accounts;
    accounts.start(*setup.primary, config);
    const auto one = accounts.account(1);
    CHECK_FALSE(has(calls(*one->plugin), "connect_server"));
    CHECK(one.use_count() == 2); // start() left no worker behind

    online = false;
    accounts.connect_server();
    accounts.merge(list_of({"A1"}));
    CHECK(one.use_count() == 2);
    CHECK_FALSE(has(calls(*one->plugin), "connect_server"));

    const int read_here = reads;
    std::thread([&accounts] { accounts.merge(list_of({"A1"})); }).join();
    CHECK(reads == read_here); // a worker never reads the app config

    online = true;
    accounts.connect_server();
    CHECK(wait_for([&] { return has(calls(*one->plugin), "connect_server"); }));
}

TEST_CASE("Selecting an extra's printer re-selects only what was selected on the primary", "[LynxBambu]")
{
    FakeSetup setup;
    setup.add_account(1, {"B1"});
    LynxBambuAccounts accounts;
    accounts.start(*setup.primary, setup.config());
    REQUIRE(merges_to(accounts, list_of({"A1", "A2"}), {"A1", "A2", "B1"}));
    LynxBambuPrinterAgent router(accounts, setup.primary.get());

    router.set_user_selected_machine("B1");
    CHECK(calls(*setup.primary).empty());
    router.set_user_selected_machine("A2");
    clear_calls(*setup.primary);
    router.set_user_selected_machine("B1");
    CHECK(calls(*setup.primary) == Ids{"select A2"});
}

TEST_CASE("An extra's messages without a printer are dropped", "[LynxBambu]")
{
    FakeSetup setup;
    setup.add_account(1, {"B1"});
    LynxBambuAccounts accounts;
    Ids               received;
    accounts.start(*setup.primary, setup.config());
    accounts.set_on_message_fn([&received](std::string dev_id, std::string) { received.push_back(dev_id); });
    using Fn = void (*)(const std::string&, const std::string&);
    const auto send = reinterpret_cast<Fn>(accounts.account(1)->plugin->get_function("lynx_fake_message"));
    send("", "wait_info");
    send("B1", "{}");
    CHECK(received == Ids{"B1"});
}

TEST_CASE("stop() waits for a short request and keeps a long one's account loaded", "[LynxBambu]")
{
    FakeSetup      setup;
    const fs::path folder = setup.add_account(1, {"B1"});
    const bool     slow   = GENERATE(false, true);
    boost::nowide::ofstream((folder / "delay_ms").string()) << (slow ? 300 : 50);
    auto config         = setup.config();
    config.stop_timeout = std::chrono::milliseconds(slow ? 20 : 2000);

    LynxBambuAccounts accounts;
    accounts.set_queue_on_main_fn(run_now);
    std::atomic<int> changes{0};
    accounts.set_on_list_changed_fn([&changes] { ++changes; });
    accounts.start(*setup.primary, config);
    accounts.merge(list_of({"A1"}));
    const std::weak_ptr<LynxBambuAccounts::Account> one = accounts.account(1);
    accounts.stop();
    CHECK(one.expired() == !slow); // a retired account stays
    CHECK(changes == 0);           // a stopped account reports nothing

    accounts.start(*setup.primary, config);
    CHECK(accounts.accounts().size() == (slow ? 0 : 1));
}

TEST_CASE("A failed first list is asked for again when the server connects", "[LynxBambu]")
{
    FakeSetup      setup;
    const fs::path folder = setup.add_account(1, {"B1"});
    fs::remove(folder / "devices.json");
    auto config             = setup.config();
    config.refresh_interval = std::chrono::seconds(10);
    LynxBambuAccounts accounts;
    std::atomic<int>  changes{0};
    accounts.set_queue_on_main_fn(run_now);
    accounts.set_on_list_changed_fn([&changes] { ++changes; });
    accounts.start(*setup.primary, config);
    const auto one = accounts.account(1);
    accounts.merge(list_of({"A1"}));
    REQUIRE(wait_for([&] { return one.use_count() == 2; })); // failed, and now rate-limited

    setup.set_list(folder, {"B1"});
    server_connected(*one->plugin);
    CHECK(wait_for([&] { return changes == 1; }));
    CHECK(has(calls(*one->plugin), "add_subscribe B1"));
}

TEST_CASE("A failed list is retried, and a retry delay ends when the account stops", "[LynxBambu]")
{
    FakeSetup      setup;
    const fs::path folder = setup.add_account(1, {"B1"});
    fs::remove(folder / "devices.json");
    const bool forever  = GENERATE(false, true);
    auto       config   = setup.config();
    config.retry_delays = std::vector<std::chrono::milliseconds>(forever ? 1 : 500,
                                                                 std::chrono::milliseconds(forever ? 60000 : 10));
    config.stop_timeout = std::chrono::seconds(30);
    LynxBambuAccounts accounts;
    std::atomic<int>  changes{0};
    accounts.set_queue_on_main_fn(run_now);
    accounts.set_on_list_changed_fn([&changes] { ++changes; });
    accounts.start(*setup.primary, config);
    accounts.merge(list_of({"A1"}));
    if (forever) {
        const std::weak_ptr<LynxBambuAccounts::Account> one   = accounts.account(1);
        const auto                                      begin = std::chrono::steady_clock::now();
        accounts.stop();
        CHECK(std::chrono::steady_clock::now() - begin < std::chrono::seconds(20));
        CHECK(one.expired());
    } else {
        setup.set_list(folder, {"B1"});
        CHECK(wait_for([&] { return changes == 1; })); // without another merge
    }
}

TEST_CASE("A printer the app uses over LAN stays the primary's", "[LynxBambu]")
{
    FakeSetup setup;
    setup.add_account(1, {"B1", "L1"});
    std::set<std::string> lan;
    auto                  config = setup.config();
    config.lan_printers          = [&lan] { return lan; };
    LynxBambuAccounts accounts;
    accounts.set_queue_on_main_fn(run_now);
    const bool claimed_first = GENERATE(false, true);
    if (!claimed_first)
        lan = {"L1"};
    accounts.start(*setup.primary, config);
    BBLNetworkPlugin& b    = *accounts.account(1)->plugin;
    const std::string body = list_of({"A1"});
    server_connected(b);
    if (claimed_first) {
        REQUIRE(merges_to(accounts, body, {"A1", "B1", "L1"}));
        CHECK(accounts.owns("L1"));
        lan = {"L1"};
    }
    REQUIRE(merges_to(accounts, body, {"A1", "B1"}));
    CHECK_FALSE(accounts.owns("L1"));
    CHECK(accounts.cloud_refused("L1"));
    CHECK(has(calls(b), "del_subscribe L1") == claimed_first);

    LynxBambuPrinterAgent router(accounts, setup.primary.get());
    clear_calls(*setup.primary);
    clear_calls(b);
    CHECK(router.send_message("L1", R"({"print":{}})", 0, 0) != 0);
    CHECK(router.start_print(params_for("L1"), nullptr, nullptr, nullptr) != 0);
    CHECK(router.start_local_print_with_record(params_for("L1"), nullptr, nullptr, nullptr) != 0);
    CHECK(router.start_sdcard_print(params_for("L1"), nullptr, nullptr) != 0);
    CHECK(router.unbind("L1") != 0);
    CHECK(router.set_user_selected_machine("L1") != 0);
    router.add_subscribe({"L1"});
    CHECK(calls(*setup.primary).empty());
    CHECK(router.send_message_to_printer("L1", "{}", 0, 0) == 0); // LAN, as without extra accounts
    CHECK(calls(*setup.primary) == Ids{"send_message_to_printer L1"});
    CHECK(calls(b).empty());

    lan.clear(); // the LAN connection is removed: the extra's again
    REQUIRE(merges_to(accounts, body, {"A1", "B1", "L1"}));
    CHECK(accounts.owns("L1"));
}

TEST_CASE("A stopped account's plug-in no longer reaches the app", "[LynxBambu]")
{
    FakeSetup setup;
    setup.add_account(1, {"B1"});
    auto config         = setup.config();
    config.stop_timeout = std::chrono::milliseconds(0);
    LynxBambuAccounts accounts;
    Ids               received;
    std::string       country = "CN";
    accounts.start(*setup.primary, config);
    accounts.set_on_printer_connected_fn([&received](std::string id) { received.push_back("connected " + id); });
    accounts.set_on_subscribe_failure_fn([&received](std::string id) { received.push_back("failure " + id); });
    accounts.set_get_country_code_fn([&country] { return country; });
    const auto one    = accounts.account(1); // still held: stop() keeps it loaded
    const auto notify = [&](const char* name) {
        reinterpret_cast<void (*)(const std::string&)>(one->plugin->get_function(name))("B1");
    };
    const auto country_code = [&] {
        std::string out;
        reinterpret_cast<void (*)(std::string*)>(one->plugin->get_function("lynx_fake_country_code"))(&out);
        return out;
    };
    notify("lynx_fake_printer_connected");
    notify("lynx_fake_subscribe_failure");
    CHECK(country_code() == "CN");

    accounts.stop();
    country = "gone";
    notify("lynx_fake_printer_connected");
    notify("lynx_fake_subscribe_failure");
    CHECK(country_code() == "CN");
    CHECK(received == Ids{"connected B1", "failure B1"});
}

TEST_CASE("A plug-in that throws does not leave an account busy", "[LynxBambu]")
{
    FakeSetup      setup;
    const fs::path folder = setup.add_account(1, {"B1"});
    boost::nowide::ofstream((folder / "throw").string()) << "";
    LynxBambuAccounts accounts;
    accounts.start(*setup.primary, setup.config());
    const auto one = accounts.account(1);
    for (int i = 0; i < 2; ++i) {
        clear_calls(*one->plugin);
        accounts.refresh_connection();
        REQUIRE(wait_for([&] { return one.use_count() == 2; }));
        CHECK(has(calls(*one->plugin), "refresh_connection"));
    }
    const std::string body = list_of({"A1"});
    accounts.merge(body);
    REQUIRE(wait_for([&] { return one.use_count() == 2; }));
    fs::remove(folder / "throw");
    CHECK(merges_to(accounts, body, {"A1", "B1"}));
}

TEST_CASE("A cleared selection keeps no printer of the primary's", "[LynxBambu]")
{
    FakeSetup setup;
    setup.add_account(1, {"B1"});
    LynxBambuAccounts accounts;
    accounts.start(*setup.primary, setup.config());
    REQUIRE(merges_to(accounts, list_of({"A1"}), {"A1", "B1"}));
    LynxBambuPrinterAgent router(accounts, setup.primary.get());
    router.set_user_selected_machine("A1");
    router.set_user_selected_machine("");
    accounts.forget_primary_selection(); // as the device manager does for a deliberate clear
    clear_calls(*setup.primary);
    router.set_user_selected_machine("B1");
    CHECK(calls(*setup.primary).empty());
}

TEST_CASE("A printer the user connects over LAN is taken from the extra", "[LynxBambu]")
{
    FakeSetup setup;
    setup.add_account(1, {"B1"});
    LynxBambuAccounts accounts;
    accounts.set_queue_on_main_fn(run_now);
    accounts.start(*setup.primary, setup.config());
    BBLNetworkPlugin& b = *accounts.account(1)->plugin;
    server_connected(b);
    REQUIRE(merges_to(accounts, list_of({"A1"}), {"A1", "B1"}));
    LynxBambuPrinterAgent router(accounts, setup.primary.get());
    router.set_user_selected_machine("B1");
    // Not connect_printer: the primary's needs the running app. Same gate, the LAN message path.
    REQUIRE(router.send_message_to_printer("B1", "{}", 0, 0) != 0);
    clear_calls(*setup.primary);

    accounts.use_over_lan("B1");
    CHECK_FALSE(accounts.owns("B1"));
    CHECK(accounts.selected().empty());
    CHECK(has(calls(b), "del_subscribe B1"));
    CHECK(router.send_message_to_printer("B1", "{}", 0, 0) == 0);
    CHECK(router.start_print(params_for("B1"), nullptr, nullptr, nullptr) != 0);
    CHECK(calls(*setup.primary) == Ids{"send_message_to_printer B1"});
}

TEST_CASE("A printer an extra no longer lists can be bound to the main account", "[LynxBambu]")
{
    FakeSetup      setup;
    const fs::path folder = setup.add_account(1, {"B1", "B2", "L1"});
    auto           config = setup.config();
    config.lan_printers   = [] { return std::set<std::string>{"L1"}; };
    LynxBambuAccounts accounts;
    accounts.start(*setup.primary, config);
    const std::string body = list_of({"A1"});
    REQUIRE(merges_to(accounts, body, {"A1", "B1", "B2"}));
    LynxBambuPrinterAgent router(accounts, setup.primary.get());
    CHECK(router.bind("ip", "B1", "model", "sec", "tz", false, nullptr) != 0);
    CHECK(router.bind("ip", "L1", "model", "sec", "tz", false, nullptr) != 0);

    setup.set_list(folder, {"B2"});
    REQUIRE(merges_to(accounts, body, {"A1", "B2"}));
    clear_calls(*setup.primary);
    CHECK(router.bind("ip", "B1", "model", "sec", "tz", false, nullptr) == 0);
    CHECK(router.bind("ip", "L1", "model", "sec", "tz", false, nullptr) == 0);
    CHECK(router.bind("ip", "B2", "model", "sec", "tz", false, nullptr) != 0);
    CHECK(calls(*setup.primary) == Ids{"bind", "bind"});
    CHECK(accounts.owns("B1")); // every other call still keeps it from the primary
    CHECK_FALSE(accounts.cloud_refused("L1"));
}

TEST_CASE("A forced refresh starts the retries over", "[LynxBambu]")
{
    FakeSetup      setup;
    const fs::path folder = setup.add_account(1, {"B1"});
    fs::remove(folder / "devices.json");
    auto config             = setup.config();
    config.refresh_interval = std::chrono::seconds(10);
    config.retry_delays     = {std::chrono::milliseconds(1), std::chrono::milliseconds(1)};
    LynxBambuAccounts accounts;
    accounts.set_queue_on_main_fn(run_now);
    accounts.start(*setup.primary, config);
    const auto one      = accounts.account(1);
    const auto requests = reinterpret_cast<int (*)()>(one->plugin->get_function("lynx_fake_list_requests"));
    accounts.merge(list_of({"A1"}));
    REQUIRE(wait_for([&] { return one.use_count() == 2; }));
    CHECK(requests() == 3);
    server_connected(*one->plugin);
    REQUIRE(wait_for([&] { return one.use_count() == 2; }));
    CHECK(requests() == 6);
}

TEST_CASE("A rename fetches the list again, also after a request already in flight", "[LynxBambu]")
{
    FakeSetup      setup;
    const fs::path folder   = setup.add_account(1, {"B1"});
    auto           config   = setup.config();
    config.refresh_interval = std::chrono::seconds(10);
    LynxBambuAccounts accounts;
    accounts.set_queue_on_main_fn(run_now);
    accounts.start(*setup.primary, config);
    const auto one      = accounts.account(1);
    const auto requests = reinterpret_cast<int (*)()>(one->plugin->get_function("lynx_fake_list_requests"));
    accounts.merge(list_of({"A1"}));
    REQUIRE(wait_for([&] { return one.use_count() == 2; }));
    accounts.merge(list_of({"A1"})); // B1 is the extra's from here on
    CHECK(requests() == 1);

    boost::nowide::ofstream((folder / "delay_ms").string()) << 200;
    accounts.renamed("A1"); // not an extra's
    CHECK(requests() == 1);
    accounts.renamed("B1");
    REQUIRE(wait_for([&] { return requests() == 2; }));
    accounts.renamed("B1"); // while that request runs
    REQUIRE(wait_for([&] { return one.use_count() == 2; }));
    CHECK(requests() == 3);
}

TEST_CASE("Concurrent merges never subscribe a printer before start_subscribe", "[LynxBambu]")
{
    FakeSetup      setup;
    const fs::path folder = setup.add_account(1, {"B1"});
    LynxBambuAccounts accounts; // no UI queue: merge() follows
    accounts.start(*setup.primary, setup.config());
    BBLNetworkPlugin& b    = *accounts.account(1)->plugin;
    const std::string body = list_of({"A1"});
    REQUIRE(merges_to(accounts, body, {"A1", "B1"}));

    boost::nowide::ofstream((folder / "slow_subscribe").string()) << "";
    server_connected(b);
    clear_calls(b);
    std::thread first([&] { accounts.merge(body); });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    setup.set_list(folder, {"B1", "B2"});
    const bool listed = merges_to(accounts, body, {"A1", "B1", "B2"});
    first.join();
    REQUIRE(listed);
    const auto subscribed = [&b] {
        const Ids all = calls(b);
        return std::any_of(all.begin(), all.end(), [](const std::string& call) {
            return call.rfind("add_subscribe", 0) == 0 && call.find("B2") != std::string::npos;
        });
    };
    REQUIRE(wait_for(subscribed));
    const Ids  all = calls(b);
    const auto start = std::find(all.begin(), all.end(), "start_subscribe app");
    const auto add   = std::find_if(all.begin(), all.end(), [](const std::string& call) { return call.rfind("add_subscribe", 0) == 0; });
    CHECK(start < add);
}

TEST_CASE("A failed selection of an extra's printer is not remembered", "[LynxBambu]")
{
    FakeSetup setup;
    setup.add_account(1, {"B1"});
    LynxBambuAccounts accounts;
    accounts.start(*setup.primary, setup.config());
    REQUIRE(merges_to(accounts, list_of({"A1"}), {"A1", "B1"}));
    LynxBambuPrinterAgent router(accounts, setup.primary.get());
    accounts.stop(); // the owner stays, the account is gone
    CHECK(router.set_user_selected_machine("B1") != 0);
    CHECK(accounts.selected().empty());
}
