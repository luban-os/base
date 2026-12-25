export module luban.subos.root;

import std;
import luban.subos.roles;

// What a root instance is, read from its files: its declared kind (the owner file's `kind`), the
// running machine's root (/etc/xlings/root.json names the home whose instance is `/`), the role that
// gives it, and where its tree is. A record that is present and cannot be read is an error, never
// "a view": only an absent record defaults.
export namespace luban::subos::root {

namespace fs = std::filesystem;

std::expected<roles::Kind, std::string> read_kind(const fs::path& home, std::string_view name);
std::expected<void, std::string> declare_kind(const fs::path& home, std::string_view name, roles::Kind kind);

// The instance that is `/` of the running machine, when `home` is that machine's system home.
std::expected<std::optional<std::string>, std::string> read_running_host(const fs::path& home);
std::expected<roles::Role, std::string> read_role(const fs::path& home, std::string_view name);
// Where an instance's root tree is: `/` for the running host, else <instance>/rootfs.
fs::path tree_of(const fs::path& home, std::string_view name);

}  // namespace luban::subos::root
