export module luban.archive;

import std;

// A directory, or a list of entries, written as an archive in process (no host tar, cpio or
// xorriso): a root filesystem's tarball, a Linux initramfs, a bootable CD image.
export namespace luban::archive {

// Who the entries of a written archive belong to.
//   AsOnDisk  the owner each file has (numeric), as `tar --numeric-owner`
//   Root      0:0 for every entry -- a root filesystem's image, written by
//             a user who is not root, without a user namespace
enum class ArchiveOwner { AsOnDisk, Root };

// Writes the tree under `root` to a gzip-compressed tar at `output`, each
// entry named `prefix/<path relative to root>` (prefix "." as `tar -C root
// .`). Symlinks are stored as links, never followed. In-process: the
// replacement for running the host's tar (SubOS design part 3 §6.4).
std::expected<void, std::string> write_tar_gz(const std::filesystem::path& root,
                                              const std::filesystem::path& output,
                                              ArchiveOwner owner,
                                              std::string_view prefix = ".");

// What a directory becomes (Luban design §A9).
//   TarGz        a root tarball (docker import, wsl --import)
//   CpioNewcGz   a Linux initramfs: the kernel unpacks it into memory and
//                runs its init -- a live system with nothing to mount. A
//                /dev/console is added when the tree has none, so the first
//                process has somewhere to speak.
//   Iso9660      a CD image with Rock Ridge and Joliet names and, when
//                `boot` names a file of the tree, an El Torito no-emulation
//                boot record for it: a 4-sector load with a boot-info table
//                patched in, as limine's BIOS CD stage expects -- or, with
//                `boot_info_table` off, the file untouched (a FAT image a
//                firmware boots; luban.subos.image::make_iso_hybrid finishes it).
//                `volume` is its label.
enum class ArchiveFormat { TarGz, CpioNewcGz, Iso9660 };
struct ArchiveOptions {
    ArchiveOwner owner { ArchiveOwner::Root };
    std::string prefix { "." };
    std::string boot;          // Iso9660: path inside the tree
    bool boot_info_table { true };
    std::string volume { "LUBAN" };
};
std::expected<void, std::string> write_archive(const std::filesystem::path& root,
                                               const std::filesystem::path& output,
                                               ArchiveFormat format, const ArchiveOptions& options = {});

// An archive written from a description rather than a directory: what a
// guest image is (part 3 §5.3) on a host that may not be able to make the
// symlinks it holds (Windows without developer mode). Every entry root's.
struct TarEntry {
    std::string path;                       // inside, relative
    std::string content;                    // a regular file's bytes, or...
    std::filesystem::path from;             // ...the host file streamed as its bytes
    unsigned mode { 0644 };
    std::string link;                       // non-empty: a symbolic link
    bool directory { false };
};
std::expected<void, std::string> write_tar_gz_entries(const std::filesystem::path& output,
                                                      std::span<const TarEntry> entries);

// One regular file out of an archive of any format libarchive reads (a package's tarball, made for
// another system): the first whose name is `name` -- and whose directory is named `parent`, when one
// is given -- written to `to` with its bytes alone (no owner, mode or link of the archive's). What a
// guest image takes from a package on a host that cannot make that package's tree.
std::expected<std::filesystem::path, std::string> extract_file(const std::filesystem::path& archive,
                                                               std::string_view name, std::string_view parent,
                                                               const std::filesystem::path& to);

}  // namespace luban::archive
