#pragma once

// LynxSlicer: extra Bambu cloud accounts, which cannot print, take files or bind yet. Each folder data_dir/bambu_accounts/<n> that holds
// a plug-in login is one account with its own copy of the network plug-in, run by a LynxBambuHelper.

#include "BBLPrinterAgent.hpp"
#include "CloudProvider.hpp"
#include "ICloudServiceAgent.hpp"
#include "LynxBambuRouting.hpp"
#include "bambu_networking.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace Slic3r {

class BBLCloudServiceAgent;
class BBLNetworkPlugin;

class LynxBambuAccounts
{
public:
    struct PluginDeleter { void operator()(BBLNetworkPlugin* plugin) const; };
    using PluginPtr = std::unique_ptr<BBLNetworkPlugin, PluginDeleter>;

    // What an account's plug-in callbacks hold, so that none of them ever holds the account.
    struct Link
    {
        std::atomic<bool> connected{false};
        std::atomic<bool> resubscribe{false}; // the server (re)connected, subscribe again
        std::atomic<bool> stopped{false};
        std::mutex        country_mutex;
        std::string       country; // what the plug-in gets once the app's handler may be gone
    };

    struct Account
    {
        int                                   index{0};
        std::shared_ptr<BBLCloudServiceAgent> cloud;
        std::shared_ptr<BBLPrinterAgent>      printer;
        std::shared_ptr<Link>                 link{std::make_shared<Link>()};
        std::atomic<bool>                     refreshing{false}; // a refresh_connection is in flight
        std::mutex                            follow_mutex; // one subscribe change at a time; taken before m_mutex, never under it
        std::string                           list;     // last good device list; m_mutex guards it and the members down to next_fetch
        std::map<std::string, std::string>    printers; // dev_id -> name in that list
        std::set<std::string>                 followed; // subscribed dev_ids
        bool                                  fetching{false};
        bool                                  again{false}; // a refresh was forced while fetching
        std::size_t                           failures{0};  // automatic retries used since the last good list
        std::chrono::steady_clock::time_point next_fetch{};
        PluginPtr                             plugin;   // last, so it stops its threads before the agents go
    };

    struct Config
    {
        std::string data_dir;
        std::string cert_dir;
        std::string country_code;
        std::function<bool()>     online;                  // false in stealth mode; unset means online. See update_online()
        std::chrono::milliseconds refresh_interval{10000}; // at most one list request per account in this time
        std::chrono::milliseconds stop_timeout{3000};      // how long stop() waits for an account in use
        // The printers the app has a saved LAN connection to; they are never an extra's. Called on the
        // main thread only: by start() and through the queue-on-main handler.
        std::function<std::set<std::string>()> lan_printers;
        std::vector<std::chrono::milliseconds> retry_delays{std::chrono::seconds(5), std::chrono::seconds(15),
                                                            std::chrono::seconds(60)}; // after a failed list request
        // The command that runs an account's plug-in in a process of its own. Empty loads it into this one, which
        // is for tests: two real agents in one process break each other.
        std::vector<std::string> helper;
    };

    // Leaked on purpose: a plug-in must not be unloaded during static destruction.
    static LynxBambuAccounts& instance();

    LynxBambuAccounts() = default;
    ~LynxBambuAccounts(); // waits for its workers

    static bool is_extra_provider(const std::string& provider) { return provider.rfind("bbl#", 0) == 0; }

    // One more instance of the network plug-in, loaded from library. Null when it does not load.
    static PluginPtr load_instance(const std::string& library, const std::string& version);
    static PluginPtr empty_instance(); // for LynxBambuHelper::attach()

    // Starts every account found under config.data_dir, without connecting it. Without any, nothing is
    // loaded or created.
    void start(const BBLNetworkPlugin& primary, const Config& config);
    // An account still in use after config.stop_timeout is kept loaded for good and not started again.
    void stop();

    // The extra account dev_id belongs to, 0 for the primary's and unknown printers. It stays set
    // after stop(): an extra's printer is never handed to the primary.
    int  owner(const std::string& dev_id) const;
    bool owns(const std::string& dev_id) const { return owner(dev_id) != 0; }
    // No cloud call of the primary's for it: an extra's printer, or one an extra lists that the app
    // uses over LAN only. The latter is not owned, so its LAN calls go to the primary as ever.
    bool cloud_refused(const std::string& dev_id) const;
    // The cloud provider that answers for dev_id: "bbl#<n>" for an extra's printer, also when its account
    // is stopped and has no agent; "bbl#0", which never has one, for a printer left to LAN; else fallback.
    std::string provider_of(const std::string& dev_id, const std::string& fallback) const;
    // fn, silent once the account behind an extra provider is stopped. Any other provider's stays as it is.
    std::function<void(std::string)> guard_callback(const std::string& provider, std::function<void(std::string)> fn) const;
    // An extra's printer got a new name: fetches that account's list again.
    void renamed(const std::string& dev_id);
    // Whether an extra's last good list has it.
    bool listed(const std::string& dev_id) const;
    // The user connects to it over LAN: an extra's printer is handed to the primary's LAN calls.
    void use_over_lan(const std::string& dev_id);
    // Reads Config::online, which reads the app config: main thread only. Workers use the value kept.
    void update_online();

    std::vector<std::shared_ptr<Account>> accounts() const;
    std::shared_ptr<Account>              account(int index) const;
    // The cloud agent of "bbl#<n>", or null.
    std::shared_ptr<ICloudServiceAgent> cloud_agent(const std::string& provider) const;

    // Adds the extras' printers, as last fetched, to the primary's device list. Never waits for an
    // extra's network: the lists are refreshed in the background.
    std::string merge(const std::string& primary_body);

    // The machine selection across accounts.
    std::string selected() const; // an extra's printer, or empty
    int         select(const std::string& dev_id, const std::function<int(const std::string&)>& select_primary);

    // The user cleared the selection or signed out: no printer of the primary's is left to keep.
    void forget_primary_selection();

    // A subscribe list by owner; key 0 is the primary.
    std::map<int, std::vector<std::string>> split(const std::vector<std::string>& dev_ids) const;

    // Call after the primary's. Both return at once.
    void connect_server();
    void refresh_connection();

    // Queued on the app's main thread when the set of an extra's printers changes.
    void set_on_list_changed_fn(std::function<void()> fn);

    // The app's handlers, kept for accounts that start later.
    void set_on_server_connected_fn(AppOnServerConnectedFn fn);
    void set_on_http_error_fn(AppOnHttpErrorFn fn);
    void set_get_country_code_fn(GetCountryCodeFn fn);
    void set_queue_on_main_fn(QueueOnMainFn fn);
    void set_on_message_fn(OnMessageFn fn);
    void set_on_printer_connected_fn(OnPrinterConnectedFn fn);
    void set_on_subscribe_failure_fn(GetSubscribeFailureFn fn);
    void set_server_callback(OnServerErrFn fn);

private:
    struct Callbacks
    {
        AppOnServerConnectedFn server_connected;
        AppOnHttpErrorFn       http_error;
        GetCountryCodeFn       country_code;
        QueueOnMainFn          queue;
        OnMessageFn            message;
        OnPrinterConnectedFn   printer_connected;
        GetSubscribeFailureFn  subscribe_failure;
        OnServerErrFn          server_error;
        std::function<void()>  list_changed;
    };

    std::shared_ptr<Account> start_account(int index, const std::string& folder, const BBLNetworkPlugin& primary, const Config& config);
    Callbacks                callbacks() const;
    void                     wire_server_connected(const std::shared_ptr<Account>& account, AppOnServerConnectedFn fn);
    // force skips the rate limit, starts the retries over, and reruns a request in flight once it is done.
    void                     refresh(const std::shared_ptr<Account>& account, bool force = false);
    void                     fetch_list(const std::shared_ptr<Account>& account);
    void                     follow(const std::shared_ptr<Account>& account);
    OnMessageFn              guard_messages(OnMessageFn fn, std::shared_ptr<Link> link) const;
    bool                     lan_only(const std::string& dev_id) const;
    void                     sync_lan_printers();
    // Under m_mutex. Returns what each account has to unsubscribe.
    std::vector<std::pair<std::shared_ptr<Account>, std::vector<std::string>>> take_lan_printers();
    // Without m_mutex: it takes each account's follow_mutex.
    static void              unsubscribe(const std::vector<std::pair<std::shared_ptr<Account>, std::vector<std::string>>>& released);
    // Runs work on its own thread, which holds the account until it is done. False without a thread.
    bool                     run(std::shared_ptr<Account> account, std::function<void(const std::shared_ptr<Account>&)> work);

    mutable std::mutex                    m_mutex; // never held across a call into a plug-in
    std::condition_variable               m_wake;  // ends a retry delay: stop() or a forced refresh
    std::set<std::string>                 m_lan;      // the last Config::lan_printers
    std::set<std::string>                 m_lan_only; // listed by an extra, left to LAN
    std::vector<std::shared_ptr<Account>> m_accounts;
    LynxBambu::Owners                     m_owners;
    std::set<std::string>                 m_primary_ids;
    bool                                  m_primary_seen{false};
    Config                                m_config;
    std::string                           m_selected;         // selected printer, when an extra's
    std::string                           m_primary_selected; // the primary's last one
    Callbacks                             m_callbacks;
    std::atomic<bool>                     m_active{false};
    std::atomic<bool>                     m_online{true};
    std::atomic<bool>                     m_has_owners{false};
    std::atomic<int>                      m_workers{0};
    // Stopped while still in use; never unloaded. Last, so a test instance drops them first.
    std::vector<std::shared_ptr<Account>> m_retired;
};

// The "bbl" printer agent: the primary's calls go as before, calls for an extra's printer go to that
// account, or are refused when they start a print, use LAN or bind.
class LynxBambuPrinterAgent final : public BBLPrinterAgent
{
public:
    explicit LynxBambuPrinterAgent(LynxBambuAccounts& accounts = LynxBambuAccounts::instance(), BBLNetworkPlugin* primary = nullptr)
        : BBLPrinterAgent(primary), m_accounts(accounts) {}

    int  send_message(std::string dev_id, std::string json_str, int qos, int flag) override;
    int  send_message_to_printer(std::string dev_id, std::string json_str, int qos, int flag) override;
    int  connect_printer(const PrinterConnectionParams& params) override;
    void install_device_cert(std::string dev_id, bool lan_only) override;
    int  bind(std::string dev_ip, std::string dev_id, std::string dev_model, std::string sec_link, std::string timezone, bool improved, OnUpdateStatusFn update_fn) override;
    int  unbind(std::string dev_id) override;
    int  get_hms_snapshot(std::string dev_id, std::string file_name, std::function<void(std::string, int)> callback) override;

    std::string get_user_selected_machine() override;
    int         set_user_selected_machine(std::string dev_id) override;

    int start_subscribe(std::string module) override;
    int stop_subscribe(std::string module) override;
    int add_subscribe(std::vector<std::string> dev_list) override;
    int del_subscribe(std::vector<std::string> dev_list) override;

    int start_print(PrintParams params, OnUpdateStatusFn update_fn, WasCancelledFn cancel_fn, OnWaitFn wait_fn) override;
    int start_local_print_with_record(PrintParams params, OnUpdateStatusFn update_fn, WasCancelledFn cancel_fn, OnWaitFn wait_fn) override;
    int start_send_gcode_to_sdcard(PrintParams params, OnUpdateStatusFn update_fn, WasCancelledFn cancel_fn, OnWaitFn wait_fn) override;
    int start_local_print(PrintParams params, OnUpdateStatusFn update_fn, WasCancelledFn cancel_fn) override;
    int start_sdcard_print(PrintParams params, OnUpdateStatusFn update_fn, WasCancelledFn cancel_fn) override;

    int set_on_printer_connected_fn(OnPrinterConnectedFn fn) override;
    int set_on_subscribe_failure_fn(GetSubscribeFailureFn fn) override;
    int set_on_message_fn(OnMessageFn fn) override;
    int set_server_callback(OnServerErrFn fn) override;

private:
    int split_subscribe(const std::vector<std::string>& dev_list, bool add);

    LynxBambuAccounts& m_accounts;
};

} // namespace Slic3r
