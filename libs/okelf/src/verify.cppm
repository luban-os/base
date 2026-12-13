// What a written file is checked against before it replaces the original.
//
// The temporary file is read again, by the same reader that read the original, and two things are
// asserted: the structure a loader depends on, and the fields the caller asked for. The result of a
// write is asserted, not its intent (the rule `elfpatch` already follows): a file that fails either
// is discarded and the original stays byte for byte.
export module luban.okelf:verify;

import std;
import :file;
import :read;
import :layout;

export namespace luban::okelf::detail {

// What the loader needs of what was written. The segments a file had are not judged -- some real
// files overlap or are placed oddly and load -- only the one that was added, and the places the loader
// reads the program header table, the interpreter, the dynamic section and the string table from.
inline std::optional<std::string> structure_problem(const Image& img, const Image& before) {
    const auto same = [](const ProgramHeader& a, const ProgramHeader& b) {
        return a.type == b.type && a.offset == b.offset && a.vaddr == b.vaddr && a.filesz == b.filesz && a.memsz == b.memsz;
    };
    for (const auto& p : img.program) {
        if (p.type != elf::PT_LOAD || std::ranges::any_of(before.program, [&](const auto& q) { return same(p, q); })) continue;
        if (p.offset > img.fileSize || p.filesz > img.fileSize - p.offset) return "the added segment lies beyond the end of the file";
        if (p.filesz > p.memsz) return "the added segment has more bytes in the file than in memory";
        if (p.align > 1 && (p.vaddr - p.offset) % p.align != 0) return "the added segment's address and offset are not congruent";
        for (const auto& q : img.program)
            if (q.type == elf::PT_LOAD && &q != &p && q.vaddr < p.vaddr + p.memsz && p.vaddr < q.vaddr + q.memsz && !same(p, q))
                return "the added segment overlaps another in memory";
        for (const auto& q : img.program)
            if (q.type == elf::PT_LOAD && !same(p, q) && q.vaddr + q.memsz > p.vaddr) return "the added segment is not the last in memory";
    }
    const auto held = [&](std::uint64_t vaddr, std::uint64_t offset, std::uint64_t size) {
        return std::ranges::any_of(img.program, [&](const ProgramHeader& load) {
            return load.type == elf::PT_LOAD && vaddr >= load.vaddr && vaddr + size <= load.vaddr + load.filesz
                   && offset - load.offset == vaddr - load.vaddr;
        });
    };
    for (const auto kind : {elf::PT_PHDR, elf::PT_INTERP, elf::PT_DYNAMIC})
        if (const auto at = img.header_of(kind); at && !held(img.program[*at].vaddr, img.program[*at].offset, img.program[*at].filesz))
            return "a header the loader reads is not inside a loadable segment";
    if (const auto at = img.header_of(elf::PT_PHDR); at && img.program[*at].offset != img.phoff)
        return "PT_PHDR does not name the program header table the file header names";
    if (img.phnum != 0 && !std::ranges::any_of(img.program, [&](const ProgramHeader& load) {
            return load.type == elf::PT_LOAD && img.phoff >= load.offset
                   && img.phoff + std::uint64_t{img.phnum} * img.phentsize <= load.offset + load.filesz;
        }))
        return "the program header table is not inside a loadable segment";
    if (img.strtabAddr && img.offset_of(*img.strtabAddr) != std::optional<std::uint64_t>(img.strtabOffset))
        return "DT_STRTAB does not name bytes of the file";
    return std::nullopt;
}

inline std::expected<void, Error> verify(const std::filesystem::path& written, const std::filesystem::path& original,
                                         const Image& before, const Expect& expect) {
    const auto fail = [&](std::string why) { return std::unexpected(Error{original, "was not written: " + std::move(why)}); };
    const auto img = load(written, Depth::whole);
    if (!img) return fail("the result does not read back (" + img.error().reason + ")");
    if (const auto problem = structure_problem(*img, before)) return fail(*problem);

    if (img->interpreter != expect.interpreter) return fail("the interpreter reads as '" + img->interpreter + "'");
    const auto info = info_of(*img);
    const auto listed = [](const std::vector<std::string>& names) {
        std::string out;
        for (const auto& name : names) out += (out.empty() ? "" : ", ") + name;
        return "[" + out + "]";
    };
    if (info.needed != expect.needed) return fail("the needed libraries read as " + listed(info.needed) + ", not " + listed(expect.needed));
    std::optional<std::string> soname;
    for (const auto& entry : img->dynamic)
        if (entry.tag == elf::DT_SONAME) soname = img->string(entry.value);
    if (soname != expect.soname) return fail("the soname reads as '" + soname.value_or("") + "', not '" + expect.soname.value_or("") + "'");
    std::optional<std::pair<std::string, std::uint64_t>> search;
    for (const auto& entry : img->dynamic)
        if ((entry.tag == elf::DT_RPATH || entry.tag == elf::DT_RUNPATH) && (!search || entry.tag == elf::DT_RUNPATH))
            search = {img->string(entry.value), entry.tag};
    if (search != expect.search)
        return fail("the search path reads as '" + (search ? search->first : std::string()) + "', not '"
                    + (expect.search ? expect.search->first : std::string()) + "'");
    return {};
}

}  // namespace luban::okelf::detail
