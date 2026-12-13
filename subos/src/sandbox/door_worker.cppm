export module luban.subos.door.worker;

import std;
import luban.hostdoor;
import luban.subos.worker;

// A confined worker's start with its network (a proxy relay) and its trace (exec and network
// audits into one file): what a hook worker is given when its program starts it, and what the host
// door starts for an image (`confine_start`, host door design S2c). Its caller is xlings' hook
// boundary and the door program that serves an image.
export namespace luban::subos::door::worker {

// Where a worker's audits go, whether a record that cannot be kept stops the worker, and how the
// first such failure is told (the caller's warning; standard error when it gives none).
struct AuditState {
    std::filesystem::path path;
    bool required{false};
    std::atomic<bool> warning{false};
    std::atomic<bool> failed{false};
    std::function<void(std::string_view)> warn = [](std::string_view message) {
        std::println(std::cerr, "{}", message);
    };
};

// What a worker's network and trace are, recording into `state_ptr`'s file.
std::expected<std::pair<luban::subos::worker::Network, luban::subos::worker::Trace>, std::string>
worker_watch(const std::shared_ptr<AuditState>& state_ptr, std::vector<std::string> pasta,
             const std::string& proxy_url, bool full_trace);

// The verb `confine_start`: the door starts a worker for an image and hands back its exchange,
// holding the worker's unit, relay and audits until it ends.
void add_door_verbs(luban::hostdoor::Provider& provider);

}  // namespace luban::subos::door::worker
