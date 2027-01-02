// luban.sha.sha256: SHA-256 (FIPS 180-4) in this process, so that nothing depends on a tool of the machine: a stock macOS has no
// `sha256sum`. By the processor's own instructions where it has them, which is six times as fast.
export module luban.sha.sha256;

import std;

export namespace luban::sha256 {

using Words = std::array<std::uint32_t, 8>;    // a digest, its first word first

// Bytes that arrive a piece at a time.
class Hasher {
public:
    void reset() { *this = {}; }
    void update(const void* data, std::size_t len);
    void update(std::span<const std::byte> bytes) { update(bytes.data(), bytes.size()); }

    // Of all given so far; more may follow.
    Words       digest() const;
    std::string hex_digest() const;    // in lowercase

private:
    Words                         state_ {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    std::array<unsigned char, 64> part_ {};         // of a block that is not whole yet
    std::uint64_t                 length_ { 0 };
};

std::string hex(std::string_view data);
std::optional<std::string> hex_file(const std::filesystem::path& path);    // nothing when it cannot be read

}  // namespace luban::sha256

namespace luban::sha256 {

inline constexpr std::array<std::uint32_t, 64> kRound {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

// So many whole blocks of 64 bytes, added to a state.
using Rounds = void (*)(std::uint32_t* state, const unsigned char* blocks, std::size_t count);

namespace native {
// By this processor's own instructions; nothing where it has none, or nobody can ask it (native/, one unit for an architecture).
Rounds found();
}  // namespace native

}  // namespace luban::sha256
