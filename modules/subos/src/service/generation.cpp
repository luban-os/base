module luban.subos.service.generation;

import std;
import nlohmann.json;
import luban.journal;
import luban.platform;
import luban.sha.sha256;
import luban.subos.home_view;
import luban.subos.library_cache;
import luban.subos.roles;
import luban.subos.root;
import luban.subos.root_etc;
import luban.subos.root_view;
import luban.subos.rootfs;
import luban.subos.service.lock;
import luban.subos.service.present;

namespace luban::subos::service {

namespace rf = luban::subos::rootfs;
namespace cache = luban::subos::library_cache;
using json = nlohmann::json;

namespace {
fs::path generations_dir(const fs::path& scope_dir) { return scope_dir / std::string(rf::kGenerations); }
}  // namespace

fs::path facts_dir(const fs::path& scope_dir, int number) { return generations_dir(scope_dir) / std::format(".{}", number); }

namespace {

std::optional<json> json_of(const fs::path& file) {
    const auto text = luban::platform::read_file(file);
    if (!text) return std::nullopt;
    auto j = json::parse(*text, nullptr, false);
    return j.is_discarded() ? std::nullopt : std::optional{std::move(j)};
}

std::expected<void, std::string> write(const fs::path& file, const std::string& text) {
    try {
        fs::create_directories(file.parent_path());
        luban::platform::write_file_atomic(file.string(), text);
    } catch (const std::exception& e) {
        return std::unexpected(std::format("{}: {}", file.string(), e.what()));
    }
    return {};
}

// The view that facts are of: its manifest says the number and when it was made. An earlier program can take a
// number that a prepared generation has; the facts beside it are then of another view.
std::string identity(std::string_view manifest) { return luban::sha256::hex(manifest); }

bool of_this_view(const fs::path& scope_dir, int number, const json& origin) {
    const auto view = rf::view_dir(scope_dir, number);
    if (view.empty() || !origin.is_object()) return false;
    const auto manifest = luban::platform::read_file(view / "generation.json");
    return manifest && origin.value("view", std::string{}) == identity(*manifest);
}

std::optional<json> origin_of(const fs::path& scope_dir, int number) {
    auto origin = json_of(facts_dir(scope_dir, number) / "origin.json");
    return origin && of_this_view(scope_dir, number, *origin) ? std::move(origin) : std::nullopt;
}

std::set<int> kept_numbers(const fs::path& scope_dir) {
    std::set<int> out;
    if (const auto j = json_of(generations_dir(scope_dir) / "kept.json"); j && j->is_array())
        for (const auto& one : *j)
            if (one.is_number_integer()) out.insert(one.get<int>());
    return out;
}

// ── the instance ───────────────────────────────────────────────────────

struct Root { fs::path home; std::string name; fs::path tree; };

// The root whose directory this is; nothing for an instance that is none.
std::expected<std::optional<Root>, std::string> root_at(const fs::path& scope_dir) {
    const auto name = scope_dir.filename().string();
    const auto home = scope_dir.parent_path().parent_path();
    if (luban::subos::HomeView{home}.instance(name) != scope_dir)
        return std::unexpected(scope_dir.string() + " is not an instance directory of a home");
    auto kind = luban::subos::root::read_kind(home, name);
    if (!kind) return std::unexpected(kind.error());
    if (*kind != luban::subos::roles::Kind::Rootfs) return std::optional<Root>{};
    if (auto role = luban::subos::root::read_role(home, name); !role) return std::unexpected(role.error());
    return std::optional{Root{home, name, luban::subos::root::tree_of(home, name)}};
}

// The highest number that says anything: of a view, a prepared one, or a content table an earlier program kept.
int highest(const fs::path& scope_dir) {
    int out = 0;
    for (const int k : rf::generations(scope_dir)) out = std::max(out, k);
    for (const int k : rf::prepared(scope_dir)) out = std::max(out, k);
    std::error_code ec;
    for (fs::directory_iterator it(scope_dir / "content", ec), end; !ec && it != end; it.increment(ec)) {
        const auto stem = it->path().stem().string();
        int k = 0;
        if (const auto [ptr, error] = std::from_chars(stem.data(), stem.data() + stem.size(), k);
            it->path().extension() == ".json" && error == std::errc{} && ptr == stem.data() + stem.size())
            out = std::max(out, k);
    }
    return out;
}

// The links of the SubOS's own /etc -- certificates, a package's configuration -- as files of the factory, whose own
// names come first. Those that stand in for a host in a sandbox are not a system's.
void add_own_etc(rf::Plan& plan, const fs::path& scope_dir) {
    constexpr std::array<std::string_view, 4> kView{"passwd", "group", "hosts", "nsswitch.conf"};
    const auto etc = scope_dir / "etc";
    std::error_code ec;
    for (fs::directory_iterator it(etc, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (name.starts_with(".xlings-") || std::ranges::contains(kView, name)) continue;
        plan.links.push_back({.rel = "usr/share/factory/etc/" + name, .target = it->path(), .from = "etc", .within = true});
    }
}

// The first of two claims of one place keeps it, and nothing lies below a link.
void settle_claims(rf::Plan& plan) {
    std::set<std::string> names, above;
    std::vector<rf::Link> out;
    for (auto& link : plan.links) {
        bool taken = names.contains(link.rel) || above.contains(link.rel);
        std::vector<std::string> parents;
        for (auto parent = fs::path(link.rel).parent_path(); !parent.empty(); parent = parent.parent_path()) parents.push_back(parent.generic_string());
        taken = taken || std::ranges::any_of(parents, [&](const auto& parent) { return names.contains(parent); });
        if (taken) {
            plan.conflicts.push_back({link.rel, "the factory", link.from});
            continue;
        }
        names.insert(link.rel);
        above.insert_range(parents);
        out.push_back(std::move(link));
    }
    plan.links = std::move(out);
}

// A view's records but for the library list, which is made of the others.
std::string without_cache(std::string_view records) {
    std::string out;
    for (const auto part : std::views::split(records, '\n'))
        if (const std::string_view line(part.begin(), part.end()); !line.empty() && !line.starts_with(std::string(cache::kInView) + "\t"))
            out += std::string(line) + "\n";
    return out;
}

// What of a content table says what a generation holds: not its number, nor where the view of it was planned to be, nor
// what a document in it says of the home around the system -- its other environments, and the client that keeps it.
json as_content(json table) {
    table.erase("generation");
    const auto view = table.find("view");
    if (view == table.end() || !view->is_object()) return table;
    for (const char* place : {"generation", "generation_usr"}) view->erase(place);
    if (const auto steps = view->find("steps"); steps != view->end() && steps->is_array())
        for (auto& step : *steps)
            if (step.is_object() && step.value("op", "") == "document" && step.contains("value") && step["value"].is_object())
                for (const char* around : {"subos", "upgrade", "version"}) step["value"].erase(around);
    return table;
}

// The library list of a view that is being made at `staged`, as a link of it.
std::expected<std::optional<rf::Link>, std::string> library_list(const Root& root, const fs::path& scope_dir, const json& table,
                                                                 int number, const fs::path& staged) {
    const auto usr = staged / "usr";
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(usr / "bin/ldconfig", ec))) return std::optional<rf::Link>{};
    std::expected<std::optional<std::string>, std::string> bytes{std::optional<std::string>{}};
    if (root.tree == "/") {
        bytes = cache::of_view(root.tree, usr);
    } else {
        auto plan = table.find("view");
        if (plan == table.end()) return std::unexpected("the content table of a root has no `view`");
        auto at = *plan;
        at["generation"] = number;
        at["generation_usr"] = usr.string();
        auto view = luban::subos::root_view::prepare(at);
        if (!view) return std::unexpected(view.error());
        bytes = cache::of_view(root.tree, usr, (*view)->bindings());
        (*view)->close();
    }
    if (!bytes) return std::unexpected(bytes.error());
    if (!*bytes) return std::optional<rf::Link>{};
    auto file = rf::keep_file(scope_dir, **bytes);
    if (!file) return std::unexpected(file.error());
    return std::optional{rf::Link{.rel = std::string(cache::kInView), .target = *file, .from = "library list"}};
}

// ── the SubOS's own directories ────────────────────────────────────────

constexpr std::array<std::string_view, 4> kOwn{"usr", "lib", "share", "etc"};

fs::path own_marker(const fs::path& scope_dir) { return generations_dir(scope_dir) / "own"; }
int own_number(const fs::path& scope_dir) {
    const auto text = luban::platform::read_file(own_marker(scope_dir));
    int k = 0;
    if (text) std::from_chars(text->data(), text->data() + text->size(), k);
    return k;
}

// What is in them, by path: `L<target>` for a link, `F<digest>` for a file kept by its content.
std::expected<std::map<std::string, std::string>, std::string> own_entries(const fs::path& scope_dir, bool keep) {
    std::map<std::string, std::string> out;
    for (const auto top : kOwn) {
        std::error_code ec;
        const auto dir = scope_dir / std::string(top);
        if (!fs::is_directory(fs::symlink_status(dir, ec))) continue;
        for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            const auto name = it->path().filename().string();
            const auto status = it->symlink_status(ec);
            if (ec) break;
            if (name.starts_with(".xlings-")) { it.disable_recursion_pending(); continue; }   // a writer's staging
            const auto rel = it->path().lexically_relative(scope_dir).generic_string();
            if (rel.find_first_of("\t\n\r") != std::string::npos) return std::unexpected(rel + ": a name with a separator cannot be recorded");
            if (fs::is_symlink(status)) {
                const auto to = luban::platform::read_symlink(it->path(), ec).generic_string();
                if (ec) break;
                if (to.find_first_of("\t\n\r") != std::string::npos) return std::unexpected(rel + ": leads to a name with a separator");
                out.emplace(rel, "L" + to);
            } else if (fs::is_regular_file(status)) {
                const auto bytes = luban::platform::read_file(it->path());
                if (!bytes) return std::unexpected(std::format("{}: {}", it->path().string(), bytes.error().message()));
                const bool program = luban::platform::file_is_executable(it->path());
                if (keep)
                    if (auto kept = rf::keep_file(scope_dir, *bytes, program); !kept) return std::unexpected(kept.error());
                out.emplace(rel, "F" + luban::sha256::hex(*bytes) + (program ? "x" : ""));
            }
        }
        if (ec) return std::unexpected(std::format("{}: {}", dir.string(), ec.message()));
    }
    return out;
}

std::string encode(const std::map<std::string, std::string>& own) {
    std::string out;
    for (const auto& [rel, what] : own) out += rel + "\t" + what + "\n";
    return out;
}

std::optional<std::map<std::string, std::string>> own_of(const fs::path& scope_dir, int number) {
    if (!origin_of(scope_dir, number)) return std::nullopt;
    const auto text = luban::platform::read_file(facts_dir(scope_dir, number) / "own.tsv");
    if (!text) return std::nullopt;
    std::map<std::string, std::string> out;
    for (const auto part : std::views::split(*text, '\n')) {
        const std::string_view line(part.begin(), part.end());
        if (const auto tab = line.find('\t'); tab != std::string_view::npos) out.emplace(line.substr(0, tab), line.substr(tab + 1));
    }
    return out;
}

// Makes them what generation `number` had. Only what differs is touched; one that an earlier program made has no
// list, and they stay.
std::expected<void, std::string> put_own(const fs::path& scope_dir, int number) {
    const auto wanted = own_of(scope_dir, number);
    if (!wanted) return {};
    const auto there = own_entries(scope_dir, false);
    if (!there) return std::unexpected(there.error());
    std::error_code ec;
    for (const auto& [rel, what] : *there)
        if (const auto it = wanted->find(rel); it == wanted->end() || it->second != what) fs::remove(scope_dir / rel, ec);
    for (const auto& [rel, what] : *wanted) {
        if (const auto it = there->find(rel); it != there->end() && it->second == what) continue;
        const auto at = scope_dir / rel;
        fs::create_directories(at.parent_path(), ec);
        if (what.starts_with('L')) {
            fs::create_symlink(what.substr(1), at, ec);
            if (ec) return std::unexpected(std::format("{}: {}", at.string(), ec.message()));
            continue;
        }
        const auto bytes = luban::platform::read_file(generations_dir(scope_dir) / std::string(rf::kFiles) / what.substr(1));
        if (!bytes) return std::unexpected(std::format("{}: the file kept for it cannot be read", at.string()));
        if (auto done = write(at, *bytes); !done) return done;
        if (what.ends_with('x') && !luban::platform::set_file_executable(at, true)) return std::unexpected(at.string() + ": cannot be made a program");
    }
    // Directories nothing is left in.
    for (const auto top : kOwn) {
        std::vector<fs::path> dirs;
        for (fs::recursive_directory_iterator it(scope_dir / std::string(top), ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code none;
            if (fs::is_directory(it->symlink_status(none))) dirs.push_back(it->path());
        }
        for (const auto& dir : dirs | std::views::reverse) {
            std::error_code none;
            if (fs::is_empty(dir, none) && !none) fs::remove(dir, none);
        }
    }
    return write(own_marker(scope_dir), std::format("{}\n", number));
}

// The tree a root's programs see /etc of: laid out and completed from `usr`. Only what is missing is added, so the
// generation in effect reads what it read.
std::expected<void, std::string> complete_tree(const Root& root, const fs::path& scope_dir, const fs::path& usr) {
    const auto etc = root.tree / "etc";
    const auto where = [&](const std::string& e) { return std::unexpected("machine /etc " + etc.string() + ": " + e); };
    if (root.tree != "/")
        if (auto laid = rf::lay_out(root.tree, rf::usr_of(scope_dir), root.home); !laid) return std::unexpected(laid.error());
    if (auto r = luban::subos::root_etc::fill_machine_etc(etc, usr); !r) return where(r.error());
    if (auto r = luban::subos::root_etc::apply_sysusers(etc, usr); !r) return where(r.error());
    if (auto r = luban::subos::root_etc::ensure_prompt_script(etc); !r) return where(r.error());
    if (auto r = luban::subos::root_etc::ensure_user_layer_scripts(etc); !r) return where(r.error());
    if (auto r = luban::subos::root_etc::ensure_sudoers(etc); !r) return where(r.error());
    if (auto r = luban::subos::root_etc::ensure_machine_id(etc); !r) return where(r.error());
    return {};
}

void forget(const fs::path& scope_dir, int number) {
    std::error_code ec;
    fs::remove_all(facts_dir(scope_dir, number), ec); // subos-remove-all-ok: the facts of a generation, written by this module
    fs::remove(scope_dir / "content" / std::format("{}.json", number), ec);
    for (const char* kind : {"content", "workspace"}) fs::remove(scope_dir / "generations" / std::format("{}.{}.json", number, kind), ec);
}

bool remove_view(const fs::path& scope_dir, int number) {
    std::error_code ec;
    const auto view = rf::view_dir(scope_dir, number);
    fs::remove_all(view, ec); // subos-remove-all-ok: a generation's view, by its number, under the instance's lock
    if (ec) return false;
    fs::remove(generations_dir(scope_dir) / std::format(".{}.inventory", number), ec);
    forget(scope_dir, number);
    return true;
}

// What an interrupted change left: a stage of either kind, and facts whose view was never placed.
void clear_unfinished(const fs::path& scope_dir) {
    std::error_code ec;
    for (fs::directory_iterator it(generations_dir(scope_dir), ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        int k = 0;
        const bool number = name.starts_with('.') && std::from_chars(name.data() + 1, name.data() + name.size(), k).ptr == name.data() + name.size();
        std::error_code none;
        if (name.starts_with(".xlings-stage-") || (number && rf::view_dir(scope_dir, k).empty()))
            fs::remove_all(it->path(), none); // subos-remove-all-ok: this module's own staging, under the instance's lock
    }
}

// What programs of before read: the content table by its number, which one is current, and which a root generation
// was made from. Written until 2027.7.
std::expected<void, std::string> tell_earlier(const fs::path& scope_dir, int number, const json& content) {
    if (auto done = write(scope_dir / "generations" / std::format("{}.content.json", number), json{{"content", number}}.dump() + "\n"); !done) return done;
    if (auto done = write(scope_dir / "content" / std::format("{}.json", number), content.dump(2) + "\n"); !done) return done;
    return write(scope_dir / "content" / "current", std::format("{}\n", number));
}

Refusal broken(std::string text, int current = 0) { return {.why = Refusal::Why::Broken, .current = current, .text = std::move(text)}; }

// What the generation declares: the word `of` of its origin.
json declared_of(const Facts& facts) { return facts.origin.is_object() ? facts.origin.value("of", json()) : json(); }

}  // namespace

std::optional<fs::path> selection_of(const fs::path& scope_dir, int number) {
    std::error_code ec;
    auto file = facts_dir(scope_dir, number) / "packages.json";
    return fs::is_regular_file(file, ec) && origin_of(scope_dir, number) ? std::optional{std::move(file)} : std::nullopt;
}

std::optional<json> beside(const fs::path& scope_dir, int number, std::string_view name) {
    return origin_of(scope_dir, number) ? json_of(facts_dir(scope_dir, number) / std::string(name)) : std::nullopt;
}

std::optional<Facts> facts_of(const fs::path& scope_dir, int number) {
    auto origin = origin_of(scope_dir, number);
    auto content = json_of(facts_dir(scope_dir, number) / "content.json");
    if (!origin || !content) return std::nullopt;
    auto selection = json_of(facts_dir(scope_dir, number) / "packages.json");
    return Facts{.content = std::move(*content), .selection = selection ? std::move(*selection) : json(), .origin = std::move(*origin), .beside = {}};
}

std::expected<Prepared, std::string> prepare(const fs::path& scope_dir, Facts facts) {
    const auto root = root_at(scope_dir);
    if (!root) return std::unexpected(root.error());
    if (!*root) return Prepared{};
    // Asked with a number of its own: the table's comes from here.
    if (facts.content.is_object()) facts.content["generation"] = 1;
    if (auto ok = check_content_table(facts.content); !ok)
        return std::unexpected(std::format("{}: the content table to present: {}", scope_dir.string(), ok.error()));
    auto links = rf::inputs_from_json(facts.content.value("links", json()));
    if (!links) return std::unexpected(links.error());
    const auto one = InstanceLock::acquire(scope_dir, "a change of its packages");
    if (!one) return std::unexpected(one.error());
    clear_unfinished(scope_dir);

    std::optional<luban::journal::Timed> step{std::in_place, "what the view holds"};
    auto plan = rf::plan(*links);
    add_own_etc(plan, scope_dir);
    auto frozen = rf::freeze(scope_dir, std::move(plan));
    if (!frozen) return std::unexpected(frozen.error());
    settle_claims(*frozen);

    Prepared out{.base = rf::current(scope_dir).value_or(0), .conflicts = frozen->conflicts.size()};
    if (out.base > 0) {
        const auto had = facts_of(scope_dir, out.base);
        const auto records = rf::records_of(scope_dir, out.base);
        if (had && records && without_cache(*records) == rf::records_of(*frozen) && as_content(had->content) == as_content(facts.content)
            && had->selection == facts.selection && declared_of(*had) == declared_of(facts) && rf::validate_generation(scope_dir, out.base)) {
            out.number = out.base;
            out.usr = generations_dir(scope_dir) / std::to_string(out.base) / "usr";
            return out;
        }
    }
    step.emplace("its own files");
    const auto own = own_entries(scope_dir, true);
    if (!own) return std::unexpected(own.error());
    out.number = highest(scope_dir) + 1;
    out.changed = true;
    facts.content["generation"] = out.number;
    if (!facts.origin.is_object()) facts.origin = json::object();
    const auto dir = facts_dir(scope_dir, out.number);
    const rf::Making making{
        .last = [&](const fs::path& staged) {
            step.emplace("the library list");
            auto list = library_list(**root, scope_dir, facts.content, out.number, staged);
            step.emplace("the view's records");
            return list;
        },
        // The facts are there before the view is, so a view that is there has them.
        .sealed = [&](std::string_view manifest) -> std::expected<void, std::string> {
            facts.origin["base"] = out.base;
            facts.origin["view"] = identity(manifest);
            for (const auto& [name, value] : {std::pair{"content.json", &facts.content}, std::pair{"packages.json", &facts.selection},
                                              std::pair{"origin.json", &facts.origin}})
                if (auto done = write(dir / name, value->dump(1) + "\n"); !done) return done;
            for (const auto& [name, value] : facts.beside)
                if (auto done = write(dir / name, value.dump(1) + "\n"); !done) return done;
            if (auto done = write(dir / "own.tsv", encode(*own)); !done) return done;
            luban::platform::sync_directory(dir);
            return {};
        }};
    step.emplace("the view");
    if (auto made = rf::prepare_view(scope_dir, *frozen, out.number, facts.origin.value("reason", std::string("workspace change")), making); !made) {
        forget(scope_dir, out.number);
        return std::unexpected(made.error());
    }
    out.usr = rf::view_dir(scope_dir, out.number) / "usr";
    step.emplace("the system's /etc");
    // What is tried in it finds the /etc it will have.
    auto completed = complete_tree(**root, scope_dir, out.usr);
    if (completed && out.base == 0)
        if (std::error_code none; fs::exists(fs::symlink_status(out.usr / "lib/ld.so.cache", none))) completed = cache::lead_to_view((*root)->tree / "etc");
    if (completed) completed = write(own_marker(scope_dir), std::format("{}\n", out.number));
    if (completed) return out;
    (void)remove_view(scope_dir, out.number);
    return std::unexpected(completed.error());
}

std::expected<void, std::string> settle(const fs::path& scope_dir) {
    const auto root = root_at(scope_dir);
    if (!root) return std::unexpected(root.error());
    const auto now = rf::current(scope_dir);
    if (!*root || !now) return {};
    const auto usr = generations_dir(scope_dir) / std::to_string(*now) / "usr";
    const auto facts = facts_of(scope_dir, *now);
    const auto done_for = generations_dir(scope_dir) / "settled";
    if ((*root)->tree == "/")
        // The running machine's /usr is the generation mounted: this one is mounted over it, so what starts from now on sees it.
        if (auto mounted = rf::mount_usr("/", scope_dir); !mounted) return std::unexpected("its /usr: " + mounted.error());
    if (auto done = complete_tree(**root, scope_dir, usr); !done) return done;
    const auto etc = (*root)->tree / "etc";
    std::error_code ec;
    if (fs::exists(fs::symlink_status(usr / "lib/ld.so.cache", ec))) {
        if (auto led = cache::lead_to_view(etc); !led) return led;
    } else if (const auto table = json_of(scope_dir / "content" / std::format("{}.json",
                   json_of(scope_dir / "generations" / std::format("{}.content.json", *now)).value_or(json::object()).value("content", 0)));
               table && table->contains("view")) {
        // A generation of an earlier program: its library list is a file of /etc.
        if (fs::is_symlink(fs::symlink_status(etc / "ld.so.cache", ec))) fs::remove(etc / "ld.so.cache", ec);
        if (auto made = refresh_library_cache((*root)->home, (*root)->name, (*root)->tree, *table); !made) return made;
    }
    luban::subos::root_etc::lead_etc_to_usr(etc, usr, scope_dir);
    luban::subos::root_etc::sweep_machine_etc(etc, usr);
    if (facts)
        if (auto told = tell_earlier(scope_dir, *now, facts->content); !told) return told;
    return write(done_for, std::format("{}\n", *now));
}

std::expected<void, std::string> bring_back(const fs::path& scope_dir) {
    const auto root = root_at(scope_dir);
    if (!root) return std::unexpected(root.error());
    const int now = rf::current(scope_dir).value_or(0);
    if (!*root || now == 0 || own_number(scope_dir) == now) return {};
    return put_own(scope_dir, now);
}

std::expected<void, std::string> begin_change(const fs::path& scope_dir) {
    if (auto done = bring_back(scope_dir); !done) return done;
    const auto root = root_at(scope_dir);
    if (!root || !*root || rf::current(scope_dir).value_or(0) == 0) return {};
    return write(own_marker(scope_dir), "0\n");
}

std::expected<void, std::string> end_change(const fs::path& scope_dir) {
    const auto root = root_at(scope_dir);
    const int now = rf::current(scope_dir).value_or(0);
    if (!root || !*root || now == 0) return {};
    return write(own_marker(scope_dir), std::format("{}\n", now));
}

bool own_in_effect(const fs::path& scope_dir) {
    const int now = rf::current(scope_dir).value_or(0);
    return now == 0 || own_number(scope_dir) == now || !origin_of(scope_dir, now);
}

std::expected<Taken, Refusal> take(const fs::path& scope_dir, int number, int expected) {
    const auto root = root_at(scope_dir);
    if (!root) return std::unexpected(broken(root.error()));
    if (!*root) return std::unexpected(broken(std::format("'{}' is not a system: it has no generations", scope_dir.filename().string())));
    const auto one = InstanceLock::acquire(scope_dir, "a change of its generation");
    if (!one) return std::unexpected(broken(one.error()));
    const int now = rf::current(scope_dir).value_or(0);
    const auto refuse = [&](Refusal::Why why, std::string text) { return std::unexpected(Refusal{why, expected, now, std::move(text)}); };
    if (now != expected)
        return refuse(Refusal::Why::Moved, std::format("generation {} is in effect, not {}: it was changed meanwhile", now, expected));
    if (rf::view_dir(scope_dir, number).empty()) return refuse(Refusal::Why::Absent, std::format("there is no generation {}", number));
    if (number == now) {
        if (auto done = settle(scope_dir); !done) return refuse(Refusal::Why::Broken, done.error());
        if (auto done = write(own_marker(scope_dir), std::format("{}\n", now)); !done) return refuse(Refusal::Why::Broken, done.error());
        return Taken{number, now};
    }
    const bool first = std::ranges::contains(rf::prepared(scope_dir), number);
    if (first)
        if (auto placed = rf::publish(scope_dir, number); !placed) return refuse(Refusal::Why::Broken, placed.error());
    if (auto done = rf::switch_to(scope_dir, number, rf::Flush::Durable, first ? rf::Verify::Tree : rf::Verify::TreeAndPayloads); !done)
        return refuse(Refusal::Why::Broken, done.error());
    luban::journal::Timed timed("what follows from the generation");
    auto done = settle(scope_dir);
    if (done && own_number(scope_dir) != number) done = put_own(scope_dir, number);
    if (!done) {
        auto why = done.error();
        if (now > 0) {
            if (auto back = rf::switch_to(scope_dir, now, rf::Flush::Durable, rf::Verify::Tree); !back) why += "; cannot restore prior generation: " + back.error();
            else if (auto again = settle(scope_dir); !again) why += "; generation " + std::to_string(now) + ": " + again.error();
        }
        return refuse(Refusal::Why::Broken, std::move(why));
    }
    return Taken{number, now};
}

namespace {

std::expected<InstanceLock, Refusal> held(const fs::path& scope_dir, int number) {
    auto one = InstanceLock::acquire(scope_dir, "a change of its generations");
    if (!one) return std::unexpected(broken(one.error()));
    if (rf::view_dir(scope_dir, number).empty())
        return std::unexpected(Refusal{.why = Refusal::Why::Absent, .current = rf::current(scope_dir).value_or(0), .text = std::format("there is no generation {}", number)});
    return std::move(*one);
}

}  // namespace

std::expected<void, Refusal> drop(const fs::path& scope_dir, int number) {
    const auto one = held(scope_dir, number);
    if (!one) return std::unexpected(one.error());
    const int now = rf::current(scope_dir).value_or(0);
    if (number == now) return std::unexpected(Refusal{.why = Refusal::Why::InEffect, .current = now, .text = std::format("generation {} is in effect", number)});
    if (kept_numbers(scope_dir).contains(number))
        return std::unexpected(Refusal{.why = Refusal::Why::Kept, .current = now, .text = std::format("generation {} is kept", number)});
    if (!remove_view(scope_dir, number)) return std::unexpected(broken(std::format("generation {} could not be removed", number), now));
    rf::sweep_files(scope_dir);
    if (const auto root = root_at(scope_dir); root && *root && now > 0)
        luban::subos::root_etc::sweep_machine_etc((*root)->tree / "etc", generations_dir(scope_dir) / std::to_string(now) / "usr");
    return {};
}

std::expected<void, Refusal> keep(const fs::path& scope_dir, int number, bool kept) {
    const auto one = held(scope_dir, number);
    if (!one) return std::unexpected(one.error());
    auto numbers = kept_numbers(scope_dir);
    if (kept ? !numbers.insert(number).second : numbers.erase(number) == 0) return {};
    if (auto done = write(generations_dir(scope_dir) / "kept.json", json(numbers).dump() + "\n"); !done) return std::unexpected(broken(done.error()));
    return {};
}

std::vector<int> collect(const fs::path& scope_dir) {
    const auto one = InstanceLock::acquire(scope_dir, "the removal of old generations");
    if (!one) return {};
    const auto kept = kept_numbers(scope_dir);
    const std::vector<int> pinned(kept.begin(), kept.end());
    auto gone = rf::prune(scope_dir, rf::kKeepGenerations, pinned);
    for (const int k : gone) forget(scope_dir, k);
    if (!gone.empty()) rf::sweep_files(scope_dir);
    return gone;
}

std::string_view word(Generation::State state) {
    switch (state) {
    case Generation::State::Prepared: return "prepared";
    case Generation::State::Current: return "current";
    case Generation::State::Earlier: break;
    }
    return "earlier";
}

Generations generations_of(const fs::path& scope_dir) {
    Generations out{.current = rf::current(scope_dir).value_or(0)};
    const auto kept = kept_numbers(scope_dir);
    const auto add = [&](int number, Generation::State state) {
        const auto origin = origin_of(scope_dir, number).value_or(json::object());
        const auto info = json_of(rf::view_dir(scope_dir, number) / "generation.json").value_or(json::object());
        out.all.push_back({.number = number, .base = origin.value("base", 0), .state = state, .kept = kept.contains(number),
                           .links = info.value("links", std::size_t{0}), .created = info.value("created", std::string{}),
                           .reason = info.value("reason", std::string{}), .asked_by = origin.value("asked_by", std::string{})});
    };
    for (const int k : rf::generations(scope_dir)) add(k, k == out.current ? Generation::State::Current : Generation::State::Earlier);
    for (const int k : rf::prepared(scope_dir)) add(k, Generation::State::Prepared);
    std::ranges::sort(out.all, {}, &Generation::number);
    // What it was made from; where that is gone, or an earlier program made this one, the one below it.
    const auto there = [&](int number) { return std::ranges::contains(out.all, number, &Generation::number); };
    const auto now = std::ranges::find(out.all, out.current, &Generation::number);
    if (now != out.all.end() && now->base > 0 && there(now->base)) out.previous = now->base;
    else if (now != out.all.end() && (now->base > 0 || !origin_of(scope_dir, out.current)))
        for (const auto& one : out.all)
            if (one.state == Generation::State::Earlier && one.number < out.current) out.previous = one.number;
    return out;
}

}  // namespace luban::subos::service
