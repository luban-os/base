module luban.subos.service.present;

import std;
import nlohmann.json;
import luban.platform;
import luban.subos.home_view;
import luban.subos.rootfs;
import luban.subos.root_view;
import luban.subos.library_cache;
import luban.subos.service.generation;

namespace luban::subos::service {

namespace rf = luban::subos::rootfs;

std::expected<void, std::string> check_content_table(const nlohmann::json& table) {
    if (!table.is_object()) return std::unexpected("is not a content table");
    if (const auto schema = table.value("schema", nlohmann::json()); schema != 1)
        return std::unexpected(std::format("content table schema {} is not one this program reads (1); update it",
                                           schema.is_null() ? "(none)" : schema.dump()));
    std::vector<std::string> wrong;
    if (const auto number = table.value("generation", nlohmann::json()); !number.is_number_integer() || number.get<std::int64_t>() < 1)
        wrong.push_back("`generation` is not a number from 1");
    if (auto links = rf::inputs_from_json(table.value("links", nlohmann::json())); !links) wrong.push_back(links.error());
    if (const auto view = table.find("view"); view != table.end()) wrong.append_range(luban::subos::root_view::problems(*view));
    if (wrong.empty()) return {};
    return std::unexpected(std::ranges::fold_left(wrong | std::views::join_with(std::string("; ")), std::string{},
                                                  [](std::string all, char c) { all.push_back(c); return all; }));
}

std::expected<nlohmann::json, std::string> read_content_table(const fs::path& file) {
    auto text = luban::platform::read_file(file);
    if (!text) return std::unexpected(std::format("{}: cannot be read: {}", file.string(), text.error().message()));
    auto j = nlohmann::json::parse(*text, nullptr, false);
    if (!j.is_object()) return std::unexpected(file.string() + ": is not a content table");
    if (j.value("schema", 0) != 1)
        return std::unexpected(std::format("{}: content table schema {} is not one this program reads (1); "
                                           "update it", file.string(), j.value("schema", 0)));
    return j;
}

std::expected<void, std::string> refresh_library_cache(const fs::path& home, std::string_view name,
                                                       const fs::path& tree, const nlohmann::json& table) {
    namespace cache = luban::subos::library_cache;
    const auto written = [](std::expected<bool, std::string> made) -> std::expected<void, std::string> {
        if (!made) return std::unexpected(made.error());
        return {};
    };
    // The running machine's paths are the root's; its /usr is read as the generation it is, so the
    // cache is the same before that is mounted and after.
    if (tree == "/") return written(cache::refresh(tree, rf::usr_of(luban::subos::HomeView{home}.instance(name))));
    std::error_code ec;
    const auto usr = rf::presented_usr(tree);
    if (!fs::exists(usr / "bin/ldconfig", ec)) {
        if (ec) return std::unexpected("cannot inspect root ldconfig: " + ec.message());
        return {};
    }
    const auto view_plan = table.find("view");
    if (view_plan == table.end()) return std::unexpected("the content table of a root has no `view`");
    auto view = luban::subos::root_view::prepare(*view_plan);
    if (!view) return std::unexpected(view.error());
    auto made = cache::refresh(tree, usr, (*view)->bindings());
    (*view)->close();
    return written(std::move(made));
}

std::expected<Presented, std::string> present_root(const fs::path& scope_dir, const nlohmann::json& table) {
    if (auto sound = check_content_table(table); !sound)
        return std::unexpected(std::format("{}: the content table to present: {}", scope_dir.string(), sound.error()));
    auto prepared = prepare(scope_dir, {.content = table, .selection = {}, .origin = {{"reason", "workspace change"}}});
    if (!prepared) return std::unexpected(prepared.error());
    if (prepared->number == 0) return Presented{};
    auto taken = take(scope_dir, prepared->number, prepared->base);
    if (!taken) {
        if (prepared->changed) (void)drop(scope_dir, prepared->number);   // a change that failed leaves no generation
        return std::unexpected(taken.error().text);
    }
    (void)collect(scope_dir);
    return Presented{.generation = taken->number, .changed = prepared->changed, .conflicts = prepared->conflicts};
}

}  // namespace luban::subos::service
