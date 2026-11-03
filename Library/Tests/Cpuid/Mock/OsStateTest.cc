/*
 * Copyright (C) 2026, Advanced Micro Devices. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are met:
 * 1. Redistributions of source code must retain the above copyright notice,
 *    this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright notice,
 *    this list of conditions and the following disclaimer in the documentation
 *    and/or other materials provided with the distribution.
 * 3. Neither the name of the copyright holder nor the names of its contributors
 *    may be used to endorse or promote products derived from this software
 * without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 * CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 *
 */

/*
 * OS-enabled register state (XCR0) gating of `usable`, and GFNI detection.
 *
 * The synthetic processor reports every feature bit as present, so `avail`
 * is the full table and every difference in `usable` is caused by the OS
 * state under test. Bits are cleared explicitly where a test needs them absent.
 */

#include "Capi/au/cpuid/cpuid_core.h"

#include "gtest/gtest.h"

#include <cstdint>
#include <string>
#include <vector>

namespace {

/* XCR0 state bits (Intel SDM Vol. 1, 13.1). */
constexpr uint64_t kX87      = 1ULL << 0;
constexpr uint64_t kSse      = 1ULL << 1;
constexpr uint64_t kAvx      = 1ULL << 2;
constexpr uint64_t kOpmask   = 1ULL << 5;
constexpr uint64_t kZmmHi256 = 1ULL << 6;
constexpr uint64_t kHi16Zmm  = 1ULL << 7;
constexpr uint64_t kAllState =
    kX87 | kSse | kAvx | kOpmask | kZmmHi256 | kHi16Zmm;

/* CPUID output registers, for naming the bits a test clears. */
enum class Reg
{
    Eax,
    Ebx,
    Ecx,
    Edx,
};

/* Feature bits, by name, for readability at the call sites. Add a constant here
 * when a new test needs one. */
constexpr uint32_t kBitOsxsave = 1U << 27; /* leaf 1, ECX */
constexpr uint32_t kBitGfni    = 1U << 8;  /* leaf 7 subleaf 0, ECX */

/* Synthetic processor. CPUID answers are all-ones except the vendor string and
 * leaf 1 EAX (AMD family 19h model 11h). To model a missing feature, call
 * clearBit() with its leaf, subleaf, register and mask. Any number of bits may
 * be cleared, and XCR0 and the XGETBV call count are controlled here too. */
struct SyntheticCpu
{
    struct ClearedBit
    {
        uint32_t eax;
        uint32_t ecx;
        Reg      reg;
        uint32_t mask;
    };

    std::vector<ClearedBit> clearedBits;
    uint64_t                xcr0        = kAllState;
    int                     xgetbvCalls = 0;

    void clearBit(uint32_t eax, uint32_t ecx, Reg reg, uint32_t mask)
    {
        clearedBits.push_back({ eax, ecx, reg, mask });
    }
};

void
syntheticCpuid(uint32_t eax, uint32_t ecx, au_cpuid_regs_t* out, void* ctx)
{
    const auto*     cpu = static_cast<const SyntheticCpu*>(ctx);
    au_cpuid_regs_t r = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };

    if (eax == 0x0) {
        /* "AuthenticAMD" */
        r = { 0x10, 0x68747541, 0x444D4163, 0x69746E65 };
    } else if (eax == 0x1) {
        r.eax = 0x00A10F11;
    }
    for (const auto& cleared : cpu->clearedBits) {
        if (cleared.eax != eax || cleared.ecx != ecx)
            continue;
        switch (cleared.reg) {
            case Reg::Eax:
                r.eax &= ~cleared.mask;
                break;
            case Reg::Ebx:
                r.ebx &= ~cleared.mask;
                break;
            case Reg::Ecx:
                r.ecx &= ~cleared.mask;
                break;
            case Reg::Edx:
                r.edx &= ~cleared.mask;
                break;
        }
    }
    *out = r;
}

uint64_t
syntheticXgetbv(uint32_t xcr, void* ctx)
{
    auto* cpu = static_cast<SyntheticCpu*>(ctx);

    ++cpu->xgetbvCalls;
    return xcr == 0 ? cpu->xcr0 : 0;
}

/* Resolve the synthetic processor through the real core path. The XGETBV hook
 * is always installed so tests can observe whether it is consulted. */
au_cpu_info_t
resolve(SyntheticCpu& cpu)
{
    au_cpu_info_t info{};

    info.raw_fn     = &syntheticCpuid;
    info.raw_ctx    = &cpu;
    info.xgetbv_fn  = &syntheticXgetbv;
    info.xgetbv_ctx = &cpu;
    EXPECT_TRUE(au_cpuid_init(&info, AU_CPUID_CURRENT_CPU, false));
    return info;
}

const std::vector<std::string>&
allFlagNames()
{
    static const std::vector<std::string> names = {
#define AU_OSSTATE_TEST_NAME(name) #name,
        AU_CPUID_FLAG_LIST(AU_OSSTATE_TEST_NAME)
#undef AU_OSSTATE_TEST_NAME
    };
    return names;
}

uint16_t
flagId(const std::string& name)
{
    return au_cpuid_flag_from_string(name.c_str());
}

bool
inAvail(const au_cpu_info_t& c, const std::string& name)
{
    return au_flag_get(&c.avail, flagId(name));
}

bool
inUsable(const au_cpu_info_t& c, const std::string& name)
{
    return au_flag_get(&c.usable, flagId(name));
}

/* Features whose encodings need YMM state. */
bool
needsYmm(const std::string& name)
{
    return name == "avx" || name == "avx2" || name == "fma" || name == "fma4"
           || name == "avxvnni";
}

/* Features whose encodings need ZMM state: every AVX-512 flag and GFNI. */
bool
needsZmm(const std::string& name)
{
    return name.rfind("avx512", 0) == 0 || name == "gfni";
}

} // namespace

/* ---------------------------------------------------------------------- *
 *  Full OS state: usable tracks avail exactly.                            *
 * ---------------------------------------------------------------------- */
TEST(OsStateTest, FullStateLeavesUsableEqualToAvail)
{
    SyntheticCpu  cpu;
    au_cpu_info_t info = resolve(cpu);

    for (const auto& name : allFlagNames()) {
        SCOPED_TRACE(name);
        EXPECT_EQ(inUsable(info, name), inAvail(info, name));
    }
    EXPECT_TRUE(inUsable(info, "avx512f"));
    EXPECT_TRUE(inUsable(info, "gfni"));
}

/* ---------------------------------------------------------------------- *
 *  GFNI presence: CPUID leaf 7 subleaf 0 ECX bit 8.                       *
 * ---------------------------------------------------------------------- */
TEST(OsStateTest, GfniIsDetectedFromLeaf7Ecx)
{
    SyntheticCpu  cpu;
    au_cpu_info_t on = resolve(cpu);

    EXPECT_TRUE(inAvail(on, "gfni"));
    EXPECT_TRUE(inUsable(on, "gfni"));
    EXPECT_TRUE(au_cpuid_info_has_flag(&on, flagId("gfni")));

    cpu.clearBit(0x7, 0x0, Reg::Ecx, kBitGfni);
    au_cpu_info_t off = resolve(cpu);

    EXPECT_FALSE(inAvail(off, "gfni"));
    EXPECT_FALSE(inUsable(off, "gfni"));
    EXPECT_FALSE(au_cpuid_info_has_flag(&off, flagId("gfni")));
    /* Removing GFNI must not disturb its neighbours. */
    EXPECT_TRUE(inUsable(off, "avx512f"));
}

TEST(OsStateTest, GfniNameResolvesToItsEnumValue)
{
    EXPECT_NE(flagId("gfni"), 0);
    EXPECT_EQ(flagId("gfni"), static_cast<uint16_t>(AU_FLAG_gfni));
    EXPECT_EQ(static_cast<unsigned>(AU_FLAG_gfni),
              static_cast<unsigned>(AU_FLAG_avx10) + 1U);
    EXPECT_EQ(static_cast<unsigned>(AU_FLAG_MAX),
              static_cast<unsigned>(AU_FLAG_gfni) + 1U);
}

/* ---------------------------------------------------------------------- *
 *  XMM state missing: nothing is usable, avail is untouched.              *
 * ---------------------------------------------------------------------- */
TEST(OsStateTest, XmmStateMissingClearsAllUsable)
{
    SyntheticCpu cpu;
    cpu.xcr0           = kX87;
    au_cpu_info_t info = resolve(cpu);

    EXPECT_TRUE(inAvail(info, "sse2"));
    EXPECT_FALSE(inUsable(info, "sse2"));
    EXPECT_TRUE(inAvail(info, "avx"));
    EXPECT_FALSE(inUsable(info, "avx"));
    EXPECT_FALSE(au_cpuid_info_has_flag(&info, flagId("sse2")));
    EXPECT_FALSE(info.is_x86_64_v2);
}

/* ---------------------------------------------------------------------- *
 *  YMM state missing: AVX, AVX2, FMA3, FMA4 cleared. AVX-512 and GFNI   *
 *  need YMM as well, so they are cleared too. SSE-family flags remain.   *
 * ---------------------------------------------------------------------- */
TEST(OsStateTest, YmmStateMissingClearsAvxFamilyAndAvx512)
{
    SyntheticCpu cpu;
    cpu.xcr0 = kSse | kX87 | kOpmask | kZmmHi256 | kHi16Zmm; /* bit 2 clear */
    au_cpu_info_t info = resolve(cpu);

    for (const auto& name : allFlagNames()) {
        SCOPED_TRACE(name);
        EXPECT_TRUE(inAvail(info, name))
            << "avail must stay the raw CPUID view";
        const bool masked = needsYmm(name) || needsZmm(name);
        EXPECT_EQ(inUsable(info, name), !masked);
    }
    EXPECT_FALSE(inUsable(info, "avx"));
    EXPECT_FALSE(inUsable(info, "fma4"));
    EXPECT_TRUE(inUsable(info, "sse4_2"));
}

/* ---------------------------------------------------------------------- *
 *  ZMM state missing (one of opmask, ZMM_Hi256, Hi16_ZMM): AVX-512 and    *
 *  GFNI cleared. AVX, AVX2 and FMA3 keep working, since YMM is intact.    *
 * ---------------------------------------------------------------------- */
class ZmmStateMissing : public testing::TestWithParam<uint64_t>
{};

TEST_P(ZmmStateMissing, ClearsAvx512AndGfniOnly)
{
    SyntheticCpu cpu;
    cpu.xcr0           = kAllState & ~GetParam();
    au_cpu_info_t info = resolve(cpu);

    for (const auto& name : allFlagNames()) {
        SCOPED_TRACE(name);
        EXPECT_TRUE(inAvail(info, name));
        EXPECT_EQ(inUsable(info, name), !needsZmm(name));
    }
    EXPECT_TRUE(inUsable(info, "avx"));
    EXPECT_TRUE(inUsable(info, "avx2"));
    EXPECT_TRUE(inUsable(info, "fma"));
    EXPECT_FALSE(inUsable(info, "avx512f"));
    EXPECT_FALSE(inUsable(info, "gfni"));
    EXPECT_FALSE(au_cpuid_info_has_flag(&info, flagId("avx512f")));
    EXPECT_TRUE(au_cpuid_info_has_flag(&info, flagId("avx2")));
}

INSTANTIATE_TEST_SUITE_P(OsStateTest,
                         ZmmStateMissing,
                         testing::Values(kOpmask, kZmmHi256, kHi16Zmm));

/* ---------------------------------------------------------------------- *
 *  No OSXSAVE: XGETBV must not be executed, and the AVX family is masked. *
 *  Legacy SSE stays usable because CPUID offers no XCR0 to consult.       *
 * ---------------------------------------------------------------------- */
TEST(OsStateTest, NoOsxsaveSkipsXgetbvAndMasksAvxFamily)
{
    SyntheticCpu cpu;
    cpu.clearBit(0x1, 0x0, Reg::Ecx, kBitOsxsave);
    au_cpu_info_t info = resolve(cpu);

    EXPECT_EQ(cpu.xgetbvCalls, 0);
    EXPECT_TRUE(inAvail(info, "avx"));
    EXPECT_FALSE(inUsable(info, "avx"));
    EXPECT_FALSE(inUsable(info, "avx512f"));
    EXPECT_FALSE(inUsable(info, "gfni"));
    EXPECT_TRUE(inUsable(info, "sse2"));
    EXPECT_TRUE(inUsable(info, "popcnt"));
}

/* ---------------------------------------------------------------------- *
 *  XGETBV is read exactly once per resolve when OSXSAVE is set.           *
 * ---------------------------------------------------------------------- */
TEST(OsStateTest, XgetbvIsConsultedWhenOsxsaveIsSet)
{
    SyntheticCpu cpu;
    (void)resolve(cpu);

    EXPECT_EQ(cpu.xgetbvCalls, 1);
}

/* ---------------------------------------------------------------------- *
 *  Mocked CPUID with no XGETBV hook: OS state is assumed fully enabled,  *
 *  so CPUID-only mocks do not depend on the host operating system.        *
 * ---------------------------------------------------------------------- */
TEST(OsStateTest, MockedCpuidWithoutHookAssumesFullState)
{
    SyntheticCpu  cpu;
    au_cpu_info_t info{};

    info.raw_fn  = &syntheticCpuid;
    info.raw_ctx = &cpu;
    ASSERT_TRUE(au_cpuid_init(&info, AU_CPUID_CURRENT_CPU, false));

    for (const auto& name : allFlagNames()) {
        SCOPED_TRACE(name);
        EXPECT_EQ(inUsable(info, name), inAvail(info, name));
    }
}

/* ---------------------------------------------------------------------- *
 *  The ZMM-gated set must cover every AVX-512 flag the library knows.     *
 *  A new avx512* flag added to the list without a gate fails here.        *
 * ---------------------------------------------------------------------- */
TEST(OsStateTest, EveryAvx512FlagIsZmmGated)
{
    int seen = 0;
    for (const auto& name : allFlagNames()) {
        if (name.rfind("avx512", 0) != 0)
            continue;
        ++seen;
        SCOPED_TRACE(name);

        SyntheticCpu cpu;
        cpu.xcr0           = kAllState & ~kHi16Zmm;
        au_cpu_info_t info = resolve(cpu);
        EXPECT_TRUE(inAvail(info, name));
        EXPECT_FALSE(inUsable(info, name));
    }
    EXPECT_GT(seen, 0);
}
