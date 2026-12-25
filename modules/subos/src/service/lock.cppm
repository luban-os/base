// An instance has one writer at a time (opensubos §2; design 2026-12-14 D96): xlings and Luban are two
// programs over the same instance directories, and a verb that writes takes this lock first. A verb that
// only reads takes none. The system drops the lock when its holder exits, so none is ever stale.
export module luban.subos.service.lock;

import std;
import luban.platform;

export namespace luban::subos::service {

namespace fs = std::filesystem;

class InstanceLock {
public:
    InstanceLock() = default;
    InstanceLock(InstanceLock&&) noexcept = default;
    InstanceLock& operator=(InstanceLock&&) noexcept = default;

    // The lock of the instance directory `scope_dir`, held by the program `who` (named in the answer
    // of whoever finds it taken). Not waited for: when another holds it, the answer says who and what
    // to do.
    static std::expected<InstanceLock, std::string> acquire(const fs::path& scope_dir, std::string_view who);

    void release();

private:
    luban::platform::FileLock lock_;
    fs::path file_;
};

}  // namespace luban::subos::service
