// okelf: an ELF file read and written in this process (design 2026-12-14, E13).
//
// WHY IT IS OURS
//
// xlings and libxpkg stamp an interpreter and a search path on every payload they install, and asked
// a separate program, patchelf, to do it: a dependency to be installed before the first package, a
// process per file, and a rewrite that is known to damage some programs (a Go program's segments are
// related in metadata the rewrite does not follow). patchelf is GPL-3.0 and has no library
// interface, so it cannot be a part of a program here. What was asked of it is a small set of
// operations, and this module is those operations, with the same results, without moving what
// exists (`:layout`).
//
// PARTS
//
//   :read    the structure of a file; the loader's fields (the audit's reader, equivalent to
//            `patchelf --print-*`)
//   :ok      an ok image's notes (read only: its signature covers its bytes)
//   :edit    what is asked of a file and how it changed
//   :layout  where the new bytes go: in place, or in a segment after the last
//   :verify  the check a written file passes before it replaces the original
//
// A write goes to a temporary file in the same directory, is read back and checked, and replaces
// the original with one rename; the original's permissions stay, and any failure leaves it as it
// was. A file reached through a link is edited where it is. An ok image is refused.
export module luban.okelf;

export import :read;
export import :ok;
// What the parts share and how they decide are exported with them, in `luban::okelf::detail`: a
// partition's interface cannot be left out of its module's, and the tests read them.
export import :edit;
export import :file;
export import :layout;
export import :verify;

import std;
import luban.platform;
import mcpplibs.os;

export namespace luban::okelf {

// What a file reads as: the fields `elf.read` of the hook environment returns.
struct Facts {
    std::string interpreter;
    std::optional<std::string> soname;
    std::vector<std::string> needed;
    std::optional<std::string> rpath;      // DT_RPATH
    std::optional<std::string> runpath;    // DT_RUNPATH
    std::uint16_t type{};                  // e_type
    std::uint16_t machine{};               // e_machine
    int bits{0};                           // 32 or 64
    bool little{true};
    std::optional<OkImage> ok;             // the OPENKAL notes of an ok image
};

std::expected<Facts, Error> inspect(const std::filesystem::path& file) {
    const auto img = load(file, Depth::whole);
    if (!img) return std::unexpected(img.error());
    Facts facts;
    facts.interpreter = img->interpreter;
    facts.type = img->type;
    facts.machine = img->machine;
    facts.bits = img->is64 ? 64 : 32;
    facts.little = img->little;
    for (const auto& entry : img->dynamic) {
        if (entry.tag == elf::DT_NEEDED) facts.needed.push_back(img->string(entry.value));
        if (entry.tag == elf::DT_SONAME) facts.soname = img->string(entry.value);
        if (entry.tag == elf::DT_RPATH && !facts.rpath) facts.rpath = img->string(entry.value);
        if (entry.tag == elf::DT_RUNPATH && !facts.runpath) facts.runpath = img->string(entry.value);
    }
    facts.ok = ok_image(file, *img);
    return facts;
}

namespace detail {

inline std::filesystem::path temporary_beside(const std::filesystem::path& file) {
    static std::atomic<std::uint64_t> counter{0};
    return file.parent_path() / std::format(".{}.okelf-{}-{}", file.filename().string(),
        std::chrono::steady_clock::now().time_since_epoch().count(), counter.fetch_add(1));
}

// The patch applied to a copy of `file`; the copy's path, or why it could not be made.
inline std::expected<std::filesystem::path, Error> write_copy(const std::filesystem::path& file, const Patch& patch) {
    namespace fs = std::filesystem;
    const auto fail = [&](std::string why) { return std::unexpected(Error{file, std::move(why)}); };
    const auto copy = temporary_beside(file);
    std::error_code ec;
    // mcpplibs.os's copy: writable whatever the file is, and kept as one that may be
    // started where it was, in a native build and an ok image alike.
    if (auto copied = mcpplibs::os::fs::copy_file(file, copy); !copied)
        return fail("cannot be copied beside itself to be written (" + copied.error().message() + ")");
    const auto cleanup = [&] { std::error_code ignored; fs::remove(copy, ignored); };
    if (patch.appendAt) {
        fs::resize_file(copy, patch.appendAt + patch.append.size(), ec);
        if (ec) { cleanup(); return fail("cannot grow to hold the new segment (" + ec.message() + ")"); }
    }
    std::fstream out(copy, std::ios::in | std::ios::out | std::ios::binary);
    const auto put_at = [&](std::uint64_t offset, const Bytes& bytes) {
        out.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    };
    for (const auto& write : patch.writes) put_at(write.offset, write.bytes);
    if (patch.appendAt) put_at(patch.appendAt, patch.append);
    out.flush();
    if (!out) { cleanup(); return fail("cannot be written beside itself"); }
    return copy;
}

}  // namespace detail

// Every change of `edits` made to `file`, or why none was: the file is then as it was.
std::expected<Outcome, Error> edit(const std::filesystem::path& file, const Edits& edits) {
    namespace fs = std::filesystem;
    std::error_code ec;
    auto real = fs::canonical(file, ec);
    if (ec) real = file;
    const auto img = load(real, Depth::whole);
    if (!img) return std::unexpected(Error{file, img.error().reason});
    if (ok_image(real, *img))
        return std::unexpected(Error{file, "is an ok image: it is not relocated, its names resolve through the runner that starts it"});
    const auto patch = detail::plan(*img, real, edits);
    if (!patch) return std::unexpected(Error{file, patch.error().reason});
    if (patch->way == Way::unchanged) return Outcome{Way::unchanged};

    const auto permissions = fs::status(real, ec).permissions();
    const bool executable = luban::platform::file_is_executable(real);
    const auto copy = detail::write_copy(real, *patch);
    if (!copy) return std::unexpected(Error{file, copy.error().reason});
    const auto discard = [&] { std::error_code ignored; fs::remove(*copy, ignored); };
    if (const auto checked = detail::verify(*copy, file, *img, patch->expect); !checked) {
        discard();
        return std::unexpected(checked.error());
    }
    fs::permissions(*copy, permissions, ec);
    if (!luban::platform::set_file_executable(*copy, executable)) {
        discard();
        return std::unexpected(Error{file, "cannot preserve the executable property"});
    }
    ec.clear();
    fs::rename(*copy, real, ec);
    if (ec) {
        discard();
        return std::unexpected(Error{file, "cannot be replaced (" + ec.message() + ")"});
    }
    return Outcome{patch->way};
}

struct Job {
    std::filesystem::path file;
    Edits edits;
};

// Many files at once, by `workers` threads (0: the machine's); the results in the order of the jobs.
std::vector<std::expected<Outcome, Error>> edit_many(std::span<const Job> jobs, unsigned workers = 0) {
    std::vector<std::expected<Outcome, Error>> results(jobs.size(), Outcome{});
    if (workers == 0) workers = std::max(1u, std::thread::hardware_concurrency());
    workers = std::min<unsigned>(workers, static_cast<unsigned>(jobs.size()));
    std::atomic<std::size_t> next{0};
    const auto run = [&] {
        for (auto i = next.fetch_add(1); i < jobs.size(); i = next.fetch_add(1)) results[i] = edit(jobs[i].file, jobs[i].edits);
    };
    if (workers <= 1) { run(); return results; }
    std::vector<std::jthread> pool;
    for (unsigned i = 0; i < workers; ++i) pool.emplace_back(run);
    pool.clear();
    return results;
}

}  // namespace luban::okelf
