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
 * au_cpuid_info_is_hybrid(): the capture reads CPUID.(EAX=7,ECX=0):EDX[15]
 * through the raw_fn hook, and the accessor only reports that bit. The
 * synthetic processor reports every feature bit as present, so the hybrid
 * bit is set unless a test clears it.
 */

#include "Capi/au/cpuid/cpuid_core.h"

#include "gtest/gtest.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

enum class Reg
{
    Eax,
    Ebx,
    Ecx,
    Edx,
};

constexpr uint32_t kBitHybrid = 1U << 15; /* leaf 7 subleaf 0, EDX */

struct SyntheticCpu
{
    struct Cleared
    {
        uint32_t eax;
        uint32_t ecx;
        Reg      reg;
        uint32_t mask;
    };

    std::vector<Cleared> cleared;
    int                  xgetbvCalls = 0;
    int                  leaf7Reads  = 0; /* CPUID(7,0) requests */

    void clearBit(uint32_t eax, uint32_t ecx, Reg reg, uint32_t mask)
    {
        cleared.push_back({ eax, ecx, reg, mask });
    }
};

void
syntheticCpuid(uint32_t eax, uint32_t ecx, au_cpuid_regs_t* out, void* ctx)
{
    auto* cpu = static_cast<SyntheticCpu*>(ctx);
    if (eax == 0x7 && ecx == 0x0)
        ++cpu->leaf7Reads;
    au_cpuid_regs_t r = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };

    if (eax == 0x0) {
        /* "AuthenticAMD" */
        r = { 0x10, 0x68747541, 0x444D4163, 0x69746E65 };
    } else if (eax == 0x1) {
        r.eax = 0x00A10F11;
    }
    for (const auto& cleared : cpu->cleared) {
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

/* Resolve through the real core path with a mocked CPUID and no XGETBV hook. */
bool
resolve(SyntheticCpu& cpu, au_cpu_info_t* info)
{
    *info         = au_cpu_info_t{};
    info->raw_fn  = &syntheticCpuid;
    info->raw_ctx = &cpu;
    return au_cpuid_init(info, AU_CPUID_CURRENT_CPU, false);
}

} // namespace

TEST(HybridAccessor, SetBitReportsHybrid)
{
    SyntheticCpu  cpu;
    au_cpu_info_t info{};

    ASSERT_TRUE(resolve(cpu, &info));
    EXPECT_TRUE(au_cpuid_info_is_hybrid(&info));
}

TEST(HybridAccessor, ClearBitReportsNotHybrid)
{
    SyntheticCpu cpu;
    cpu.clearBit(0x7, 0x0, Reg::Edx, kBitHybrid);
    au_cpu_info_t info{};

    ASSERT_TRUE(resolve(cpu, &info));
    EXPECT_FALSE(au_cpuid_info_is_hybrid(&info));
}

TEST(HybridAccessor, HybridBitDoesNotAffectValidCapture)
{
    SyntheticCpu  cpu;
    au_cpu_info_t info{};

    /* The accessor is the signal. A set bit must not make init fail or drop
     * the rest of the capture. */
    ASSERT_TRUE(resolve(cpu, &info));
    EXPECT_TRUE(au_cpuid_info_is_hybrid(&info));
    EXPECT_TRUE(au_cpuid_info_is_amd(&info));
    EXPECT_TRUE(
        au_cpuid_info_has_flag(&info, au_cpuid_flag_from_string("avx2")));
    EXPECT_NE(info.uarch, AU_UARCH_UNKNOWN);
}

TEST(HybridAccessor, Leaf7SubleafZeroIsReadOnce)
{
    /* The table walk already reads (7,0); the hybrid bit must reuse that
     * response instead of asking the CPU again. */
    SyntheticCpu  cpu;
    au_cpu_info_t info{};

    ASSERT_TRUE(resolve(cpu, &info));
    EXPECT_EQ(cpu.leaf7Reads, 1);
    EXPECT_TRUE(au_cpuid_info_is_hybrid(&info));
}

TEST(HybridAccessor, ZeroedStructIsNotHybrid)
{
    au_cpu_info_t info{};

    EXPECT_FALSE(au_cpuid_info_is_hybrid(&info));
}

TEST(HybridAccessor, AbiOffsetsOfExistingFieldsUnchanged)
{
    /* Offsets measured on amd-main before this change. Appending is_hybrid
     * must not move any field that existed before it. */
    EXPECT_EQ(offsetof(au_cpu_info_t, cpu_num), 0u);
    EXPECT_EQ(offsetof(au_cpu_info_t, vendor), 4u);
    EXPECT_EQ(offsetof(au_cpu_info_t, family), 8u);
    EXPECT_EQ(offsetof(au_cpu_info_t, model), 10u);
    EXPECT_EQ(offsetof(au_cpu_info_t, stepping), 12u);
    EXPECT_EQ(offsetof(au_cpu_info_t, uarch), 16u);
    EXPECT_EQ(offsetof(au_cpu_info_t, avail), 24u);
    EXPECT_EQ(offsetof(au_cpu_info_t, usable), 48u);
    EXPECT_EQ(offsetof(au_cpu_info_t, is_x86_64_v2), 72u);
    EXPECT_EQ(offsetof(au_cpu_info_t, is_x86_64_v3), 73u);
    EXPECT_EQ(offsetof(au_cpu_info_t, is_x86_64_v4), 74u);
    EXPECT_EQ(offsetof(au_cpu_info_t, is_zen_family), 75u);
    EXPECT_EQ(offsetof(au_cpu_info_t, affinity_honored), 76u);
    EXPECT_EQ(offsetof(au_cpu_info_t, raw_fn), 80u);
    EXPECT_EQ(offsetof(au_cpu_info_t, raw_ctx), 88u);
    EXPECT_EQ(offsetof(au_cpu_info_t, xgetbv_fn), 96u);
    EXPECT_EQ(offsetof(au_cpu_info_t, xgetbv_ctx), 104u);
    /* The new field comes last. */
    EXPECT_EQ(offsetof(au_cpu_info_t, is_hybrid), 112u);
}
