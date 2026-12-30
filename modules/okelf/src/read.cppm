// An ELF file read: its headers, its program and section tables, its dynamic section and the
// strings it names.
//
// The audit of a home needs two loader fields per file -- which interpreter it asks for and which
// directories it searches -- and asked them of `patchelf` through a shell, which read the whole
// file each time: 15,008 invocations and 56 GB read over 13,729 files of one measured home, and
// `self doctor --deep` took two minutes. The same answer is a few kilobytes of headers, and only
// 1,279 of those files have an interpreter at all. This reader is that answer in process.
//
// EQUIVALENCE WITH `patchelf --print-*` IS THE CONTRACT, NOT THE SPEED
//
// A repair acts on what this returns, so a faster reader that answers differently is a repair
// applied to the wrong package. Two behaviours are reproduced and pinned by tests:
//
//   * the search path is DT_RUNPATH when the tag is present and DT_RPATH otherwise -- not both,
//     not concatenated;
//   * a file with no PT_INTERP has an empty interpreter, and "static or a library" and "unreadable"
//     were the same value to the caller (both meant: skip). `read` still tells them apart: no value
//     is "not an ELF this reads"; an empty interpreter is "read, and it chooses no loader".
//
// patchelf is no longer a dependency of the audit. It remains the oracle of the tests.
export module luban.okelf:read;

import std;
import :file;

export namespace luban::okelf {

// Constants are spelled out rather than taken from <elf.h>: this parses files on Windows and macOS
// too, where there is no such header and a payload is audited wherever it is installed.
namespace elf {
constexpr std::uint8_t ELFCLASS32 = 1, ELFCLASS64 = 2, ELFDATA2LSB = 1, ELFDATA2MSB = 2;
constexpr std::uint16_t ET_EXEC = 2, ET_DYN = 3;
constexpr std::uint32_t PT_NULL = 0, PT_LOAD = 1, PT_DYNAMIC = 2, PT_INTERP = 3, PT_NOTE = 4, PT_PHDR = 6;
constexpr std::uint32_t PF_X = 1, PF_W = 2, PF_R = 4;
constexpr std::uint32_t SHT_PROGBITS = 1, SHT_STRTAB = 3, SHT_DYNAMIC = 6, SHT_NOBITS = 8;
constexpr std::uint64_t DT_NULL = 0, DT_NEEDED = 1, DT_STRTAB = 5, DT_STRSZ = 10, DT_SONAME = 14,
                        DT_RPATH = 15, DT_RUNPATH = 29;
}  // namespace elf

// A failure: the file and what is wrong with it, in words a user can act on.
struct Error {
    std::filesystem::path file;
    std::string reason;
    [[nodiscard]] std::string text() const { return file.string() + " " + reason; }
};

// The fields the loader itself would read.
struct DynamicInfo {
    // PT_INTERP. Empty for a shared library or a static executable: neither chooses a loader.
    std::string interpreter;
    // DT_RUNPATH if the tag is present, otherwise DT_RPATH, split on ':' with empty parts dropped.
    std::vector<std::string> searchPaths;
    // Which tag supplied `searchPaths`: DT_RUNPATH does not apply to a dependency's own
    // dependencies and DT_RPATH does, so the distinction is kept.
    bool fromRunpath{false};
    // DT_NEEDED, in order.
    std::vector<std::string> needed;
    // e_machine and the class as a width (32 or 64): a payload's files must be the host's; which
    // name a pair of numbers has is libxpkg's table of architectures.
    std::uint16_t machine{0};
    int bits{0};
};

struct ProgramHeader {
    std::uint32_t type{}, flags{};
    std::uint64_t offset{}, vaddr{}, paddr{}, filesz{}, memsz{}, align{};
};

struct SectionHeader {
    std::uint32_t name{}, type{}, link{}, info{};
    std::uint64_t flags{}, addr{}, offset{}, size{}, addralign{}, entsize{};
};

struct DynEntry {
    std::uint64_t tag{}, value{};
};

// The structure of one ELF file, as much as a reader or a writer needs.
struct Image {
    bool is64{true};
    bool little{true};
    std::uint16_t type{}, machine{};
    std::uint64_t entry{}, phoff{}, shoff{};
    std::uint32_t flags{};
    std::uint16_t ehsize{}, phentsize{}, phnum{}, shentsize{}, shnum{}, shstrndx{};
    std::uint64_t fileSize{};

    std::vector<ProgramHeader> program;
    std::vector<SectionHeader> sections;

    // The dynamic section: its program header, the entries before the first DT_NULL, and how many
    // entries the segment holds (the DT_NULLs that end it and the room after them included).
    std::optional<std::size_t> dynamicHeader;
    std::vector<DynEntry> dynamic;
    std::uint64_t dynamicSlots{};

    std::optional<std::size_t> interpHeader;
    std::string interpreter;

    // DT_STRTAB: its address, its place in the file, and its bytes.
    std::optional<std::uint64_t> strtabAddr;
    std::uint64_t strtabOffset{};
    std::vector<char> strtab;
    bool hasStrsz{false};

    [[nodiscard]] std::size_t program_size() const { return is64 ? 56 : 32; }
    [[nodiscard]] std::size_t section_size() const { return is64 ? 64 : 40; }
    [[nodiscard]] std::size_t dynamic_size() const { return is64 ? 16 : 8; }
    [[nodiscard]] std::size_t header_size() const { return is64 ? 64 : 52; }

    // The string at `offset` of the dynamic string table; empty when it is not one.
    [[nodiscard]] std::string string(std::uint64_t offset) const {
        if (offset >= strtab.size()) return {};
        const auto end = std::find(strtab.begin() + static_cast<std::ptrdiff_t>(offset), strtab.end(), '\0');
        if (end == strtab.end()) return {};
        return std::string(strtab.begin() + static_cast<std::ptrdiff_t>(offset), end);
    }

    // The file offset of a virtual address, through the PT_LOAD segments that hold it. A address
    // inside a segment's memory but past its file bytes is .bss, which has no byte on disk.
    [[nodiscard]] std::optional<std::uint64_t> offset_of(std::uint64_t vaddr) const {
        for (const auto& segment : program) {
            if (segment.type != elf::PT_LOAD || segment.memsz == 0) continue;
            if (vaddr < segment.vaddr || vaddr - segment.vaddr >= segment.memsz) continue;
            const auto delta = vaddr - segment.vaddr;
            if (delta >= segment.filesz) return std::nullopt;
            return segment.offset + delta;
        }
        return std::nullopt;
    }

    [[nodiscard]] std::optional<std::size_t> header_of(std::uint32_t kind) const {
        for (std::size_t i = 0; i < program.size(); ++i)
            if (program[i].type == kind) return i;
        return std::nullopt;
    }
};

namespace detail_read {

constexpr std::size_t kMaxProgramHeaders = 4096;      // a corrupt file can claim 65535
constexpr std::size_t kMaxStringField = 64 * 1024;    // an interpreter or a search path
constexpr std::uint64_t kMaxDynamic = 16ull << 20;
constexpr std::uint64_t kMaxStrtab = 256ull << 20;

inline ProgramHeader decode_program(std::span<const std::byte> in, std::size_t at, bool is64, bool le) {
    using detail::get;
    ProgramHeader p;
    p.type = get<std::uint32_t>(in, at, le);
    if (is64) {
        p.flags  = get<std::uint32_t>(in, at + 4, le);
        p.offset = get<std::uint64_t>(in, at + 8, le);
        p.vaddr  = get<std::uint64_t>(in, at + 16, le);
        p.paddr  = get<std::uint64_t>(in, at + 24, le);
        p.filesz = get<std::uint64_t>(in, at + 32, le);
        p.memsz  = get<std::uint64_t>(in, at + 40, le);
        p.align  = get<std::uint64_t>(in, at + 48, le);
    } else {
        p.offset = get<std::uint32_t>(in, at + 4, le);
        p.vaddr  = get<std::uint32_t>(in, at + 8, le);
        p.paddr  = get<std::uint32_t>(in, at + 12, le);
        p.filesz = get<std::uint32_t>(in, at + 16, le);
        p.memsz  = get<std::uint32_t>(in, at + 20, le);
        p.flags  = get<std::uint32_t>(in, at + 24, le);
        p.align  = get<std::uint32_t>(in, at + 28, le);
    }
    return p;
}

inline SectionHeader decode_section(std::span<const std::byte> in, std::size_t at, bool is64, bool le) {
    using detail::get;
    SectionHeader s;
    s.name = get<std::uint32_t>(in, at, le);
    s.type = get<std::uint32_t>(in, at + 4, le);
    if (is64) {
        s.flags = get<std::uint64_t>(in, at + 8, le);
        s.addr = get<std::uint64_t>(in, at + 16, le);
        s.offset = get<std::uint64_t>(in, at + 24, le);
        s.size = get<std::uint64_t>(in, at + 32, le);
        s.link = get<std::uint32_t>(in, at + 40, le);
        s.info = get<std::uint32_t>(in, at + 44, le);
        s.addralign = get<std::uint64_t>(in, at + 48, le);
        s.entsize = get<std::uint64_t>(in, at + 56, le);
    } else {
        s.flags = get<std::uint32_t>(in, at + 8, le);
        s.addr = get<std::uint32_t>(in, at + 12, le);
        s.offset = get<std::uint32_t>(in, at + 16, le);
        s.size = get<std::uint32_t>(in, at + 20, le);
        s.link = get<std::uint32_t>(in, at + 24, le);
        s.info = get<std::uint32_t>(in, at + 28, le);
        s.addralign = get<std::uint32_t>(in, at + 32, le);
        s.entsize = get<std::uint32_t>(in, at + 36, le);
    }
    return s;
}

}  // namespace detail_read

// How much of a file `load` reads: `tables` the program headers and the dynamic entries (where the
// strings are, not the strings: one library's table of them can be many megabytes), `dynamic` the
// strings too, which is what the audit needs, `whole` the section headers, which a write needs.
enum class Depth { tables, dynamic, whole };

namespace detail_read {
std::expected<Image, Error> load_from(detail::FileView& view, const std::filesystem::path& file, Depth depth) {
    using detail::get;
    const auto fail = [&](std::string why) { return std::unexpected(Error{file, std::move(why)}); };

    if (!view.ok()) return fail("cannot be opened");
    const auto ident = view.bytes(0, 16);
    if (!ident || get<std::uint32_t>(*ident, 0, true) != 0x464c457f) return fail("is not an ELF file");
    const auto klass = static_cast<std::uint8_t>((*ident)[4]);
    const auto data = static_cast<std::uint8_t>((*ident)[5]);
    if ((klass != elf::ELFCLASS32 && klass != elf::ELFCLASS64) || (data != elf::ELFDATA2LSB && data != elf::ELFDATA2MSB))
        return fail("has an ELF class or byte order this does not read");

    Image img;
    img.is64 = klass == elf::ELFCLASS64;
    img.little = data == elf::ELFDATA2LSB;
    img.fileSize = view.size();
    const bool le = img.little;
    const auto header = view.bytes(0, img.header_size());
    if (!header) return fail("has a truncated ELF header");
    img.type = get<std::uint16_t>(*header, 16, le);
    img.machine = get<std::uint16_t>(*header, 18, le);
    if (img.is64) {
        img.entry = get<std::uint64_t>(*header, 24, le);
        img.phoff = get<std::uint64_t>(*header, 32, le);
        img.shoff = get<std::uint64_t>(*header, 40, le);
        img.flags = get<std::uint32_t>(*header, 48, le);
        img.ehsize = get<std::uint16_t>(*header, 52, le);
        img.phentsize = get<std::uint16_t>(*header, 54, le);
        img.phnum = get<std::uint16_t>(*header, 56, le);
        img.shentsize = get<std::uint16_t>(*header, 58, le);
        img.shnum = get<std::uint16_t>(*header, 60, le);
        img.shstrndx = get<std::uint16_t>(*header, 62, le);
    } else {
        img.entry = get<std::uint32_t>(*header, 24, le);
        img.phoff = get<std::uint32_t>(*header, 28, le);
        img.shoff = get<std::uint32_t>(*header, 32, le);
        img.flags = get<std::uint32_t>(*header, 36, le);
        img.ehsize = get<std::uint16_t>(*header, 40, le);
        img.phentsize = get<std::uint16_t>(*header, 42, le);
        img.phnum = get<std::uint16_t>(*header, 44, le);
        img.shentsize = get<std::uint16_t>(*header, 46, le);
        img.shnum = get<std::uint16_t>(*header, 48, le);
        img.shstrndx = get<std::uint16_t>(*header, 50, le);
    }

    if (img.phoff == 0 || img.phnum == 0) return img;
    if (img.phentsize < img.program_size()) return fail("has a program header entry too small to read");
    if (img.phnum > kMaxProgramHeaders) return fail("claims more program headers than a file has");
    const auto table = view.bytes(img.phoff, std::uint64_t{img.phentsize} * img.phnum);
    if (!table) return fail("has a program header table that lies outside the file");
    for (std::uint16_t i = 0; i < img.phnum; ++i)
        img.program.push_back(decode_program(*table, std::size_t{i} * img.phentsize, img.is64, le));
    img.dynamicHeader = img.header_of(elf::PT_DYNAMIC);
    img.interpHeader = img.header_of(elf::PT_INTERP);

    if (depth == Depth::whole && img.shoff != 0 && img.shnum != 0 && img.shentsize >= img.section_size()) {
        if (const auto sections = view.bytes(img.shoff, std::uint64_t{img.shentsize} * img.shnum))
            for (std::uint16_t i = 0; i < img.shnum; ++i)
                img.sections.push_back(decode_section(*sections, std::size_t{i} * img.shentsize, img.is64, le));
    }

    if (img.interpHeader) {
        const auto& interp = img.program[*img.interpHeader];
        // filesz counts the terminating NUL; a segment not NUL-terminated is malformed and answers empty.
        if (interp.filesz > 0 && interp.filesz <= kMaxStringField)
            img.interpreter = view.string_at(interp.offset, static_cast<std::size_t>(interp.filesz));
    }

    if (!img.dynamicHeader) return img;
    const auto& dynamic = img.program[*img.dynamicHeader];
    if (dynamic.filesz == 0 || dynamic.filesz > kMaxDynamic) return img;
    const auto entries = view.bytes(dynamic.offset, dynamic.filesz);
    if (!entries) return img;
    const auto width = img.dynamic_size();
    img.dynamicSlots = dynamic.filesz / width;
    std::optional<std::uint64_t> strsz;
    for (std::uint64_t i = 0; i < img.dynamicSlots; ++i) {
        DynEntry entry;
        entry.tag = img.is64 ? get<std::uint64_t>(*entries, i * width, le) : get<std::uint32_t>(*entries, i * width, le);
        entry.value = img.is64 ? get<std::uint64_t>(*entries, i * width + 8, le) : get<std::uint32_t>(*entries, i * width + 4, le);
        if (entry.tag == elf::DT_NULL) break;
        if (entry.tag == elf::DT_STRTAB && !img.strtabAddr) img.strtabAddr = entry.value;
        if (entry.tag == elf::DT_STRSZ && !strsz) strsz = entry.value;
        img.dynamic.push_back(entry);
    }

    if (img.strtabAddr) {
        if (const auto offset = img.offset_of(*img.strtabAddr)) {
            img.strtabOffset = *offset;
            // The size is DT_STRSZ; without it, the rest of the segment that holds the table.
            std::uint64_t size = 0;
            if (strsz) {
                size = *strsz;
                img.hasStrsz = true;
            } else {
                for (const auto& segment : img.program)
                    if (segment.type == elf::PT_LOAD && *offset >= segment.offset && *offset < segment.offset + segment.filesz)
                        size = segment.offset + segment.filesz - *offset;
            }
            size = std::min({size, img.fileSize > *offset ? img.fileSize - *offset : 0, kMaxStrtab});
            if (depth == Depth::tables) return img;
            if (const auto bytes = view.bytes(*offset, size))
                for (const auto byte : *bytes) img.strtab.push_back(static_cast<char>(byte));
        }
    }
    return img;
}
}  // namespace detail_read

// The structure of `file`. An error names what is wrong; a file with no program headers (a
// relocatable object) is an Image with none, which is a right answer.
std::expected<Image, Error> load(const std::filesystem::path& file, Depth depth = Depth::whole) {
    detail::FileView view(file);
    return detail_read::load_from(view, file, depth);
}

// What a shared library is to the loader that looks for one by name.
struct Library {
    std::uint16_t machine{0};
    int bits{0};
    std::uint32_t flags{0};      // e_flags: some processors state their floating-point ABI there
    std::string soname;          // DT_SONAME; empty when it has none
};

// `file` as a shared library, or nothing when it is not one a loader opens: not a shared object, or
// one without a dynamic section (a file of separated debug information). A few reads of a few
// kilobytes, whatever the size of the library.
std::optional<Library> library(const std::filesystem::path& file) {
    detail::FileView view(file);
    const auto img = detail_read::load_from(view, file, Depth::tables);
    if (!img || img->type != elf::ET_DYN || img->dynamic.empty()) return std::nullopt;
    Library out{.machine = img->machine, .bits = img->is64 ? 64 : 32, .flags = img->flags, .soname = {}};
    const auto name = std::ranges::find(img->dynamic, elf::DT_SONAME, &DynEntry::tag);
    if (name != img->dynamic.end() && img->strtabOffset != 0)
        out.soname = view.string_at(img->strtabOffset + name->value, detail_read::kMaxStringField);
    return out;
}

// True when `file` begins with the ELF magic: the cheap gate, a four-byte read.
bool is_elf(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    char magic[4] = {};
    if (!in || !in.read(magic, 4)) return false;
    return magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F';
}

namespace detail_read {
inline std::vector<std::string> split_paths(std::string_view joined) {
    std::vector<std::string> out;
    for (const auto part : std::views::split(joined, ':')) {
        std::string entry(part.begin(), part.end());
        if (!entry.empty()) out.push_back(std::move(entry));
    }
    return out;
}
}  // namespace detail_read

// The loader's fields of an image already loaded.
DynamicInfo info_of(const Image& img) {
    DynamicInfo info;
    info.interpreter = img.interpreter;
    info.machine = img.machine;
    info.bits = img.is64 ? 64 : 32;
    std::optional<std::uint64_t> rpath, runpath;
    for (const auto& entry : img.dynamic) {
        if (entry.tag == elf::DT_NEEDED)
            if (auto name = img.string(entry.value); !name.empty()) info.needed.push_back(std::move(name));
        if (entry.tag == elf::DT_RPATH && !rpath) rpath = entry.value;
        if (entry.tag == elf::DT_RUNPATH && !runpath) runpath = entry.value;
    }
    // RUNPATH wins when both are present: what `patchelf --print-rpath` prints, and what the audit's
    // verdicts were calibrated against.
    const auto chosen = runpath ? runpath : rpath;
    if (chosen) {
        info.searchPaths = detail_read::split_paths(img.string(*chosen));
        info.fromRunpath = runpath.has_value();
    }
    return info;
}

// The loader's fields of `file`, or nothing when it is not an ELF this reads. Nothing and an empty
// interpreter differ: the first is "not something we read", the second "read, and it chooses no loader".
std::optional<DynamicInfo> read(const std::filesystem::path& file) {
    const auto img = load(file, Depth::dynamic);
    if (!img) return std::nullopt;
    return info_of(*img);
}

}  // namespace luban::okelf
