module luban.archive;

import std;
// libarchive's names as upstream spells them, its constants as C++ constants (no header outside a
// binding).
import mcpplibs.mwrap.libarchive;

using namespace mcpplibs::mwrap::libarchive::macros;

namespace luban::archive {

std::expected<void, std::string> write_tar_gz(const std::filesystem::path& root,
                                              const std::filesystem::path& output,
                                              ArchiveOwner owner, std::string_view prefix) {
    return write_archive(root, output, ArchiveFormat::TarGz,
                         ArchiveOptions{.owner = owner, .prefix = std::string(prefix)});
}

std::expected<void, std::string> write_archive(const std::filesystem::path& root,
                                               const std::filesystem::path& output,
                                               ArchiveFormat format, const ArchiveOptions& options) {
    namespace fs = std::filesystem;
    struct Handles {
        struct archive* disk { ::archive_read_disk_new() };
        struct archive* out { ::archive_write_new() };
        struct archive_entry* entry { ::archive_entry_new() };
        ~Handles() {
            if (entry) ::archive_entry_free(entry);
            if (disk) { ::archive_read_close(disk); ::archive_read_free(disk); }
            if (out) ::archive_write_free(out);
        }
    } h;
    if (!h.disk || !h.out || !h.entry) return std::unexpected("libarchive: failed to allocate handles");
    auto failed = [](struct archive* a, std::string_view what) {
        const char* why = ::archive_error_string(a);
        return std::unexpected(std::format("{}: {}", what, why ? why : "libarchive error"));
    };
    ::archive_read_disk_set_symlink_physical(h.disk);   // store links, never follow them
    ::archive_read_disk_set_standard_lookup(h.disk);
    switch (format) {
    case ArchiveFormat::TarGz:
        if (::archive_write_add_filter_gzip(h.out) != ARCHIVE_OK) return failed(h.out, "gzip");
        if (::archive_write_set_format_pax_restricted(h.out) != ARCHIVE_OK) return failed(h.out, "tar format");
        break;
    case ArchiveFormat::CpioNewcGz:
        if (::archive_write_add_filter_gzip(h.out) != ARCHIVE_OK) return failed(h.out, "gzip");
        if (::archive_write_set_format_cpio_newc(h.out) != ARCHIVE_OK) return failed(h.out, "cpio format");
        break;
    case ArchiveFormat::Iso9660: {
        if (::archive_write_set_format_iso9660(h.out) != ARCHIVE_OK) return failed(h.out, "iso9660 format");
        std::string opts = "rockridge,joliet,volume-id=" + options.volume;
        if (!options.boot.empty())
            opts += ",boot=" + options.boot + ",boot-type=no-emulation,boot-load-size=4" +
                    (options.boot_info_table ? ",boot-info-table" : "");
        if (::archive_write_set_options(h.out, opts.c_str()) != ARCHIVE_OK) return failed(h.out, "iso9660 options");
        break;
    }
    }
    if (::archive_write_open_filename(h.out, output.string().c_str()) != ARCHIVE_OK)
        return failed(h.out, "cannot create " + output.string());
    if (::archive_read_disk_open(h.disk, root.string().c_str()) != ARCHIVE_OK)
        return failed(h.disk, "cannot read " + root.string());

    // An initramfs's entries are named as the kernel unpacks them: relative,
    // no "./", and no entry for the root itself.
    const bool initramfs = format == ArchiveFormat::CpioNewcGz;
    const bool iso = format == ArchiveFormat::Iso9660;
    const auto base = root.lexically_normal();
    bool console = false;
    std::vector<char> buffer(1 << 20);
    for (;;) {
        ::archive_entry_clear(h.entry);
        const int r = ::archive_read_next_header2(h.disk, h.entry);
        if (r == ARCHIVE_EOF) break;
        if (r != ARCHIVE_OK && r != ARCHIVE_WARN) return failed(h.disk, "reading " + root.string());
        ::archive_read_disk_descend(h.disk);
        // Windows' reader names its source with the long-path prefix
        // ("\\?\C:\..."), which the root it was opened at does not carry.
        const char* raw = ::archive_entry_sourcepath(h.entry);
        std::string spelled = raw ? raw : "";
        if (spelled.starts_with("\\\\?\\UNC\\")) spelled = "\\\\" + spelled.substr(8);
        else if (spelled.starts_with("\\\\?\\")) spelled.erase(0, 4);
        const fs::path source = spelled;
        const auto rel = source.lexically_normal().lexically_relative(base);
        if (rel.empty() || *rel.begin() == "..")
            return std::unexpected(std::format("{} is not under {}", spelled, base.string()));
        std::string name;
        if (initramfs || iso) {
            if (rel.empty() || rel == ".") continue;
            name = rel.generic_string();
        } else {
            name = rel.empty() || rel == "." ? options.prefix
                                             : (fs::path(options.prefix) / rel).generic_string();
            if (::archive_entry_filetype(h.entry) == AE_IFDIR && !name.ends_with('/')) name += '/';
        }
        if (name == "dev/console") console = true;
        ::archive_entry_copy_pathname(h.entry, name.c_str());
        if (options.owner == ArchiveOwner::Root) {
            ::archive_entry_set_uid(h.entry, 0);
            ::archive_entry_set_gid(h.entry, 0);
            ::archive_entry_copy_uname(h.entry, "root");
            ::archive_entry_copy_gname(h.entry, "root");
        } else {
            ::archive_entry_copy_uname(h.entry, nullptr);   // numeric, as --numeric-owner
            ::archive_entry_copy_gname(h.entry, nullptr);
        }
        if (::archive_write_header(h.out, h.entry) != ARCHIVE_OK) return failed(h.out, "writing " + name);
        if (::archive_entry_filetype(h.entry) != AE_IFREG || ::archive_entry_size(h.entry) == 0) continue;
        std::ifstream in(source, std::ios::binary);
        if (!in) return std::unexpected("cannot open " + source.string());
        while (in) {
            in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const auto n = in.gcount();
            if (n > 0 && ::archive_write_data(h.out, buffer.data(), static_cast<std::size_t>(n)) < 0)
                return failed(h.out, "writing " + name);
        }
        if (in.bad()) return std::unexpected("cannot read " + source.string());
    }
    if (initramfs && !console) {
        // The kernel opens /dev/console for the first process before anything
        // mounts devtmpfs; without it stage-0 runs with no stdio.
        for (const auto* dir : {"dev"}) {
            ::archive_entry_clear(h.entry);
            ::archive_entry_copy_pathname(h.entry, dir);
            ::archive_entry_set_filetype(h.entry, AE_IFDIR);
            ::archive_entry_set_perm(h.entry, 0755);
            ::archive_entry_set_size(h.entry, 0);
            if (::archive_write_header(h.out, h.entry) != ARCHIVE_OK) return failed(h.out, "writing dev");
        }
        ::archive_entry_clear(h.entry);
        ::archive_entry_copy_pathname(h.entry, "dev/console");
        ::archive_entry_set_filetype(h.entry, AE_IFCHR);
        ::archive_entry_set_perm(h.entry, 0600);
        ::archive_entry_set_rdevmajor(h.entry, 5);
        ::archive_entry_set_rdevminor(h.entry, 1);
        ::archive_entry_set_size(h.entry, 0);
        if (::archive_write_header(h.out, h.entry) != ARCHIVE_OK) return failed(h.out, "writing dev/console");
    }
    if (::archive_write_close(h.out) != ARCHIVE_OK) return failed(h.out, "finishing " + output.string());
    return {};
}

std::expected<void, std::string> write_tar_gz_entries(const std::filesystem::path& output,
                                                      std::span<const TarEntry> entries) {
    struct Handles {
        struct archive* out { ::archive_write_new() };
        struct archive_entry* entry { ::archive_entry_new() };
        ~Handles() {
            if (entry) ::archive_entry_free(entry);
            if (out) ::archive_write_free(out);
        }
    } h;
    if (!h.out || !h.entry) return std::unexpected("libarchive: failed to allocate handles");
    auto failed = [&](std::string_view what) {
        const char* why = ::archive_error_string(h.out);
        return std::unexpected(std::format("{}: {}", what, why ? why : "libarchive error"));
    };
    if (::archive_write_add_filter_gzip(h.out) != ARCHIVE_OK) return failed("gzip");
    if (::archive_write_set_format_pax_restricted(h.out) != ARCHIVE_OK) return failed("tar format");
    if (::archive_write_open_filename(h.out, output.string().c_str()) != ARCHIVE_OK)
        return failed("cannot create " + output.string());
    std::vector<char> buffer(1 << 20);
    for (const auto& e : entries) {
        ::archive_entry_clear(h.entry);
        std::string name = "./" + e.path;
        if (e.directory && !name.ends_with('/')) name += '/';
        ::archive_entry_copy_pathname(h.entry, name.c_str());
        ::archive_entry_set_uid(h.entry, 0);
        ::archive_entry_set_gid(h.entry, 0);
        ::archive_entry_copy_uname(h.entry, "root");
        ::archive_entry_copy_gname(h.entry, "root");
        ::archive_entry_set_mtime(h.entry, 0, 0);
        std::uintmax_t size = 0;
        if (e.directory) {
            ::archive_entry_set_filetype(h.entry, AE_IFDIR);
            ::archive_entry_set_perm(h.entry, e.mode == 0644 ? 0755 : e.mode);
        } else if (!e.link.empty()) {
            ::archive_entry_set_filetype(h.entry, AE_IFLNK);
            ::archive_entry_set_perm(h.entry, 0777);
            ::archive_entry_copy_symlink(h.entry, e.link.c_str());
        } else {
            ::archive_entry_set_filetype(h.entry, AE_IFREG);
            ::archive_entry_set_perm(h.entry, e.mode);
            std::error_code ec;
            size = e.from.empty() ? e.content.size() : std::filesystem::file_size(e.from, ec);
            if (ec) return std::unexpected("cannot read " + e.from.string() + ": " + ec.message());
            ::archive_entry_set_size(h.entry, static_cast<la_int64_t>(size));
        }
        if (::archive_write_header(h.out, h.entry) != ARCHIVE_OK) return failed("writing " + name);
        if (size == 0) continue;
        if (e.from.empty()) {
            if (::archive_write_data(h.out, e.content.data(), e.content.size()) < 0) return failed("writing " + name);
            continue;
        }
        std::ifstream in(e.from, std::ios::binary);
        if (!in) return std::unexpected("cannot open " + e.from.string());
        while (in) {
            in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const auto n = in.gcount();
            if (n > 0 && ::archive_write_data(h.out, buffer.data(), static_cast<std::size_t>(n)) < 0)
                return failed("writing " + name);
        }
        if (in.bad()) return std::unexpected("cannot read " + e.from.string());
    }
    if (::archive_write_close(h.out) != ARCHIVE_OK) return failed("finishing " + output.string());
    return {};
}

std::expected<std::filesystem::path, std::string> extract_file(const std::filesystem::path& archive,
                                                               std::string_view name, std::string_view parent,
                                                               const std::filesystem::path& to) {
    namespace fs = std::filesystem;
    struct Reader {
        struct archive* in { ::archive_read_new() };
        ~Reader() {
            if (in) { ::archive_read_close(in); ::archive_read_free(in); }
        }
    } r;
    if (!r.in) return std::unexpected("libarchive: failed to allocate a reader");
    ::archive_read_support_filter_all(r.in);
    ::archive_read_support_format_all(r.in);
    if (::archive_read_open_filename(r.in, archive.string().c_str(), 64 * 1024) != ARCHIVE_OK) {
        const char* why = ::archive_error_string(r.in);
        return std::unexpected(std::format("{}: {}", archive.string(), why ? why : "not an archive"));
    }
    struct archive_entry* entry = nullptr;
    for (;;) {
        const int next = ::archive_read_next_header(r.in, &entry);
        if (next == ARCHIVE_EOF) break;
        if (next < ARCHIVE_WARN) {
            const char* why = ::archive_error_string(r.in);
            return std::unexpected(std::format("{}: {}", archive.string(), why ? why : "unreadable entry"));
        }
        if (::archive_entry_filetype(entry) != AE_IFREG) continue;
        const char* path = ::archive_entry_pathname(entry);
        if (!path) continue;
        const fs::path inside(path);
        if (inside.filename() != name) continue;
        if (!parent.empty() && inside.parent_path().filename() != parent) continue;
        std::error_code ec;
        fs::create_directories(to.parent_path(), ec);
        std::ofstream out(to, std::ios::binary | std::ios::trunc);
        if (!out) return std::unexpected(std::format("{} could not be written", to.string()));
        std::array<char, 64 * 1024> buffer{};
        for (;;) {
            const auto n = ::archive_read_data(r.in, buffer.data(), buffer.size());
            if (n < 0) {
                const char* why = ::archive_error_string(r.in);
                return std::unexpected(std::format("{} in {}: {}", path, archive.string(), why ? why : "unreadable"));
            }
            if (n == 0) break;
            out.write(buffer.data(), n);
        }
        if (!out) return std::unexpected(std::format("{} could not be written", to.string()));
        return to;
    }
    return std::unexpected(std::format("{} holds no {}{}", archive.string(),
                                       parent.empty() ? std::string() : std::string(parent) + "/", name));
}

}  // namespace luban::archive
