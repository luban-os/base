module luban.subos.root;

import std;
import nlohmann.json;
import luban.platform;
import luban.subos.roles;
import luban.subos.rootfs;
import luban.subos.boot;
import luban.subos.home_view;

namespace luban::subos::root {

namespace {

std::expected<nlohmann::json, std::string> read_json(const fs::path& p) {
    std::error_code ec;
    const auto status = fs::symlink_status(p, ec);
    if (ec && ec != std::errc::no_such_file_or_directory)
        return std::unexpected(p.string() + ": cannot be inspected: " + ec.message());
    if (status.type() == fs::file_type::not_found) return nlohmann::json::object();
    if (!fs::is_regular_file(p, ec) || ec) return std::unexpected(p.string() + ": is not a readable regular file");
    auto read = luban::platform::read_file(p);
    if (!read) return std::unexpected(p.string() + ": cannot be read: " + read.error().message());
    auto j = nlohmann::json::parse(*read, nullptr, false);
    if (!j.is_object()) return std::unexpected(p.string() + ": could not be parsed as a JSON object");
    return j;
}

std::expected<roles::Kind, std::string> kind_in(const nlohmann::json& j, const fs::path& file) {
    auto it = j.find("kind");
    if (it == j.end()) return roles::Kind::View;
    if (it->is_string())
        if (auto kind = roles::kind_from_string(it->get<std::string>()); kind) return *kind;
    return std::unexpected(file.string() + ": unknown or invalid SubOS kind");
}

}  // namespace

std::expected<roles::Kind, std::string> read_kind(const fs::path& home, std::string_view name) {
    const auto file = HomeView{home}.instance_file(name);
    const auto j = read_json(file);
    if (!j) return std::unexpected(j.error());
    return kind_in(*j, file);
}

std::expected<void, std::string> declare_kind(const fs::path& home, std::string_view name, roles::Kind kind) {
    const auto file = HomeView{home}.instance_file(name);
    auto j = read_json(file);
    if (!j) return std::unexpected(j.error());
    if (auto previous = kind_in(*j, file); !previous) return std::unexpected(previous.error());
    (*j)["kind"] = std::string(roles::to_string(kind));
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) return std::unexpected("cannot create " + file.parent_path().string() + ": " + ec.message());
    try {
        luban::platform::write_file_atomic(file.string(), j->dump(2) + "\n");
    } catch (const std::exception& e) {
        return std::unexpected(e.what());
    }
    return {};
}

std::expected<std::optional<std::string>, std::string> read_running_host(const fs::path& home) {
    const auto anchor = read_json("/etc/xlings/root.json");
    if (!anchor) return std::unexpected(anchor.error());
    std::error_code anchor_ec;
    if (fs::symlink_status("/etc/xlings/root.json", anchor_ec).type() == fs::file_type::not_found) return std::nullopt;
    auto it = anchor->find("home");
    if (it == anchor->end() || !it->is_string())
        return std::unexpected("/etc/xlings/root.json: home must be an absolute path string");
    const auto declared = fs::path(it->get<std::string>());
    if (declared.empty() || !declared.is_absolute() || declared.lexically_normal() != declared)
        return std::unexpected("/etc/xlings/root.json: home must be a nonempty absolute path");
    std::error_code ec;
    if (!fs::equivalent(declared, home, ec)) return std::nullopt;
    return rootfs::host_of("/", declared);
}

std::expected<roles::Role, std::string> read_role(const fs::path& home, std::string_view name) {
    roles::Role r;
    auto host = read_running_host(home);
    if (!host) return std::unexpected(host.error());
    r.host = *host == std::string(name);
    const auto boot_file = HomeView{home}.boot_file();
    auto c = boot::load(boot_file);
    if (!c) return std::unexpected(c.error());
    if (std::error_code ec; fs::exists(boot_file, ec))
        r.boot_entry = c->default_entry == name || c->fallback == name || (c->once && *c->once == name);
    return r;
}

fs::path tree_of(const fs::path& home, std::string_view name) {
    if (read_running_host(home).value_or(std::nullopt) == std::string(name)) return "/";
    return HomeView{home}.instance(name) / std::string(rootfs::kTree);
}

}  // namespace luban::subos::root
