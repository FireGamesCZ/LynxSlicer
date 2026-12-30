#include "LynxBambuHelper.hpp"

#include "BBLNetworkPlugin.hpp"
#include "BBLPrinterAgent.hpp"
#include "BoostProcessCompat.hpp"
#include "LynxBambuAccounts.hpp"
#include "Http.hpp"
#include "bambu_networking.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>
#include <boost/log/trivial.hpp>
#include <boost/nowide/convert.hpp>
#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <Windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace bp = boost::process;

namespace Slic3r {

namespace {

using json = nlohmann::json;
using Lock = std::unique_lock<std::mutex>;

// A message is its length in 4 bytes, low byte first, then CBOR: unlike JSON text it carries any bytes.
// app -> helper: {setup: [[name, args]...], library, version, folder} first, then {id, fn, args}; id 0 wants no answer
// helper -> app: {ready, why}, {id, r: {rc, ...}}, {ev, args}
// A print is a call too. Until its answer the helper sends {ev: "job", args: [id, "update" or "wait", ...]}, and
// the app posts job_waited [id, go on] and job_cancel [id].
constexpr std::uint32_t MAX_MESSAGE = 64u << 20;

std::string encode(const json& message)
{
    const std::vector<std::uint8_t> body = json::to_cbor(message);
    std::string                     out;
    out.reserve(body.size() + 4);
    for (int shift = 0; shift < 32; shift += 8)
        out.push_back(static_cast<char>((body.size() >> shift) & 0xff));
    out.append(body.begin(), body.end());
    return out;
}

// read(data, size) returns the number of bytes, 0 or less at the end.
bool read_all(const std::function<int(char*, int)>& read, char* data, std::size_t size)
{
    while (size > 0) {
        const int got = read(data, static_cast<int>(std::min<std::size_t>(size, 1 << 16)));
        if (got <= 0)
            return false;
        data += got;
        size -= static_cast<std::size_t>(got);
    }
    return true;
}

// Nothing at the end of the stream or when the other side does not keep to the format.
std::optional<json> decode(const std::function<int(char*, int)>& read)
{
    std::array<char, 4> head{};
    if (!read_all(read, head.data(), head.size()))
        return std::nullopt;
    std::uint32_t size = 0;
    for (int i = 0; i < 4; ++i)
        size |= static_cast<std::uint32_t>(static_cast<unsigned char>(head[i])) << (8 * i);
    if (size > MAX_MESSAGE)
        return std::nullopt;
    std::string body(size, '\0');
    if (!read_all(read, body.data(), body.size()))
        return std::nullopt;
    json message = json::from_cbor(body, true, false);
    if (!message.is_object())
        return std::nullopt;
    return message;
}

// Every member of PrintParams, in order. Does not compile when one is added or removed.
template<class Params> auto fields(Params& params)
{
    auto& [dev_id, task_name, project_name, preset_name, filename, config_filename, plate_index, ftp_folder,
           ftp_file, ftp_file_md5, nozzle_mapping, ams_mapping, ams_mapping2, ams_mapping_info, nozzles_info,
           connection_type, comments, origin_profile_id, stl_design_id, origin_model_id, print_type, dst_file,
           dev_name, dev_ip, use_ssl_for_ftp, use_ssl_for_mqtt, username, password, task_bed_leveling,
           task_flow_cali, task_vibration_cali, task_layer_inspect, task_record_timelapse,
           task_timelapse_use_internal, task_use_ams, task_bed_type, extra_options, auto_bed_leveling,
           auto_flow_cali, auto_offset_cali, extruder_cali_manual_mode, task_ext_change_assist, try_emmc_print,
           svc_context, slicer_uid, queue_plate_id] = params;
    return std::tie(dev_id, task_name, project_name, preset_name, filename, config_filename, plate_index, ftp_folder,
                    ftp_file, ftp_file_md5, nozzle_mapping, ams_mapping, ams_mapping2, ams_mapping_info, nozzles_info,
                    connection_type, comments, origin_profile_id, stl_design_id, origin_model_id, print_type, dst_file,
                    dev_name, dev_ip, use_ssl_for_ftp, use_ssl_for_mqtt, username, password, task_bed_leveling,
                    task_flow_cali, task_vibration_cali, task_layer_inspect, task_record_timelapse,
                    task_timelapse_use_internal, task_use_ams, task_bed_type, extra_options, auto_bed_leveling,
                    auto_flow_cali, auto_offset_cali, extruder_cali_manual_mode, task_ext_change_assist, try_emmc_print,
                    svc_context, slicer_uid, queue_plate_id);
}

json to_json(const PrintParams& params)
{
    json list = json::array();
    std::apply([&list](const auto&... field) { (list.push_back(json(field)), ...); }, fields(params));
    return list;
}

PrintParams print_params(const json& list)
{
    PrintParams params{};
    std::size_t i = 0;
    std::apply([&list, &i](auto&... field) { (list.at(i++).get_to(field), ...); }, fields(params));
    return params;
}

// ---------------------------------------------------------------------------------------------- the app's side

class Client
{
public:
    explicit Client(LynxBambuHelper::Options options) : m_options(std::move(options)), m_events_thread([this] { deliver(); }) {}

    ~Client()
    {
        {
            Lock lock(m_mutex);
            m_stop = true;
        }
        m_wake.notify_all();
        if (m_thread.joinable()) {
            {
                Lock lock(m_mutex);
                m_wake.wait_for(lock, m_options.exit_limit, [this] { return m_over; });
            }
            kill();
            m_thread.join();
        }
        {
            Lock lock(m_mutex);
            m_events_over = true;
        }
        m_wake.notify_all();
        m_events_thread.join();
    }

    // Kept, and repeated to every new helper before it is asked anything.
    int set_up(const std::string& fn, json args)
    {
        Lock       lock(m_mutex);
        const auto it = std::find_if(m_setup.begin(), m_setup.end(), [&fn](const auto& call) { return call.first == fn; });
        if (it == m_setup.end())
            m_setup.emplace_back(fn, args);
        else
            it->second = args;
        if (m_ready)
            post(fn, std::move(args));
        return 0;
    }

    int start()
    {
        set_up("start", json::array());
        Lock lock(m_mutex);
        if (!m_thread.joinable())
            m_thread = std::thread([this] { run(); });
        return 0;
    }

    int connect_server()
    {
        const std::string code = country();
        Lock              lock(m_mutex);
        m_connect_late = false;
        m_connect      = true; // a helper that is not up yet, or starts again, connects by itself
        if (m_ready)
            post("connect_server", json::array({code}));
        return 0;
    }

    int refresh_connection()
    {
        bool late;
        {
            Lock lock(m_mutex);
            late = m_connect_late;
        }
        if (late) // the helper came up in stealth mode, which is over
            return connect_server();
        return call_slow("refresh_connection", json::array({country()})).value("rc", BAMBU_NETWORK_ERR_SEND_MSG_FAILED);
    }

    void send(const std::string& fn, json args)
    {
        Lock lock(m_mutex);
        if (m_ready)
            post(fn, std::move(args));
    }

    // The answer, or an empty object without one.
    json call(const std::string& fn, json args) { return call(fn, std::move(args), m_options.quick_limit); }
    json call_slow(const std::string& fn, json args) { return call(fn, std::move(args), m_options.slow_limit); }
    // The UI waits for it too, but it is a cloud request.
    json call_medium(const std::string& fn, json args) { return call(fn, std::move(args), 3 * m_options.quick_limit); }

    json call(const std::string& fn, json args, std::chrono::milliseconds limit)
    {
        Lock lock(m_mutex);
        if (!m_ready)
            return json::object();
        const std::uint64_t id = ++m_last_id;
        m_pending[id];
        enqueue({{"id", id}, {"fn", fn}, {"args", std::move(args)}});
        const auto answered = [this, id] {
            const auto it = m_pending.find(id);
            return it == m_pending.end() || it->second.has_value(); // gone with its helper, or answered
        };
        const bool in_time = m_wake.wait_for(lock, limit, answered);
        const auto it      = m_pending.find(id);
        json       answer  = it != m_pending.end() && it->second ? std::move(*it->second) : json::object();
        if (it != m_pending.end())
            m_pending.erase(it);
        const bool hung = !in_time && ++m_unanswered >= 3 && m_jobs.empty(); // a print being sent is not cut off
        lock.unlock();
        if (!in_time)
            BOOST_LOG_TRIVIAL(warning) << "Bambu helper: no answer to " << fn;
        if (hung) {
            BOOST_LOG_TRIVIAL(error) << "Bambu helper hangs, ended";
            kill();
        }
        return answer;
    }

    // Starts a print and returns when the plug-in is done with it. The three functions are called on this thread
    // only, as they may use the caller's locals. Never repeated: a print the helper died with may have started.
    int print(const std::string& fn, const PrintParams& params, const OnUpdateStatusFn& update, const WasCancelledFn& cancel, const OnWaitFn& wait)
    {
        if (cancel && cancel())
            return BAMBU_NETWORK_ERR_CANCELED;
        const json args = to_json(params);
        Lock       lock(m_mutex);
        if (!m_ready)
            return BAMBU_NETWORK_ERR_SEND_MSG_FAILED;
        const std::uint64_t id = ++m_last_id;
        m_pending[id];
        auto& events = m_jobs[id];
        ++m_uncancelled;
        enqueue({{"id", id}, {"fn", fn}, {"args", json::array({args, id})}});

        std::optional<std::chrono::steady_clock::time_point> cancelled;
        const auto over = [this, id] {
            const auto it = m_pending.find(id);
            return it == m_pending.end() || it->second.has_value();
        };
        for (;;) {
            m_wake.wait_for(lock, std::chrono::milliseconds(50), [&] { return !events.empty() || over(); });
            if (events.empty() && over())
                break;
            const json event = events.empty() ? json() : std::move(events.front());
            if (!events.empty())
                events.pop_front();
            lock.unlock();
            bool go_on = true, stop = false;
            try {
                if (!event.is_null() && event.at(1) == "update" && update)
                    update(event.at(2).get<int>(), event.at(3).get<int>(), event.at(4).get<std::string>());
                if (!event.is_null() && event.at(1) == "wait" && wait)
                    go_on = wait(event.at(2).get<int>(), event.at(3).get<std::string>());
                stop = !cancelled && cancel && cancel();
            } catch (const std::exception& e) {
                go_on = false;
                BOOST_LOG_TRIVIAL(error) << "Bambu helper: " << e.what();
            }
            lock.lock();
            // Not while the helper sends a print that nobody cancelled.
            if (cancelled && m_uncancelled == 0 && std::chrono::steady_clock::now() - *cancelled > m_options.slow_limit) {
                BOOST_LOG_TRIVIAL(error) << "Bambu helper does not cancel a print, ended";
                lock.unlock();
                kill();
                lock.lock();
            }
            if (stop) {
                cancelled = std::chrono::steady_clock::now();
                --m_uncancelled;
            }
            if (over())
                continue;
            if (stop) // before the answer to a wait: the plug-in goes on after that one
                post("job_cancel", json::array({id}));
            if (!event.is_null() && event.at(1) == "wait")
                post("job_waited", json::array({id, go_on}));
        }
        const auto it     = m_pending.find(id);
        const bool gone   = it == m_pending.end();
        const json answer = gone ? json::object() : std::move(*it->second);
        if (!gone)
            m_pending.erase(it);
        m_jobs.erase(id);
        if (!cancelled)
            --m_uncancelled;
        if (gone)
            BOOST_LOG_TRIVIAL(error) << "Bambu helper ended during a print";
        return answer.value("rc", cancelled ? BAMBU_NETWORK_ERR_CANCELED : BAMBU_NETWORK_ERR_SEND_MSG_FAILED);
    }

    // A call whose answer comes later through done, once; with an empty array when it fails or the helper is
    // gone. Does not wait: the UI asks this way.
    int call_back(const std::string& fn, json args, std::function<void(const json&)> done)
    {
        Lock                lock(m_mutex);
        const std::uint64_t token = ++m_last_id;
        m_callbacks[token]        = std::move(done);
        if (!m_ready) {
            lock.unlock();
            answer_callback(token, json::array());
            return BAMBU_NETWORK_ERR_SEND_MSG_FAILED;
        }
        args.push_back(token);
        post(fn, std::move(args));
        return 0;
    }

    void set_country_fn(GetCountryCodeFn fn)
    {
        {
            Lock lock(m_mutex);
            m_country = std::move(fn);
        }
        set_up("country", json::array({country()}));
    }

    std::string country()
    {
        GetCountryCodeFn fn;
        {
            Lock lock(m_mutex);
            fn = m_country;
        }
        return fn ? fn() : std::string();
    }

    void on(const std::string& event, std::function<void(const json&)> handler)
    {
        Lock lock(m_mutex);
        m_handlers[event] = std::move(handler);
    }

private:
    // These three under m_mutex.
    void enqueue(const json& message)
    {
        m_out.push_back(encode(message));
        m_wake.notify_all();
    }
    void post(const std::string& fn, json args) { enqueue({{"id", 0}, {"fn", fn}, {"args", std::move(args)}}); }
    void event(const std::string& name, json args)
    {
        const auto it = m_handlers.find(name);
        if (it == m_handlers.end() || !it->second)
            return;
        m_events.push_back([handler = it->second, args = std::move(args)] { handler(args); });
        m_wake.notify_all();
    }

    void answer_callback(std::uint64_t token, json args)
    {
        Lock       lock(m_mutex);
        const auto it = m_callbacks.find(token);
        if (it == m_callbacks.end())
            return;
        m_events.push_back([done = std::move(it->second), args = std::move(args)] { done(args); });
        m_callbacks.erase(it);
        m_wake.notify_all();
    }

    // The app's handlers run here, never on the thread that reads: they may call the plug-in again.
    void deliver()
    {
        Lock lock(m_mutex);
        for (;;) {
            m_wake.wait(lock, [this] { return m_events_over || !m_events.empty(); });
            if (m_events_over)
                return;
            const auto next = std::move(m_events.front());
            m_events.pop_front();
            lock.unlock();
            try {
                next();
            } catch (const std::exception& e) {
                BOOST_LOG_TRIVIAL(error) << "Bambu helper: " << e.what();
            }
            lock.lock();
        }
    }

    void kill()
    {
        Lock            lock(m_child_mutex);
        std::error_code ec;
        if (m_child && m_child->running(ec))
            m_child->terminate(ec);
    }

    void run()
    {
        std::size_t attempt = 0;
        for (;;) {
            const auto started = std::chrono::steady_clock::now();
            bool       again   = true;
            try {
                again = session();
            } catch (const std::exception& e) {
                BOOST_LOG_TRIVIAL(error) << "Bambu helper: " << e.what();
            }
            if (std::chrono::steady_clock::now() - started > std::chrono::minutes(1))
                attempt = 0;
            Lock lock(m_mutex);
            if (m_stop || !again || m_options.restart_delays.empty())
                break;
            const auto delay = m_options.restart_delays[std::min(attempt++, m_options.restart_delays.size() - 1)];
            BOOST_LOG_TRIVIAL(warning) << "Bambu helper ended, next start in " << delay.count() << " ms";
            if (m_wake.wait_for(lock, delay, [this] { return m_stop; }))
                break;
        }
        Lock lock(m_mutex);
        m_over = true;
        m_wake.notify_all();
    }

    // One helper from start to end. False when another one would not do better.
    bool session()
    {
        // Two helpers started at once: neither may inherit the other's pipes before they are marked below.
        static std::mutex start_mutex;
        Lock              start_lock(start_mutex);
#ifdef __linux__
        int in[2], out[2]; // marked from the start: another program may be started at any time
        if (::pipe2(in, O_CLOEXEC) != 0)
            throw std::system_error(errno, std::generic_category());
        bp::pipe to_child(in[0], in[1]);
        if (::pipe2(out, O_CLOEXEC) != 0)
            throw std::system_error(errno, std::generic_category());
        bp::pipe from_child(out[0], out[1]);
#else
        bp::pipe to_child, from_child;
#endif
#if !defined(_WIN32) && !defined(__linux__)
        // Another program the app starts must not hold the pipe open.
        for (const int fd : {to_child.native_source(), to_child.native_sink(), from_child.native_source(), from_child.native_sink()})
            ::fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
        {
            Lock lock(m_child_mutex);
#ifdef _WIN32
            std::vector<std::wstring> command; // a path in UTF-8 is not one in the ANSI code page
            for (const auto& part : m_options.command)
                command.push_back(boost::nowide::widen(part));
            m_child = std::make_unique<bp::child>(command.front(), bp::args(std::vector<std::wstring>(command.begin() + 1, command.end())),
                                                  bp::std_in < to_child, bp::std_out > from_child, bp::windows::create_no_window);
#else
            const std::vector<std::string> args(m_options.command.begin() + 1, m_options.command.end());
            m_child = std::make_unique<bp::child>(m_options.command.front(), bp::args(args), bp::std_in < to_child, bp::std_out > from_child);
#endif
        }
        start_lock.unlock();
        std::vector<std::pair<std::string, json>> sent;
        {
            Lock lock(m_mutex);
            sent = m_setup;
            m_out.clear();
            m_session_over = false;
            m_unanswered   = 0;
            enqueue({{"setup", sent}, {"library", m_options.library}, {"version", m_options.version}, {"folder", m_options.folder}});
        }
        std::thread writer([this, &to_child] { write(to_child); });

        const auto read = [&from_child](char* data, int size) {
            try {
                return static_cast<int>(from_child.read(data, size));
            } catch (const std::exception&) {
                return -1;
            }
        };
        bool usable = true;
        try {
            while (const auto message = decode(read))
                if (!take(*message, sent)) {
                    usable = false;
                    break;
                }
        } catch (const std::exception& e) { // a field of another type than ours
            BOOST_LOG_TRIVIAL(error) << "Bambu helper: " << e.what();
        }
        end_session();
        kill(); // it closed its side, so all it could still do is hang
        writer.join();
        Lock            lock(m_child_mutex);
        std::error_code ec;
        m_child->wait(ec);
        m_child.reset();
        return usable;
    }

    bool take(const json& message, const std::vector<std::pair<std::string, json>>& sent)
    {
        if (message.contains("ready")) {
            if (!message["ready"].get<bool>()) {
                BOOST_LOG_TRIVIAL(error) << "Bambu helper: " << message.value("why", "not usable");
                return false;
            }
            const std::string code   = country();
            const bool        online = !m_options.online || m_options.online();
            Lock              lock(m_mutex);
            m_ready = true;
            for (const auto& call : m_setup) // changed since the helper was sent them
                if (std::find(sent.begin(), sent.end(), call) == sent.end())
                    post(call.first, call.second);
            m_connect_late = m_connect && !online;
            if (m_connect && online)
                post("connect_server", json::array({code}));
            BOOST_LOG_TRIVIAL(info) << "Bambu helper ready";
            return true;
        }
        if (message.contains("id")) {
            Lock       lock(m_mutex);
            const auto it = m_pending.find(message["id"].get<std::uint64_t>());
            m_unanswered  = 0;
            if (it != m_pending.end())
                it->second = message.at("r");
            m_wake.notify_all();
            return true;
        }
        const std::string name = message.at("ev").get<std::string>();
        json              args = message.at("args");
        if (name == "callback") {
            const auto token = args.at(0).get<std::uint64_t>();
            args.erase(0);
            answer_callback(token, std::move(args));
            return true;
        }
        Lock lock(m_mutex);
        if (name == "job") {
            if (const auto it = m_jobs.find(args.at(0).get<std::uint64_t>()); it != m_jobs.end())
                it->second.push_back(std::move(args));
            m_wake.notify_all();
            return true;
        }
        event(name, std::move(args));
        return true;
    }

    void end_session()
    {
        Lock lock(m_mutex);
        if (std::exchange(m_ready, false))
            event("server_connected", json::array({-1, 0}));
        m_session_over = true;
        m_pending.clear();
        for (auto& [token, done] : m_callbacks)
            m_events.push_back([done = std::move(done)] { done(json::array()); });
        m_callbacks.clear();
        m_wake.notify_all();
    }

    // On its own thread, so a full pipe never holds up the UI. Ends a helper that does not get ready.
    void write(bp::pipe& pipe)
    {
        const auto deadline = std::chrono::steady_clock::now() + m_options.slow_limit;
        Lock       lock(m_mutex);
        for (;;) {
            const auto due = [this] { return m_stop || m_session_over || !m_out.empty(); };
            if (!m_wake.wait_until(lock, deadline, [this, &due] { return m_ready || due(); })) {
                BOOST_LOG_TRIVIAL(error) << "Bambu helper does not start, ended";
                break;
            }
            m_wake.wait(lock, [this, &due] { return !m_ready || due(); });
            if (!due())
                continue;
            if (m_stop || m_session_over)
                break;
            const std::string message = std::move(m_out.front());
            m_out.pop_front();
            lock.unlock();
            bool ok = true;
            try {
                for (std::size_t done = 0; ok && done < message.size();) {
                    const int size = static_cast<int>(std::min<std::size_t>(message.size() - done, 1 << 16));
                    const int put  = static_cast<int>(pipe.write(message.data() + done, size));
                    ok             = put > 0;
                    done += ok ? static_cast<std::size_t>(put) : 0;
                }
            } catch (const std::exception&) {
                ok = false;
            }
            lock.lock();
            if (!ok)
                break;
        }
        const bool late = !m_stop && !m_session_over && !m_ready;
        lock.unlock();
        pipe.close(); // the helper ends on this
        if (late)
            kill();
    }

    const LynxBambuHelper::Options                        m_options;
    std::mutex                                            m_mutex;
    std::condition_variable                               m_wake; // every change below
    std::vector<std::pair<std::string, json>>             m_setup;
    std::map<std::string, std::function<void(const json&)>> m_handlers;
    std::map<std::uint64_t, std::optional<json>>          m_pending;
    std::map<std::uint64_t, std::function<void(const json&)>> m_callbacks;
    std::map<std::uint64_t, std::deque<json>>             m_jobs; // what the prints being sent report
    int                                                   m_uncancelled{0}; // of m_jobs
    std::deque<std::string>                               m_out;
    std::deque<std::function<void()>>                     m_events;
    GetCountryCodeFn                                      m_country;
    std::uint64_t                                         m_last_id{0};
    int                                                   m_unanswered{0}; // calls in a row
    bool                                                  m_ready{false};
    bool                                                  m_connect{false};
    bool                                                  m_connect_late{false}; // wanted, but this helper came up offline
    bool                                                  m_session_over{false};
    bool                                                  m_stop{false};
    bool                                                  m_over{false};
    bool                                                  m_events_over{false};
    std::mutex                                            m_child_mutex;
    std::unique_ptr<bp::child>                            m_child;
    std::thread                                           m_thread;
    std::thread                                           m_events_thread; // last: it runs from the constructor on
};

Client& client(void* agent) { return *static_cast<Client*>(agent); }

int rc_of(const json& answer) { return answer.value("rc", BAMBU_NETWORK_ERR_SEND_MSG_FAILED); }

template<class T> void put(T* out, const json& answer, const char* key)
{
    if (out && answer.contains(key))
        *out = answer.at(key).get<T>();
}

// ---------------------------------------------------------------------------------------------- the helper's side

int read_fd(int fd, char* data, int size)
{
#ifdef _WIN32
    return _read(fd, data, static_cast<unsigned>(size));
#else
    ssize_t got;
    do
        got = ::read(fd, data, static_cast<std::size_t>(size));
    while (got < 0 && errno == EINTR);
    return static_cast<int>(got);
#endif
}

void write_fd(int fd, const std::string& data)
{
    for (std::size_t done = 0; done < data.size();) {
#ifdef _WIN32
        const int put = _write(fd, data.data() + done, static_cast<unsigned>(std::min<std::size_t>(data.size() - done, 1 << 16)));
#else
        const ssize_t put = ::write(fd, data.data() + done, data.size() - done);
        if (put < 0 && errno == EINTR)
            continue;
#endif
        if (put <= 0)
            return; // the app is gone, the reader ends the process
        done += static_cast<std::size_t>(put);
    }
}

class Server
{
public:
    Server(int in, int out) : m_in(in), m_out(out) {}

    int run()
    {
        const auto read  = [this](char* data, int size) { return read_fd(m_in, data, size); };
        const auto hello = decode(read);
        if (!hello)
            return 1;
        // From here on the pipe's end ends the process, whatever the plug-in is stuck in. Nothing but that end
        // comes before the app was told "ready".
        std::thread([this, read] {
            try {
                while (const auto message = decode(read))
                    // One thread each: a slow request must not hold up the others.
                {
                    if (job_message(*message))
                        continue;
                    {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        ++m_running;
                    }
                    std::thread([this, message = *message] {
                        answer(message);
                        std::lock_guard<std::mutex> lock(m_mutex);
                        --m_running;
                        m_wake.notify_all();
                    }).detach();
                }
            } catch (const std::exception& e) {
                BOOST_LOG_TRIVIAL(error) << "Bambu helper: " << e.what();
            }
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_end = true;
                m_wake.notify_all();
            }
            std::this_thread::sleep_for(std::chrono::seconds(2)); // for the main thread to stop the plug-in
            std::_Exit(0);
        }).detach();

        if (const std::string why = set_up(*hello); !why.empty()) {
            send({{"ready", false}, {"why", why}});
            return 1;
        }
        send({{"ready", true}});

        // What the plug-in wants on the main thread.
        Lock lock(m_mutex);
        for (;;) {
            m_wake.wait(lock, [this] { return m_end || !m_queue.empty(); });
            if (m_end)
                break;
            const auto next = std::move(m_queue.front());
            m_queue.pop_front();
            lock.unlock();
            next();
            lock.lock();
        }
        // Taking the agent from under a call would crash; the process ends without it too.
        const bool idle = m_wake.wait_for(lock, std::chrono::seconds(1), [this] { return m_running == 0; });
        lock.unlock();
        if (idle)
            m_plugin->destroy_agent();
        return 0;
    }

private:
    void send(const json& message)
    {
        const std::string           data = encode(message);
        std::lock_guard<std::mutex> lock(m_out_mutex);
        write_fd(m_out, data);
    }
    void event(const char* name, json args) { send({{"ev", name}, {"args", std::move(args)}}); }

    // Returns what is wrong, nothing when all is well.
    std::string set_up(const json& hello)
    {
        const auto version = hello.at("version").get<std::string>();
        m_plugin           = LynxBambuAccounts::load_instance(hello.at("library").get<std::string>(), version);
        if (!m_plugin)
            return "the plug-in does not load";
        if (m_plugin->get_version() != version)
            return "plug-in version " + m_plugin->get_version() + " differs from the main account's " + version;
        if (m_plugin->network_abi() == NetworkAbi::Unsupported)
            return "plug-in version " + version + " is not supported";
        m_agent = m_plugin->create_agent(hello.at("folder").get<std::string>());
        if (!m_agent)
            return "no plug-in agent";

        BBLNetworkPlugin& p = *m_plugin;
        if (const auto fn = p.get_set_server_callback())
            fn(m_agent, [this](std::string url, int status) { event("server_error", json::array({url, status})); });
        if (const auto fn = p.get_set_on_server_connected_fn())
            fn(m_agent, [this](int code, int reason) { event("server_connected", json::array({code, reason})); });
        if (const auto fn = p.get_set_on_printer_connected_fn())
            fn(m_agent, [this](std::string topic) { event("printer_connected", json::array({topic})); });
        if (const auto fn = p.get_set_on_subscribe_failure_fn())
            fn(m_agent, [this](std::string topic) { event("subscribe_failure", json::array({topic})); });
        if (const auto fn = p.get_set_on_http_error_fn())
            fn(m_agent, [this](unsigned code, std::string body) { event("http_error", json::array({code, body})); });
        if (const auto fn = p.get_set_on_message_fn())
            fn(m_agent, [this](std::string dev_id, std::string msg) { event("message", json::array({dev_id, msg})); });
        if (const auto fn = p.get_set_get_country_code_fn())
            fn(m_agent, [this] {
                std::lock_guard<std::mutex> lock(m_mutex);
                return m_country;
            });
        if (const auto fn = p.get_set_queue_on_main_fn())
            fn(m_agent, [this](std::function<void()> work) {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_queue.push_back(std::move(work));
                m_wake.notify_all();
            });
        for (const auto& call : hello.at("setup"))
            handle(call.at(0).get<std::string>(), call.at(1));
        return {};
    }

    void answer(const json& message)
    {
        json reply = json::object();
        try {
            reply = handle(message.at("fn").get<std::string>(), message.at("args"));
        } catch (const std::exception& e) {
            BOOST_LOG_TRIVIAL(error) << "Bambu helper: " << e.what();
            reply = {{"rc", BAMBU_NETWORK_ERR_SEND_MSG_FAILED}};
            const std::string fn = message.value("fn", "");
            if (fn == "get_camera_url" || fn == "get_hms_snapshot")
                event("callback", json::array({message.at("args").back()}));
        }
        if (const auto id = message.value("id", std::uint64_t(0)))
            send({{"id", id}, {"r", std::move(reply)}});
    }

    void set_country(const json& code)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_country = code.get<std::string>();
    }

    struct Job
    {
        std::atomic<bool>   cancelled{false};
        std::optional<bool> go_on; // the app's answer to a wait
    };

    // On the reading thread, so a cancel is neither lost before its print starts nor overtaken by what follows it.
    // True when nothing is left to do for the message.
    bool job_message(const json& message)
    {
        const std::string name = message.at("fn").get<std::string>();
        const json&       a    = message.at("args");
        std::lock_guard<std::mutex> lock(m_mutex);
        if (name == "start_print" || name == "start_sdcard_print")
            m_jobs[a.at(1).get<std::uint64_t>()] = std::make_shared<Job>();
        if (name != "job_cancel" && name != "job_waited")
            return false;
        if (const auto it = m_jobs.find(a.at(0).get<std::uint64_t>()); it != m_jobs.end()) {
            if (name == "job_cancel")
                it->second->cancelled = true;
            else
                it->second->go_on = a.at(1).get<bool>();
        }
        m_wake.notify_all();
        return true;
    }

    json print(const std::string& name, const PrintParams& params, const json& id)
    {
        std::shared_ptr<Job> job;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            job = m_jobs.at(id.get<std::uint64_t>());
        }
        const OnUpdateStatusFn update = [this, id](int stage, int code, std::string info) {
            event("job", json::array({id, "update", stage, code, info}));
        };
        const WasCancelledFn cancel = [job] { return job->cancelled.load(); };
        const OnWaitFn       wait   = [this, id, job](int state, std::string info) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                job->go_on.reset();
            }
            event("job", json::array({id, "wait", state, info}));
            Lock lock(m_mutex);
            m_wake.wait(lock, [&job] { return job->go_on.has_value(); });
            return *job->go_on;
        };
        BBLPrinterAgent agent(m_plugin.get()); // knows how each plug-in version takes the parameters
        const int       rc = name == "start_print" ? agent.start_print(params, update, cancel, wait) :
                                                     agent.start_sdcard_print(params, update, cancel);
        std::lock_guard<std::mutex> lock(m_mutex);
        m_jobs.erase(id.get<std::uint64_t>());
        return {{"rc", rc}};
    }

    // A request that failed never calls back, so the app is told here.
    json called_back(const json& token, json result)
    {
        if (result.at("rc") != 0)
            event("callback", json::array({token}));
        return result;
    }

    json handle(const std::string& name, const json& a)
    {
        BBLNetworkPlugin& p    = *m_plugin;
        const auto        text = [&a](std::size_t i) { return a.at(i).get<std::string>(); };
        const auto        ids  = [&a] { return a.at(0).get<std::vector<std::string>>(); };
        // fn is null when this plug-in version does not have the function.
        const auto call = [this](auto fn, auto&&... args) { return json{{"rc", fn ? fn(m_agent, std::forward<decltype(args)>(args)...) : -1}}; };

        if (name == "country") {
            set_country(a.at(0));
            return {{"rc", 0}};
        }
        if (name == "set_config_dir")
            return call(p.get_set_config_dir(), text(0));
        if (name == "init_log")
            return call(p.get_init_log());
        if (name == "set_cert_file")
            return call(p.get_set_cert_file(), text(0), text(1));
        if (name == "set_country_code")
            return call(p.get_set_country_code(), text(0));
        if (name == "set_extra_http_header")
            return call(p.get_set_extra_http_header(), a.at(0).get<std::map<std::string, std::string>>());
        if (name == "track_enable")
            return call(p.get_track_enable(), a.at(0).get<bool>());
        if (name == "track_remove_files")
            return call(p.get_track_remove_files());
        if (name == "start")
            return call(p.get_start());
        if (name == "connect_server") {
            set_country(a.at(0));
            return call(p.get_connect_server());
        }
        if (name == "refresh_connection") {
            set_country(a.at(0));
            return call(p.get_refresh_connection());
        }
        if (name == "start_subscribe")
            return call(p.get_start_subscribe(), text(0));
        if (name == "stop_subscribe")
            return call(p.get_stop_subscribe(), text(0));
        if (name == "add_subscribe")
            return call(p.get_add_subscribe(), ids());
        if (name == "del_subscribe")
            return call(p.get_del_subscribe(), ids());
        if (name == "set_user_selected_machine")
            return call(p.get_set_user_selected_machine(), text(0));
        if (name == "enable_multi_machine") {
            if (const auto fn = p.get_enable_multi_machine())
                fn(m_agent, a.at(0).get<bool>());
            return {{"rc", 0}};
        }
        if (name == "install_device_cert") {
            if (const auto fn = p.get_install_device_cert())
                fn(m_agent, text(0), a.at(1).get<bool>());
            return {{"rc", 0}};
        }
        if (name == "send_message") {
            const auto fn = p.get_send_message();
            if (p.network_abi() == NetworkAbi::Legacy)
                return call(reinterpret_cast<func_send_message_legacy>(reinterpret_cast<void (*)()>(fn)), text(0), text(1), a.at(2).get<int>());
            return call(fn, text(0), text(1), a.at(2).get<int>(), a.at(3).get<int>());
        }
        if (name == "start_print" || name == "start_sdcard_print")
            return print(name, print_params(a.at(0)), a.at(1));
        if (name == "modify_printer_name")
            return call(p.get_modify_printer_name(), text(0), text(1));

        std::string  body, task;
        unsigned int http   = 0;
        json         answer;
        if (name == "get_user_print_info")
            answer = call(p.get_get_user_print_info(), &http, &body);
        else if (name == "get_printer_firmware")
            answer = call(p.get_get_printer_firmware(), text(0), &http, &body);
        else if (name == "get_subtask_info")
            answer = call(p.get_get_subtask_info(), text(0), &task, &http, &body);
        else if (name == "get_camera_url")
            return called_back(a.at(1), call(p.get_get_camera_url(), text(0), [this, token = a.at(1)](std::string url) {
                event("callback", json::array({token, url}));
            }));
        else if (name == "get_hms_snapshot") {
            std::string dev_id = text(0), file = text(1);
            const auto  fn     = p.get_get_hms_snapshot();
            return called_back(a.at(2), {{"rc", fn ? fn(m_agent, dev_id, file, [this, token = a.at(2)](std::string data, int status) {
                                              event("callback", json::array({token, data, status}));
                                          }) : -1}});
        } else {
            BOOST_LOG_TRIVIAL(error) << "Bambu helper: unknown call " << name;
            return {{"rc", -1}};
        }
        answer["http"] = http;
        answer["body"] = std::move(body);
        answer["task"] = std::move(task);
        return answer;
    }

    const int                         m_in;
    const int                         m_out;
    std::mutex                        m_out_mutex;
    std::mutex                        m_mutex; // the members below; never held across a call into the plug-in
    std::condition_variable           m_wake;
    std::deque<std::function<void()>> m_queue;
    std::string                       m_country;
    bool                              m_end{false};
    int                               m_running{0}; // calls being answered
    std::map<std::uint64_t, std::shared_ptr<Job>> m_jobs;
    void*                             m_agent{nullptr};
    LynxBambuAccounts::PluginPtr      m_plugin;
};

} // namespace

void LynxBambuHelper::attach(BBLNetworkPlugin& p, Options options)
{
    p.m_agent       = new Client(std::move(options));
    p.m_network_abi = NetworkAbi::Current; // of the functions here; the helper knows the library's
    p.m_destroy_agent = [](void* agent) { delete &client(agent); return 0; };

    p.m_set_config_dir        = [](void* a, std::string dir) { return client(a).set_up("set_config_dir", json::array({dir})); };
    p.m_init_log              = [](void* a) { return client(a).set_up("init_log", json::array()); };
    p.m_set_cert_file         = [](void* a, std::string dir, std::string file) { return client(a).set_up("set_cert_file", json::array({dir, file})); };
    p.m_set_country_code      = [](void* a, std::string code) { return client(a).set_up("set_country_code", json::array({code})); };
    p.m_set_extra_http_header = [](void* a, std::map<std::string, std::string> headers) {
        json args = json::array();
        args.push_back(headers);
        return client(a).set_up("set_extra_http_header", std::move(args));
    };
    p.m_track_enable       = [](void* a, bool enable) { return client(a).set_up("track_enable", json::array({enable})); };
    p.m_track_remove_files = [](void* a) { return client(a).set_up("track_remove_files", json::array()); };
    p.m_start              = [](void* a) { return client(a).start(); };
    p.m_connect_server     = [](void* a) { return client(a).connect_server(); };
    p.m_refresh_connection = [](void* a) { return client(a).refresh_connection(); };

    p.m_start_subscribe = [](void* a, std::string module) { return rc_of(client(a).call("start_subscribe", json::array({module}))); };
    p.m_stop_subscribe  = [](void* a, std::string module) { return rc_of(client(a).call("stop_subscribe", json::array({module}))); };
    p.m_add_subscribe   = [](void* a, std::vector<std::string> ids) {
        json args = json::array();
        args.push_back(ids);
        return rc_of(client(a).call("add_subscribe", std::move(args)));
    };
    p.m_del_subscribe = [](void* a, std::vector<std::string> ids) {
        json args = json::array();
        args.push_back(ids);
        return rc_of(client(a).call("del_subscribe", std::move(args)));
    };
    p.m_enable_multi_machine      = [](void* a, bool enable) { client(a).call("enable_multi_machine", json::array({enable})); };
    p.m_set_user_selected_machine = [](void* a, std::string id) { return rc_of(client(a).call("set_user_selected_machine", json::array({id}))); };
    p.m_send_message = [](void* a, std::string id, std::string text, int qos, int flag) {
        return rc_of(client(a).call("send_message", json::array({id, text, qos, flag})));
    };
    p.m_install_device_cert = [](void* a, std::string id, bool lan_only) { client(a).send("install_device_cert", json::array({id, lan_only})); };

    p.m_start_print = [](void* a, PrintParams params, OnUpdateStatusFn update, WasCancelledFn cancel, OnWaitFn wait) {
        return client(a).print("start_print", params, update, cancel, wait);
    };
    p.m_start_sdcard_print = [](void* a, PrintParams params, OnUpdateStatusFn update, WasCancelledFn cancel) {
        return client(a).print("start_sdcard_print", params, update, cancel, nullptr);
    };

    p.m_modify_printer_name = [](void* a, std::string id, std::string name) {
        return rc_of(client(a).call_medium("modify_printer_name", json::array({id, name})));
    };
    p.m_get_user_print_info = [](void* a, unsigned int* http, std::string* body) {
        const json answer = client(a).call_slow("get_user_print_info", json::array());
        put(http, answer, "http");
        put(body, answer, "body");
        return rc_of(answer);
    };
    p.m_get_printer_firmware = [](void* a, std::string id, unsigned* http, std::string* body) {
        const json answer = client(a).call_slow("get_printer_firmware", json::array({id}));
        put(http, answer, "http");
        put(body, answer, "body");
        return rc_of(answer);
    };
    p.m_get_subtask_info = [](void* a, std::string id, std::string* task, unsigned int* http, std::string* body) {
        const json answer = client(a).call_slow("get_subtask_info", json::array({id}));
        put(task, answer, "task");
        put(http, answer, "http");
        put(body, answer, "body");
        return rc_of(answer);
    };
    p.m_get_camera_url = [](void* a, std::string id, std::function<void(std::string)> fn) {
        return client(a).call_back("get_camera_url", json::array({id}), [fn](const json& r) {
            if (fn)
                fn(r.empty() ? std::string() : r.at(0).get<std::string>());
        });
    };
    p.m_get_hms_snapshot = [](void* a, std::string& id, std::string& file, std::function<void(std::string, int)> fn) {
        return client(a).call_back("get_hms_snapshot", json::array({id, file}), [fn](const json& r) {
            if (fn)
                r.empty() ? fn({}, -1) : fn(r.at(0).get<std::string>(), r.at(1).get<int>());
        });
    };

    p.m_set_get_country_code_fn = [](void* a, GetCountryCodeFn fn) { client(a).set_country_fn(std::move(fn)); return 0; };
    p.m_set_queue_on_main_fn    = [](void*, QueueOnMainFn) { return 0; }; // the helper has a main thread of its own
    p.m_set_server_callback     = [](void* a, OnServerErrFn fn) {
        client(a).on("server_error", !fn ? nullptr : std::function<void(const json&)>([fn](const json& r) { fn(r.at(0).get<std::string>(), r.at(1).get<int>()); }));
        return 0;
    };
    p.m_set_on_server_connected_fn = [](void* a, OnServerConnectedFn fn) {
        client(a).on("server_connected", !fn ? nullptr : std::function<void(const json&)>([fn](const json& r) { fn(r.at(0).get<int>(), r.at(1).get<int>()); }));
        return 0;
    };
    p.m_set_on_http_error_fn = [](void* a, OnHttpErrorFn fn) {
        client(a).on("http_error", !fn ? nullptr : std::function<void(const json&)>([fn](const json& r) { fn(r.at(0).get<unsigned>(), r.at(1).get<std::string>()); }));
        return 0;
    };
    p.m_set_on_printer_connected_fn = [](void* a, OnPrinterConnectedFn fn) {
        client(a).on("printer_connected", !fn ? nullptr : std::function<void(const json&)>([fn](const json& r) { fn(r.at(0).get<std::string>()); }));
        return 0;
    };
    p.m_set_on_subscribe_failure_fn = [](void* a, GetSubscribeFailureFn fn) {
        client(a).on("subscribe_failure", !fn ? nullptr : std::function<void(const json&)>([fn](const json& r) { fn(r.at(0).get<std::string>()); }));
        return 0;
    };
    p.m_set_on_message_fn = [](void* a, OnMessageFn fn) {
        client(a).on("message", !fn ? nullptr : std::function<void(const json&)>([fn](const json& r) { fn(r.at(0).get<std::string>(), r.at(1).get<std::string>()); }));
        return 0;
    };
}

int LynxBambuHelper::run_process()
{
    // The plug-in prints to stdout, so the pipe moves out of its way first.
#ifdef _WIN32
    const int in = _dup(0), out = _dup(1), null = _open("NUL", _O_RDWR);
    if (in < 0 || out < 0 || null < 0)
        return 1;
    _dup2(null, 0);
    _dup2(null, 1);
    SetStdHandle(STD_INPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(0))); // _dup2 does it for console programs only
    SetStdHandle(STD_OUTPUT_HANDLE, reinterpret_cast<HANDLE>(_get_osfhandle(1)));
    _setmode(in, _O_BINARY);
    _setmode(out, _O_BINARY);
#else
#ifdef __linux__ // macOS ends a program that closes some of the system's own
    for (int fd = 3; fd < 1024; ++fd)
        ::close(fd); // what the app had open, such as a listening socket
#endif
    const int in = ::dup(0), out = ::dup(1), null = ::open("/dev/null", O_RDWR);
    if (in < 0 || out < 0 || null < 0)
        return 1;
    ::dup2(null, 0);
    ::dup2(null, 1);
#endif
    Http::tls_global_init(); // the plug-in needs the certificate bundle it finds
    auto* server = new Server(in, out); // left to the process's end: the plug-in's threads may still call it
    int   code   = 1;
    try {
        code = server->run();
    } catch (const std::exception& e) {
        BOOST_LOG_TRIVIAL(error) << "Bambu helper: " << e.what();
    }
    std::_Exit(code);
}

} // namespace Slic3r
