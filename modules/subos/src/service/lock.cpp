module luban.subos.service.lock;

import std;
import luban.platform;

namespace luban::subos::service {

std::expected<InstanceLock, std::string> InstanceLock::acquire(const fs::path& scope_dir, std::string_view who) {
    std::error_code ec;
    fs::create_directories(scope_dir, ec);
    if (ec) return std::unexpected(std::format("{}: {}", scope_dir.string(), ec.message()));
    InstanceLock out;
    out.file_ = scope_dir / ".instance.lock";
    std::string error;
    if (!out.lock_.try_acquire(out.file_, error)) {
        if (!error.empty()) return std::unexpected(std::format("{}: {}", out.file_.string(), error));
        std::string holder = "another program";
        if (auto text = luban::platform::read_file(scope_dir / ".instance.holder"); text && !text->empty()) {
            auto line = text->substr(0, text->find('\n'));
            if (!line.empty()) holder = std::move(line);
        }
        return std::unexpected(std::format("{} is being changed by {}; run this again when it has finished",
                                           scope_dir.filename().string(), holder));
    }
    // Who holds it, for the one that finds it taken: advisory text in a file of its own (the lock is
    // the open lock file; replacing that file would replace the thing locked) that decides nothing.
    try {
        luban::platform::write_file_atomic((scope_dir / ".instance.holder").string(),
                                           std::format("{} (process {})\n", who, luban::platform::get_pid()));
    } catch (const std::exception&) {
        // The holder's name is a courtesy; the lock stands without it.
    }
    return out;
}

void InstanceLock::release() { lock_.release(); }

}  // namespace luban::subos::service
