// luban.platform:machine_etc in an image: the native entry anchors the directory and answers the
// reads and writes (the image's own filesystem cannot hold a descriptor across calls). An image
// does not serve the host door itself.
module luban.platform;
import std;
import mcpplibs.os;
import luban.hostdoor;
import :machine_etc;
import :os;

namespace luban::platform::machine_etc {
namespace {
namespace fs = std::filesystem;
using json = luban::hostdoor::json;

std::string to_hex(std::string_view bytes) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const unsigned char byte : bytes) {
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 0x0f]);
    }
    return out;
}

std::optional<std::string> from_hex(std::string_view text) {
    if (text.size() % 2 != 0) return std::nullopt;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    out.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size(); i += 2) {
        const int high = nibble(text[i]), low = nibble(text[i + 1]);
        if (high < 0 || low < 0) return std::nullopt;
        out.push_back(static_cast<char>((high << 4) | low));
    }
    return out;
}

std::expected<json, std::string> call(std::string_view verb, json args) {
    auto* client = luban::platform_impl::image_host_door_client();
    if (!client) return std::unexpected("no host door is reachable");
    auto answer = client->call(std::string(verb), std::move(args));
    if (!answer) {
        return std::unexpected(answer.reason.empty() ? std::string("the host door did not answer")
                                                     : answer.reason);
    }
    return answer.value;
}
}  // namespace

Directory::Directory(int descriptor) : descriptor_{descriptor} {}
Directory::Directory(Directory&& other) noexcept : descriptor_{std::exchange(other.descriptor_, -1)} {}
Directory& Directory::operator=(Directory&& other) noexcept {
    if (this != &other) {
        if (descriptor_ >= 0) (void)call("machine_etc_close", json{{"handle", descriptor_}});
        descriptor_ = std::exchange(other.descriptor_, -1);
    }
    return *this;
}
Directory::~Directory() {
    if (descriptor_ >= 0) (void)call("machine_etc_close", json{{"handle", descriptor_}});
}
std::expected<Directory, std::string> Directory::open(const fs::path& root, bool create) {
    auto answer = call("machine_etc_open", json{{"root", root.string()}, {"create", create}});
    if (!answer) return std::unexpected(answer.error());
    return Directory{answer->value("handle", -1)};
}
std::expected<bool, std::string> Directory::ensure_directory(const fs::path& relative,
                                                            std::optional<unsigned> mode) {
    json args{{"handle", descriptor_}, {"relative", relative.string()}};
    if (mode) args["mode"] = *mode;
    auto answer = call("machine_etc_ensure_directory", std::move(args));
    if (!answer) return std::unexpected(answer.error());
    return answer->value("created", false);
}
std::expected<bool, std::string> Directory::link_missing(const fs::path& relative, const fs::path& target) {
    auto answer = call("machine_etc_link_missing",
                       json{{"handle", descriptor_}, {"relative", relative.string()}, {"target", target.string()}});
    if (!answer) return std::unexpected(answer.error());
    return answer->value("created", false);
}
std::expected<bool, std::string> Directory::write_missing(const fs::path& relative, std::string_view bytes) {
    auto answer = call("machine_etc_write_missing",
                       json{{"handle", descriptor_},
                            {"relative", relative.string()},
                            {"bytes", to_hex(bytes)}});
    if (!answer) return std::unexpected(answer.error());
    return answer->value("created", false);
}
std::expected<std::optional<std::string>, std::string>
Directory::read_regular(const fs::path& relative, bool singleLink) const {
    auto answer = call("machine_etc_read_regular",
                       json{{"handle", descriptor_}, {"relative", relative.string()}, {"single_link", singleLink}});
    if (!answer) return std::unexpected(answer.error());
    if (!answer->value("present", false)) return std::optional<std::string>{};
    auto bytes = from_hex(answer->value("bytes", std::string()));
    if (!bytes) return std::unexpected("the host door returned malformed machine file bytes");
    return std::optional<std::string>{std::move(*bytes)};
}
std::expected<std::vector<std::string>, std::string>
Directory::append_named(const fs::path& relative, std::span<const std::pair<std::string, std::string>> rows) {
    json list = json::array();
    for (const auto& [name, text] : rows) list.push_back(json{{"name", name}, {"text", text}});
    auto answer = call("machine_etc_append_named",
                       json{{"handle", descriptor_}, {"relative", relative.string()}, {"rows", std::move(list)}});
    if (!answer) return std::unexpected(answer.error());
    std::vector<std::string> added;
    if (answer->contains("added") && (*answer)["added"].is_array())
        for (const auto& item : (*answer)["added"])
            if (item.is_string()) added.push_back(item.get<std::string>());
    return added;
}

}  // namespace luban::platform::machine_etc

namespace luban::platform {

void offer_machine_etc_verbs(luban::hostdoor::Provider& provider) {
    for (const auto* verb : {"machine_etc_open", "machine_etc_close", "machine_etc_ensure_directory",
                             "machine_etc_link_missing", "machine_etc_write_missing",
                             "machine_etc_read_regular", "machine_etc_append_named"})
        provider.decline(verb, "an image does not serve the host door");
}

}  // namespace luban::platform::machine_etc
