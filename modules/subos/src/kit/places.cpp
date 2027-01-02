module luban.subos.places;

import std;
import mcpplibs.os;
import luban.subos.spec;

namespace luban::subos::places {

namespace {

using spec::MountKind;

// A file copied into a directory of this start's: what a sandbox is given one at a time is an
// identity, a resolver's configuration, a loader's cache. Another program or a library is given with
// its directory.
constexpr std::uintmax_t kFile = std::uintmax_t{16} << 20;

// Where the directories stand that files are given from: a name of the start's own root, and beneath no other. One of
// /run was hidden, and with it every file given, where the start has the host's /run.
constexpr std::string_view kGiven = "/.given";

std::string below(std::string_view path, std::string_view at) {
    if (at == "/") return std::string(path.substr(1));
    if (path == at) return {};
    return path.starts_with(at) && path[at.size()] == '/' ? std::string(path.substr(at.size() + 1)) : std::string{};
}
bool holds(std::string_view at, std::string_view path) {
    return at == "/" || path == at || (path.starts_with(at) && path.size() > at.size() && path[at.size()] == '/');
}

// A name of one spelling: `/work/`, `/work/.` and `/work` are one place.
std::string plain(const std::string& path) {
    auto text = fs::path(path).lexically_normal().generic_string();
    while (text.size() > 1 && text.ends_with('/')) text.pop_back();
    return text;
}

// Whether a name on the way from `in` to `rest` beneath it is a link: a program that wrote there before chose where it
// leads, and what is made here for a start is made with the rights of whoever starts it.
bool by_a_link(const fs::path& in, const std::string& rest) {
    auto at = in;
    std::error_code ec;
    for (const auto& name : fs::path(rest))
        if (at /= name; fs::is_symlink(fs::symlink_status(at, ec))) return true;
    return false;
}

class Layout {
public:
    Layout(std::span<const spec::MountOp> mounts, fs::path own) : mounts_(mounts.begin(), mounts.end()), own_(std::move(own)) {
        for (auto& mount : mounts_) {
            mount.dst = plain(mount.dst);
            if (!mount.src.empty()) mount.src = plain(mount.src);
        }
    }

    std::expected<std::vector<Place>, std::string> run() {
        cover("/", made("root"), false, true);
        for (const auto& mount : mounts_)
            if (auto wrong = one(mount)) return std::unexpected(std::format("{}: {}", mount.dst, *wrong));
        std::vector<Place> out;
        for (const auto& node : nodes_) out.push_back({node.at, node.from, node.write});
        std::ranges::stable_sort(out, {}, [](const Place& p) { return p.at == "/" ? std::string{} : p.at; });
        return out;
    }

private:
    struct Node {
        std::string at;
        fs::path from;
        bool write;
        bool own;       // made here: names may be added to it
    };

    fs::path made(std::string_view kind) {
        auto directory = own_ / std::format("{}-{}", kind, ++count_);
        fs::create_directories(directory);
        return directory;
    }
    // The deepest directory that holds `path`: what it hid is no longer among them.
    Node& holder(std::string_view path) {
        return *std::ranges::max_element(nodes_, {}, [&](const Node& n) { return holds(n.at, path) ? n.at.size() : 0; });
    }
    void cover(std::string at, fs::path from, bool write, bool own) {
        std::erase_if(nodes_, [&](const Node& n) { return holds(at, n.at); });
        nodes_.push_back({std::move(at), std::move(from), write, own});
    }

    // A directory by which `at` can be covered: there already, or made where that changes nothing of the host's.
    std::optional<std::string> point(const std::string& at) {
        if (at == "/") return std::nullopt;
        const auto& in = holder(at.substr(0, std::max<std::size_t>(at.rfind('/'), 1)));
        const auto name = in.from / below(at, in.at);
        std::error_code ec;
        if (fs::is_directory(name, ec)) return std::nullopt;
        if (!in.own && !in.write) return std::format("{} is only read, and has no directory there to cover", in.at);
        if (!in.own && by_a_link(in.from, below(at, in.at))) return std::format("what is there in {} is a link, and no directory is made where it leads", in.at);
        fs::create_directories(name, ec);
        return ec ? std::optional(std::format("no directory could be made for it: {}", ec.message())) : std::nullopt;
    }

    std::optional<std::string> directory(const spec::MountOp& mount) {
        if (auto wrong = point(mount.dst)) return wrong;
        cover(mount.dst, mount.src, mount.kind == MountKind::Bind, false);
        return std::nullopt;
    }

    // Whether every file beside `file` is given as well, by the same right.
    bool with_its_directory(const fs::path& file) const {
        std::error_code ec;
        for (fs::directory_iterator it(file.parent_path(), ec), end; !ec && it != end; it.increment(ec))
            if (!std::ranges::any_of(mounts_, [&](const spec::MountOp& m) { return m.kind == MountKind::Bind && fs::path(m.src) == it->path(); }))
                return false;
        return !ec;
    }

    // A file put where it can only be read: a program is the same file by another name, where the file system
    // lets it be.
    static std::optional<std::string> put(const fs::path& source, const fs::path& name) {
        std::error_code ec;
        if (fs::create_hard_link(source, name, ec); !ec) return std::nullopt;
        if (fs::file_size(source, ec) > kFile) return "is more than a file to be copied";
        const auto copied = mcpplibs::os::fs::copy_file(source, name);
        return copied ? std::nullopt : std::optional(copied.error().message());
    }

    std::optional<std::string> file(const spec::MountOp& mount) {
        const fs::path source = mount.src, at = mount.dst;
        auto& in = holder(at.parent_path().generic_string());
        const auto name = in.from / below(mount.dst, in.at);
        std::error_code ec;
        const bool read_there = in.own && !in.write;    // what is put there can only be read
        if (!in.own) {
            // What is the host's stays as it is. The same file, by the same right, is there already.
            const bool there = fs::exists(fs::symlink_status(name, ec));
            if (there && in.write == (mount.kind == MountKind::Bind) && fs::equivalent(name, source, ec) && !ec) return std::nullopt;
            if (there && in.write && mount.kind != MountKind::Bind) return std::format("a file of {} cannot be kept from being written where that is", in.at);
            return std::format("a file cannot be put into {}, which is the host's", in.at);
        } else if (fs::exists(fs::symlink_status(name, ec))) {
            fs::remove(name, ec);
        }
        fs::create_directories(name.parent_path(), ec);
        if (mount.kind == MountKind::Bind) {
            const auto link = name;
            if (!with_its_directory(source)) {
                // Alone in a directory of this start's, the same file by another name: written there, it is written.
                if (!nodes_.front().own) return "the root is the host's, and has no place for it";
                const auto shelf = made("written");
                if (fs::create_hard_link(source, shelf / source.filename(), ec); ec)
                    return std::format("a file that is written is given by another name of it, and it can have none ({})", ec.message());
                const auto at_shelf = std::format("{}/written-{}", kGiven, count_);
                fs::create_directories(nodes_.front().from / at_shelf.substr(1), ec);
                nodes_.push_back({at_shelf, shelf, true, true});
                fs::create_symlink(fs::path(at_shelf) / source.filename(), link, ec);
                return ec ? std::optional(ec.message()) : std::nullopt;
            }
            auto& given = given_[source.parent_path()];
            if (given.empty()) {
                if (!nodes_.front().own) return "the root is the host's, and has no place for its directory";
                given = std::format("{}/{}", kGiven, given_.size());
                fs::create_directories(nodes_.front().from / given.substr(1), ec);
                nodes_.push_back({given, source.parent_path(), true, false});
            }
            fs::create_symlink(fs::path(given) / source.filename(), link, ec);
        } else {
            if (!fs::is_regular_file(source, ec)) return "is no file that can be read";
            if (read_there) return put(source, name);
            // Beneath a directory that is written: a link to where it can only be read, since what is put into
            // the directory itself could be written there -- and, as another name of the host's file, be the host's.
            // One place has them all, each in a directory of its own: a start is given no more than a few places, and
            // a runtime is forty files.
            if (!nodes_.front().own) return "the root is the host's, and has no place for it";
            const auto given = std::format("{}/read", kGiven);
            if (read_.empty()) {
                read_ = made("read");
                fs::create_directories(nodes_.front().from / given.substr(1), ec);
                nodes_.push_back({given, read_, false, true});
            }
            const auto shelf = std::to_string(++count_);
            fs::create_directories(read_ / shelf, ec);
            if (auto wrong = put(source, read_ / shelf / source.filename())) return wrong;
            fs::create_symlink(fs::path(given) / shelf / source.filename(), name, ec);
        }
        return ec ? std::optional(ec.message()) : std::nullopt;
    }

    // A directory of the host's with names added to it: one of this start's own, which finds each of the host's
    // by a link. What is written to those is refused, as they are only read.
    std::optional<std::string> added_to(const spec::MountOp& mount) {
        if (auto wrong = point(mount.dst)) return wrong;
        if (!nodes_.front().own) return "the root is the host's, and has no place for its directory";
        const auto given = std::format("{}/{}", kGiven, given_.size());
        given_.emplace(fs::path(mount.src), given);
        const auto own = made("added");
        std::error_code ec;
        for (fs::directory_iterator it(mount.src, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code lec;
            fs::create_symlink(fs::path(given) / it->path().filename(), own / it->path().filename(), lec);
        }
        if (ec) return ec.message();
        cover(mount.dst, own, true, true);
        fs::create_directories(nodes_.front().from / given.substr(1), ec);
        nodes_.push_back({given, mount.src, false, false});
        return ec ? std::optional(ec.message()) : std::nullopt;
    }

    std::optional<std::string> one(const spec::MountOp& mount) {
        std::error_code ec;
        switch (mount.kind) {
        case MountKind::RoBind:
        case MountKind::Bind:
            return fs::is_directory(mount.src, ec) ? directory(mount) : file(mount);
        case MountKind::DevBind:
            // All of the host's devices are the start's own few, which a program finds at the same names.
            return mount.dst == "/dev" ? point(mount.dst) : std::optional<std::string>("a device is given by whoever has it, not as a file");
        case MountKind::Dev:
        case MountKind::Proc:
        case MountKind::Dir:
            return point(mount.dst);
        case MountKind::Tmpfs:
            if (auto wrong = point(mount.dst)) return wrong;
            cover(mount.dst, made("empty"), true, true);
            return std::nullopt;
        case MountKind::TmpOverlay:
            return added_to(mount);
        }
        return std::nullopt;
    }

    std::vector<spec::MountOp> mounts_;
    fs::path own_;
    std::vector<Node> nodes_;                        // the root first
    std::map<fs::path, std::string> given_;          // directories given for the files in them
    fs::path read_;                                  // of this start's own: the files that are only read, in the one place of theirs
    int count_ { 0 };
};

}  // namespace

std::expected<std::vector<Place>, std::string> lay_out(std::span<const spec::MountOp> mounts, const fs::path& own) {
    try {
        return Layout(mounts, own).run();
    } catch (const fs::filesystem_error& e) {
        return std::unexpected(std::string(e.what()));
    }
}

namespace {

// What openkal gives one start at most, and some of it is for what a caller adds.
constexpr std::size_t kMostPlaces = 56;

// The entry as it is at `source`, put at `name` in one step: a link as the link, a file as another name of it, or its copy.
void stand_in(const fs::path& source, const fs::path& name) {
    std::error_code ec;
    const auto fresh = fs::path(name).concat(".new");
    fs::remove(fresh, ec);
    if (fs::is_symlink(fs::symlink_status(source, ec))) fs::create_symlink(fs::read_symlink(source, ec), fresh, ec);
    else if (fs::create_hard_link(source, fresh, ec); ec) {
        if (fs::file_size(source, ec) > kFile || ec || !mcpplibs::os::fs::copy_file(source, fresh)) return;
        fs::last_write_time(fresh, fs::last_write_time(source, ec), ec);
    }
    fs::rename(fresh, name, ec);
}

// Whether `name` stands for what is at `source` now.
bool stands(const fs::path& source, const fs::path& name) {
    std::error_code ec, one, other;
    if (fs::is_symlink(fs::symlink_status(source, ec))) return fs::read_symlink(source, one) == fs::read_symlink(name, other) && !one && !other;
    if (!fs::exists(name, ec) || fs::is_symlink(fs::symlink_status(name, ec))) return false;
    if (fs::equivalent(source, name, ec) && !ec) return true;
    // A copy: two that were written in one moment and are as long may still say another thing.
    if (fs::last_write_time(source, one) != fs::last_write_time(name, other) || one || other || fs::file_size(source, one) != fs::file_size(name, other)) return false;
    std::ifstream is(source, std::ios::binary), was(name, std::ios::binary);
    return std::ranges::equal(std::views::istream<char>(is >> std::noskipws), std::views::istream<char>(was >> std::noskipws));
}

// Names beneath a directory, of those that are not directories themselves.
std::vector<fs::path> files_in(const fs::path& directory) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
        const auto kind = it->symlink_status(ec).type();
        if (kind == fs::file_type::regular || kind == fs::file_type::symlink) out.push_back(it->path());
    }
    return out;
}

}  // namespace

void follow(const Followed& files) {
    std::set<fs::path> there;
    for (const auto& source : files_in(files.from)) {
        there.insert(source.filename());
        if (const auto name = files.at / source.filename(); !stands(source, name)) stand_in(source, name);
    }
    std::error_code ec;
    for (const auto& name : files_in(files.at))
        if (!there.contains(name.filename())) fs::remove(name, ec);
}

std::vector<Followed> by_parts(std::vector<Place>& places, const fs::path& own) {
    std::vector<Followed> out;
    const auto beneath = [&](const Place& in) {
        return std::ranges::any_of(places, [&](const Place& p) { return p.at != in.at && holds(in.at, p.at); });
    };
    // One at a time: the directories it is taken apart into are looked at after it.
    for (std::size_t i = 0; i < places.size(); ++i) {
        const auto whole = places[i];
        if (whole.write || holds(own.generic_string(), whole.from.generic_string()) || !beneath(whole)) continue;
        std::vector<fs::path> directories;
        std::error_code ec;
        for (fs::directory_iterator it(whole.from, ec), end; !ec && it != end; it.increment(ec))
            if (it->symlink_status(ec).type() == fs::file_type::directory) directories.push_back(it->path());
        if (ec || places.size() + directories.size() > kMostPlaces) continue;
        const Followed files{whole.from, own / std::format("parts-{}", out.size() + 1)};
        fs::create_directories(files.at);
        follow(files);
        places[i].from = files.at;
        for (const auto& directory : directories) {
            fs::create_directory(files.at / directory.filename(), ec);
            const auto at = std::format("{}/{}", whole.at == "/" ? "" : whole.at, directory.filename().generic_string());
            if (std::ranges::contains(places, at, &Place::at)) continue;
            places.push_back({at, directory, false});
        }
        out.push_back(files);
    }
    std::ranges::stable_sort(places, {}, [](const Place& p) { return p.at == "/" ? std::string{} : p.at; });
    return out;
}

std::string named_in(std::span<const Place> places, std::string_view path) {
    const auto it = std::ranges::max_element(places, {}, [&](const Place& p) { return holds(p.at, path) ? p.at.size() : 0; });
    if (it == places.end() || !holds(it->at, path)) return std::string(path);
    std::error_code ec;
    const auto target = fs::read_symlink(it->from / below(path, it->at), ec);
    return !ec && target.generic_string().starts_with(std::format("{}/", kGiven)) ? target.generic_string() : std::string(path);
}

}  // namespace luban::subos::places
