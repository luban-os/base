module luban.subos.door.worker;

import std;
import nlohmann.json;
import luban.hostdoor;
import luban.journal;
import luban.platform;
import luban.subos.network;
import luban.subos.confine;
import luban.subos.session;
import luban.subos.worker;

namespace luban::subos::door::worker {


std::expected<std::pair<luban::subos::worker::Network, luban::subos::worker::Trace>, std::string>
worker_watch(const std::shared_ptr<AuditState>& state_ptr, std::vector<std::string> pasta,
             const std::string& proxy_url, bool full_trace) {
    luban::subos::worker::Network network;
    network.pasta = std::move(pasta);
    if (!proxy_url.empty()) {
        auto resolved = luban::subos::network::resolve_proxy(proxy_url);
        if (!resolved)
            return std::unexpected(resolved.error());
        auto relay = std::make_shared<luban::subos::network::Relay>(std::move(*resolved));
        network.proxy = true;
        network.accept_client = [relay](int client) { return relay->add(client); };
        network.relay_fds = [relay] { return relay->fds(); };
        network.relay_tick = [relay, state = state_ptr] {
            relay->tick([state](const luban::subos::network::Event& event) {
                bool stored = luban::journal::append_checked(
                    state->path, {.kind = luban::journal::Kind::Net,
                                  .fields = {{"event", event.event},
                                             {"worker", "lua"},
                                             {"connection", event.connection},
                                             {"target", event.target},
                                             {"port", event.port},
                                             {"remote_dns", event.remote_dns},
                                             {"reason", event.reason}}});
                if (!stored && state->required) {
                    state->failed.store(true);
                    return false;
                }
                if (!stored && !state->warning.exchange(true))
                    state->warn(std::format("Lua proxy audit could not be persisted: {}", state->path.string()));
                return true;
            });
        };
    }
    luban::subos::worker::Trace trace;
    trace.enabled = full_trace;
    trace.audit = [state = state_ptr](int pid, std::string_view path) {
        const bool stored =
            luban::journal::append_checked(state->path, {.kind = luban::journal::Kind::Exec,
                                                  .fields = {{"event", "exec"},
                                                             {"worker", "lua"},
                                                             {"pid", pid},
                                                             {"path", std::string(path)}}});
        if (stored)
            return true;
        if (state->required) {
            state->failed.store(true);
            return false;
        }
        if (!state->warning.exchange(true))
            state->warn(std::format("Lua worker exec audit could not be persisted: {}", state->path.string()));
        return true;
    };
    trace.net_audit = [state =
                           state_ptr](const luban::platform::net_notify::Notice& notification) {
        const bool stored = luban::journal::append_checked(
            state->path, {.kind = luban::journal::Kind::Net,
                          .fields = {{"event", "net-attempt"},
                                     {"worker", "lua"},
                                     {"pid", notification.pid},
                                     {"syscall", notification.syscall},
                                     {"address", notification.address},
                                     {"port", notification.port},
                                     {"address_readable", notification.address_readable},
                                     {"result", "unknown"}}});
        if (stored)
            return true;
        if (state->required) {
            state->failed.store(true);
            return false;
        }
        if (!state->warning.exchange(true))
            state->warn(std::format("Lua worker network audit could not be persisted: {}", state->path.string()));
        return true;
    };
    return std::pair{std::move(network), std::move(trace)};
}

void add_door_verbs(luban::hostdoor::Provider& provider) {
    // The workers this door started, held until their unit has ended.
    static std::mutex held_lock;
    static std::vector<luban::subos::worker::Process> held;
    const auto start = [](luban::hostdoor::Request& r, std::optional<luban::subos::confine::Within> within) {
        using luban::hostdoor::Answer;
        if (!r.args.contains("argv") || !r.args["argv"].is_array() || r.args["argv"].empty())
            return Answer::failed("nothing to start");
        auto argv = r.args["argv"].get<std::vector<std::string>>();
        std::map<std::string, std::string> env;
        if (r.args.contains("env") && r.args["env"].is_object())
            env = r.args["env"].get<std::map<std::string, std::string>>();
        std::vector<std::string> pasta;
        if (r.args.contains("pasta") && r.args["pasta"].is_array())
            pasta = r.args["pasta"].get<std::vector<std::string>>();
        auto state = std::make_shared<AuditState>();
        state->path = r.args.value("audit_log", std::string());
        state->required = r.args.value("audit_required", false);
        auto watch = worker_watch(state, std::move(pasta), r.args.value("proxy_url", std::string()),
                                  r.args.value("trace", false));
        if (!watch)
            return Answer::failed(watch.error());
        if (!watch->first.pasta.empty() && !within) argv = luban::subos::session::in_private_network(std::move(argv));
        auto child = luban::subos::worker::Process::launch(argv, env, watch->first, watch->second, std::move(within));
        if (!child)
            return Answer::failed(child.error());
        auto [requests, answers] = child->release_exchange();
        auto answer = Answer::ok();
        answer.streams.push_back(std::move(requests));
        answer.streams.push_back(std::move(answers));
        std::lock_guard guard(held_lock);
        std::erase_if(held, [](auto& p) { return p.ended(); });
        held.push_back(std::move(*child));
        return answer;
    };
    provider.offer("confine_start", [start](luban::hostdoor::Request& r) { return start(r, std::nullopt); });
    provider.offer("confine_start_held", [start](luban::hostdoor::Request& r) {
        try {
            return start(r, luban::subos::confine::within_from_json(r.args.at("within")));
        } catch (const nlohmann::json::exception& e) {
            return luban::hostdoor::Answer::failed(std::string("what the worker finds: ") + e.what());
        }
    });
}

}  // namespace luban::subos::door::worker
