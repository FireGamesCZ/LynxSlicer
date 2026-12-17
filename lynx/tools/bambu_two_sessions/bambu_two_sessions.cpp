// Standalone probe: can libbambu_networking run two independent agents in one process?
// Loads the plug-in through its public exports exactly like src/slic3r/Utils/BBLNetworkPlugin.cpp
// and mirrors the call order of GUI_App::on_init_network(). Not part of the app build.
//
//   bambu_two_sessions smoke [--plugin SO] [--scratch DIR]
//   bambu_two_sessions run --config-a DIR --config-b DIR --minutes N [--plugin SO] [--scratch DIR]
//
// Never prints payloads: only event names, lengths, the JSON "command" field and redacted ids.

#include <dlfcn.h>
#include <signal.h>
#include <unistd.h>
#include <sys/stat.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

// Callback types, copied from src/slic3r/Utils/bambu_networking.hpp (same libstdc++ ABI as Orca).
typedef std::function<void(std::string topic_str)>                           OnPrinterConnectedFn;
typedef std::function<void(int status, std::string dev_id, std::string msg)> OnLocalConnectedFn;
typedef std::function<void(int return_code, int reason_code)>                OnServerConnectedFn;
typedef std::function<void(std::string dev_id, std::string msg)>             OnMessageFn;
typedef std::function<void(unsigned http_code, std::string http_body)>       OnHttpErrorFn;
typedef std::function<std::string()>                                         GetCountryCodeFn;
typedef std::function<void(std::string topic)>                               GetSubscribeFailureFn;
typedef std::function<void(std::string dev_info_json_str)>                   OnMsgArrivedFn;
typedef std::function<void(std::function<void()>)>                           QueueOnMainFn;
typedef std::function<void(std::string url, int status)>                     OnServerErrFn;

// Function pointer types, copied from src/slic3r/Utils/BBLNetworkPlugin.hpp.
typedef bool (*func_check_debug_consistent)(bool is_debug);
typedef std::string (*func_get_version)(void);
typedef void* (*func_create_agent)(std::string log_dir);
typedef int (*func_destroy_agent)(void* agent);
typedef int (*func_init_log)(void* agent);
typedef int (*func_set_config_dir)(void* agent, std::string config_dir);
typedef int (*func_set_cert_file)(void* agent, std::string folder, std::string filename);
typedef int (*func_set_country_code)(void* agent, std::string country_code);
typedef int (*func_start)(void* agent);
typedef int (*func_set_on_ssdp_msg_fn)(void* agent, OnMsgArrivedFn fn);
typedef int (*func_set_on_printer_connected_fn)(void* agent, OnPrinterConnectedFn fn);
typedef int (*func_set_on_server_connected_fn)(void* agent, OnServerConnectedFn fn);
typedef int (*func_set_on_http_error_fn)(void* agent, OnHttpErrorFn fn);
typedef int (*func_set_get_country_code_fn)(void* agent, GetCountryCodeFn fn);
typedef int (*func_set_on_subscribe_failure_fn)(void* agent, GetSubscribeFailureFn fn);
typedef int (*func_set_on_message_fn)(void* agent, OnMessageFn fn);
typedef int (*func_set_on_local_connect_fn)(void* agent, OnLocalConnectedFn fn);
typedef int (*func_set_queue_on_main_fn)(void* agent, QueueOnMainFn fn);
typedef int (*func_set_server_callback)(void* agent, OnServerErrFn fn);
typedef int (*func_set_extra_http_header)(void* agent, std::map<std::string, std::string> extra_headers);
typedef int (*func_track_enable)(void* agent, bool enable);
typedef int (*func_connect_server)(void* agent);
typedef bool (*func_is_server_connected)(void* agent);
typedef int (*func_start_subscribe)(void* agent, std::string module);
typedef int (*func_stop_subscribe)(void* agent, std::string module);
typedef int (*func_add_subscribe)(void* agent, std::vector<std::string> dev_list);
typedef int (*func_del_subscribe)(void* agent, std::vector<std::string> dev_list);
typedef void (*func_enable_multi_machine)(void* agent, bool enable);
typedef bool (*func_start_discovery)(void* agent, bool start, bool sending);
typedef bool (*func_is_user_login)(void* agent);
typedef std::string (*func_get_user_id)(void* agent);
typedef std::string (*func_get_user_name)(void* agent);
typedef std::string (*func_get_user_selected_machine)(void* agent);
typedef int (*func_set_user_selected_machine)(void* agent, std::string dev_id);
typedef int (*func_get_user_print_info)(void* agent, unsigned int* http_code, std::string* http_body);

// ---------------------------------------------------------------------------------------------
static std::atomic<const char*> g_step{"init"};
static void step(const char* s)
{
    g_step = s;
    std::printf("== %s\n", s);
    std::fflush(stdout);
}

static void on_fatal(int sig)
{
    // async-signal-safe: write() only
    const char* s = g_step.load();
    char buf[256];
    int n = std::snprintf(buf, sizeof buf, "\n!! FATAL signal %d during step: %s\n", sig, s);
    if (n > 0) (void) !write(2, buf, (size_t) n);
    signal(sig, SIG_DFL);
    raise(sig);
}

static std::mutex g_out_mtx;
#define LOG(...) do { std::lock_guard<std::mutex> lk_(g_out_mtx); std::printf(__VA_ARGS__); std::printf("\n"); std::fflush(stdout); } while (0)

static std::string tail4(const std::string& s) { return s.size() <= 4 ? "****" : "..." + s.substr(s.size() - 4); }
static std::string head3(const std::string& s) { return s.empty() ? "(empty)" : s.substr(0, 3) + "..."; }
static std::string strip_tunnel(const std::string& id) { return id.rfind("tunnel/", 0) == 0 ? id.substr(7) : id; }

// Value of a top-level-ish string field such as "command":"push_status"; safe to print.
static std::string json_str_field(const std::string& j, const std::string& key, size_t from = 0, size_t* at = nullptr)
{
    const std::string k = "\"" + key + "\"";
    size_t p = j.find(k, from);
    if (p == std::string::npos) return {};
    p = j.find(':', p + k.size());
    if (p == std::string::npos) return {};
    p = j.find('"', p);
    if (p == std::string::npos) return {};
    size_t e = j.find('"', p + 1);
    if (e == std::string::npos) return {};
    if (at) *at = e;
    return j.substr(p + 1, e - p - 1);
}

// Main-thread queue standing in for wxApp::CallAfter (Orca's queue_on_main_fn).
static std::mutex                         g_q_mtx;
static std::deque<std::function<void()>> g_queue;
static void drain_queue()
{
    std::deque<std::function<void()>> q;
    { std::lock_guard<std::mutex> lk(g_q_mtx); q.swap(g_queue); }
    for (auto& f : q) if (f) f();
}
static void pump_for(int ms)
{
    auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
        drain_queue();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

// ---------------------------------------------------------------------------------------------
struct Api
{
    void* h = nullptr;
#define F(name) func_##name name = nullptr;
    F(check_debug_consistent) F(get_version) F(create_agent) F(destroy_agent) F(init_log) F(set_config_dir)
    F(set_cert_file) F(set_country_code) F(start) F(set_on_ssdp_msg_fn) F(set_on_printer_connected_fn)
    F(set_on_server_connected_fn) F(set_on_http_error_fn) F(set_get_country_code_fn) F(set_on_subscribe_failure_fn)
    F(set_on_local_connect_fn) F(set_queue_on_main_fn) F(set_server_callback) F(set_extra_http_header)
    F(track_enable) F(connect_server) F(is_server_connected) F(start_subscribe) F(stop_subscribe) F(add_subscribe)
    F(del_subscribe) F(enable_multi_machine) F(start_discovery) F(is_user_login) F(get_user_id) F(get_user_name)
    F(get_user_selected_machine) F(set_user_selected_machine) F(get_user_print_info)
#undef F
    func_set_on_message_fn set_on_message_fn = nullptr, set_on_user_message_fn = nullptr, set_on_local_message_fn = nullptr;

    bool load(const std::string& path)
    {
        h = dlopen(path.c_str(), RTLD_LAZY);   // same flags as BBLNetworkPlugin::initialize
        if (!h) { LOG("dlopen failed: %s", dlerror()); return false; }
        int missing = 0;
        auto sym = [&](const char* n) {
            void* p = dlsym(h, (std::string("bambu_network_") + n).c_str());
            if (!p) { LOG("  missing symbol bambu_network_%s", n); ++missing; }
            return p;
        };
#define R(name) name = reinterpret_cast<func_##name>(sym(#name));
        R(check_debug_consistent) R(get_version) R(create_agent) R(destroy_agent) R(init_log) R(set_config_dir)
        R(set_cert_file) R(set_country_code) R(start) R(set_on_ssdp_msg_fn) R(set_on_printer_connected_fn)
        R(set_on_server_connected_fn) R(set_on_http_error_fn) R(set_get_country_code_fn) R(set_on_subscribe_failure_fn)
        R(set_on_local_connect_fn) R(set_queue_on_main_fn) R(set_server_callback) R(set_extra_http_header)
        R(track_enable) R(connect_server) R(is_server_connected) R(start_subscribe) R(stop_subscribe) R(add_subscribe)
        R(del_subscribe) R(enable_multi_machine) R(start_discovery) R(is_user_login) R(get_user_id) R(get_user_name)
        R(get_user_selected_machine) R(set_user_selected_machine) R(get_user_print_info)
#undef R
        set_on_message_fn       = reinterpret_cast<func_set_on_message_fn>(sym("set_on_message_fn"));
        set_on_user_message_fn  = reinterpret_cast<func_set_on_message_fn>(sym("set_on_user_message_fn"));
        set_on_local_message_fn = reinterpret_cast<func_set_on_message_fn>(sym("set_on_local_message_fn"));
        LOG("symbols resolved, missing=%d", missing);
        return missing == 0;
    }
};

static std::mutex g_dev_mtx;   // one lock for both agents' device sets and counters (no lock-order issues)

struct Agent
{
    const char* tag;            // "A" / "B"
    struct Api* api = nullptr;  // the library instance this agent lives in
    std::string config_dir, log_dir, country = "US";
    void* a = nullptr;
    std::set<std::string> own_devs;                               // bound to this account
    std::map<std::string, int> msg_count, user_msg_count;         // per dev id
    std::atomic<int> wrong_agent{0}, server_connected_events{0};
    std::mutex& mtx = g_dev_mtx;
};

static void count_msg(Agent& g, Agent& other, const char* kind, std::map<std::string, int>& counter,
                      const std::string& dev_id_raw, const std::string& msg)
{
    const std::string dev = strip_tunnel(dev_id_raw);
    const std::string cmd = json_str_field(msg, "command");
    bool wrong = false;
    {
        std::lock_guard<std::mutex> lk(g.mtx);
        ++counter[dev];
        wrong = !g.own_devs.count(dev) && other.own_devs.count(dev);
    }
    if (wrong) {
        ++g.wrong_agent;
        LOG("[%s] !! WRONG AGENT: %s for dev %s (belongs to the other account) cmd=%s len=%zu", g.tag, kind, tail4(dev).c_str(), cmd.c_str(), msg.size());
    }
}

static void wire_callbacks(Api& api, Agent& g, Agent& other)
{
    Agent* p = &g; Agent* o = &other;
    // Same set and order as GUI_App::init_networking_callbacks().
    api.set_server_callback(g.a, [p](std::string url, int status) {
        LOG("[%s] server_callback status=%d url_len=%zu", p->tag, status, url.size()); });
    api.set_on_server_connected_fn(g.a, [p](int rc, int reason) {
        ++p->server_connected_events;
        LOG("[%s] on_server_connected rc=%d reason=%d", p->tag, rc, reason); });
    api.set_on_printer_connected_fn(g.a, [p](std::string topic) {
        // Orca answers this with pushall; we send no commands.
        LOG("[%s] on_printer_connected dev=%s", p->tag, tail4(strip_tunnel(topic)).c_str()); });
    api.set_get_country_code_fn(g.a, [p]() { return p->country; });
    api.set_on_subscribe_failure_fn(g.a, [p](std::string topic) {
        LOG("[%s] on_subscribe_failure dev=%s", p->tag, tail4(topic).c_str()); });
    api.set_on_local_connect_fn(g.a, [p](int st, std::string dev, std::string msg) {
        LOG("[%s] on_local_connect status=%d dev=%s msg_len=%zu", p->tag, st, tail4(dev).c_str(), msg.size()); });
    api.set_on_ssdp_msg_fn(g.a, [p](std::string m) {
        LOG("[%s] on_ssdp_msg len=%zu", p->tag, m.size()); });
    api.set_on_http_error_fn(g.a, [p](unsigned code, std::string body) {
        LOG("[%s] on_http_error code=%u body_len=%zu", p->tag, code, body.size()); });
    api.set_on_message_fn(g.a, [p, o](std::string dev, std::string msg) {
        count_msg(*p, *o, "on_message", p->msg_count, dev, msg); });
    api.set_on_user_message_fn(g.a, [p, o](std::string dev, std::string msg) {
        LOG("[%s] on_user_message dev=%s cmd=%s len=%zu", p->tag, tail4(strip_tunnel(dev)).c_str(), json_str_field(msg, "command").c_str(), msg.size());
        count_msg(*p, *o, "on_user_message", p->user_msg_count, dev, msg); });
    api.set_on_local_message_fn(g.a, [p](std::string dev, std::string msg) {
        LOG("[%s] on_local_message dev=%s len=%zu", p->tag, tail4(dev).c_str(), msg.size()); });
    api.set_queue_on_main_fn(g.a, [](std::function<void()> f) {
        std::lock_guard<std::mutex> lk(g_q_mtx); g_queue.push_back(std::move(f)); });
}

// GUI_App::on_init_network() order: create_agent, set_config_dir, init_log, set_cert_file,
// callbacks, set_country_code, track_enable(false), start (start() sets the extra HTTP header first).
static bool setup_agent(Api& api, Agent& g, Agent& other, const std::string& cert_dir)
{
    std::string s;
    s = std::string("[") + g.tag + "] create_agent"; step(s.c_str());
    g.a = api.create_agent(g.log_dir);
    LOG("[%s] agent=%p", g.tag, g.a);
    if (!g.a) return false;
    step(g.tag[0] == 'A' ? "[A] set_config_dir" : "[B] set_config_dir");
    LOG("[%s] set_config_dir -> %d", g.tag, api.set_config_dir(g.a, g.config_dir));
    step(g.tag[0] == 'A' ? "[A] init_log" : "[B] init_log");
    LOG("[%s] init_log -> %d", g.tag, api.init_log(g.a));
    step(g.tag[0] == 'A' ? "[A] set_cert_file" : "[B] set_cert_file");
    LOG("[%s] set_cert_file -> %d", g.tag, api.set_cert_file(g.a, cert_dir, "slicer_base64.cer"));
    step(g.tag[0] == 'A' ? "[A] set callbacks" : "[B] set callbacks");
    wire_callbacks(api, g, other);
    step(g.tag[0] == 'A' ? "[A] set_country_code" : "[B] set_country_code");
    LOG("[%s] set_country_code(%s) -> %d", g.tag, g.country.c_str(), api.set_country_code(g.a, g.country));
    step(g.tag[0] == 'A' ? "[A] track_enable(false)" : "[B] track_enable(false)");
    LOG("[%s] track_enable(false) -> %d", g.tag, api.track_enable(g.a, false));
    // BBLCloudServiceAgent::get_extra_header(); X-BBL-Device-ID (slicer_uuid) and OS version left out.
    std::map<std::string, std::string> hdr{{"X-BBL-Client-Type", "slicer"}, {"X-BBL-Client-Name", "BambuStudio"},
                                           {"X-BBL-Client-Version", "02.08.01.55"}, {"X-BBL-OS-Type", "linux"},
                                           {"X-BBL-Language", "en"}};
    step(g.tag[0] == 'A' ? "[A] set_extra_http_header" : "[B] set_extra_http_header");
    LOG("[%s] set_extra_http_header -> %d", g.tag, api.set_extra_http_header(g.a, hdr));
    step(g.tag[0] == 'A' ? "[A] start" : "[B] start");
    LOG("[%s] start -> %d", g.tag, api.start(g.a));
    return true;
}

static void report_login(Api& api, Agent& g)
{
    bool in = api.is_user_login(g.a);
    LOG("[%s] is_user_login=%d is_server_connected=%d", g.tag, (int) in, (int) api.is_server_connected(g.a));
    if (in)
        LOG("[%s] user_id=%s user_name=%s", g.tag, head3(api.get_user_id(g.a)).c_str(), head3(api.get_user_name(g.a)).c_str());
}

static void teardown(Api& api, Agent& g)
{
    if (!g.a) return;
    step(g.tag[0] == 'A' ? "[A] start_discovery(false,false)" : "[B] start_discovery(false,false)");
    api.start_discovery(g.a, false, false);   // as BBLNetworkPlugin::destroy_agent
    step(g.tag[0] == 'A' ? "[A] destroy_agent" : "[B] destroy_agent");
    LOG("[%s] destroy_agent -> %d", g.tag, api.destroy_agent(g.a));
    g.a = nullptr;
}

static std::vector<std::pair<std::string, std::string>> parse_devices(const std::string& body)
{
    // shortcut: naive scan of "dev_id"/"dev_name" pairs instead of a JSON parser; fine for the bind list shape DevManager parses.
    std::vector<std::pair<std::string, std::string>> out;
    size_t pos = 0, at = 0;
    for (;;) {
        std::string id = json_str_field(body, "dev_id", pos, &at);
        if (id.empty()) break;
        size_t next = body.find("\"dev_id\"", at);
        size_t nat = 0;
        std::string name = json_str_field(body, "dev_name", at, &nat);
        if (next != std::string::npos && nat > next) name.clear();
        out.emplace_back(id, name);
        pos = at;
    }
    return out;
}

static void mkdirs(const std::string& d) { std::string cmd = "mkdir -p '" + d + "'"; if (system(cmd.c_str()) != 0) LOG("mkdir failed: %s", d.c_str()); }

int main(int argc, char** argv)
{
    signal(SIGSEGV, on_fatal); signal(SIGABRT, on_fatal); signal(SIGBUS, on_fatal); signal(SIGILL, on_fatal); signal(SIGFPE, on_fatal);
    setvbuf(stdout, nullptr, _IOLBF, 0);

    if (argc < 2) { std::fprintf(stderr, "usage: %s smoke|run [options]\n", argv[0]); return 2; }
    const std::string mode = argv[1];
    std::string scratch = "/tmp/claude-1000/-home-jkosinka-Documents-Code-LynxSlicer/e653222d-6369-4bc8-9e13-25c516aac38a/scratchpad/bambu2";
    std::string plugin, plugin_b, cfg_a, cfg_b, country = "US";
    std::string cert_dir = "/home/jkosinka/Documents/Code/LynxSlicer/resources/cert";
    int minutes = 5;
    for (int i = 2; i + 1 < argc; i += 2) {
        std::string k = argv[i], v = argv[i + 1];
        if (k == "--plugin") plugin = v;
        else if (k == "--plugin-b") plugin_b = v;
        else if (k == "--scratch") scratch = v;
        else if (k == "--config-a") cfg_a = v;
        else if (k == "--config-b") cfg_b = v;
        else if (k == "--minutes") minutes = std::atoi(v.c_str());
        else if (k == "--country") country = v;
        else if (k == "--cert-dir") cert_dir = v;
        else { std::fprintf(stderr, "unknown option %s\n", k.c_str()); return 2; }
    }
    if (plugin.empty()) plugin = scratch + "/plugin/libbambu_networking_02.08.04.so";
    if (mode != "smoke" && mode != "run") { std::fprintf(stderr, "unknown mode\n"); return 2; }
    if (mode == "run" && (cfg_a.empty() || cfg_b.empty() || cfg_a == cfg_b)) {
        std::fprintf(stderr, "run needs two different --config-a and --config-b\n"); return 2;
    }

    // --plugin-b: a second file copy of the library at another path, so dlopen maps a separate
    // instance (own globals) for agent B. Without it both agents come from one library instance.
    Api apiA, apiB_storage;
    Api* apiB = &apiA;
    step("dlopen + dlsym (A)");
    if (!apiA.load(plugin)) return 1;
    if (!plugin_b.empty()) {
        step("dlopen + dlsym (B, second copy)");
        if (!apiB_storage.load(plugin_b)) return 1;
        apiB = &apiB_storage;
        LOG("library handles: A=%p B=%p distinct=%d", apiA.h, apiB->h, (int) (apiA.h != apiB->h));
    }
    for (Api* api : {&apiA, apiB}) {
        step("check_debug_consistent(false)");
        LOG("check_debug_consistent(false) -> %d", (int) api->check_debug_consistent(false));
        step("get_version");
        LOG("get_version -> %s", api->get_version().c_str());
        if (apiB == &apiA) break;
    }

    Agent A, B;
    A.tag = "A"; B.tag = "B";
    A.api = &apiA; B.api = apiB;
    A.country = B.country = country;
    A.log_dir = scratch + "/agentA"; B.log_dir = scratch + "/agentB";
    if (mode == "smoke") { A.config_dir = A.log_dir; B.config_dir = B.log_dir; }
    else { A.config_dir = cfg_a; B.config_dir = cfg_b; A.log_dir += "-run"; B.log_dir += "-run"; }
    mkdirs(A.log_dir); mkdirs(B.log_dir);

    if (!setup_agent(*A.api, A, B, cert_dir)) return 1;
    if (!setup_agent(*B.api, B, A, cert_dir)) return 1;
    const bool distinct = A.a != B.a;
    LOG("two agents alive: A=%p B=%p distinct=%d", A.a, B.a, (int) distinct);
    if (!distinct) {
        LOG("RESULT: create_agent returned the SAME agent twice: one agent per library instance. "
            "B's set_config_dir/callbacks replaced A's on that agent.");
        B.a = nullptr;   // destroy it once, via A
        if (mode == "run") { LOG("run aborted: two accounts would share one agent (use --plugin-b)"); teardown(*A.api, A); return 3; }
    }

    if (mode == "smoke") {
        step("pump 5 s (no discovery, no login)");
        pump_for(5000);
        step("is_user_login");
        report_login(*A.api, A);
        if (B.a) report_login(*B.api, B);
    } else {
        step("connect_server A"); LOG("[A] connect_server -> %d", A.api->connect_server(A.a));
        step("connect_server B"); LOG("[B] connect_server -> %d", B.api->connect_server(B.a));
        step("wait for server connection (max 30 s)");
        for (int i = 0; i < 60 && !(A.api->is_server_connected(A.a) && B.api->is_server_connected(B.a)); ++i) pump_for(500);
        report_login(*A.api, A);
        if (B.a) report_login(*B.api, B);

        for (Agent* g : {&A, &B}) {
            Api& api = *g->api;
            if (!api.is_user_login(g->a)) { LOG("[%s] not logged in, skipping subscribe", g->tag); continue; }
            step(g->tag[0] == 'A' ? "[A] get_user_print_info" : "[B] get_user_print_info");
            unsigned code = 0; std::string body;
            int rc = api.get_user_print_info(g->a, &code, &body);
            auto devs = parse_devices(body);
            LOG("[%s] get_user_print_info rc=%d http=%u bound machines=%zu", g->tag, rc, code, devs.size());
            std::vector<std::string> ids;
            for (auto& d : devs) { LOG("[%s]   dev=%s name=%s", g->tag, tail4(d.first).c_str(), d.second.c_str()); ids.push_back(d.first); }
            { std::lock_guard<std::mutex> lk(g->mtx); g->own_devs.insert(ids.begin(), ids.end()); }
            // GUI_App idle handler + DeviceManager: start_subscribe("app"), then select / subscribe the machines.
            step(g->tag[0] == 'A' ? "[A] subscribe" : "[B] subscribe");
            LOG("[%s] start_subscribe(app) -> %d", g->tag, api.start_subscribe(g->a, "app"));
            api.enable_multi_machine(g->a, true);
            if (!ids.empty()) {
                LOG("[%s] set_user_selected_machine -> %d", g->tag, api.set_user_selected_machine(g->a, ids.front()));
                LOG("[%s] add_subscribe(%zu) -> %d", g->tag, ids.size(), api.add_subscribe(g->a, ids));
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_dev_mtx);
            for (auto& d : A.own_devs) if (B.own_devs.count(d)) LOG("note: dev %s is bound to BOTH accounts, wrong-agent check is blind for it", tail4(d).c_str());
        }

        step("listen");
        for (int m = 1; m <= minutes; ++m) {
            pump_for(60000);
            for (Agent* g : {&A, &B}) {
            Api& api = *g->api;
                std::lock_guard<std::mutex> lk(g->mtx);
                std::string line;
                for (auto& kv : g->msg_count) line += " " + tail4(kv.first) + ":" + std::to_string(kv.second);
                std::string uline;
                for (auto& kv : g->user_msg_count) uline += " " + tail4(kv.first) + ":" + std::to_string(kv.second);
                LOG("[%s] minute %d  on_message{%s } on_user_message{%s } wrong_agent=%d login=%d", g->tag, m,
                    line.c_str(), uline.c_str(), g->wrong_agent.load(), (int) api.is_user_login(g->a));
            }
        }
        for (Agent* g : {&A, &B}) {
            Api& api = *g->api;
            if (!api.is_user_login(g->a)) continue;
            step(g->tag[0] == 'A' ? "[A] unsubscribe" : "[B] unsubscribe");
            std::vector<std::string> ids(g->own_devs.begin(), g->own_devs.end());
            api.set_user_selected_machine(g->a, "");
            if (!ids.empty()) api.del_subscribe(g->a, ids);
            api.stop_subscribe(g->a, "app");
        }
        LOG("RESULT wrong_agent A=%d B=%d", A.wrong_agent.load(), B.wrong_agent.load());
    }

    teardown(*A.api, A);
    teardown(*B.api, B);
    step("drain queue");
    { std::lock_guard<std::mutex> lk(g_q_mtx); g_queue.clear(); }   // callbacks into destroyed agents must not run
    step("done (plugin left loaded, as Orca does until exit)");
    return 0;
}
