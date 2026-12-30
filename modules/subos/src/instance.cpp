module luban.subos.instance;

import std;
import nlohmann.json;
import luban.platform;
import luban.subos.home_view;

namespace luban::subos::instance {

namespace fs = std::filesystem;

std::expected<void, std::string> check(const nlohmann::json& doc, const fs::path& file, std::string_view reader,
                                       std::string_view upgrade) {
    if (!doc.is_object()) return std::unexpected(std::format("{} is not a JSON object", file.string()));
    const auto schema = doc.find("schema");
    if (schema == doc.end()) return {};
    if (!schema->is_number_integer() || schema->get<int>() < 1)
        return std::unexpected(std::format("{}: `schema` is not a positive integer", file.string()));
    if (schema->get<int>() > kSchema)
        return std::unexpected(std::format("{} is of schema {}, newer than this {} reads ({}): upgrade it ({})",
                                           file.string(), schema->get<int>(), reader, kSchema, upgrade));
    return {};
}

std::expected<nlohmann::json, std::string> read(const luban::subos::HomeView& home, std::string_view name,
                                                std::string_view reader, std::string_view upgrade) {
    const auto file = home.instance_file(name);
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(file, ec))) {
        if (ec && ec != std::errc::no_such_file_or_directory)
            return std::unexpected(std::format("{} could not be read: {}", file.string(), ec.message()));
        return nlohmann::json::object();
    }
    const auto text = luban::platform::read_file(file);
    if (!text) return std::unexpected(std::format("{} could not be read: {}", file.string(), text.error().message()));
    auto doc = nlohmann::json::parse(*text, nullptr, false);
    if (doc.is_discarded()) return std::unexpected(std::format("{} is not JSON", file.string()));
    if (auto ok = check(doc, file, reader, upgrade); !ok) return std::unexpected(ok.error());
    return doc;
}

std::expected<Enters, std::string> entered_by(const nlohmann::json& doc) {
    const auto stated = doc.find("enters");
    if (stated == doc.end()) return Enters::Content;
    if (stated->is_string() && stated->get_ref<const std::string&>() == "owner") return Enters::Owner;
    return std::unexpected("`enters` is \"owner\" or is left out, not " + stated->dump());
}

std::expected<void, std::string> write(const luban::subos::HomeView& home, std::string_view name, nlohmann::json doc) {
    const auto file = home.instance_file(name);
    if (!doc.is_object()) return std::unexpected(std::format("{}: an owner file is a JSON object", file.string()));
    doc["schema"] = kSchema;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (ec) return std::unexpected(std::format("{} could not be made: {}", file.parent_path().string(), ec.message()));
    try {
        luban::platform::write_file_atomic(file.string(), doc.dump(2) + "\n");
    } catch (const std::exception& e) {
        return std::unexpected(std::format("{} could not be written: {}", file.string(), e.what()));
    }
    return {};
}

}  // namespace luban::subos::instance
