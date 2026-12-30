// LynxSlicer: an extra account's plug-in in a process of its own. The helper is this test program, started
// again with LynxBambuHelper::ARGUMENT; the plug-in is lynx_fake_bambu, never the real one.

#include <catch2/catch_all.hpp>

#include "slic3r/Utils/BBLNetworkPlugin.hpp"
#include "slic3r/Utils/LynxBambuAccounts.hpp"
#include "slic3r/Utils/LynxBambuHelper.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstring>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <boost/dll/runtime_symbol_info.hpp>
#include <boost/filesystem.hpp>
#include <boost/nowide/fstream.hpp>

using namespace Slic3r;
namespace fs = boost::filesystem;
using Ids    = std::vector<std::string>;

// In place of Catch2's own main.
int main(int argc, char** argv)
{
    if (argc == 2 && std::strcmp(argv[1], LynxBambuHelper::ARGUMENT) == 0)
        return LynxBambuHelper::run_process();
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN); // as the app does
#endif
    return Catch::Session().run(argc, argv);
}

namespace {

bool wait_for(const std::function<bool()>& done, std::chrono::seconds limit = std::chrono::seconds(20))
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (!done()) {
        if (std::chrono::steady_clock::now() > deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

struct Folder
{
    fs::path dir{fs::temp_directory_path() / fs::unique_path("lynx-helper-%%%%-%%%%")};
    Folder() { fs::create_directories(dir); touch("calls"); }
    ~Folder() { boost::system::error_code ec; fs::remove_all(dir, ec); }
    void touch(const std::string& name, const std::string& text = "") const { boost::nowide::ofstream((dir / name).string()) << text; }
    Ids  calls() const
    {
        boost::nowide::ifstream file((dir / "calls").string());
        Ids                     lines;
        for (std::string line; std::getline(file, line);)
            lines.push_back(line);
        return lines;
    }
    long count(const std::string& call) const
    {
        const Ids all = calls();
        return std::count(all.begin(), all.end(), call);
    }
};

std::string fake_library() { return (boost::dll::program_location().parent_path() / LYNX_FAKE_BAMBU).string(); }

Ids helper_command() { return {boost::dll::program_location().string(), LynxBambuHelper::ARGUMENT}; }

LynxBambuHelper::Options options_for(const Folder& folder)
{
    LynxBambuHelper::Options options;
    options.command        = helper_command();
    options.library        = fake_library();
    options.version        = "02.08.04.00";
    options.folder         = folder.dir.string();
    options.restart_delays = {std::chrono::milliseconds(10)};
    return options;
}

// The plug-in as the agents see it. The library is never loaded here.
struct Remote
{
    LynxBambuAccounts::PluginPtr plugin;
    std::atomic<int>             connected{0};
    std::atomic<int>             lost{0};

    explicit Remote(const LynxBambuHelper::Options& options) : plugin(LynxBambuAccounts::empty_instance())
    {
        LynxBambuHelper::attach(*plugin, options);
        plugin->get_set_on_server_connected_fn()(agent(), [this](int code, int) { ++(code == 0 ? connected : lost); });
        plugin->get_set_config_dir()(agent(), options.folder);
        plugin->get_start()(agent());
        plugin->get_connect_server()(agent());
    }
    void* agent() const { return plugin->get_agent(); }
    int   send(const std::string& text) const { return plugin->get_send_message()(agent(), "B1", text, 0, 0); }
};

} // namespace

TEST_CASE("Calls and callbacks reach a plug-in in another process", "[LynxBambu]")
{
    Folder folder;
    folder.touch("auto_connect");
    folder.touch("devices.json", "{\"devices\":[]}");
    Remote remote(options_for(folder));
    REQUIRE(wait_for([&] { return remote.connected == 1; })); // connect_server() came before the helper was up
    auto& p = *remote.plugin;

    unsigned int http = 0;
    std::string  body;
    CHECK(p.get_get_user_print_info()(remote.agent(), &http, &body) == 0);
    CHECK(http == 200);
    CHECK(body == "{\"devices\":[]}");
    CHECK(p.get_add_subscribe()(remote.agent(), {"B1", "B2"}) == 0);
    CHECK(folder.count("add_subscribe B1,B2") == 1);

    std::mutex  mutex;
    std::string message, url;
    p.get_set_on_message_fn()(remote.agent(), [&](std::string, std::string text) { std::lock_guard<std::mutex> lock(mutex); message = text; });
    CHECK(remote.send("echo") == 0);
    CHECK(wait_for([&] { std::lock_guard<std::mutex> lock(mutex); return message == std::string("bytes \xff\x00 kept", 13); }));
    CHECK(p.get_get_camera_url()(remote.agent(), "B1", [&](std::string text) { std::lock_guard<std::mutex> lock(mutex); url = text; }) == 0);
    CHECK(wait_for([&] { std::lock_guard<std::mutex> lock(mutex); return url == "bambu:///B1"; }));

    CHECK(p.get_send_message()(remote.agent(), "B1", "signed", 1, 3) == 0);
    CHECK(folder.count("send_message B1 signed 1/3") == 1);
    CHECK(p.get_modify_printer_name()(remote.agent(), "B1", "name") == 0);
    CHECK(folder.count("modify_printer_name B1 name") == 1);
    CHECK(p.get_get_printer_firmware()(remote.agent(), "B1", &http, &body) == 0);
    CHECK(folder.count("get_printer_firmware B1") == 1);

    // Not known to the helper, so nothing can print, bind or use LAN through it.
    CHECK(p.get_start_print() == nullptr);
    CHECK(p.get_start_local_print() == nullptr);
    CHECK(p.get_connect_printer() == nullptr);
    CHECK(p.get_bind() == nullptr);
    CHECK(p.get_unbind() == nullptr);
}

TEST_CASE("A helper that dies is replaced and connects again", "[LynxBambu]")
{
    Folder folder;
    folder.touch("auto_connect");
    Remote remote(options_for(folder));
    REQUIRE(wait_for([&] { return remote.connected == 1; }));

    CHECK(remote.send("crash") != 0);
    REQUIRE(wait_for([&] { return remote.connected == 2; }));
    CHECK(remote.lost == 1);
    CHECK(remote.send("after") == 0);
    CHECK(folder.count("send_message B1 after") == 1);
    CHECK(folder.count("connect_server") == 2);
}

TEST_CASE("Every error picture request is answered once, also when it is refused or the helper dies", "[LynxBambu]")
{
    Folder folder;
    folder.touch("auto_connect");
    Remote remote(options_for(folder));
    REQUIRE(wait_for([&] { return remote.connected == 1; }));

    std::mutex                               mutex;
    std::vector<std::pair<std::string, int>> answers;
    const auto                               ask = [&](std::string file) {
        std::string dev_id = "B1";
        return remote.plugin->get_get_hms_snapshot()(remote.agent(), dev_id, file, [&](std::string data, int status) {
            std::lock_guard<std::mutex> lock(mutex);
            answers.emplace_back(data, status);
        });
    };
    const auto answered = [&](std::size_t count) { return wait_for([&] { std::lock_guard<std::mutex> lock(mutex); return answers.size() == count; }); };
    CHECK(ask("image") == 0);
    REQUIRE(answered(1));
    CHECK(answers[0] == std::make_pair(std::string("\x89\x00\xff", 3), 200));
    CHECK(ask("refused") == 0);
    REQUIRE(answered(2));
    CHECK(answers[1] == std::make_pair(std::string(), -1));
    CHECK(ask("never") == 0);
    CHECK(wait_for([&] { return folder.count("get_hms_snapshot B1 never") == 1; }));
    remote.send("crash");
    REQUIRE(answered(3));
    CHECK(answers[2] == std::make_pair(std::string(), -1));
}

TEST_CASE("A helper that hangs while it starts is replaced, one that hangs while it stops is ended", "[LynxBambu]")
{
    Folder folder;
    for (const char* name : {"auto_connect", "hang_start", "hang_exit"})
        folder.touch(name);
    auto options       = options_for(folder);
    options.slow_limit = std::chrono::milliseconds(1500);
    options.exit_limit = std::chrono::milliseconds(300);
    auto remote        = std::make_unique<Remote>(options);
    REQUIRE(wait_for([&] { return remote->connected == 1; }));

    const auto before = std::chrono::steady_clock::now();
    remote.reset();
    CHECK(std::chrono::steady_clock::now() - before < std::chrono::milliseconds(1500)); // before its own two seconds
}

TEST_CASE("A helper started in stealth mode connects once it is over", "[LynxBambu]")
{
    Folder folder;
    folder.touch("auto_connect");
    std::atomic<bool> online{false};
    auto              options = options_for(folder);
    options.online            = [&online] { return online.load(); };
    Remote remote(options);
    REQUIRE(wait_for([&] { return remote.send("up") == 0; }));
    CHECK(folder.count("connect_server") == 0);

    online = true;
    CHECK(remote.plugin->get_refresh_connection()(remote.agent()) == 0);
    CHECK(wait_for([&] { return remote.connected == 1; }));
    CHECK(remote.plugin->get_refresh_connection()(remote.agent()) == 0);
    CHECK(folder.count("refresh_connection") == 1);
    CHECK(folder.count("connect_server") == 1);
}

TEST_CASE("A helper that hangs holds a call up only for its limit and is replaced", "[LynxBambu]")
{
    Folder folder;
    folder.touch("auto_connect");
    auto options        = options_for(folder);
    options.quick_limit = std::chrono::milliseconds(300);
    Remote remote(options);
    REQUIRE(wait_for([&] { return remote.connected == 1; }));

    const auto before = std::chrono::steady_clock::now();
    for (int i = 0; i < 3; ++i)
        CHECK(remote.send("hang") != 0);
    CHECK(std::chrono::steady_clock::now() - before < std::chrono::seconds(5));
    CHECK(wait_for([&] { return remote.connected == 2; }));
}

TEST_CASE("Another plug-in version or a helper that does not start only refuses the calls", "[LynxBambu]")
{
    Folder folder;
    folder.touch("auto_connect");
    auto options = options_for(folder);
    const std::string wrong = GENERATE("version", "no such program", "a program that says something else");
    CAPTURE(wrong);
    if (wrong == "version")
        options.version = "02.08.04.99";
    else if (wrong == "no such program")
        options.command.front() += "-missing";
    else
        options.command.back() = "--list-tags";
    Remote remote(options);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    CHECK(remote.connected == 0);
    CHECK(remote.send("x") != 0);
    std::atomic<bool> answered{false};
    CHECK(remote.plugin->get_get_camera_url()(remote.agent(), "B1", [&](std::string url) { answered = url.empty(); }) != 0);
    CHECK(wait_for([&] { return answered.load(); })); // the camera page does not wait for ever
}

TEST_CASE("An extra account works through its helper and stops with it", "[LynxBambu]")
{
    Folder data;
    fs::create_directories(data.dir / "primary");
    const fs::path library = data.dir / "primary" / fs::path(fake_library()).filename();
    fs::copy_file(fake_library(), library);
    auto primary = LynxBambuAccounts::load_instance(library.string(), "02.08.04");
    REQUIRE(primary);

    const fs::path account = data.dir / "bambu_accounts" / "1";
    fs::create_directories(account);
    for (const char* name : {"BambuNetworkEngine.conf", "calls", "auto_connect"})
        boost::nowide::ofstream((account / name).string()) << "";
    boost::nowide::ofstream((account / "devices.json").string()) << R"({"devices":[{"dev_id":"B1","dev_name":"b"}]})";
    const auto calls = [&account] {
        boost::nowide::ifstream file((account / "calls").string());
        std::string             all;
        for (std::string line; std::getline(file, line);)
            all += line + "\n";
        return all;
    };

    LynxBambuAccounts         accounts;
    LynxBambuAccounts::Config config;
    config.data_dir         = data.dir.string();
    config.cert_dir         = data.dir.string();
    config.country_code     = "US";
    config.refresh_interval = std::chrono::milliseconds(0);
    config.helper           = helper_command();
    accounts.set_queue_on_main_fn([](std::function<void()> fn) { fn(); });
    accounts.start(*primary, config);
    REQUIRE(accounts.accounts().size() == 1);
    accounts.connect_server();
    const std::string body = R"({"devices":[{"dev_id":"A1","dev_name":"a"}]})";
    REQUIRE(wait_for([&] { return accounts.merge(body).find("B1") != std::string::npos && calls().find("add_subscribe B1") != std::string::npos; }));

    LynxBambuPrinterAgent router(accounts, primary.get());
    CHECK(router.send_message("B1", R"({"print":{"command":"stop"}})", 0, 0) == 0);
    CHECK(calls().find(R"(send_message B1 {"print":{"command":"stop"}})") != std::string::npos);
    PrintParams params{};
    params.dev_id = "B1";
    CHECK(router.start_print(params, nullptr, nullptr, nullptr) != 0);

    const auto before = std::chrono::steady_clock::now();
    accounts.stop();
    CHECK(std::chrono::steady_clock::now() - before < std::chrono::seconds(3));
    CHECK(router.send_message("B1", R"({"print":{"command":"stop"}})", 0, 0) != 0);
}
