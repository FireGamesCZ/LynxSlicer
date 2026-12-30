#pragma once

// LynxSlicer: the network plug-in of an extra Bambu account, run in a process of its own. The plug-in keeps
// one fully working agent per process: a second one costs the first its camera and its signed commands.
// The app starts its own executable with ARGUMENT and talks to it over stdin and stdout only. The helper
// ends when that pipe closes, so it never outlives the app.

#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace Slic3r {

class BBLNetworkPlugin;

class LynxBambuHelper
{
public:
    static constexpr const char* ARGUMENT = "--lynx-bambu-account";

    struct Options
    {
        std::vector<std::string> command; // the executable and its arguments
        std::string              library;
        std::string              version;
        std::string              folder;  // the account's
        std::vector<std::chrono::milliseconds> restart_delays{std::chrono::seconds(2), std::chrono::seconds(10),
                                                              std::chrono::seconds(60)}; // the last one repeats
        std::chrono::milliseconds quick_limit{5000};  // the UI waits for these calls
        std::chrono::milliseconds slow_limit{60000};  // cloud requests, and a helper's start
        std::chrono::milliseconds exit_limit{3000};
        std::function<bool()>     online; // whether a new helper may connect by itself; unset means yes
    };

    // Fills plugin with functions that forward to a helper, started by the plug-in's start(). Destroying the
    // plug-in's agent ends it. Calls the helper does not know stay null, so the agents refuse them.
    static void attach(BBLNetworkPlugin& plugin, Options options);

    // The helper's side. Returns the process's exit code.
    static int run_process();
};

} // namespace Slic3r
