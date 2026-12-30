module luban.subos.service.present;

import std;
import nlohmann.json;
import luban.platform;
import luban.subos.home_view;
import luban.subos.roles;
import luban.subos.root;
import luban.subos.rootfs;
import luban.subos.root_etc;
import luban.subos.root_view;
import luban.subos.library_cache;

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
    const auto name = scope_dir.filename().string();
    const auto home = scope_dir.parent_path().parent_path();
    if (luban::subos::HomeView{home}.instance(name) != scope_dir)
        return std::unexpected(scope_dir.string() + " is not an instance directory of a home");
    auto kind = luban::subos::root::read_kind(home, name);
    if (!kind) return std::unexpected(kind.error());
    if (*kind != luban::subos::roles::Kind::Rootfs) return Presented{};
    if (auto role = luban::subos::root::read_role(home, name); !role) return std::unexpected(role.error());
    if (auto sound = check_content_table(table); !sound)
        return std::unexpected(std::format("{}: the content table to present: {}", scope_dir.string(), sound.error()));

    auto links = rf::inputs_from_json(table.value("links", nlohmann::json()));
    if (!links) return std::unexpected(links.error());

    Presented out;
    const auto plan = rf::plan(*links);
    out.conflicts = plan.conflicts.size();
    const auto before = rf::current(scope_dir);
    auto gen = rf::commit(scope_dir, plan, "workspace change");
    if (!gen) return std::unexpected(gen.error());
    out.generation = *gen;
    out.changed = !before || *before != *gen;
    // Which content generation it was made from: what a rollback restores.
    try {
        const auto record = scope_dir / "generations" / std::format("{}.content.json", *gen);
        fs::create_directories(record.parent_path());
        luban::platform::write_file_atomic(record.string(),
            nlohmann::json{{"content", table.value("generation", 0)}}.dump() + "\n");
    } catch (const std::exception& e) {
        return std::unexpected(std::format("generation {}: its content record: {}", *gen, e.what()));
    }

    const auto failed = [&](std::string error) -> std::expected<Presented, std::string> {
        if (before && out.changed)
            if (auto restored = rf::switch_to(scope_dir, *before, rf::Flush::Durable, rf::Verify::Tree); !restored)
                error += "; cannot restore prior generation: " + restored.error();
        return std::unexpected(std::move(error));
    };
    try {
        const auto tree = luban::subos::root::tree_of(home, name);
        if (tree != "/") {
            if (auto laid = rf::lay_out(tree, rf::usr_of(scope_dir), home); !laid) return failed(laid.error());
        } else if (out.changed) {
            // The running machine's /usr is the generation mounted: the new one is mounted over it,
            // so what starts from now on sees it.
            if (auto mounted = rf::mount_usr("/", scope_dir); !mounted) return failed("its /usr: " + mounted.error());
        }
        const auto etc = tree / "etc";
        const auto where = [&](const std::string& e) { return "machine /etc " + etc.string() + ": " + e; };
        if (auto r = luban::subos::root_etc::fill_machine_etc(etc, scope_dir); !r) return failed(where(r.error()));
        if (auto r = luban::subos::root_etc::apply_sysusers(etc, rf::usr_of(scope_dir)); !r) return failed(where(r.error()));
        if (auto r = luban::subos::root_etc::ensure_prompt_script(etc); !r) return failed(where(r.error()));
        if (auto r = luban::subos::root_etc::ensure_user_layer_scripts(etc); !r) return failed(where(r.error()));
        if (auto r = luban::subos::root_etc::ensure_sudoers(etc); !r) return failed(where(r.error()));
        if (auto r = luban::subos::root_etc::ensure_machine_id(etc); !r) return failed(where(r.error()));
        if (auto r = refresh_library_cache(home, name, tree, table); !r) return failed(r.error());
    } catch (const std::exception& error) {
        return failed(error.what());
    }
    // Retention (design part 3 §7.1): the newest generations besides the current one; the records
    // of those not kept go with them. What only the pruned ones held, the content owner releases.
    if (out.changed && !rf::prune(scope_dir, rf::kKeepGenerations).empty()) {
        std::error_code ec;
        const auto kept = rf::generations(scope_dir);
        for (const auto& entry : fs::directory_iterator(scope_dir / "generations", ec)) {
            const auto file = entry.path().filename().string();
            if (!file.ends_with(".content.json") && !file.ends_with(".workspace.json")) continue;
            int n = 0;
            std::from_chars(file.data(), file.data() + file.size(), n);
            if (std::ranges::find(kept, n) == kept.end()) fs::remove(entry.path(), ec);
        }
    }
    return out;
}

}  // namespace luban::subos::service
