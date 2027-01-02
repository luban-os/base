// The rounds of SHA-256 by the processor's own instructions (the SHA2 extension of ARMv8). A program asks for them where it can know of them:
// each processor macOS runs on has them, Linux states the identification registers' answer as it starts a program, and an image asks its
// runner (openkal 0.27.13) through the same function of its C library.
module;
#include <arm_neon.h>
#if __has_include(<sys/auxv.h>)
#include <sys/auxv.h>
#endif
module luban.sha.sha256;

import std;

namespace luban::sha256::native {

namespace {

__attribute__((target("arch=armv8-a+sha2"))) void rounds(std::uint32_t* h, const unsigned char* from, std::size_t count) {
    uint32x4_t abcd = vld1q_u32(h), efgh = vld1q_u32(h + 4);
    for (; count > 0; --count, from += 64) {
        const uint32x4_t abcd_was = abcd, efgh_was = efgh;
        uint32x4_t       w[16];
        for (int i = 0; i < 4; ++i) w[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(from + 16 * i)));
        for (int g = 0; g < 16; ++g) {
            if (g >= 4) w[g] = vsha256su1q_u32(vsha256su0q_u32(w[g - 4], w[g - 3]), w[g - 2], w[g - 1]);
            const uint32x4_t with = vaddq_u32(w[g], vld1q_u32(kRound.data() + 4 * g)), was = abcd;
            abcd = vsha256hq_u32(abcd, efgh, with);
            efgh = vsha256h2q_u32(efgh, was, with);
        }
        abcd = vaddq_u32(abcd, abcd_was), efgh = vaddq_u32(efgh, efgh_was);
    }
    vst1q_u32(h, abcd), vst1q_u32(h + 4, efgh);
}

}  // namespace

Rounds found() {
#if defined(__ARM_FEATURE_SHA2)
    return &rounds;
#elif __has_include(<sys/auxv.h>)
    constexpr unsigned long kSha2 = 1ul << 6;    // HWCAP_SHA2
    return getauxval(AT_HWCAP) & kSha2 ? &rounds : nullptr;
#else
    return nullptr;
#endif
}

}  // namespace luban::sha256::native
