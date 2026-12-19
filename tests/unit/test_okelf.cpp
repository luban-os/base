// okelf: an ELF file written in this process (design 2026-12-14, E13).
//
// The files are built here, byte by byte, in every class and byte order: a committed binary cannot
// be read to see what it asserts, and the cases that matter (a value that does not fit, a file with
// data after its structures, a first segment that is not at address zero) are the ones a linker does
// not produce on demand. Three further cases use what a machine really has: a program of the host
// started through a rewritten interpreter (Linux), and, where a patchelf is named, the same rewrites
// by patchelf, which agree field by field (OKELF_PATCHELF).
import luban.testkit;
import std;
import luban.okelf;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace tk = luban::testkit;
namespace fs = std::filesystem;
namespace ok = luban::okelf;
namespace okd = luban::okelf::detail;
using okd::Bytes;

namespace {

struct Tmp {
    fs::path root = fs::weakly_canonical(fs::temp_directory_path()) / std::format("okelf-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    Tmp() { fs::create_directories(root); }
    ~Tmp() { std::error_code ec; fs::remove_all(root, ec); }
};

// What a file is built to be.
struct Spec {
    bool is64{true};
    bool little{true};
    std::uint16_t type{ok::elf::ET_DYN};
    std::uint16_t machine{0x3e};
    std::uint64_t base{0};                 // the address of the first segment
    std::optional<std::string> interp{"/lib64/ld-linux-x86-64.so.2"};
    std::optional<std::string> rpath, runpath, soname;
    std::vector<std::string> needed{"libc.so.6"};
    std::size_t spare{0};                  // DT_NULLs after the one that ends the section
    std::uint64_t bss{0};
    std::string trailing;                  // bytes after the ELF structures
    bool note{false};                      // an OPENKAL note: an ok image
    bool dynamic{true};
};

// The variants every write is checked in.
constexpr std::array<std::pair<bool, bool>, 4> kVariants{{{true, true}, {false, true}, {true, false}, {false, false}}};

fs::path make(const fs::path& path, const Spec& s) {
    ok::Image shape;
    shape.is64 = s.is64;
    shape.little = s.little;
    const bool le = s.little;
    const std::size_t word = s.is64 ? 8 : 4, ehsz = shape.header_size(), phsz = shape.program_size(),
                      shsz = shape.section_size(), dysz = shape.dynamic_size(), symsz = s.is64 ? 24 : 16;
    const auto put_word = [&](Bytes& b, std::size_t at, std::uint64_t v) {
        if (s.is64) okd::put<std::uint64_t>(b, at, v, le); else okd::put<std::uint32_t>(b, at, static_cast<std::uint32_t>(v), le);
    };

    Bytes dynstr{std::byte{0}};
    const auto add_string = [&](const std::string& text) {
        const auto at = dynstr.size();
        for (const char c : text) dynstr.push_back(static_cast<std::byte>(c));
        dynstr.push_back(std::byte{0});
        return at;
    };
    std::vector<std::size_t> neededAt;
    if (s.dynamic) for (const auto& n : s.needed) neededAt.push_back(add_string(n));
    const auto sonameAt = s.soname ? add_string(*s.soname) : 0;
    const auto rpathAt = s.rpath ? add_string(*s.rpath) : 0;
    const auto runpathAt = s.runpath ? add_string(*s.runpath) : 0;
    const auto symAt = add_string("sym");

    const std::size_t count = 1 + (s.interp ? 1 : 0) + 2 + (s.dynamic ? 1 : 0) + (s.note ? 1 : 0) + 1;
    std::size_t cursor = ehsz + count * phsz;
    const auto interpAt = cursor;
    if (s.interp) cursor += s.interp->size() + 1;
    cursor = okd::align_up(cursor, 8);
    const auto symOff = cursor;
    cursor += 2 * symsz;
    const auto strOff = cursor;
    cursor = okd::align_up(cursor + dynstr.size(), 4);
    const auto noteOff = cursor;
    Bytes note;
    if (s.note) {
        note.resize(12 + 8 + 16);
        okd::put<std::uint32_t>(note, 0, 8, le);
        okd::put<std::uint32_t>(note, 4, 16, le);
        okd::put<std::uint32_t>(note, 8, 1, le);
        const std::string_view owner("OPENKAL\0", 8);
        for (std::size_t i = 0; i < 8; ++i) note[12 + i] = static_cast<std::byte>(owner[i]);
        okd::put<std::uint32_t>(note, 20, 1, le);
        okd::put<std::uint32_t>(note, 24, 1, le);
        okd::put<std::uint64_t>(note, 28, 0xf, le);
        cursor += note.size();
    }
    const auto seg0End = cursor;
    const auto o2 = okd::align_up(seg0End, 0x1000);
    const auto vaddr = [&](std::uint64_t off) { return s.base + off + (off >= o2 ? 0x1000 : 0); };

    const std::size_t entries = s.dynamic ? neededAt.size() + (s.soname ? 1 : 0) + (s.rpath ? 1 : 0) + (s.runpath ? 1 : 0) + 4 : 0;
    const std::size_t slots = s.dynamic ? entries + 1 + s.spare : 0;
    const auto dynOff = o2;
    const auto dataOff = dynOff + slots * dysz;
    const auto seg1End = dataOff + 8;

    std::vector<ok::ProgramHeader> program;
    program.push_back({ok::elf::PT_PHDR, ok::elf::PF_R, ehsz, vaddr(ehsz), vaddr(ehsz), count * phsz, count * phsz, 8});
    if (s.interp) program.push_back({ok::elf::PT_INTERP, ok::elf::PF_R, interpAt, vaddr(interpAt), vaddr(interpAt), s.interp->size() + 1, s.interp->size() + 1, 1});
    program.push_back({ok::elf::PT_LOAD, ok::elf::PF_R | ok::elf::PF_X, 0, vaddr(0), vaddr(0), seg0End, seg0End, 0x1000});
    program.push_back({ok::elf::PT_LOAD, ok::elf::PF_R | ok::elf::PF_W, o2, vaddr(o2), vaddr(o2), seg1End - o2, seg1End - o2 + s.bss, 0x1000});
    if (s.dynamic) program.push_back({ok::elf::PT_DYNAMIC, ok::elf::PF_R | ok::elf::PF_W, dynOff, vaddr(dynOff), vaddr(dynOff), slots * dysz, slots * dysz, 8});
    if (s.note) program.push_back({ok::elf::PT_NOTE, ok::elf::PF_R, noteOff, vaddr(noteOff), vaddr(noteOff), note.size(), note.size(), 4});
    program.push_back({0x6474e551, ok::elf::PF_R | ok::elf::PF_W, 0, 0, 0, 0, 0, 16});

    // Section names, then the headers: null, .interp, .dynsym, .dynstr, .dynamic, .shstrtab.
    std::string names("\0", 1);
    std::vector<ok::SectionHeader> sections(1);
    const auto add_section = [&](std::string_view name, std::uint32_t type, std::uint64_t flags, std::uint64_t off, std::uint64_t size, std::uint64_t entsize) {
        ok::SectionHeader h;
        h.name = static_cast<std::uint32_t>(names.size());
        names += std::string(name) + '\0';
        h.type = type; h.flags = flags; h.addr = flags & 2 ? vaddr(off) : 0; h.offset = off; h.size = size; h.addralign = 1; h.entsize = entsize;
        sections.push_back(h);
    };
    if (s.interp) add_section(".interp", ok::elf::SHT_PROGBITS, 2, interpAt, s.interp->size() + 1, 0);
    add_section(".dynsym", 11, 2, symOff, 2 * symsz, symsz);
    add_section(".dynstr", ok::elf::SHT_STRTAB, 2, strOff, dynstr.size(), 0);
    const auto strIndex = sections.size() - 1;
    sections[strIndex - 1].link = static_cast<std::uint32_t>(strIndex);
    if (s.dynamic) { add_section(".dynamic", ok::elf::SHT_DYNAMIC, 3, dynOff, slots * dysz, dysz); sections.back().link = static_cast<std::uint32_t>(strIndex); }
    const auto shstrOff = okd::align_up(seg1End, 8);
    names += ".shstrtab";
    add_section(".shstrtab", ok::elf::SHT_STRTAB, 0, shstrOff, 0, 0);
    sections.back().size = names.size() + 1;
    const auto shoff = okd::align_up(shstrOff + names.size() + 1, 8);

    Bytes file(shoff + sections.size() * shsz);
    file[0] = std::byte{0x7f}; file[1] = std::byte{'E'}; file[2] = std::byte{'L'}; file[3] = std::byte{'F'};
    file[4] = static_cast<std::byte>(s.is64 ? 2 : 1); file[5] = static_cast<std::byte>(le ? 1 : 2); file[6] = std::byte{1};
    okd::put<std::uint16_t>(file, 16, s.type, le);
    okd::put<std::uint16_t>(file, 18, s.machine, le);
    okd::put<std::uint32_t>(file, 20, 1, le);
    put_word(file, 24, vaddr(0) + 0x100);
    put_word(file, s.is64 ? 32 : 28, ehsz);
    put_word(file, s.is64 ? 40 : 32, shoff);
    okd::put<std::uint16_t>(file, s.is64 ? 52 : 40, static_cast<std::uint16_t>(ehsz), le);
    okd::put<std::uint16_t>(file, s.is64 ? 54 : 42, static_cast<std::uint16_t>(phsz), le);
    okd::put<std::uint16_t>(file, s.is64 ? 56 : 44, static_cast<std::uint16_t>(count), le);
    okd::put<std::uint16_t>(file, s.is64 ? 58 : 46, static_cast<std::uint16_t>(shsz), le);
    okd::put<std::uint16_t>(file, s.is64 ? 60 : 48, static_cast<std::uint16_t>(sections.size()), le);
    okd::put<std::uint16_t>(file, s.is64 ? 62 : 50, static_cast<std::uint16_t>(sections.size() - 1), le);
    for (std::size_t i = 0; i < program.size(); ++i) {
        const auto bytes = okd::encode_program(shape, program[i]);
        std::ranges::copy(bytes, file.begin() + static_cast<std::ptrdiff_t>(ehsz + i * phsz));
    }
    if (s.interp) for (std::size_t i = 0; i < s.interp->size(); ++i) file[interpAt + i] = static_cast<std::byte>((*s.interp)[i]);
    okd::put<std::uint32_t>(file, symOff + symsz, static_cast<std::uint32_t>(symAt), le);
    std::ranges::copy(dynstr, file.begin() + static_cast<std::ptrdiff_t>(strOff));
    std::ranges::copy(note, file.begin() + static_cast<std::ptrdiff_t>(noteOff));
    if (s.dynamic) {
        std::vector<ok::DynEntry> dyn;
        for (const auto at : neededAt) dyn.push_back({ok::elf::DT_NEEDED, at});
        if (s.soname) dyn.push_back({ok::elf::DT_SONAME, sonameAt});
        if (s.rpath) dyn.push_back({ok::elf::DT_RPATH, rpathAt});
        if (s.runpath) dyn.push_back({ok::elf::DT_RUNPATH, runpathAt});
        dyn.push_back({ok::elf::DT_STRTAB, vaddr(strOff)});
        dyn.push_back({ok::elf::DT_STRSZ, dynstr.size()});
        dyn.push_back({6, vaddr(symOff)});
        dyn.push_back({11, symsz});
        std::span<std::byte> area(file.data() + dynOff, slots * dysz);
        for (std::size_t i = 0; i < dyn.size(); ++i) okd::encode_dynamic(shape, area, i, dyn[i]);
    }
    std::ranges::copy(std::as_bytes(std::span(names.data(), names.size() + 1)), file.begin() + static_cast<std::ptrdiff_t>(shstrOff));
    for (std::size_t i = 0; i < sections.size(); ++i)
        std::ranges::copy(okd::encode_section(shape, sections[i]), file.begin() + static_cast<std::ptrdiff_t>(shoff + i * shsz));
    for (const char c : s.trailing) file.push_back(static_cast<std::byte>(c));

    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    return path;
}

Bytes bytes_of(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), {});
    Bytes out(raw.size());
    std::memcpy(out.data(), raw.data(), raw.size());
    return out;
}

bool good(const std::expected<ok::Outcome, ok::Error>& done) {
    if (!done) std::cerr << "edit failed: " << done.error().text() << '\n';
    return static_cast<bool>(done);
}

ok::Edits interpreter(std::string path) { ok::Edits e; e.interpreter = std::move(path); return e; }
ok::Edits rpath(ok::RpathEdit::Mode mode, std::string value = {}, bool force = false, bool shrink = false) {
    ok::Edits e;
    e.rpath = ok::RpathEdit{mode, std::move(value), force, shrink};
    return e;
}

const std::string kLong = "/store/xim-x-glibc/2.39.0/lib64/a-directory-long-enough/ld-linux-x86-64.so.2";

}  // namespace

// What is read is what was built, in every class and byte order.
UTest Okelf__ReadsEveryClassAndByteOrder{"Okelf.ReadsEveryClassAndByteOrder", tag{"area:okelf"}, clause{"OKELF-READ"}, [] {
    Tmp tmp;
    for (const auto [is64, le] : kVariants) {
        const auto file = make(tmp.root / "f", {.is64 = is64, .little = le, .runpath = "/a:/b", .soname = "libx.so.1", .needed = {"libz.so.1", "libc.so.6"}});
        const auto facts = ok::inspect(file);
        expect(fatal(static_cast<bool>(facts))) << (facts ? "" : facts.error().text());
        expect(eq(facts->interpreter, "/lib64/ld-linux-x86-64.so.2"));
        expect(eq(facts->needed, (std::vector<std::string>{"libz.so.1", "libc.so.6"})));
        expect(eq(*facts->runpath, "/a:/b"));
        expect(eq(*facts->soname, "libx.so.1"));
        expect(eq(facts->bits, is64 ? 64 : 32));
        expect(eq(static_cast<bool>(facts->little), le));
        expect(!static_cast<bool>(facts->ok));
    }
}};

// A value that is not longer than the old one, strings already in the table, and entries that fit:
// no segment changes and the file keeps its size.
UTest Okelf__WhatFitsIsWrittenInPlace{"Okelf.WhatFitsIsWrittenInPlace", tag{"area:okelf"}, clause{"OKELF-INPLACE"}, [] {
    Tmp tmp;
    for (const auto [is64, le] : kVariants) {
        const auto file = make(tmp.root / "f", {.is64 = is64, .little = le, .rpath = "/old/rpath", .needed = {"libz.so.1", "libc.so.6"}});
        const auto size = fs::file_size(file);
        auto done = ok::edit(file, interpreter("/lib/ld.so"));
        expect(fatal(static_cast<bool>(done))) << (done ? "" : done.error().text());
        expect(static_cast<bool>(done->way == ok::Way::in_place));
        expect(eq(ok::inspect(file)->interpreter, "/lib/ld.so"));
        expect(eq(fs::file_size(file), size));

        // The tag changes and nothing else: DT_RPATH to DT_RUNPATH over the string it already has.
        done = ok::edit(file, rpath(ok::RpathEdit::Mode::set, "/old/rpath"));
        expect(fatal(static_cast<bool>(done)));
        expect(static_cast<bool>(done->way == ok::Way::in_place));
        auto facts = ok::inspect(file);
        expect(!static_cast<bool>(facts->rpath));
        expect(eq(*facts->runpath, "/old/rpath"));

        // A removal moves the entries after it forward.
        ok::Edits drop;
        drop.remove_needed = {"libz.so.1"};
        done = ok::edit(file, drop);
        expect(fatal(static_cast<bool>(done)));
        expect(static_cast<bool>(done->way == ok::Way::in_place));
        expect(eq(ok::inspect(file)->needed, (std::vector<std::string>{"libc.so.6"})));
        expect(eq(fs::file_size(file), size));
    }
}};

// What does not fit goes to a segment after the last; nothing that exists moves.
UTest Okelf__WhatDoesNotFitGoesToASegmentAfterTheLast{"Okelf.WhatDoesNotFitGoesToASegmentAfterTheLast", tag{"area:okelf"}, clause{"OKELF-NEWSEG"}, [] {
    Tmp tmp;
    for (const auto [is64, le] : kVariants) {
        for (const auto base : {std::uint64_t{0}, std::uint64_t{0x400000}}) {
            const auto file = make(tmp.root / "f", {.is64 = is64, .little = le, .type = base ? ok::elf::ET_EXEC : ok::elf::ET_DYN, .base = base, .runpath = "$ORIGIN"});
            const auto before = ok::load(file);
            const auto original = bytes_of(file);
            ok::Edits edits = interpreter(kLong);
            edits.rpath = ok::RpathEdit{ok::RpathEdit::Mode::set, "/store/a/lib:/store/b/lib", false};
            edits.soname = "libnew.so.9";
            edits.add_needed = {"libfirst.so"};
            const auto done = ok::edit(file, edits);
            expect(fatal(static_cast<bool>(done))) << (done ? "" : done.error().text());
            expect(static_cast<bool>(done->way == ok::Way::new_segment));

            const auto after = ok::load(file);
            expect(fatal(static_cast<bool>(after)));
            expect(eq(after->program.size(), before->program.size() + 1));
            // The added segment: last of the loadable ones, read-write, 64 KiB aligned, and placed the
            // way the first one is (address minus offset), which a kernel before 5.18 relies on.
            const auto added = *std::ranges::find_last_if(after->program, [](const auto& p) { return p.type == ok::elf::PT_LOAD; }).begin();
            expect(eq(added.flags, ok::elf::PF_R | ok::elf::PF_W));
            expect(eq(added.align, 0x10000u));
            expect(eq(added.offset % 0x10000, 0u));
            expect(eq(added.vaddr - added.offset, base));
            expect(ge(added.offset, original.size()));
            // The loadable segments that were there are as they were.
            for (const auto& p : before->program)
                if (p.type == ok::elf::PT_LOAD)
                    expect(static_cast<bool>(std::ranges::any_of(after->program, [&](const auto& q) {
                        return q.type == p.type && q.offset == p.offset && q.vaddr == p.vaddr && q.filesz == p.filesz && q.memsz == p.memsz;
                    })));
            // The bytes of the file that were there differ only in the header and in section headers.
            const auto now = bytes_of(file);
            for (std::size_t i = 0; i < original.size(); ++i)
                if (original[i] != now[i])
                    expect(static_cast<bool>(i < before->header_size() || i >= before->shoff)) << "byte " << i << " changed";

            const auto facts = ok::inspect(file);
            expect(eq(facts->interpreter, kLong));
            expect(eq(*facts->runpath, "/store/a/lib:/store/b/lib"));
            expect(eq(*facts->soname, "libnew.so.9"));
            expect(eq(facts->needed, (std::vector<std::string>{"libfirst.so", "libc.so.6"})));
            // The old table's strings are where they were: a name offset taken before still reads.
            expect(eq(after->string(1), before->string(1)));
            // The sections name the new places.
            expect(static_cast<bool>(std::ranges::any_of(after->sections, [&](const auto& sec) {
                return sec.type == ok::elf::SHT_PROGBITS && sec.offset == after->program[*after->interpHeader].offset;
            })));
            expect(!static_cast<bool>(okd::structure_problem(*after, *before)));
        }
    }
}};

UTest Okelf__TheSearchPathOperations{"Okelf.TheSearchPathOperations", tag{"area:okelf"}, clause{"OKELF-RPATH"}, [] {
    using Mode = ok::RpathEdit::Mode;
    Tmp tmp;
    for (const auto [is64, le] : kVariants) {
        const auto file = make(tmp.root / "f", {.is64 = is64, .little = le, .rpath = "/one:/two"});
        const auto read = [&] { return ok::inspect(file).value(); };

        // add: the directories not yet present, after the present ones.
        expect(good(ok::edit(file, rpath(Mode::add, "/two:/three"))));
        expect(eq(*read().runpath, "/one:/two:/three"));
        expect(!static_cast<bool>(read().rpath));   // one tag stays: the loader's DT_RUNPATH

        // set, forced: exactly one tag, DT_RPATH, whatever the file had.
        expect(good(ok::edit(file, rpath(Mode::set, "/forced/lib", true))));
        expect(eq(*read().rpath, "/forced/lib"));
        expect(!static_cast<bool>(read().runpath));
        expect(good(ok::edit(file, rpath(Mode::set, "/plain/lib"))));
        expect(eq(*read().runpath, "/plain/lib"));
        expect(!static_cast<bool>(read().rpath));

        // shrink: a directory stays when it holds a library the file needs, for the same machine.
        const auto here = make(tmp.root / "keep/libneeded.so.1", {.is64 = is64, .little = le, .interp = std::nullopt});
        fs::create_directories(tmp.root / "empty");
        expect(good(ok::edit(file, [&] { ok::Edits e; e.add_needed = {"libneeded.so.1"}; return e; }())));
        expect(good(ok::edit(file, rpath(Mode::set, tmp.root.string() + "/empty:$ORIGIN/keep:/missing", false, true))));
        expect(eq(*read().runpath, "$ORIGIN/keep"));

        // remove: neither tag.
        expect(good(ok::edit(file, rpath(Mode::remove))));
        expect(!static_cast<bool>(read().runpath) && !static_cast<bool>(read().rpath));
        (void)here;
    }
}};

UTest Okelf__NeededAndSoname{"Okelf.NeededAndSoname", tag{"area:okelf"}, clause{"OKELF-NEEDED"}, [] {
    Tmp tmp;
    for (const auto [is64, le] : kVariants) {
        const auto file = make(tmp.root / "f", {.is64 = is64, .little = le, .needed = {"liba.so", "libb.so"}});
        ok::Edits edits;
        edits.add_needed = {"libx.so", "liby.so"};
        edits.remove_needed = {"liba.so"};
        edits.replace_needed = {{"libb.so", "libb.so.2"}};
        edits.soname = "libmine.so.3";
        expect(good(ok::edit(file, edits)));
        const auto facts = ok::inspect(file);
        expect(eq(facts->needed, (std::vector<std::string>{"libx.so", "liby.so", "libb.so.2"})));
        expect(eq(*facts->soname, "libmine.so.3"));
        // A soname that exists is replaced, not added twice.
        ok::Edits again;
        again.soname = "libmine.so.4";
        expect(good(ok::edit(file, again)));
        expect(eq(*ok::inspect(file)->soname, "libmine.so.4"));
        expect(eq(std::ranges::count(ok::load(file)->dynamic, ok::elf::DT_SONAME, &ok::DynEntry::tag), 1));
    }
}};

UTest Okelf__AnEditAlreadyMadeChangesNothing{"Okelf.AnEditAlreadyMadeChangesNothing", tag{"area:okelf"}, clause{"OKELF-IDEMPOTENT"}, [] {
    Tmp tmp;
    const auto file = make(tmp.root / "f", {.runpath = "$ORIGIN"});
    ok::Edits edits = interpreter(kLong);
    edits.rpath = ok::RpathEdit{ok::RpathEdit::Mode::set, "/store/a/lib", false};
    expect(good(ok::edit(file, edits)));
    const auto once = bytes_of(file);
    const auto again = ok::edit(file, edits);
    expect(fatal(static_cast<bool>(again)));
    expect(static_cast<bool>(again->way == ok::Way::unchanged));
    expect(static_cast<bool>(bytes_of(file) == once));
    expect(static_cast<bool>(ok::edit(file, ok::Edits{})->way == ok::Way::unchanged));
}};

UTest Okelf__SpareEntriesAreUsedBeforeAnythingMoves{"Okelf.SpareEntriesAreUsedBeforeAnythingMoves", tag{"area:okelf"}, clause{"OKELF-INPLACE"}, [] {
    Tmp tmp;
    const auto file = make(tmp.root / "f", {.needed = {"libz.so.1"}, .spare = 2});
    ok::Edits edits;
    edits.add_needed = {"libc.so.6"};   // a string the table has? no: appended, so the table moves
    const auto first = ok::edit(file, edits);
    expect(fatal(static_cast<bool>(first)));
    expect(static_cast<bool>(first->way == ok::Way::new_segment));
    // The segment the first edit added has spare entries: the next fits the dynamic section there.
    ok::Edits drop;
    drop.remove_needed = {"libc.so.6"};
    expect(static_cast<bool>(ok::edit(file, drop)->way == ok::Way::in_place));
}};

// A file that cannot be written well is not written, and says why; it is as it was.
UTest Okelf__WhatCannotBeWrittenIsRefusedAndLeftAsItWas{"Okelf.WhatCannotBeWrittenIsRefusedAndLeftAsItWas", tag{"area:okelf"}, clause{"OKELF-REFUSE"}, [] {
    Tmp tmp;
    const auto refused = [&](const fs::path& file, const ok::Edits& edits, std::string_view reason) {
        const auto before = bytes_of(file);
        const auto done = ok::edit(file, edits);
        expect(fatal(!static_cast<bool>(done)));
        expect(static_cast<bool>(done.error().text().find(reason) != std::string::npos)) << done.error().text();
        expect(static_cast<bool>(bytes_of(file) == before));
        std::size_t siblings = 0;
        for (const auto& entry : fs::directory_iterator(file.parent_path())) { (void)entry; ++siblings; }
        expect(eq(siblings, std::size_t{1})) << "a temporary file was left behind";
    };
    const auto where = [&](std::string name) { fs::create_directories(tmp.root / name); return tmp.root / name / "f"; };

    refused(make(where("trailing"), {.trailing = "PAYLOAD-OF-AN-ARCHIVE"}), interpreter(kLong), "data after its ELF structures");
    refused(make(where("bss"), {.bss = 1ull << 30}), interpreter(kLong), "bss");
    refused(make(where("static"), {.interp = std::nullopt, .dynamic = false}), rpath(ok::RpathEdit::Mode::set, "/a"), "no dynamic section");
    refused(make(where("nointerp"), {.interp = std::nullopt}), interpreter("/lib/ld.so"), "no interpreter");
    refused(make(where("image"), {.note = true}), interpreter(kLong), "ok image");
    const auto text = where("text");
    tk::write_file(text, "#!/bin/sh\n");
    refused(text, interpreter("/x"), "not an ELF");

    // Data that is only zero padding after the structures is not data.
    const auto padded = make(where("padded"), {.trailing = std::string(100, '\0')});
    expect(good(ok::edit(padded, interpreter(kLong))));
}};

UTest Okelf__AnOkImageIsReadAndNotWritten{"Okelf.AnOkImageIsReadAndNotWritten", tag{"area:okelf"}, clause{"OKELF-OK-IMAGE"}, [] {
    Tmp tmp;
    const auto file = make(tmp.root / "image.oke", {.interp = std::nullopt, .note = true, .dynamic = true});
    const auto facts = ok::inspect(file);
    expect(fatal(static_cast<bool>(facts)));
    expect(fatal(static_cast<bool>(facts->ok)));
    expect(eq(facts->ok->major, 1u));
    expect(eq(facts->ok->interfaces, 0xfu));
    expect(!static_cast<bool>(facts->ok->signature));
    const auto done = ok::edit(file, rpath(ok::RpathEdit::Mode::set, "/a"));
    expect(!static_cast<bool>(done));
}};

// The check is on the written file: a file that does not read as asked is not put in place.
UTest Okelf__AFileThatDoesNotReadAsAskedIsNotPutInPlace{"Okelf.AFileThatDoesNotReadAsAskedIsNotPutInPlace", tag{"area:okelf"}, clause{"OKELF-CHECKED"}, [] {
    Tmp tmp;
    const auto file = make(tmp.root / "f", {.runpath = "$ORIGIN"});
    const auto image = ok::load(file);
    auto patch = okd::plan(*image, file, interpreter(kLong));
    expect(fatal(static_cast<bool>(patch)));
    const auto copy = okd::write_copy(file, *patch);
    expect(fatal(static_cast<bool>(copy)));
    expect(static_cast<bool>(okd::verify(*copy, file, *image, patch->expect)));
    auto wrong = patch->expect;
    wrong.needed.push_back("libnot.so");
    expect(!static_cast<bool>(okd::verify(*copy, file, *image, wrong)));
    wrong = patch->expect;
    wrong.interpreter = "/elsewhere";
    expect(!static_cast<bool>(okd::verify(*copy, file, *image, wrong)));
    // A copy whose structure is broken (its header names a table that is not in a segment).
    auto damaged = bytes_of(*copy);
    okd::put<std::uint64_t>(damaged, 32, 8, true);
    std::ofstream(*copy, std::ios::binary).write(reinterpret_cast<const char*>(damaged.data()), static_cast<std::streamsize>(damaged.size()));
    expect(!static_cast<bool>(okd::verify(*copy, file, *image, patch->expect)));
    std::error_code ec;
    fs::remove(*copy, ec);
}};

UTest Okelf__ManyFilesAtOnce{"Okelf.ManyFilesAtOnce", tag{"area:okelf"}, clause{"OKELF-MANY"}, [] {
    Tmp tmp;
    std::vector<ok::Job> jobs;
    for (int i = 0; i < 40; ++i)
        jobs.push_back({make(tmp.root / std::format("f{}", i), {.runpath = "$ORIGIN"}), interpreter(kLong + std::to_string(i))});
    jobs.push_back({tmp.root / "missing", interpreter("/x")});
    const auto results = ok::edit_many(jobs, 8);
    expect(fatal(eq(results.size(), jobs.size())));
    for (std::size_t i = 0; i < 40; ++i) {
        expect(static_cast<bool>(results[i])) << (results[i] ? "" : results[i].error().text());
        expect(eq(ok::inspect(jobs[i].file)->interpreter, kLong + std::to_string(i)));
    }
    expect(!static_cast<bool>(results[40]));
}};

// The host's own program, started through the interpreter a rewrite moved: what the loader reads of a
// file with a new segment is what this module assumed it reads.
UTest Okelf__AProgramOfTheHostRunsAfterItsInterpreterMoves{"Okelf.AProgramOfTheHostRunsAfterItsInterpreterMoves", tag{"area:okelf"}, [] {
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "an ELF program starts on Linux").str());
    Tmp tmp;
    const auto program = fs::path("/bin/true");
    const auto facts = ok::inspect(program);
    if (!facts || facts->interpreter.empty() || !fs::exists(facts->interpreter) || facts->little == false)
        skip((std::ostringstream{} << "the host's /bin/true is not a dynamic program with a loader").str());
    const auto loader = tmp.root / "a/long/directory/name/that/is/longer/than/the/loader/it/replaces/ld.so";
    fs::create_directories(loader.parent_path());
    fs::copy_file(fs::canonical(facts->interpreter), loader);
    const auto copy = tmp.root / "true";
    fs::copy_file(program, copy);
    ok::Edits edits = interpreter(loader.string());
    edits.rpath = ok::RpathEdit{ok::RpathEdit::Mode::set, "/nowhere/a-directory-that-does-not-exist", false};
    const auto done = ok::edit(copy, edits);
    expect(fatal(static_cast<bool>(done))) << (done ? "" : done.error().text());
    expect(static_cast<bool>(done->way == ok::Way::new_segment));
    const auto ran = tk::run({.argv = {copy.string()}, .env = {}});
    expect(eq(ran.exit_code, 0)) << ran.transcript();
}};

// Where a patchelf is named, the same rewrites by it and by this module read the same, field by field.
UTest Okelf__ReadsWhatPatchelfWrites{"Okelf.ReadsWhatPatchelfWrites", tag{"area:okelf"}, [] {
    const char* oracle = std::getenv("OKELF_PATCHELF");
    if (!oracle) skip((std::ostringstream{} << "set OKELF_PATCHELF to a patchelf to compare against").str());
    const auto program = fs::path("/bin/true");
    const auto host = ok::inspect(program);
    if (!host || host->interpreter.empty()) skip((std::ostringstream{} << "no dynamic program at /bin/true").str());
    Tmp tmp;
    const auto theirs = tmp.root / "theirs", ours = tmp.root / "ours";
    fs::copy_file(program, theirs);
    fs::copy_file(program, ours);
    const std::string long_interp = (tmp.root / "a/long/loader/path/that/needs/room/ld.so").string();
    const std::string path = "/store/one/lib:/store/two/lib";
    const auto sh = [&](std::string command) { return tk::run({.argv = {"/bin/sh", "-c", std::move(command)}, .env = {}}); };
    const auto q = [&](const fs::path& p) { return "'" + p.string() + "'"; };
    for (const std::string command : {
             std::format("'{}' --set-interpreter '{}' {}", oracle, long_interp, q(theirs)),
             std::format("'{}' --set-rpath '{}' {}", oracle, path, q(theirs)),
             std::format("'{}' --add-needed libextra.so.1 {}", oracle, q(theirs)),
             std::format("'{}' --set-soname libme.so.1 {}", oracle, q(theirs))}) {
        const auto result = sh(command);
        expect(fatal(eq(result.exit_code, 0))) << result.transcript();
    }
    ok::Edits edits = interpreter(long_interp);
    edits.rpath = ok::RpathEdit{ok::RpathEdit::Mode::set, path, false, false};
    edits.add_needed = {"libextra.so.1"};
    edits.soname = "libme.so.1";
    const auto done = ok::edit(ours, edits);
    expect(fatal(static_cast<bool>(done))) << (done ? "" : done.error().text());
    const auto a = ok::inspect(theirs), b = ok::inspect(ours);
    expect(fatal(static_cast<bool>(a) && static_cast<bool>(b)));
    expect(eq(b->interpreter, a->interpreter));
    expect(eq(b->runpath.value_or("-"), a->runpath.value_or("-")));
    expect(eq(b->rpath.value_or("-"), a->rpath.value_or("-")));
    expect(eq(b->soname.value_or("-"), a->soname.value_or("-")));
    expect(eq(b->needed, a->needed));
    const auto printed = sh(std::format("'{}' --print-rpath {} && '{}' --print-needed {}", oracle, q(ours), oracle, q(ours)));
    expect(eq(printed.exit_code, 0)) << "patchelf cannot read what this wrote: " << printed.transcript();
}};

// A corpus of real programs and libraries (OKELF_CORPUS: a directory, e.g. a home's payload store):
// each one is copied, its interpreter and search path rewritten the way an install does, and the
// result must load -- `<loader> --list` answers as it did for the original. The counts of the ways
// taken, and every refusal with its reason, are printed (design 2026-12-14, V49).
UTest Okelf__RewritesACorpusAndTheResultLoads{"Okelf.RewritesACorpusAndTheResultLoads", tag{"area:okelf"}, [] {
    const char* corpus = std::getenv("OKELF_CORPUS");
    if (!corpus) skip((std::ostringstream{} << "set OKELF_CORPUS to a directory of real ELF files").str());
    if constexpr (!tk::is_linux) skip((std::ostringstream{} << "an ELF file loads on Linux").str());
    Tmp tmp;
    const std::size_t limit = std::getenv("OKELF_LIMIT") ? std::stoul(std::getenv("OKELF_LIMIT")) : 400;
    std::map<std::string, fs::path> loaders;   // original interpreter -> a copy at a long path
    std::size_t unchanged = 0, in_place = 0, moved = 0, refused = 0, loads = 0, broken = 0, seen = 0;
    std::chrono::steady_clock::duration spent{};
    std::map<std::string, std::size_t> reasons;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(corpus, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator() && seen < limit; it.increment(ec)) {
        if (ec) break;
        if (!it->is_regular_file(ec) || it->is_symlink(ec) || !ok::is_elf(it->path())) continue;
        if (std::getenv("OKELF_MAX_BYTES") && it->file_size(ec) > std::stoull(std::getenv("OKELF_MAX_BYTES"))) continue;
        const auto before = ok::inspect(it->path());
        if (!before || before->ok || before->bits != 64) continue;
        ++seen;
        const auto copy = tmp.root / std::format("c{}", seen);
        fs::copy_file(it->path(), copy);
        ok::Edits edits;
        fs::path loader;
        if (!before->interpreter.empty() && fs::exists(before->interpreter)) {
            auto& at = loaders[before->interpreter];
            if (at.empty()) {
                at = tmp.root / std::format("a/long/path/for/a/loader/of/the/store/{}/ld.so", loaders.size());
                fs::create_directories(at.parent_path());
                fs::copy_file(fs::canonical(before->interpreter), at);
            }
            loader = at;
            edits.interpreter = at.string();
        }
        edits.rpath = ok::RpathEdit{ok::RpathEdit::Mode::set, "/a/very/long/store/path/lib:/another/very/long/store/path/lib64", false};
        const auto began = std::chrono::steady_clock::now();
        const auto done = ok::edit(copy, edits);
        spent += std::chrono::steady_clock::now() - began;
        if (!done) {
            ++refused;
            ++reasons[done.error().reason.substr(0, 60)];
            if (done.error().reason.find("no dynamic section") == std::string::npos)
                std::cerr << "refused: " << it->path() << ": " << done.error().reason << '\n';
            continue;
        }
        (done->way == ok::Way::unchanged ? unchanged : done->way == ok::Way::in_place ? in_place : moved)++;
        if (loader.empty()) continue;
        // The original and the copy are listed by the same loader. The copy's search path does not
        // exist, so a library may now be missing, and that answer (127, "cannot open shared object
        // file") is a loader that read the file and went on to look for libraries. Any other answer
        // -- a signal, a refused segment, a bad header -- is a file that does not load.
        const auto original = tk::run({.argv = {loader.string(), "--list", it->path().string()}, .env = {}});
        if (original.exit_code != 0) continue;
        const auto listed = tk::run({.argv = {loader.string(), "--list", copy.string()}, .env = {}});
        const bool reached = listed.exit_code == 0
                             || (listed.exit_code == 127 && (listed.err.find("error while loading shared libraries") != std::string::npos
                                                             || listed.err.find("symbol lookup error") != std::string::npos))
                             || listed.err.find("version `") != std::string::npos;
        if (reached) ++loads;
        else {
            ++broken;
            std::cerr << "does not load: " << it->path() << "\n" << listed.transcript() << '\n';
        }
        fs::remove(copy, ec);
    }
    std::cerr << std::format("corpus: {} files, {} unchanged, {} in place, {} new segment, {} refused; {} load, {} do not\n",
                             seen, unchanged, in_place, moved, refused, loads, broken);
    std::cerr << std::format("edits: {:.2f} ms a file on average, {} files\n",
                             std::chrono::duration<double, std::milli>(spent).count() / std::max<std::size_t>(seen, 1), seen);
    for (const auto& [reason, n] : reasons) std::cerr << std::format("  refused x{}: {}\n", n, reason);
    expect(eq(broken, std::size_t{0}));
    expect(gt(seen, std::size_t{0}));
}};

// A library is mapped segment by segment, so its new segment goes right after the last, however
// large its .bss; a program the kernel starts keeps the first segment's difference of address and
// offset, which is why one with a large .bss is refused.
UTest Okelf__ALibraryWithALargeBssIsNotPadded{"Okelf.ALibraryWithALargeBssIsNotPadded", tag{"area:okelf"}, clause{"OKELF-NEWSEG"}, [] {
    Tmp tmp;
    for (const auto [is64, le] : kVariants) {
        const auto lib = make(tmp.root / "lib.so", {.is64 = is64, .little = le, .interp = std::nullopt, .bss = 1ull << 28});
        const auto size = fs::file_size(lib);
        const auto done = ok::edit(lib, rpath(ok::RpathEdit::Mode::set, "/store/a-long-directory/lib"));
        expect(fatal(static_cast<bool>(done))) << (done ? "" : done.error().text());
        expect(static_cast<bool>(done->way == ok::Way::new_segment));
        expect(lt(fs::file_size(lib), size + 0x30000));
        const auto after = ok::load(lib);
        expect(!static_cast<bool>(okd::structure_problem(*after, *after)));
        expect(eq(*ok::inspect(lib)->runpath, "/store/a-long-directory/lib"));
    }
}};
