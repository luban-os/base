export module luban.subos.instance;

import std;
import nlohmann.json;
import luban.subos.home_view;

// An instance's owner file, config/subos/<n>/instance.json (opensubos §2): what its owner says of
// it -- its kind, carrier, presenter, prefix domain. xlings and Luban both read and write it, each
// a program released apart, so it carries a schema: a file without one is the first format; a
// reader refuses a newer one and names itself as the program to upgrade (requirement
// INSTANCE-SCHEMA). "Could not read" is never "empty": only an absent file is the empty object.
export namespace luban::subos::instance {

inline constexpr int kSchema = 1;

// The owner file of `name` under `home`, as an object; {} when there is none. `reader` is the
// program reading it and `upgrade` the command that brings it forward ("xlings", "xlings self
// update"): a newer schema says to run it.
std::expected<nlohmann::json, std::string> read(const luban::subos::HomeView& home, std::string_view name,
                                                std::string_view reader, std::string_view upgrade);

// The same check of a document already read (`file` names it in the answer).
std::expected<void, std::string> check(const nlohmann::json& doc, const std::filesystem::path& file,
                                       std::string_view reader, std::string_view upgrade);

// `doc` written whole and atomically as the owner file of `name`, with this schema.
std::expected<void, std::string> write(const luban::subos::HomeView& home, std::string_view name, nlohmann::json doc);

}  // namespace luban::subos::instance
