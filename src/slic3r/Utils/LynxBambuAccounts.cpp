#include "LynxBambuAccounts.hpp"

#include "BBLCloudServiceAgent.hpp"
#include "BBLNetworkPlugin.hpp"
#include "LynxBambuHelper.hpp"
#include "libslic3r/Utils.hpp" // ScopeGuard

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <ios>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <boost/filesystem.hpp>
#include <boost/log/trivial.hpp>
#include <boost/nowide/fstream.hpp>
#include <nlohmann/json.hpp>

namespace fs = boost::filesystem;

namespace Slic3r {

namespace {

bool same_content(const fs::path& a, const fs::path& b)
{
    boost::system::error_code ec;
    if (fs::file_size(a, ec) != fs::file_size(b, ec) || ec)
        return false;
    boost::nowide::ifstream ia(a.string(), std::ios::binary), ib(b.string(), std::ios::binary);
    std::vector<char>       ba(1 << 16), bb(1 << 16);
    while (ia && ib) {
        ia.read(ba.data(), ba.size());
        ib.read(bb.data(), bb.size());
        if (ia.gcount() != ib.gcount() || std::memcmp(ba.data(), bb.data(), ia.gcount()) != 0)
            return false;
    }
    return ia.eof() && ib.eof();
}

// The account's own copy of the primary's library. Replaced by rename: a mapped file is never written.
std::string refresh_library_copy(const fs::path& folder, const fs::path& source)
{
    const fs::path dir    = folder / "plugin";
    const fs::path target = dir / source.filename();
    if (!fs::exists(target) || !same_content(source, target)) {
        fs::create_directories(dir);
        const fs::path temp = dir / (source.filename().string() + ".tmp");
        fs::remove(temp);
        fs::copy_file(source, temp);
        fs::rename(temp, target);
    }
    return target.string();
}

// Folders named by a canonical positive number that hold a plug-in login. The login file is never read.
std::map<int, std::string> find_accounts(const std::string& data_dir)
{
    std::map<int, std::string> found;
    boost::system::error_code  ec;
    for (fs::directory_iterator it(fs::path(data_dir) / "bambu_accounts", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string         name = it->path().filename().string();
        boost::system::error_code conf_ec;
        const bool                number = !name.empty() && name.size() <= 4 && name[0] != '0' &&
                            std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isdigit(c); });
        if (number && fs::exists(it->path() / "BambuNetworkEngine.conf", conf_ec))
            found.emplace(std::stoi(name), it->path().string());
        else
            BOOST_LOG_TRIVIAL(info) << "bambu_accounts: a folder ignored, not a numbered account folder with a login";
    }
    return found;
}

// dev_id -> name of a device list. False when the body holds none.
bool list_printers(const std::string& body, std::map<std::string, std::string>& printers)
{
    std::vector<std::string> ids;
    if (!LynxBambu::device_ids(body, ids))
        return false;
    const auto json = nlohmann::json::parse(body); // named: the loop must not outlive it
    for (const auto& device : json["devices"])
        if (device.is_object() && device.contains("dev_id") && device["dev_id"].is_string())
            printers[device["dev_id"].get<std::string>()] =
                device.contains("dev_name") && device["dev_name"].is_string() ? device["dev_name"].get<std::string>() : "";
    return true;
}

// A retired account's plug-in may still call back, after the app behind the handler is gone.
template<class R, class... A>
std::function<R(A...)> guard_stopped(std::function<R(A...)> fn, std::shared_ptr<LynxBambuAccounts::Link> link)
{
    if (!fn)
        return fn;
    return [fn, link](A... args) -> R { return link->stopped ? R() : fn(std::move(args)...); };
}

GetCountryCodeFn guard_country_code(GetCountryCodeFn fn, std::shared_ptr<LynxBambuAccounts::Link> link)
{
    if (!fn)
        return fn;
    return [fn, link] {
        std::lock_guard<std::mutex> lock(link->country_mutex);
        if (!link->stopped)
            link->country = fn();
        return link->country;
    };
}

} // namespace

void LynxBambuAccounts::PluginDeleter::operator()(BBLNetworkPlugin* plugin) const { delete plugin; }

LynxBambuAccounts& LynxBambuAccounts::instance()
{
    static LynxBambuAccounts* self = new LynxBambuAccounts(); // never destroyed, see the header
    return *self;
}

LynxBambuAccounts::~LynxBambuAccounts()
{
    stop();
    while (m_workers > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

// An extra's messages without a printer would open dialogs or act on the selected printer.
OnMessageFn LynxBambuAccounts::guard_messages(OnMessageFn fn, std::shared_ptr<Link> link) const
{
    if (!fn)
        return fn;
    return [this, fn, link](std::string dev_id, std::string msg) {
        // stopped first: a retired account may outlive this
        if (!dev_id.empty() && !link->stopped && !lan_only(dev_id))
            fn(std::move(dev_id), std::move(msg));
    };
}

LynxBambuAccounts::PluginPtr LynxBambuAccounts::empty_instance() { return PluginPtr(new BBLNetworkPlugin()); }

LynxBambuAccounts::PluginPtr LynxBambuAccounts::load_instance(const std::string& library, const std::string& version)
{
    PluginPtr plugin(new BBLNetworkPlugin());
    if (plugin->load(library, version, false) != 0)
        return nullptr;
    return plugin;
}

void LynxBambuAccounts::start(const BBLNetworkPlugin& primary, const Config& config)
{
    stop();
    std::set<std::string> lan = config.lan_printers ? config.lan_printers() : std::set<std::string>();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_config = config;
        m_lan    = std::move(lan);
    }
    update_online();
    for (const auto& [index, folder] : find_accounts(config.data_dir)) {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            // Loading its path again would return the mapping still in use.
            if (std::any_of(m_retired.begin(), m_retired.end(), [index = index](const auto& a) { return a->index == index; })) {
                BOOST_LOG_TRIVIAL(warning) << "Bambu account " << index << " skipped until the app restarts";
                continue;
            }
        }
        try {
            auto account = start_account(index, folder, primary, config);
            if (!account)
                continue;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_accounts.push_back(account);
                m_active = true;
            }
            BOOST_LOG_TRIVIAL(info) << "Bambu account " << index << " started";
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(error) << "Bambu account " << index << " skipped: " << e.what();
        }
    }
}

std::shared_ptr<LynxBambuAccounts::Account> LynxBambuAccounts::start_account(
    int index, const std::string& folder, const BBLNetworkPlugin& primary, const Config& config)
{
    if (!primary.is_loaded() || primary.library_path().empty())
        return nullptr;

    auto account    = std::make_shared<Account>();
    account->index  = index;
    const std::string library = refresh_library_copy(folder, primary.library_path());
    if (!config.helper.empty()) {
        LynxBambuHelper::Options options;
        options.command = config.helper;
        options.library = library;
        options.version = primary.get_version(); // the helper refuses another one
        options.folder  = folder;
        options.online  = [this] { return m_online.load(); };
        account->plugin = empty_instance();
        LynxBambuHelper::attach(*account->plugin, std::move(options));
    } else
        account->plugin = load_instance(library, primary.get_version());
    if (!account->plugin) {
        BOOST_LOG_TRIVIAL(warning) << "Bambu account " << index << " skipped: its copy of the plug-in does not load";
        return nullptr;
    }
    if (const std::string version = account->plugin->get_version(); config.helper.empty() && version != primary.get_version()) {
        BOOST_LOG_TRIVIAL(warning) << "Bambu account " << index << " skipped: plug-in version " << version
                                   << " differs from the main account's " << primary.get_version();
        return nullptr;
    }
    if (!account->plugin->create_agent(folder)) {
        BOOST_LOG_TRIVIAL(warning) << "Bambu account " << index << " skipped: no plug-in agent";
        return nullptr;
    }
    account->cloud   = std::make_shared<BBLCloudServiceAgent>(account->plugin.get(), "bbl#" + std::to_string(index));
    account->printer = std::make_shared<BBLPrinterAgent>(account->plugin.get());

    account->link->country = config.country_code;

    // The order proven by lynx/tools/bambu_two_sessions.
    const Callbacks fns = callbacks();
    account->cloud->set_config_dir(folder);
    account->cloud->init_log();
    account->cloud->set_cert_file(config.cert_dir, "slicer_base64.cer");
    account->printer->set_server_callback(guard_stopped(fns.server_error, account->link));
    wire_server_connected(account, fns.server_connected);
    account->printer->set_on_printer_connected_fn(guard_stopped(fns.printer_connected, account->link));
    account->cloud->set_get_country_code_fn(guard_country_code(fns.country_code, account->link));
    account->printer->set_on_subscribe_failure_fn(guard_stopped(fns.subscribe_failure, account->link));
    account->cloud->set_on_http_error_fn(guard_stopped(fns.http_error, account->link));
    account->printer->set_on_message_fn(guard_messages(fns.message, account->link));
    account->printer->set_queue_on_main_fn(guard_stopped(fns.queue, account->link));
    account->cloud->set_country_code(config.country_code);
    account->cloud->track_enable(false);
    account->cloud->track_remove_files();
    account->cloud->start();
    return account;
}

void LynxBambuAccounts::stop()
{
    std::vector<std::shared_ptr<Account>> stopping;
    std::chrono::milliseconds             timeout;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        stopping.swap(m_accounts);
        m_active = false;
        m_selected.clear();
        m_primary_selected.clear();
        m_primary_ids.clear();
        m_primary_seen = false;
        timeout        = m_config.stop_timeout;
        for (const auto& account : stopping)
            account->link->stopped = true; // under the lock, so no retry delay misses it
    }
    m_wake.notify_all();
    // Unloading happens here, on the caller's thread, and only once nobody else holds the account.
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (auto& account : stopping) {
        while (account.use_count() > 1 && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (account.use_count() > 1) {
            BOOST_LOG_TRIVIAL(warning) << "Bambu account " << account->index << " still in use, left loaded";
            std::lock_guard<std::mutex> lock(m_mutex);
            m_retired.push_back(std::move(account));
        }
    }
}

int LynxBambuAccounts::owner(const std::string& dev_id) const
{
    if (!m_has_owners)
        return 0;
    std::lock_guard<std::mutex> lock(m_mutex);
    return LynxBambu::owner_of(m_owners, dev_id);
}

bool LynxBambuAccounts::lan_only(const std::string& dev_id) const
{
    if (!m_has_owners)
        return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lan_only.count(dev_id) && !m_owners.count(dev_id);
}

bool LynxBambuAccounts::cloud_refused(const std::string& dev_id) const { return !provider_of(dev_id, "").empty(); }

std::string LynxBambuAccounts::provider_of(const std::string& dev_id, const std::string& fallback) const
{
    if (!m_has_owners)
        return fallback;
    std::lock_guard<std::mutex> lock(m_mutex); // one look at both, as a merge can move the printer
    const int index = LynxBambu::owner_of(m_owners, dev_id);
    return index || m_lan_only.count(dev_id) ? "bbl#" + std::to_string(index) : fallback;
}

std::function<void(std::string)> LynxBambuAccounts::guard_callback(const std::string& provider, std::function<void(std::string)> fn) const
{
    for (const auto& account : accounts())
        if (account->cloud->get_id() == provider)
            return guard_stopped(std::move(fn), account->link);
    return fn;
}

void LynxBambuAccounts::renamed(const std::string& dev_id)
{
    if (const auto extra = account(owner(dev_id)))
        refresh(extra, true);
}

std::vector<std::pair<std::shared_ptr<LynxBambuAccounts::Account>, std::vector<std::string>>> LynxBambuAccounts::take_lan_printers()
{
    std::vector<std::pair<std::shared_ptr<Account>, std::vector<std::string>>> released;
    // Until the primary's list was seen, its own LAN printers cannot be told apart.
    if (!m_primary_seen)
        return released;
    for (const auto& account : m_accounts) {
        std::vector<std::string> unfollow;
        for (const auto& [id, name] : account->printers) {
            if (!m_lan.count(id) || m_primary_ids.count(id))
                continue;
            m_lan_only.insert(id);
            m_has_owners = true;
            m_owners.erase(id);
            if (m_selected == id)
                m_selected.clear();
            if (account->followed.erase(id))
                unfollow.push_back(id);
        }
        if (!unfollow.empty())
            released.emplace_back(account, std::move(unfollow));
    }
    return released;
}

bool LynxBambuAccounts::listed(const std::string& dev_id) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return std::any_of(m_accounts.begin(), m_accounts.end(), [&dev_id](const auto& account) { return account->printers.count(dev_id); });
}

void LynxBambuAccounts::use_over_lan(const std::string& dev_id)
{
    std::vector<std::pair<std::shared_ptr<Account>, std::vector<std::string>>> released;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_owners.count(dev_id))
            return;
        m_lan.insert(dev_id);
        m_lan_only.insert(dev_id);
        released = take_lan_printers();
        m_owners.erase(dev_id);
        if (m_selected == dev_id)
            m_selected.clear();
    }
    unsubscribe(released);
}

void LynxBambuAccounts::unsubscribe(const std::vector<std::pair<std::shared_ptr<Account>, std::vector<std::string>>>& released)
{
    for (const auto& [account, ids] : released) {
        std::lock_guard<std::mutex> lock(account->follow_mutex);
        account->printer->del_subscribe(ids);
    }
}

// The app's config belongs to the main thread, so it is read there and takes effect from then on.
void LynxBambuAccounts::sync_lan_printers()
{
    const auto queue = callbacks().queue;
    if (!queue)
        return;
    queue([this] {
        update_online();
        std::function<std::set<std::string>()> read;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            read = m_config.lan_printers;
        }
        if (!m_active || !read)
            return;
        std::set<std::string> lan = read();
        std::vector<std::pair<std::shared_ptr<Account>, std::vector<std::string>>> released;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (lan == m_lan)
                return;
            m_lan    = std::move(lan);
            released = take_lan_printers();
        }
        unsubscribe(released);
        if (const auto changed = callbacks().list_changed)
            changed();
    });
}

std::vector<std::shared_ptr<LynxBambuAccounts::Account>> LynxBambuAccounts::accounts() const
{
    if (!m_active)
        return {};
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_accounts;
}

std::shared_ptr<LynxBambuAccounts::Account> LynxBambuAccounts::account(int index) const
{
    for (auto& account : accounts())
        if (account->index == index)
            return account;
    return nullptr;
}

std::shared_ptr<ICloudServiceAgent> LynxBambuAccounts::cloud_agent(const std::string& provider) const
{
    for (auto& account : accounts())
        if (account->cloud->get_id() == provider)
            return std::shared_ptr<ICloudServiceAgent>(account, account->cloud.get()); // keeps the plug-in loaded
    return nullptr;
}

void LynxBambuAccounts::update_online()
{
    std::function<bool()> read;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        read = m_config.online;
    }
    m_online = !read || read();
}

bool LynxBambuAccounts::run(std::shared_ptr<Account> account, std::function<void(const std::shared_ptr<Account>&)> work)
{
    const int index = account->index;
    ++m_workers;
    try {
        std::thread([this, account = std::move(account), work = std::move(work)]() mutable {
            try {
                work(account);
            } catch (const std::exception& e) {
                BOOST_LOG_TRIVIAL(error) << "Bambu account " << account->index << ": " << e.what();
            }
            account.reset();
            --m_workers; // the last touch of this
        }).detach();
        return true;
    } catch (const std::exception& e) {
        --m_workers;
        BOOST_LOG_TRIVIAL(error) << "Bambu account " << index << ": no worker thread, " << e.what();
        return false;
    }
}

void LynxBambuAccounts::refresh(const std::shared_ptr<Account>& account, bool force)
{
    if (!m_online)
        return;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto now = std::chrono::steady_clock::now();
        if (account->link->stopped)
            return;
        if (force) {
            account->next_fetch = {};
            account->failures   = 0;
        }
        if (account->fetching) {
            if (force) {
                account->again = true;
                m_wake.notify_all();
            }
            return;
        }
        if (now < account->next_fetch)
            return;
        account->fetching   = true;
        account->again      = false;
        account->next_fetch = now + m_config.refresh_interval;
    }
    if (!run(account, [this](const std::shared_ptr<Account>& account) { fetch_list(account); })) {
        std::lock_guard<std::mutex> lock(m_mutex);
        account->fetching = false;
    }
}

// On a worker thread. A failed request keeps the last good list.
void LynxBambuAccounts::fetch_list(const std::shared_ptr<Account>& account)
{
    // fetching is cleared in the same locked step that decides to finish, or a forced refresh would be
    // lost. The guard is for an exception.
    bool       finished = false;
    ScopeGuard guard([this, &account, &finished] {
        if (finished)
            return;
        std::lock_guard<std::mutex> lock(m_mutex);
        account->fetching = false;
    });
    const auto finish = [&account, &finished] {
        account->fetching = false;
        finished          = true;
    };

    std::string                        body;
    std::map<std::string, std::string> printers;
    for (;;) {
        unsigned int http_code = 0;
        body.clear();
        printers.clear();
        bool ok = false;
        try {
            ok = account->cloud->get_user_print_info(&http_code, &body) == 0 && list_printers(body, printers);
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(error) << "Bambu account " << account->index << ": " << e.what();
        }
        if (ok)
            break;
        BOOST_LOG_TRIVIAL(warning) << "Bambu account " << account->index << ": device list failed, http " << http_code;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (!account->again) {
                if (account->failures >= m_config.retry_delays.size())
                    return finish(); // only the next merge or connect asks again
                const auto delay = m_config.retry_delays[account->failures++];
                m_wake.wait_for(lock, delay, [&account] { return account->again || account->link->stopped; });
            }
            account->again = false;
            if (account->link->stopped)
                return finish();
        }
        if (!m_online)
            return;
    }

    bool changed = false;
    bool again   = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        finish();
        again             = std::exchange(account->again, false);
        account->failures = 0;
        changed           = account->list.empty() || printers != account->printers;
        account->list     = std::move(body);
        account->printers = std::move(printers);
    }
    if (account->link->stopped)
        return;
    follow(account);
    if (changed) {
        const Callbacks fns = callbacks();
        if (fns.queue && fns.list_changed)
            fns.queue(fns.list_changed);
    }
    if (again) // the answer may be older than what the forced refresh was for
        refresh(account, true);
}

std::string LynxBambuAccounts::merge(const std::string& primary_body)
{
    const auto current = accounts();
    if (current.empty())
        return primary_body;
    sync_lan_printers();
    for (const auto& account : current)
        refresh(account);

    std::string merged;
    std::vector<std::pair<std::shared_ptr<Account>, std::vector<std::string>>> released;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<std::pair<int, std::string>> extras;
        for (const auto& account : current)
            extras.emplace_back(account->index, account->list);
        std::vector<std::string> primary_ids;
        if (LynxBambu::device_ids(primary_body, primary_ids)) {
            m_primary_ids  = {primary_ids.begin(), primary_ids.end()};
            m_primary_seen = true;
        }
        merged   = LynxBambu::merge_print_info(primary_body, extras, m_owners, m_lan);
        // Rebuilt from the current lists: a printer an extra dropped is no longer held back.
        if (m_primary_seen)
            m_lan_only.clear();
        released = take_lan_printers();
        m_has_owners = !m_owners.empty() || !m_lan_only.empty();
    }
    unsubscribe(released);
    for (const auto& account : current)
        follow(account);
    return merged;
}

// Subscribes to the account's printers that are not followed yet.
void LynxBambuAccounts::follow(const std::shared_ptr<Account>& account)
{
    if (!account->link->connected || account->link->stopped)
        return;
    // Held over the plug-in calls, so that start_subscribe stays ahead of any add_subscribe.
    std::lock_guard<std::mutex> follow_lock(account->follow_mutex);
    std::vector<std::string> fresh;
    std::string              select;
    bool                     first;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        // Until the primary's list was seen, a printer shared with it cannot be told apart.
        if (!m_primary_seen)
            return;
        if (account->link->resubscribe.exchange(false))
            account->followed.clear();
        first = account->followed.empty();
        for (const auto& [id, name] : account->printers) {
            if (id.empty() || m_primary_ids.count(id) || m_lan.count(id))
                continue;
            // Claimed here too: status requests can be asked for before the app lists the printer.
            if (m_owners.emplace(id, account->index).first->second != account->index)
                continue;
            m_has_owners = true;
            if (account->followed.insert(id).second) {
                fresh.push_back(id);
                if (select.empty() || id == m_selected)
                    select = id;
            }
        }
    }
    if (fresh.empty())
        return;
    if (first) {
        account->printer->start_subscribe("app");
        account->cloud->enable_multi_machine(true);
        account->printer->set_user_selected_machine(select);
    }
    account->printer->add_subscribe(fresh);
}

void LynxBambuAccounts::wire_server_connected(const std::shared_ptr<Account>& account, AppOnServerConnectedFn fn)
{
    // Weak and locked only on the UI queue: the last reference must not drop on the plug-in's own thread.
    account->cloud->set_on_server_connected_fn(
        [this, weak = std::weak_ptr<Account>(account), link = account->link, fn](CloudEvent event, int return_code, int reason_code) {
            if (link->stopped)
                return;
            link->connected = return_code == 0;
            if (return_code == 0) {
                link->resubscribe = true;
                // Without a queue nothing runs here; the next merge() subscribes.
                if (const auto queue = callbacks().queue)
                    queue([this, weak] {
                        const auto account = weak.lock();
                        if (!account || account->link->stopped)
                            return;
                        follow(account);
                        refresh(account, true); // an earlier request may have failed or be rate-limited
                    });
            }
            if (fn)
                fn(event, return_code, reason_code);
        });
}

std::string LynxBambuAccounts::selected() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_selected;
}

int LynxBambuAccounts::select(const std::string& dev_id, const std::function<int(const std::string&)>& select_primary)
{
    if (lan_only(dev_id)) // selecting is a cloud subscription
        return BAMBU_NETWORK_ERR_SEND_MSG_FAILED;
    const int   index = owner(dev_id);
    std::string keep;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!index) {
            m_selected.clear();
            if (!dev_id.empty())
                m_primary_selected = dev_id;
        }
        keep = m_primary_selected;
    }
    if (!index)
        return select_primary(dev_id); // an empty dev_id is the primary's alone: extras keep streaming
    const auto extra  = account(index);
    const int  result = extra ? extra->printer->set_user_selected_machine(dev_id) : BAMBU_NETWORK_ERR_SEND_MSG_FAILED;
    if (extra) { // also when it failed: an account whose helper starts again selects it then
        std::lock_guard<std::mutex> lock(m_mutex);
        if (LynxBambu::owner_of(m_owners, dev_id) == index) // not handed to LAN meanwhile
            m_selected = dev_id;
    }
    if (!keep.empty())
        select_primary(keep); // the printer the user had selected there stays followed
    // The extra's plug-in is connected to its printer already and does not report it again, but the app forgets a
    // printer's status when it selects it and asks for a new one only on this report.
    if (const auto connected = callbacks().printer_connected; connected && result == 0)
        connected(dev_id);
    return result;
}

void LynxBambuAccounts::forget_primary_selection()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_primary_selected.clear();
}

std::map<int, std::vector<std::string>> LynxBambuAccounts::split(const std::vector<std::string>& dev_ids) const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return LynxBambu::split_by_owner(dev_ids, m_owners);
}

// The plug-in's calls may block, so each account's runs on its own thread.
void LynxBambuAccounts::connect_server()
{
    update_online();
    if (!m_online)
        return;
    for (const auto& account : accounts())
        run(account, [](const std::shared_ptr<Account>& account) { account->cloud->connect_server(); });
}

void LynxBambuAccounts::refresh_connection()
{
    update_online();
    if (!m_online)
        return;
    for (const auto& account : accounts())
        if (!account->refreshing.exchange(true) && !run(account, [](const std::shared_ptr<Account>& account) {
                ScopeGuard guard([&account] { account->refreshing = false; });
                account->cloud->refresh_connection();
            }))
            account->refreshing = false;
}

LynxBambuAccounts::Callbacks LynxBambuAccounts::callbacks() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_callbacks;
}

#define LYNX_KEEP(member, fn)                       \
    {                                               \
        std::lock_guard<std::mutex> lock(m_mutex);  \
        m_callbacks.member = fn;                    \
    }

void LynxBambuAccounts::set_on_server_connected_fn(AppOnServerConnectedFn fn)
{
    LYNX_KEEP(server_connected, fn)
    for (const auto& account : accounts())
        wire_server_connected(account, fn);
}

void LynxBambuAccounts::set_on_http_error_fn(AppOnHttpErrorFn fn)
{
    LYNX_KEEP(http_error, fn)
    for (const auto& account : accounts())
        account->cloud->set_on_http_error_fn(guard_stopped(fn, account->link));
}

void LynxBambuAccounts::set_get_country_code_fn(GetCountryCodeFn fn)
{
    LYNX_KEEP(country_code, fn)
    for (const auto& account : accounts())
        account->cloud->set_get_country_code_fn(guard_country_code(fn, account->link));
}

void LynxBambuAccounts::set_queue_on_main_fn(QueueOnMainFn fn)
{
    LYNX_KEEP(queue, fn)
    for (const auto& account : accounts())
        account->printer->set_queue_on_main_fn(guard_stopped(fn, account->link));
}

void LynxBambuAccounts::set_on_message_fn(OnMessageFn fn)
{
    LYNX_KEEP(message, fn)
    for (const auto& account : accounts())
        account->printer->set_on_message_fn(guard_messages(fn, account->link));
}

void LynxBambuAccounts::set_on_printer_connected_fn(OnPrinterConnectedFn fn)
{
    LYNX_KEEP(printer_connected, fn)
    for (const auto& account : accounts())
        account->printer->set_on_printer_connected_fn(guard_stopped(fn, account->link));
}

void LynxBambuAccounts::set_on_subscribe_failure_fn(GetSubscribeFailureFn fn)
{
    LYNX_KEEP(subscribe_failure, fn)
    for (const auto& account : accounts())
        account->printer->set_on_subscribe_failure_fn(guard_stopped(fn, account->link));
}

void LynxBambuAccounts::set_server_callback(OnServerErrFn fn)
{
    LYNX_KEEP(server_error, fn)
    for (const auto& account : accounts())
        account->printer->set_server_callback(guard_stopped(fn, account->link));
}

void LynxBambuAccounts::set_on_list_changed_fn(std::function<void()> fn)
{
    LYNX_KEEP(list_changed, fn)
}

#undef LYNX_KEEP

// ============================================================================
// Router
// ============================================================================

namespace {
constexpr int REFUSED = BAMBU_NETWORK_ERR_SEND_MSG_FAILED;
}

int LynxBambuPrinterAgent::send_message(std::string dev_id, std::string json_str, int qos, int flag)
{
    const int index = m_accounts.owner(dev_id);
    if (!index && m_accounts.cloud_refused(dev_id))
        return REFUSED;
    if (!index)
        return BBLPrinterAgent::send_message(std::move(dev_id), std::move(json_str), qos, flag);
    const auto account = m_accounts.account(index);
    return account ? account->printer->send_message(std::move(dev_id), std::move(json_str), qos, flag) : REFUSED;
}

int LynxBambuPrinterAgent::send_message_to_printer(std::string dev_id, std::string json_str, int qos, int flag)
{
    return m_accounts.owns(dev_id) ? REFUSED : BBLPrinterAgent::send_message_to_printer(std::move(dev_id), std::move(json_str), qos, flag);
}

int LynxBambuPrinterAgent::connect_printer(const PrinterConnectionParams& params)
{
    return m_accounts.owns(params.dev_id) ? REFUSED : BBLPrinterAgent::connect_printer(params);
}

void LynxBambuPrinterAgent::install_device_cert(std::string dev_id, bool lan_only)
{
    const int index = m_accounts.owner(dev_id);
    if (!index)
        BBLPrinterAgent::install_device_cert(std::move(dev_id), lan_only);
    else if (const auto account = m_accounts.account(index); account && !lan_only)
        account->printer->install_device_cert(std::move(dev_id), false);
}

int LynxBambuPrinterAgent::bind(std::string dev_ip, std::string dev_id, std::string dev_model, std::string sec_link, std::string timezone, bool improved, OnUpdateStatusFn update_fn)
{
    // Not the sticky owner: a printer an extra dropped can be bound to the main account.
    return m_accounts.listed(dev_id) ? REFUSED :
                                     BBLPrinterAgent::bind(dev_ip, dev_id, dev_model, sec_link, timezone, improved, update_fn);
}

int LynxBambuPrinterAgent::unbind(std::string dev_id)
{
    return m_accounts.cloud_refused(dev_id) ? REFUSED : BBLPrinterAgent::unbind(std::move(dev_id));
}

int LynxBambuPrinterAgent::get_hms_snapshot(std::string dev_id, std::string file_name, std::function<void(std::string, int)> callback)
{
    const int index = m_accounts.owner(dev_id);
    if (!index)
        return m_accounts.cloud_refused(dev_id) ? REFUSED :
                                                  BBLPrinterAgent::get_hms_snapshot(std::move(dev_id), std::move(file_name), std::move(callback));
    const auto account = m_accounts.account(index);
    return account ? account->printer->get_hms_snapshot(std::move(dev_id), std::move(file_name), guard_stopped(std::move(callback), account->link)) :
                     REFUSED;
}

std::string LynxBambuPrinterAgent::get_user_selected_machine()
{
    const std::string extra = m_accounts.selected();
    return extra.empty() ? BBLPrinterAgent::get_user_selected_machine() : extra;
}

int LynxBambuPrinterAgent::set_user_selected_machine(std::string dev_id)
{
    return m_accounts.select(dev_id, [this](const std::string& id) { return BBLPrinterAgent::set_user_selected_machine(id); });
}

int LynxBambuPrinterAgent::start_subscribe(std::string module)
{
    for (const auto& account : m_accounts.accounts())
        account->printer->start_subscribe(module);
    return BBLPrinterAgent::start_subscribe(std::move(module));
}

int LynxBambuPrinterAgent::stop_subscribe(std::string module)
{
    for (const auto& account : m_accounts.accounts())
        account->printer->stop_subscribe(module);
    return BBLPrinterAgent::stop_subscribe(std::move(module));
}

int LynxBambuPrinterAgent::split_subscribe(const std::vector<std::string>& dev_list, bool add)
{
    int result = BAMBU_NETWORK_SUCCESS;
    for (auto& [index, ids] : m_accounts.split(dev_list)) {
        if (!index) {
            if (add) // no cloud subscription for a printer left to LAN
                ids.erase(std::remove_if(ids.begin(), ids.end(), [this](const std::string& id) { return m_accounts.cloud_refused(id); }),
                          ids.end());
            if (ids.empty())
                continue;
            result = add ? BBLPrinterAgent::add_subscribe(ids) : BBLPrinterAgent::del_subscribe(ids);
        } else if (const auto account = m_accounts.account(index)) {
            if (add)
                account->printer->add_subscribe(ids);
            else
                account->printer->del_subscribe(ids);
        }
    }
    return result;
}

int LynxBambuPrinterAgent::add_subscribe(std::vector<std::string> dev_list)
{
    if (std::none_of(dev_list.begin(), dev_list.end(), [this](const std::string& id) { return m_accounts.cloud_refused(id); }))
        return BBLPrinterAgent::add_subscribe(std::move(dev_list));
    return split_subscribe(dev_list, true);
}

int LynxBambuPrinterAgent::del_subscribe(std::vector<std::string> dev_list)
{
    if (std::none_of(dev_list.begin(), dev_list.end(), [this](const std::string& id) { return m_accounts.owns(id); }))
        return BBLPrinterAgent::del_subscribe(std::move(dev_list));
    return split_subscribe(dev_list, false);
}

int LynxBambuPrinterAgent::start_print(PrintParams params, OnUpdateStatusFn update_fn, WasCancelledFn cancel_fn, OnWaitFn wait_fn)
{
    if (const int index = m_accounts.owner(params.dev_id)) {
        const auto account = m_accounts.account(index);
        return account ? account->printer->start_print(std::move(params), update_fn, cancel_fn, wait_fn) : REFUSED;
    }
    return m_accounts.cloud_refused(params.dev_id) ? REFUSED : BBLPrinterAgent::start_print(std::move(params), update_fn, cancel_fn, wait_fn);
}

int LynxBambuPrinterAgent::start_local_print_with_record(PrintParams params, OnUpdateStatusFn update_fn, WasCancelledFn cancel_fn, OnWaitFn wait_fn)
{
    return m_accounts.cloud_refused(params.dev_id) ? REFUSED :
                                            BBLPrinterAgent::start_local_print_with_record(std::move(params), update_fn, cancel_fn, wait_fn);
}

int LynxBambuPrinterAgent::start_send_gcode_to_sdcard(PrintParams params, OnUpdateStatusFn update_fn, WasCancelledFn cancel_fn, OnWaitFn wait_fn)
{
    return m_accounts.owns(params.dev_id) ? REFUSED :
                                            BBLPrinterAgent::start_send_gcode_to_sdcard(std::move(params), update_fn, cancel_fn, wait_fn);
}

int LynxBambuPrinterAgent::start_local_print(PrintParams params, OnUpdateStatusFn update_fn, WasCancelledFn cancel_fn)
{
    return m_accounts.owns(params.dev_id) ? REFUSED : BBLPrinterAgent::start_local_print(std::move(params), update_fn, cancel_fn);
}

int LynxBambuPrinterAgent::start_sdcard_print(PrintParams params, OnUpdateStatusFn update_fn, WasCancelledFn cancel_fn)
{
    if (const int index = m_accounts.owner(params.dev_id)) {
        const auto account = m_accounts.account(index);
        return account ? account->printer->start_sdcard_print(std::move(params), update_fn, cancel_fn) : REFUSED;
    }
    return m_accounts.cloud_refused(params.dev_id) ? REFUSED : BBLPrinterAgent::start_sdcard_print(std::move(params), update_fn, cancel_fn);
}

int LynxBambuPrinterAgent::set_on_printer_connected_fn(OnPrinterConnectedFn fn)
{
    m_accounts.set_on_printer_connected_fn(fn);
    return BBLPrinterAgent::set_on_printer_connected_fn(std::move(fn));
}

int LynxBambuPrinterAgent::set_on_subscribe_failure_fn(GetSubscribeFailureFn fn)
{
    m_accounts.set_on_subscribe_failure_fn(fn);
    return BBLPrinterAgent::set_on_subscribe_failure_fn(std::move(fn));
}

int LynxBambuPrinterAgent::set_on_message_fn(OnMessageFn fn)
{
    m_accounts.set_on_message_fn(fn);
    return BBLPrinterAgent::set_on_message_fn(std::move(fn));
}

int LynxBambuPrinterAgent::set_server_callback(OnServerErrFn fn)
{
    m_accounts.set_server_callback(fn);
    return BBLPrinterAgent::set_server_callback(std::move(fn));
}

} // namespace Slic3r
