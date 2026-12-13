// Where the new bytes go.
//
// Given the structure of a file and what is asked of it, this decides the bytes to write and where,
// without touching the file. The first workable way is taken:
//
//   1. IN PLACE. The new interpreter is no longer than the old; every string the dynamic section
//      needs already is in the dynamic string table (a string is found anywhere in it, as the tail
//      of a longer one too); the entries fit the dynamic segment, a removal moving those after it
//      forward, a flip of DT_RUNPATH and DT_RPATH changing a tag. No segment changes. A new string
//      is never written over an old one: linkers share the tails of strings, and the old one may be
//      the end of another.
//
//   2. A NEW SEGMENT. What does not fit is written in a read-write PT_LOAD appended after the last
//      one: the moved program header table (one entry more, for the segment, placed after the last
//      PT_LOAD), the dynamic section where it must grow, the dynamic string table rebuilt with the
//      old strings first and unchanged (every offset into it stays valid: the symbols, the version
//      tables), and the interpreter where it no longer fits. PT_PHDR, PT_INTERP, PT_DYNAMIC, DT_STRTAB,
//      DT_STRSZ and the section headers of `.interp`, `.dynamic` and `.dynstr` name the new places.
//      The segment is read-write because the loader writes into `.dynamic` (DT_DEBUG; the relocation
//      of its pointers by loaders before glibc 2.35). Its address is congruent to its offset the way
//      the file's first segment's is, so a kernel before 5.18, which finds the program header table by
//      the first segment, finds the moved one; and it is aligned to 64 KiB, the largest page of the
//      systems this runs on.
//
//   3. REFUSED. A file with data after its ELF structures, one whose segments are not placed the way
//      the loader needs, or one that would grow past what is reasonable is not written, and the
//      reason is the answer.
//
// Nothing that exists moves: no section, no segment, no address of code or data. That is where
// patchelf breaks Go programs -- to make room it shifts the file's contents, and the Go linker has
// written the relations between segments into its own metadata.
export module luban.okelf:layout;

import std;
import :file;
import :read;
import :edit;

export namespace luban::okelf::detail {

struct Write {
    std::uint64_t offset{};
    Bytes bytes;
};

// What the file must read as once written: checked after the write, before the file is replaced.
struct Expect {
    std::string interpreter;
    std::vector<std::string> needed;
    std::optional<std::string> soname;
    std::optional<std::pair<std::string, std::uint64_t>> search;   // the string and its tag
};

struct Patch {
    Way way{Way::unchanged};
    std::vector<Write> writes;       // over bytes the file has
    std::uint64_t appendAt{0};       // where the new segment starts (a multiple of 64 KiB), when there is one
    Bytes append;
    Expect expect;
};

constexpr std::uint64_t kSegmentAlign = 0x10000;
constexpr std::uint64_t kMaxPadding = 64ull << 20;   // zeros a bss may cost before the new segment
constexpr std::size_t kSpareSlots = 3;               // DT_NULLs left after a moved dynamic section

inline Bytes encode_program(const Image& img, const ProgramHeader& p) {
    Bytes out(img.program_size());
    const bool le = img.little;
    put<std::uint32_t>(out, 0, p.type, le);
    if (img.is64) {
        put<std::uint32_t>(out, 4, p.flags, le);
        put<std::uint64_t>(out, 8, p.offset, le);
        put<std::uint64_t>(out, 16, p.vaddr, le);
        put<std::uint64_t>(out, 24, p.paddr, le);
        put<std::uint64_t>(out, 32, p.filesz, le);
        put<std::uint64_t>(out, 40, p.memsz, le);
        put<std::uint64_t>(out, 48, p.align, le);
    } else {
        put<std::uint32_t>(out, 4, static_cast<std::uint32_t>(p.offset), le);
        put<std::uint32_t>(out, 8, static_cast<std::uint32_t>(p.vaddr), le);
        put<std::uint32_t>(out, 12, static_cast<std::uint32_t>(p.paddr), le);
        put<std::uint32_t>(out, 16, static_cast<std::uint32_t>(p.filesz), le);
        put<std::uint32_t>(out, 20, static_cast<std::uint32_t>(p.memsz), le);
        put<std::uint32_t>(out, 24, p.flags, le);
        put<std::uint32_t>(out, 28, static_cast<std::uint32_t>(p.align), le);
    }
    return out;
}

inline Bytes encode_section(const Image& img, const SectionHeader& s) {
    Bytes out(img.section_size());
    const bool le = img.little;
    put<std::uint32_t>(out, 0, s.name, le);
    put<std::uint32_t>(out, 4, s.type, le);
    if (img.is64) {
        put<std::uint64_t>(out, 8, s.flags, le);
        put<std::uint64_t>(out, 16, s.addr, le);
        put<std::uint64_t>(out, 24, s.offset, le);
        put<std::uint64_t>(out, 32, s.size, le);
        put<std::uint32_t>(out, 40, s.link, le);
        put<std::uint32_t>(out, 44, s.info, le);
        put<std::uint64_t>(out, 48, s.addralign, le);
        put<std::uint64_t>(out, 56, s.entsize, le);
    } else {
        put<std::uint32_t>(out, 8, static_cast<std::uint32_t>(s.flags), le);
        put<std::uint32_t>(out, 12, static_cast<std::uint32_t>(s.addr), le);
        put<std::uint32_t>(out, 16, static_cast<std::uint32_t>(s.offset), le);
        put<std::uint32_t>(out, 20, static_cast<std::uint32_t>(s.size), le);
        put<std::uint32_t>(out, 24, s.link, le);
        put<std::uint32_t>(out, 28, s.info, le);
        put<std::uint32_t>(out, 32, static_cast<std::uint32_t>(s.addralign), le);
        put<std::uint32_t>(out, 36, static_cast<std::uint32_t>(s.entsize), le);
    }
    return out;
}

inline void encode_dynamic(const Image& img, std::span<std::byte> out, std::size_t slot, const DynEntry& e) {
    const auto width = img.dynamic_size();
    if (img.is64) {
        put<std::uint64_t>(out, slot * width, e.tag, img.little);
        put<std::uint64_t>(out, slot * width + 8, e.value, img.little);
    } else {
        put<std::uint32_t>(out, slot * width, static_cast<std::uint32_t>(e.tag), img.little);
        put<std::uint32_t>(out, slot * width + 4, static_cast<std::uint32_t>(e.value), img.little);
    }
}

// A dynamic entry that holds the offset of a string.
inline bool names_string(std::uint64_t tag) {
    return tag == elf::DT_NEEDED || tag == elf::DT_SONAME || tag == elf::DT_RPATH || tag == elf::DT_RUNPATH;
}

inline std::vector<std::string> split_colon(std::string_view joined) {
    std::vector<std::string> out;
    for (const auto part : std::views::split(joined, ':'))
        if (std::string_view entry(part.begin(), part.end()); !entry.empty()) out.emplace_back(entry);
    return out;
}

inline std::string join_colon(const std::vector<std::string>& parts) {
    std::string out;
    for (const auto& part : parts) out += (out.empty() ? "" : ":") + part;
    return out;
}

// Where `text` is in the string table: anywhere, as a whole string or the tail of a longer one.
inline std::optional<std::uint64_t> find_string(const std::vector<char>& table, std::string_view text) {
    std::string needle(text);
    needle.push_back('\0');
    const auto at = std::search(table.begin(), table.end(), needle.begin(), needle.end());
    if (at == table.end()) return std::nullopt;
    return static_cast<std::uint64_t>(at - table.begin());
}

// The directories of a search path that hold one of the libraries a file needs, for the same machine.
inline std::string shrink_search(const std::string& current, const std::vector<std::string>& needed,
                                 const Image& img, const std::filesystem::path& file) {
    const auto origin = file.parent_path().string();
    std::vector<std::string> kept;
    for (const auto& part : split_colon(current)) {
        std::string expanded = part;
        for (const std::string_view key : {"${ORIGIN}", "$ORIGIN"})
            for (auto at = expanded.find(key); at != std::string::npos; at = expanded.find(key, at + origin.size()))
                expanded.replace(at, key.size(), origin);
        const bool holds = std::ranges::any_of(needed, [&](const std::string& name) {
            const auto candidate = std::filesystem::path(expanded) / name;
            std::error_code ec;
            if (!std::filesystem::is_regular_file(candidate, ec)) return false;
            const auto other = read(candidate);
            return other && other->machine == img.machine && other->bits == (img.is64 ? 64 : 32);
        });
        if (holds) kept.push_back(part);
    }
    return join_colon(kept);
}

struct Slot {
    std::uint64_t tag{};
    std::uint64_t value{};
    std::optional<std::string> text;   // a string not yet placed in the table
};

// The text of an entry: the string it will have, or the one it has.
inline std::string text_of(const Image& img, const Slot& slot) {
    return slot.text ? *slot.text : img.string(slot.value);
}

// The dynamic entries after the edits: needed libraries replaced, removed and added in front, the
// soname, the search path. Strings are not placed yet.
inline void edit_slots(const Image& img, const std::filesystem::path& file, const Edits& edits, std::vector<Slot>& slots) {
    for (auto& slot : slots) {
        if (slot.tag != elf::DT_NEEDED) continue;
        const auto name = text_of(img, slot);
        for (const auto& change : edits.replace_needed)
            if (name == change.first) slot.text = change.second;
    }
    std::erase_if(slots, [&](const Slot& s) {
        return s.tag == elf::DT_NEEDED && std::ranges::contains(edits.remove_needed, text_of(img, s));
    });
    for (std::size_t i = edits.add_needed.size(); i-- > 0;) {
        const auto& name = edits.add_needed[i];
        const bool present = std::ranges::any_of(slots, [&](const Slot& s) { return s.tag == elf::DT_NEEDED && text_of(img, s) == name; });
        if (present) continue;
        Slot added;
        added.tag = elf::DT_NEEDED;
        added.text = name;
        slots.insert(slots.begin(), std::move(added));
    }
    if (edits.soname) {
        const auto at = std::ranges::find(slots, elf::DT_SONAME, &Slot::tag);
        if (at != slots.end()) {
            at->text = *edits.soname;
        } else {
            Slot added;
            added.tag = elf::DT_SONAME;
            added.text = *edits.soname;
            slots.push_back(std::move(added));
        }
    }
    if (!edits.rpath) return;

    const auto& op = *edits.rpath;
    std::optional<std::size_t> first;
    std::optional<std::string> runpath, rpath;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        if (slots[i].tag != elf::DT_RPATH && slots[i].tag != elf::DT_RUNPATH) continue;
        if (!first) first = i;
        if (slots[i].tag == elf::DT_RUNPATH && !runpath) runpath = text_of(img, slots[i]);
        if (slots[i].tag == elf::DT_RPATH && !rpath) rpath = text_of(img, slots[i]);
    }
    // The loader reads DT_RUNPATH when both are present.
    const std::string current = runpath ? *runpath : rpath.value_or("");
    std::string value;
    switch (op.mode) {
        case RpathEdit::Mode::set: value = op.value; break;
        case RpathEdit::Mode::remove: break;
        case RpathEdit::Mode::keep: value = current; break;
        case RpathEdit::Mode::add: {
            auto parts = split_colon(current);
            for (auto& part : split_colon(op.value))
                if (!std::ranges::contains(parts, part)) parts.push_back(std::move(part));
            value = join_colon(parts);
            break;
        }
    }
    if (op.shrink) {
        std::vector<std::string> needed;
        for (const auto& s : slots) if (s.tag == elf::DT_NEEDED) needed.push_back(text_of(img, s));
        value = shrink_search(value, needed, img, file);
    }
    const auto position = first.value_or(slots.size());
    std::erase_if(slots, [](const Slot& s) { return s.tag == elf::DT_RPATH || s.tag == elf::DT_RUNPATH; });
    if (value.empty()) return;
    Slot kept;
    kept.tag = op.force_rpath ? elf::DT_RPATH : elf::DT_RUNPATH;
    kept.text = std::move(value);
    slots.insert(slots.begin() + static_cast<std::ptrdiff_t>(std::min(position, slots.size())), std::move(kept));
}

// Each string is found in the table, or appended to it (the table is the old one, then the new).
inline void place_strings(std::vector<Slot>& slots, std::vector<char>& table) {
    for (auto& slot : slots) {
        if (!slot.text) continue;
        if (const auto at = find_string(table, *slot.text)) {
            slot.value = *at;
        } else {
            slot.value = table.size();
            table.insert(table.end(), slot.text->begin(), slot.text->end());
            table.push_back('\0');
        }
    }
}

// What the file must read as, from the entries it will have.
inline Expect expectation(const Image& img, const Edits& edits, const std::vector<Slot>& slots) {
    Expect expect;
    expect.interpreter = edits.interpreter.value_or(img.interpreter);
    for (const auto& slot : slots) {
        if (slot.tag == elf::DT_NEEDED) expect.needed.push_back(text_of(img, slot));
        if (slot.tag == elf::DT_SONAME) expect.soname = text_of(img, slot);
        if ((slot.tag == elf::DT_RPATH || slot.tag == elf::DT_RUNPATH) && (!expect.search || slot.tag == elf::DT_RUNPATH))
            expect.search = std::make_pair(text_of(img, slot), slot.tag);
    }
    return expect;
}

// What `plan` decides and its steps pass on.
struct Plan {
    std::vector<Slot> slots;                 // the entries the dynamic section will have, values set
    std::vector<char> table;                 // the dynamic string table it will have
    std::vector<ProgramHeader> program;      // the program headers as they will be, the added one apart
    bool dynamicEdit{false}, changeInterp{false}, moveStrtab{false}, moveDynamic{false}, moveInterp{false};
    std::size_t interpSize{0};
    std::uint64_t dynamicSlotsNow{0};        // entries the dynamic segment will hold
    std::uint64_t segmentOffset{0}, segmentVaddr{0}, strtabAt{0};   // the added segment, and where its string table is

    [[nodiscard]] bool anyMove() const { return moveInterp || moveDynamic || moveStrtab; }
};

inline std::size_t index_of(const std::vector<Slot>& slots, std::uint64_t tag) {
    const auto at = std::ranges::find(slots, tag, &Slot::tag);
    return at == slots.end() ? slots.size() : static_cast<std::size_t>(at - slots.begin());
}

// The segment after the last one: the moved program header table, and whatever of the dynamic
// section, string table and interpreter did not fit where it was.
inline std::expected<void, Error> add_segment(const Image& img, const std::filesystem::path& file, const Edits& edits,
                                              Plan& plan, Patch& patch) {
    const auto fail = [&](std::string why) { return std::unexpected(Error{file, std::move(why)}); };
    auto& program = plan.program;
    if (img.phentsize != img.program_size()) return fail("has program header entries of an unusual size");
    if (!img.sections.empty() && img.shentsize != img.section_size()) return fail("has section header entries of an unusual size");
    if (img.phnum + 1u >= 0xff00u) return fail("has too many program headers to add one");
    const ProgramHeader* firstLoad = nullptr;
    for (const auto& p : program)
        if (p.type == elf::PT_LOAD) { firstLoad = &p; break; }
    if (!firstLoad) return fail("has no loadable segment");

    // Data after the ELF structures (an appended archive, a signature) would be taken for the
    // new segment's, or the new segment for theirs.
    std::uint64_t end = std::max<std::uint64_t>(img.header_size(), img.phoff + std::uint64_t{img.phnum} * img.phentsize);
    if (img.shoff) end = std::max(end, img.shoff + std::uint64_t{img.shnum} * img.shentsize);
    for (const auto& p : program) end = std::max(end, p.offset + p.filesz);
    for (const auto& s : img.sections) if (s.type != elf::SHT_NOBITS) end = std::max(end, s.offset + s.size);
    if (end < img.fileSize) {
        FileView view(file);
        const auto tail = view.bytes(end, img.fileSize - end);
        bool zeros = tail.has_value();
        if (tail) for (const auto byte : *tail) if (byte != std::byte{0}) { zeros = false; break; }
        if (!zeros || img.fileSize - end > (1u << 20))
            return fail("has data after its ELF structures, which a new segment would be taken for part of");
    }

    std::uint64_t reach = 0;
    for (const auto& p : program) if (p.type == elf::PT_LOAD) reach = std::max(reach, p.vaddr + p.memsz);

    const std::size_t width = img.dynamic_size();
    const std::uint64_t tableSize = (program.size() + 1) * img.program_size();
    const std::size_t newSlots = plan.slots.size() + 1 + kSpareSlots;
    std::uint64_t cursor = align_up(tableSize, 8);
    const std::uint64_t dynamicAt = cursor;
    if (plan.moveDynamic) cursor = align_up(cursor + newSlots * width, 8);
    plan.strtabAt = cursor;
    if (plan.moveStrtab) cursor = align_up(cursor + plan.table.size(), 8);
    const std::uint64_t interpAt = cursor;
    if (plan.moveInterp) cursor += plan.interpSize;
    const std::uint64_t total = cursor;

    // Where it goes. A program the kernel starts (it has an interpreter) has its program header
    // table found from the first segment's address minus its offset before Linux 5.18, so the
    // new segment keeps that difference, and the file is padded with zeros up to an address past
    // the .bss. A library is mapped by the loader segment by segment: it goes right after.
    std::uint64_t alignment = kSegmentAlign;
    std::uint64_t offset = 0, vaddr = 0;
    if (img.interpHeader) {
        const std::uint64_t delta = firstLoad->vaddr - firstLoad->offset;
        if (delta != 0) alignment = std::min<std::uint64_t>(alignment, delta & (~delta + 1));
        if (alignment < 0x1000) return fail("has a first segment whose address and offset are not congruent to a page");
        offset = align_up(std::max(img.fileSize, reach > delta ? reach - delta : 0), kSegmentAlign);
        vaddr = offset + delta;
    } else {
        offset = align_up(img.fileSize, kSegmentAlign);
        vaddr = align_up(reach, kSegmentAlign);
    }
    plan.segmentOffset = offset;
    plan.segmentVaddr = vaddr;
    if (offset - img.fileSize > kMaxPadding)
        return fail(std::format("has a .bss of {} bytes past its file, which the new segment would have to be placed beyond", offset - img.fileSize));
    if (!img.is64 && vaddr + total > 0xffffffffull) return fail("has no address left for a new segment");

    Bytes segment(static_cast<std::size_t>(total));
    if (plan.moveStrtab) {
        for (std::size_t i = 0; i < plan.table.size(); ++i) segment[plan.strtabAt + i] = static_cast<std::byte>(plan.table[i]);
        if (const auto at = index_of(plan.slots, elf::DT_STRTAB); at < plan.slots.size()) plan.slots[at].value = vaddr + plan.strtabAt;
        if (const auto at = index_of(plan.slots, elf::DT_STRSZ); at < plan.slots.size()) plan.slots[at].value = plan.table.size();
    }
    if (plan.moveInterp) {
        const auto& wanted = *edits.interpreter;
        for (std::size_t i = 0; i < wanted.size(); ++i) segment[interpAt + i] = static_cast<std::byte>(wanted[i]);
        auto& h = program[*img.interpHeader];
        h.offset = offset + interpAt;
        h.vaddr = h.paddr = vaddr + interpAt;
        h.filesz = h.memsz = plan.interpSize;
    }
    if (plan.moveDynamic) {
        std::span<std::byte> area(segment.data() + dynamicAt, newSlots * width);
        for (std::size_t i = 0; i < plan.slots.size(); ++i) encode_dynamic(img, area, i, DynEntry{plan.slots[i].tag, plan.slots[i].value});
        auto& h = program[*img.dynamicHeader];
        h.offset = offset + dynamicAt;
        h.vaddr = h.paddr = vaddr + dynamicAt;
        h.filesz = h.memsz = newSlots * width;
        plan.dynamicSlotsNow = newSlots;
    }
    if (const auto phdr = img.header_of(elf::PT_PHDR)) {
        auto& h = program[*phdr];
        h.offset = offset;
        h.vaddr = h.paddr = vaddr;
        h.filesz = h.memsz = tableSize;
    }

    // The table the segment holds is the program headers with the new entry after the last
    // loadable one; `program` itself keeps the indices the rest of the planning uses.
    ProgramHeader added;
    added.type = elf::PT_LOAD;
    added.flags = elf::PF_R | elf::PF_W;
    added.offset = offset;
    added.vaddr = added.paddr = vaddr;
    added.filesz = added.memsz = total;
    added.align = alignment;
    std::vector<ProgramHeader> headerTable = program;
    std::size_t after = 0;
    for (std::size_t i = 0; i < headerTable.size(); ++i)
        if (headerTable[i].type == elf::PT_LOAD) after = i + 1;
    headerTable.insert(headerTable.begin() + static_cast<std::ptrdiff_t>(after), added);
    for (std::size_t i = 0; i < headerTable.size(); ++i) {
        const auto entry = encode_program(img, headerTable[i]);
        std::ranges::copy(entry, segment.begin() + static_cast<std::ptrdiff_t>(i * img.program_size()));
    }
    patch.appendAt = offset;
    patch.append = std::move(segment);

    // The header: where the program header table is, and how many entries it has.
    Bytes phoff(img.is64 ? 8 : 4), phnum(2);
    if (img.is64) put<std::uint64_t>(phoff, 0, offset, img.little);
    else put<std::uint32_t>(phoff, 0, static_cast<std::uint32_t>(offset), img.little);
    put<std::uint16_t>(phnum, 0, static_cast<std::uint16_t>(headerTable.size()), img.little);
    patch.writes.push_back(Write{img.is64 ? 32u : 28u, std::move(phoff)});
    patch.writes.push_back(Write{img.is64 ? 56u : 44u, std::move(phnum)});
    patch.way = Way::new_segment;
    return {};
}

// What stays where it was: the interpreter's bytes and the size its headers state, the dynamic
// section's entries followed by DT_NULLs to the end of its segment.
inline void write_in_place(const Image& img, const Edits& edits, const Plan& plan, Patch& patch) {
    if (plan.changeInterp && !plan.moveInterp) {
        const auto& h = plan.program[*img.interpHeader];
        Bytes bytes(static_cast<std::size_t>(img.program[*img.interpHeader].filesz));
        for (std::size_t i = 0; i < edits.interpreter->size(); ++i) bytes[i] = static_cast<std::byte>((*edits.interpreter)[i]);
        patch.writes.push_back(Write{h.offset, std::move(bytes)});
        if (!plan.anyMove()) patch.writes.push_back(Write{img.phoff + *img.interpHeader * img.phentsize, encode_program(img, h)});
    }
    if (plan.dynamicEdit && !plan.moveDynamic) {
        const auto& h = plan.program[*img.dynamicHeader];
        Bytes area(static_cast<std::size_t>(plan.dynamicSlotsNow * img.dynamic_size()));
        for (std::size_t i = 0; i < plan.slots.size(); ++i) encode_dynamic(img, area, i, DynEntry{plan.slots[i].tag, plan.slots[i].value});
        patch.writes.push_back(Write{h.offset, std::move(area)});
    }
}

// The section headers that name what moved or shrank.
inline void update_sections(const Image& img, const Plan& plan, Patch& patch) {
    for (std::size_t i = 0; i < img.sections.size(); ++i) {
        auto section = img.sections[i];
        bool touched = false;
        if (plan.changeInterp && img.interpHeader && section.type == elf::SHT_PROGBITS
            && section.offset == img.program[*img.interpHeader].offset && section.addr == img.program[*img.interpHeader].vaddr) {
            const auto& h = plan.program[*img.interpHeader];
            section.offset = h.offset;
            section.addr = h.vaddr;
            section.size = plan.interpSize;
            touched = true;
        }
        if (plan.moveDynamic && section.type == elf::SHT_DYNAMIC && section.offset == img.program[*img.dynamicHeader].offset) {
            const auto& h = plan.program[*img.dynamicHeader];
            section.offset = h.offset;
            section.addr = h.vaddr;
            section.size = h.filesz;
            touched = true;
        }
        if (plan.moveStrtab && section.type == elf::SHT_STRTAB && img.strtabAddr && section.addr == *img.strtabAddr
            && section.offset == img.strtabOffset) {
            section.offset = plan.segmentOffset + plan.strtabAt;
            section.addr = plan.segmentVaddr + plan.strtabAt;
            section.size = plan.table.size();
            touched = true;
        }
        if (touched) patch.writes.push_back(Write{img.shoff + i * img.shentsize, encode_section(img, section)});
    }
}

inline std::expected<Patch, Error> plan(const Image& img, const std::filesystem::path& file, const Edits& edits) {
    const auto fail = [&](std::string why) { return std::unexpected(Error{file, std::move(why)}); };
    Plan state;
    state.dynamicEdit = edits.rpath || edits.soname || !edits.add_needed.empty() || !edits.remove_needed.empty()
                        || !edits.replace_needed.empty();
    if (edits.interpreter && !img.interpHeader) return fail("has no interpreter to set");
    if (state.dynamicEdit && !img.dynamicHeader) return fail("has no dynamic section");
    if (state.dynamicEdit && (img.strtab.empty() || !img.strtabAddr)) return fail("has no dynamic string table");

    for (const auto& entry : img.dynamic) {
        Slot slot;
        slot.tag = entry.tag;
        slot.value = entry.value;
        state.slots.push_back(std::move(slot));
    }
    edit_slots(img, file, edits, state.slots);
    state.table = img.strtab;
    place_strings(state.slots, state.table);

    state.moveStrtab = state.table.size() != img.strtab.size();
    state.changeInterp = edits.interpreter && *edits.interpreter != img.interpreter;
    state.interpSize = state.changeInterp ? edits.interpreter->size() + 1 : 0;
    state.moveInterp = state.changeInterp && state.interpSize > img.program[*img.interpHeader].filesz;
    state.moveDynamic = state.dynamicEdit && state.slots.size() + 1 > img.dynamicSlots;
    state.dynamicSlotsNow = img.dynamicSlots;
    state.program = img.program;
    if (state.changeInterp && !state.moveInterp)
        state.program[*img.interpHeader].filesz = state.program[*img.interpHeader].memsz = state.interpSize;

    Patch patch;
    patch.expect = expectation(img, edits, state.slots);

    bool original = state.slots.size() == img.dynamic.size();
    for (std::size_t i = 0; original && i < state.slots.size(); ++i)
        original = state.slots[i].tag == img.dynamic[i].tag && state.slots[i].value == img.dynamic[i].value;
    if (!state.changeInterp && original && !state.moveStrtab) return patch;

    if (state.anyMove()) {
        if (auto added = add_segment(img, file, edits, state, patch); !added) return std::unexpected(added.error());
    } else {
        if (const auto at = index_of(state.slots, elf::DT_STRSZ); state.moveStrtab && at < state.slots.size())
            state.slots[at].value = state.table.size();
        patch.way = Way::in_place;
    }
    write_in_place(img, edits, state, patch);
    update_sections(img, state, patch);
    return patch;
}

}  // namespace luban::okelf::detail
