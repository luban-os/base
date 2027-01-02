// The rounds of SHA-256 by the processor's own instructions (SHA extensions of x86-64), which CPUID says of itself under any system.
module luban.sha.sha256;

import std;

namespace luban::sha256::native {

namespace {

using Ints  = int __attribute__((vector_size(16)));
using Words = unsigned __attribute__((vector_size(16)));
using Bytes = char __attribute__((vector_size(16)));

__attribute__((target("sha,ssse3"))) void rounds(std::uint32_t* h, const unsigned char* from, std::size_t count) {
    constexpr Bytes kFirstByteHighest {3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12};
    // The instructions hold the state as ABEF and CDGH, A in the highest lane.
    Words abef{h[5], h[4], h[1], h[0]}, cdgh{h[7], h[6], h[3], h[2]};
    for (; count > 0; --count, from += 64) {
        const Words abef_was = abef, cdgh_was = cdgh;
        Words       w[16];
        for (int i = 0; i < 4; ++i) {
            Bytes b;
            std::memcpy(&b, from + 16 * i, sizeof b);
            w[i] = reinterpret_cast<Words>(__builtin_ia32_pshufb128(b, kFirstByteHighest));
        }
        for (int g = 0; g < 16; ++g) {
            if (g >= 4) {
                const Words first  = reinterpret_cast<Words>(__builtin_ia32_sha256msg1(reinterpret_cast<Ints>(w[g - 4]), reinterpret_cast<Ints>(w[g - 3])));
                const Words middle = {w[g - 2][1], w[g - 2][2], w[g - 2][3], w[g - 1][0]};
                w[g] = reinterpret_cast<Words>(__builtin_ia32_sha256msg2(reinterpret_cast<Ints>(first + middle), reinterpret_cast<Ints>(w[g - 1])));
            }
            const Words low  = w[g] + Words{kRound[4 * g], kRound[4 * g + 1], kRound[4 * g + 2], kRound[4 * g + 3]};
            const Words high = {low[2], low[3], 0u, 0u};
            cdgh = reinterpret_cast<Words>(__builtin_ia32_sha256rnds2(reinterpret_cast<Ints>(cdgh), reinterpret_cast<Ints>(abef), reinterpret_cast<Ints>(low)));
            abef = reinterpret_cast<Words>(__builtin_ia32_sha256rnds2(reinterpret_cast<Ints>(abef), reinterpret_cast<Ints>(cdgh), reinterpret_cast<Ints>(high)));
        }
        abef += abef_was, cdgh += cdgh_was;
    }
    h[0] = abef[3], h[1] = abef[2], h[4] = abef[1], h[5] = abef[0];
    h[2] = cdgh[3], h[3] = cdgh[2], h[6] = cdgh[1], h[7] = cdgh[0];
}

struct Said { unsigned a, b, c, d; };
Said cpuid(unsigned leaf) {
    Said s{};
    __asm__("cpuid" : "=a"(s.a), "=b"(s.b), "=c"(s.c), "=d"(s.d) : "a"(leaf), "c"(0u));
    return s;
}

}  // namespace

Rounds found() {
    const bool shuffles = cpuid(0).a >= 7 && (cpuid(1).c >> 9 & 1);    // SSSE3, for the order of the bytes
    return shuffles && (cpuid(7).b >> 29 & 1) ? &rounds : nullptr;
}

}  // namespace luban::sha256::native
