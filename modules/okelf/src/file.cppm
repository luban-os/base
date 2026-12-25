// What every unit of okelf shares: the integers of a file in its byte order, and ranged reads.
//
// A file is never read whole to answer a question about its headers. The audit of a home walks tens
// of thousands of ELF files (one of them a 1.6 GB library), and each question here -- the program
// header table, the dynamic section, one string -- is a few kilobytes wherever it sits. Every read
// is checked against the file's size first, so a truncated or hostile file gives an empty answer
// rather than a short read that a caller would parse as data.
export module luban.okelf:file;

import std;

export namespace luban::okelf::detail {

using Bytes = std::vector<std::byte>;

// An unsigned integer of `sizeof(T)` bytes at `offset`, in the file's byte order. Zero past the end.
template <typename T>
T get(std::span<const std::byte> buffer, std::size_t offset, bool little) {
    T value{};
    if (offset + sizeof(T) > buffer.size()) return value;
    auto* out = reinterpret_cast<unsigned char*>(&value);
    for (std::size_t i = 0; i < sizeof(T); ++i)
        out[little ? i : sizeof(T) - 1 - i] = static_cast<unsigned char>(buffer[offset + i]);
    return value;
}

// The inverse: `value` written at `offset` in the file's byte order.
template <typename T>
void put(std::span<std::byte> buffer, std::size_t offset, T value, bool little) {
    if (offset + sizeof(T) > buffer.size()) return;
    const auto* in = reinterpret_cast<const unsigned char*>(&value);
    for (std::size_t i = 0; i < sizeof(T); ++i)
        buffer[offset + i] = static_cast<std::byte>(in[little ? i : sizeof(T) - 1 - i]);
}

constexpr std::uint64_t align_up(std::uint64_t value, std::uint64_t alignment) {
    return alignment <= 1 ? value : (value + alignment - 1) / alignment * alignment;
}

class FileView {
public:
    explicit FileView(const std::filesystem::path& path) : stream_(path, std::ios::binary) {
        if (!stream_) return;
        std::error_code ec;
        size_ = static_cast<std::uint64_t>(std::filesystem::file_size(path, ec));
        ok_ = !ec;
    }

    [[nodiscard]] bool ok() const { return ok_; }
    [[nodiscard]] std::uint64_t size() const { return size_; }

    // `count` bytes at `offset`, or nothing when the range is not wholly inside the file.
    [[nodiscard]] std::optional<Bytes> bytes(std::uint64_t offset, std::uint64_t count) {
        if (!ok_ || offset > size_ || count > size_ - offset) return std::nullopt;
        Bytes out(static_cast<std::size_t>(count));
        if (count == 0) return out;
        stream_.clear();
        stream_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        stream_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(count));
        if (stream_.gcount() != static_cast<std::streamsize>(count)) return std::nullopt;
        return out;
    }

    // A NUL-terminated string at `offset`, bounded by the file and by `limit`. An unterminated run
    // is not a string: returning its bytes would turn a truncated file into a plausible path.
    [[nodiscard]] std::string string_at(std::uint64_t offset, std::size_t limit) {
        if (offset >= size_) return {};
        const auto available = static_cast<std::size_t>(std::min<std::uint64_t>(limit, size_ - offset));
        const auto run = bytes(offset, available);
        if (!run) return {};
        std::string out;
        for (const auto byte : *run) {
            const auto ch = static_cast<char>(byte);
            if (ch == '\0') return out;
            out.push_back(ch);
        }
        return {};
    }

private:
    std::ifstream stream_;
    std::uint64_t size_{0};
    bool ok_{false};
};

}  // namespace luban::okelf::detail
