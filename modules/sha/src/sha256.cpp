module luban.sha.sha256;

import std;

namespace luban::sha256 {

namespace {

constexpr void plainly(std::uint32_t* state, const unsigned char* from, std::size_t count) {
    for (; count > 0; --count, from += 64) {
        std::array<std::uint32_t, 64> w;
        for (std::size_t i = 0; i < 16; ++i)
            w[i] = std::uint32_t{from[4 * i]} << 24 | std::uint32_t{from[4 * i + 1]} << 16 | std::uint32_t{from[4 * i + 2]} << 8 | std::uint32_t{from[4 * i + 3]};
        for (std::size_t i = 16; i < 64; ++i) {
            const auto x = w[i - 15], y = w[i - 2];
            w[i] = w[i - 16] + (std::rotr(x, 7) ^ std::rotr(x, 18) ^ (x >> 3)) + w[i - 7] + (std::rotr(y, 17) ^ std::rotr(y, 19) ^ (y >> 10));
        }
        Words s;
        std::copy_n(state, 8, s.begin());
        auto [a, b, c, d, e, f, g, h] = s;
        for (std::size_t i = 0; i < 64; ++i) {
            const auto t = h + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) + ((e & f) ^ (~e & g)) + kRound[i] + w[i];
            const auto u = (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            h = g, g = f, f = e, e = d + t, d = c, c = b, b = a, a = t + u;
        }
        for (const Words add{a, b, c, d, e, f, g, h}; const auto i : std::views::iota(0u, 8u)) state[i] += add[i];
    }
}

// Where a processor has instructions of its own no test comes here: FIPS 180-4's "abc".
static_assert([] {
    std::array<unsigned char, 64> block {'a', 'b', 'c', 0x80};
    block.back() = 24;
    Words state {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    plainly(state.data(), block.data(), 1);
    return state == Words{0xba7816bfu, 0x8f01cfeau, 0x414140deu, 0x5dae2223u, 0xb00361a3u, 0x96177a9cu, 0xb410ff61u, 0xf20015adu};
}());

Rounds rounds() {
    static const Rounds by = [] {
        const auto own = native::found();
        return own ? own : &plainly;
    }();
    return by;
}

}  // namespace

void Hasher::update(const void* data, std::size_t len) {
    auto       from = static_cast<const unsigned char*>(data);
    const auto held = static_cast<std::size_t>(length_ % part_.size());
    length_ += len;
    if (held) {
        const auto taken = std::min(len, part_.size() - held);
        std::copy_n(from, taken, part_.begin() + static_cast<std::ptrdiff_t>(held));
        if (held + taken < part_.size()) return;
        rounds()(state_.data(), part_.data(), 1);
        from += taken, len -= taken;
    }
    if (const auto whole = len / part_.size()) {
        rounds()(state_.data(), from, whole);
        from += whole * part_.size(), len -= whole * part_.size();
    }
    std::copy_n(from, len, part_.begin());
}

Words Hasher::digest() const {
    // The last block or two: a one bit, zeros, and the length in bits in the last eight bytes.
    auto                           state = state_;
    std::array<unsigned char, 128> end {};
    const auto held   = static_cast<std::size_t>(length_ % part_.size());
    const auto blocks = held < 56 ? 1uz : 2uz;
    std::copy_n(part_.begin(), held, end.begin());
    end[held] = 0x80;
    for (std::size_t i = 0; i < 8; ++i) end[blocks * 64 - 1 - i] = static_cast<unsigned char>(length_ * 8 >> (8 * i));
    rounds()(state.data(), end.data(), blocks);
    return state;
}

std::string Hasher::hex_digest() const {
    std::string out;
    for (const auto word : digest()) std::format_to(std::back_inserter(out), "{:08x}", word);
    return out;
}

std::string hex(std::string_view data) {
    Hasher h;
    h.update(data.data(), data.size());
    return h.hex_digest();
}

std::optional<std::string> hex_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    Hasher            h;
    std::vector<char> piece(256 * 1024);
    while (in.read(piece.data(), static_cast<std::streamsize>(piece.size())) || in.gcount() > 0) h.update(piece.data(), static_cast<std::size_t>(in.gcount()));
    return in.bad() ? std::nullopt : std::optional(h.hex_digest());
}

}  // namespace luban::sha256
