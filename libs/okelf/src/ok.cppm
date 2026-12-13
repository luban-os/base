// An ok image: an ELF shared object that carries an `OPENKAL` note (openkal SPEC 12.4).
//
// Read here, the same way and by the same code as any ELF: which interfaces it requires, whether it
// is signed, whether it carries a placement or a touch note, and which images it needs. It is never
// written here: the signature covers its bytes, and its names resolve through the runner that starts
// it, so a relocation of it would be a second, wrong, resolution. Signing and writing the notes are
// `okld`'s.
export module luban.okelf:ok;

import std;
import :file;
import :read;

export namespace luban::okelf {

struct OkImage {
    std::uint32_t major{}, minor{};
    std::uint64_t interfaces{};   // KAL_IFACE_* positions the image requires (note type 1)
    bool signature{false};        // note type 2
    bool placement{false};        // note type 3
    bool touch{false};            // note type 4
};

// The OPENKAL notes of `file`, or nothing when it carries none.
std::optional<OkImage> ok_image(const std::filesystem::path& file, const Image& img) {
    detail::FileView view(file);
    if (!view.ok()) return std::nullopt;
    const bool le = img.little;
    std::optional<OkImage> found;
    for (const auto& segment : img.program) {
        if (segment.type != elf::PT_NOTE || segment.filesz > (16ull << 20)) continue;
        const auto bytes = view.bytes(segment.offset, segment.filesz);
        if (!bytes) continue;
        // A note: namesz, descsz, type (4 bytes each), the name and the descriptor, each padded to 4.
        std::size_t at = 0;
        while (at + 12 <= bytes->size()) {
            const auto namesz = detail::get<std::uint32_t>(*bytes, at, le);
            const auto descsz = detail::get<std::uint32_t>(*bytes, at + 4, le);
            const auto type = detail::get<std::uint32_t>(*bytes, at + 8, le);
            const auto name = at + 12;
            const auto desc = name + detail::align_up(namesz, 4);
            const auto next = desc + detail::align_up(descsz, 4);
            if (next > bytes->size() || next < at) break;
            const std::string_view owner(reinterpret_cast<const char*>(bytes->data()) + name, namesz);
            if (owner == std::string_view("OPENKAL\0", 8) || owner == "OPENKAL") {
                if (!found) found = OkImage{};
                if (type == 1 && descsz >= 16) {
                    found->major = detail::get<std::uint32_t>(*bytes, desc, le);
                    found->minor = detail::get<std::uint32_t>(*bytes, desc + 4, le);
                    found->interfaces = detail::get<std::uint64_t>(*bytes, desc + 8, le);
                }
                if (type == 2) found->signature = true;
                if (type == 3) found->placement = true;
                if (type == 4) found->touch = true;
            }
            at = next;
        }
    }
    return found;
}

}  // namespace luban::okelf
