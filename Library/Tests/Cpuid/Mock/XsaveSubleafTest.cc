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
 * The XSAVE feature bits live in CPUID leaf 0xD subleaf 1, EAX:
 *   EAX[0] XSAVEOPT, EAX[1] XSAVEC, EAX[2] XGETBV1, EAX[3] XSAVES.
 * Subleaf 0 describes state-component sizes and must not be read for them.
 *
 * Synthetic tests make subleaf 0 and subleaf 1 disagree, so a read of the
 * wrong subleaf fails. Host tests compare against a direct CPUID read that
 * bypasses aocl-utils.
 */

#include "Capi/au/cpuid/cpuid_core.h"

#include "gtest/gtest.h"

#include <cstdint>

#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif

namespace {

/* Direct CPUID read, independent of aocl-utils. */
void
hostCpuidCount(uint32_t leaf, uint32_t subleaf, uint32_t out[4])
{
#if defined(_MSC_VER)
    int info[4];
    __cpuidex(info, (int)leaf, (int)subleaf);
    out[0] = (uint32_t)info[0];
    out[1] = (uint32_t)info[1];
    out[2] = (uint32_t)info[2];
    out[3] = (uint32_t)info[3];
#else
    __cpuid_count(leaf, subleaf, out[0], out[1], out[2], out[3]);
#endif
}

/* Leaf 0xD values for each subleaf. Leaves 0 and 1 are fixed so the vendor and
 * OSXSAVE bit are present. */
struct XsaveLeaves
{
    uint32_t sub0[4];
    uint32_t sub1[4];
};

void
xsaveRaw(uint32_t eax, uint32_t ecx, au_cpuid_regs_t* out, void* ctx)
{
    const auto*     leaves = static_cast<const XsaveLeaves*>(ctx);
    au_cpuid_regs_t r      = { 0, 0, 0, 0 };

    if (eax == 0x0) {
        r = { 0x10, 0x68747541, 0x444D4163, 0x69746E65 }; /* "AuthenticAMD" */
    } else if (eax == 0x1) {
        r.eax = 0x00A10F11;
        r.ecx = 1U << 27; /* OSXSAVE only */
    } else if (eax == 0xD) {
        const uint32_t* src = (ecx == 1) ? leaves->sub1 : leaves->sub0;
        r                   = { src[0], src[1], src[2], src[3] };
    }
    *out = r;
}

au_cpu_info_t
resolveSynthetic(XsaveLeaves& leaves)
{
    au_cpu_info_t info{};

    info.raw_fn  = &xsaveRaw;
    info.raw_ctx = &leaves;
    EXPECT_TRUE(au_cpuid_init(&info, AU_CPUID_CURRENT_CPU, false));
    return info;
}

const uint16_t kXsaveFlags[] = {
    AU_FLAG_xsaveopt,
    AU_FLAG_xsavec,
    AU_FLAG_xgetbv1,
    AU_FLAG_xsaves,
};

} // namespace

/* Subleaf 1 reports all four bits: each flag must be present. */
TEST(XsaveSubleafTest, Subleaf1BitsAreReported)
{
    XsaveLeaves leaves = {};
    leaves.sub1[0]     = 0xF;

    au_cpu_info_t info = resolveSynthetic(leaves);
    for (uint16_t flag : kXsaveFlags) {
        SCOPED_TRACE(flag);
        EXPECT_TRUE(au_cpuid_info_has_flag(&info, flag));
    }
}

/* Subleaf 0 carries bits in the same positions, subleaf 1 carries none. A
 * reader that uses subleaf 0 reports all four flags here, which is wrong. */
TEST(XsaveSubleafTest, Subleaf0IsNotUsedForXsaveFlags)
{
    XsaveLeaves leaves = {};
    leaves.sub0[0]     = 0xF;
    leaves.sub0[2]     = 1U << 3;

    au_cpu_info_t info = resolveSynthetic(leaves);
    for (uint16_t flag : kXsaveFlags) {
        SCOPED_TRACE(flag);
        EXPECT_FALSE(au_cpuid_info_has_flag(&info, flag));
    }
}

/* The raw reader must pass the requested subleaf through to the CPU. */
TEST(XsaveSubleafTest, RawReaderMatchesIndependentCpuid)
{
    uint32_t        expected[4];
    au_cpuid_regs_t actual{};

    hostCpuidCount(0xD, 1, expected);
    au_cpuid_raw(0xD, 1, &actual);
    EXPECT_EQ(actual.eax, expected[0]);
    EXPECT_EQ(actual.ebx, expected[1]);
    EXPECT_EQ(actual.ecx, expected[2]);
    EXPECT_EQ(actual.edx, expected[3]);
}

/* On this host, each XSAVE flag must equal its architectural bit as read
 * directly. */
TEST(XsaveSubleafTest, HostFlagsMatchIndependentCpuid)
{
    uint32_t expected[4];
    hostCpuidCount(0xD, 1, expected);

    au_cpu_info_t info{};
    ASSERT_TRUE(au_cpuid_init(&info, AU_CPUID_CURRENT_CPU, false));

    const uint32_t bits[] = { 0, 1, 2, 3 };
    for (size_t i = 0; i < sizeof(kXsaveFlags) / sizeof(kXsaveFlags[0]); i++) {
        SCOPED_TRACE(i);
        const bool want = ((expected[0] >> bits[i]) & 1U) != 0;
        EXPECT_EQ(au_cpuid_info_has_flag(&info, kXsaveFlags[i]), want);
    }
}
