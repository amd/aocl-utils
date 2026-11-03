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

/* Pure-C CPUID core, header-only (static inline + static const). One
 * implementation for C and C++ surfaces. */

#pragma once

#include "au_platform.h"
#include "cpuid_flags.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h> /* fprintf: hybrid target-selection degradation notice */
#include <string.h>

#if AU_OS_IS_WINDOWS
#include <intrin.h>
#endif

#if AU_OS_IS_LINUX
/* Forward-declare syscall(2) ourselves (no _GNU_SOURCE leak). Match glibc's
 * declaration exactly (noexcept under C++) to avoid signature mismatch if
 * <unistd.h> is also included. */
#include <sys/syscall.h>
#ifdef __cplusplus
extern "C" long
syscall(long __number, ...) noexcept;
#else
extern long
syscall(long __number, ...);
#endif
#endif

#ifdef __cplusplus
extern "C"
{
#endif

    /* CPUID register quad (input or output). */
    typedef struct au_cpuid_regs
    {
        uint32_t eax;
        uint32_t ebx;
        uint32_t ecx;
        uint32_t edx;
    } au_cpuid_regs_t;

    /* Extract `length` bits starting at bit `start` from a 32-bit value.
     * Mirrors Au::extract32. */
    static inline uint32_t au_extract32(uint32_t value, int start, int length)
    {
        return (value >> start) & (~0U >> (32 - length));
    }

    /* Issue the CPUID instruction: eax = leaf, ecx = subleaf. The subleaf is
     * passed on every platform: Windows uses __cpuidex always, Linux passes ECX
     * for every leaf. */
    static inline void au_cpuid_raw(uint32_t eax,
                                    uint32_t ecx,
                                    // cppcheck-suppress constParameterPointer
                                    au_cpuid_regs_t* out)
    {
#if AU_OS_IS_WINDOWS
        /* __cpuidex always, so the subleaf reaches the CPU. __cpuid would clear
         * ECX, which turns leaf 0xD subleaf 1 into subleaf 0. */
        int info[4] = { -1 };
        __cpuidex(info, (int)eax, (int)ecx);
        out->eax = (uint32_t)info[0];
        out->ebx = (uint32_t)info[1];
        out->ecx = (uint32_t)info[2];
        out->edx = (uint32_t)info[3];
#else
    if (eax == 0x00000007 || (eax == 0x00000001 && ecx == 0x00000001)) {
        __asm__ volatile(
            "cpuid"
            : "=a"(out->eax), "=b"(out->ebx), "=c"(out->ecx), "=d"(out->edx)
            : "a"(eax), "c"(ecx));
    } else {
        __asm__ volatile(
            "cpuid"
            : "=a"(out->eax), "=b"(out->ebx), "=c"(out->ecx), "=d"(out->edx)
            : "a"(eax), "b"(0), "c"(ecx), "d"(0));
    }
#endif
    }

    /* Identify the CPU vendor from a leaf-0 response. Mirrors getMfgInfo. */
    static inline au_vendor_t au_cpuid_vendor(const au_cpuid_regs_t* leaf0)
    {
        if (leaf0->ebx == 0x68747541 && leaf0->ecx == 0x444d4163
            && leaf0->edx == 0x69746e65) {
            return AU_VENDOR_AMD;
        }
        if (leaf0->ebx == 0x756e6547 && leaf0->ecx == 0x6c65746e
            && leaf0->edx == 0x49656e69) {
            return AU_VENDOR_INTEL;
        }
        return AU_VENDOR_OTHER;
    }

    /* Family ID from leaf-1 EAX: ExtFamily[27:20] + BaseFamily[11:8].
     * Out-of-range (below Zen or above AU_FAMILY_MAX) => UNKNOWN. Upper clamp
     * rejects garbage reads. */
    static inline uint16_t au_cpuid_family(uint32_t eax_leaf1)
    {
        uint16_t family = (uint16_t)(au_extract32(eax_leaf1, 20, 8)
                                     + au_extract32(eax_leaf1, 8, 4));
        if (family < (uint16_t)AU_FAMILY_17H
            || family > (uint16_t)AU_FAMILY_MAX) {
            return (uint16_t)AU_FAMILY_UNKNOWN;
        }
        return family;
    }

    /* Model number from leaf-1 EAX: (ExtModel[19:16] << 4) | BaseModel[7:4].
     * Mirrors getModel. */
    static inline uint16_t au_cpuid_model(uint32_t eax_leaf1)
    {
        return (uint16_t)((au_extract32(eax_leaf1, 16, 4) << 4)
                          | au_extract32(eax_leaf1, 4, 4));
    }

    /* Stepping from leaf-1 EAX (bits [3:0]). Mirrors getStepping. */
    static inline uint16_t au_cpuid_stepping(uint32_t eax_leaf1)
    {
        return (uint16_t)au_extract32(eax_leaf1, 0, 4);
    }

    /* Per-register subset test: true iff every bit set in `expected` is also
     * set in `actual` across all four registers. Mirrors CpuidUtils::hasFlag.
     */
    static inline bool au_cpuid_has_bits(const au_cpuid_regs_t* expected,
                                         const au_cpuid_regs_t* actual)
    {
        return ((expected->eax & actual->eax) == expected->eax)
               && ((expected->ebx & actual->ebx) == expected->ebx)
               && ((expected->ecx & actual->ecx) == expected->ecx)
               && ((expected->edx & actual->edx) == expected->edx);
    }

    /* Thread-affinity primitives (header-only, au_platform.h-guarded).
     * au_cpuid_init calls au_affinity_select_target to choose a core
     * (validating specific requests, picking first-allowed, or crash-safe
     * E-core on hybrid), pins around the CPUID sweep, then restores. Mask is a
     * word array indexed by GLOBAL logical CPU (Linux: kernel numbering;
     * Windows: flat across groups). Linux uses syscall(2) (no _GNU_SOURCE).
     * Windows is GROUP-AWARE (multi-group via forward-declared GROUP_AFFINITY,
     * up to 8 groups × 64 = 512 CPUs). */

#if AU_OS_IS_LINUX

    /* Upper bound on logical CPUs (matches kernel CONFIG_NR_CPUS). Cores >=
     * this index degrade gracefully in au_cpuid_init. */
#define AU_AFFINITY_MAX_CPUS 1024
#define AU_AFFINITY_NWORDS                                                     \
    (AU_AFFINITY_MAX_CPUS / (int)(8 * sizeof(unsigned long)))

    typedef struct au_affinity
    {
        unsigned long mask[AU_AFFINITY_NWORDS];
        bool          valid; /* mask holds a genuinely-saved affinity */
    } au_affinity_t;

    /* FULL allowed set of the calling thread, word-array indexed by global
     * logical CPU. On Linux, sched_getaffinity fills this; shape matches
     * au_affinity_t. */
    typedef struct au_affinity_mask
    {
        unsigned long w[AU_AFFINITY_NWORDS];
        bool          valid;
    } au_affinity_mask_t;

    /* Capture the calling thread's current affinity. Returns true on success.
     */
    static inline bool au_affinity_save(au_affinity_t* saved)
    {
        long rc;
        int  i;
        for (i = 0; i < AU_AFFINITY_NWORDS; i++)
            saved->mask[i] = 0;
        saved->valid = false;
        /* tid 0 == calling thread. */
        rc =
            syscall(SYS_sched_getaffinity, 0, sizeof(saved->mask), saved->mask);
        if (rc < 0)
            return false;
        saved->valid = true;
        return true;
    }

    /* Read the calling thread's FULL allowed set into `out`. On Linux, global
     * index directly indexes the word array. */
    static inline bool au_affinity_read_mask(au_affinity_mask_t* out)
    {
        long rc;
        int  i;
        for (i = 0; i < AU_AFFINITY_NWORDS; i++)
            out->w[i] = 0;
        out->valid = false;
        rc         = syscall(SYS_sched_getaffinity, 0, sizeof(out->w), out->w);
        if (rc < 0)
            return false;
        out->valid = true;
        return true;
    }

    /* Pin the calling thread to exactly `core`. Returns true on success. */
    static inline bool au_affinity_set(int core)
    {
        unsigned long mask[AU_AFFINITY_NWORDS];
        int           i;
        long          rc;
        if (core < 0 || core >= AU_AFFINITY_MAX_CPUS)
            return false;
        for (i = 0; i < AU_AFFINITY_NWORDS; i++)
            mask[i] = 0;
        mask[core / (int)(8 * sizeof(unsigned long))] |=
            ((unsigned long)1 << (core % (int)(8 * sizeof(unsigned long))));
        rc = syscall(SYS_sched_setaffinity, 0, sizeof(mask), mask);
        return rc == 0;
    }

    /* Group-aware pin. On Linux, wraps au_affinity_set (no group concept);
     * uniform GLOBAL-index interface across Linux/Windows. */
    static inline bool au_affinity_pin(int global_core)
    {
        return au_affinity_set(global_core);
    }

    /* Restore a previously-saved affinity. No-op if the save did not succeed.
     */
    static inline void au_affinity_restore(const au_affinity_t* saved)
    {
        if (!saved->valid)
            return;
        (void)syscall(
            SYS_sched_setaffinity, 0, sizeof(saved->mask), saved->mask);
    }

#elif AU_OS_IS_WINDOWS

/* Same ceiling as Linux: up to 8 processor groups × 64 = 512, well under 1024.
 * Cores >= this index degrade gracefully. */
#define AU_AFFINITY_MAX_CPUS 1024
#define AU_AFFINITY_NWORDS                                                     \
    (AU_AFFINITY_MAX_CPUS / (int)(8 * sizeof(unsigned long)))
#define AU_AFFINITY_MAX_GROUPS 8

/* Forward declarations of Win32 affinity (no <windows.h> needed). KAFFINITY is
 * pointer-sized (64-bit on _WIN64 = one processor group). Use `unsigned long
 * long` (not __int64) to avoid -Wlanguage-extension-token warnings. */
#if defined(_WIN64)
typedef unsigned long long AU_DWORD_PTR;
typedef unsigned long long AU_KAFFINITY;
#else
typedef unsigned long AU_DWORD_PTR;
typedef unsigned long AU_KAFFINITY;
#endif

/* GROUP_AFFINITY interop without <windows.h>. Forward-declare `struct
 * _GROUP_AFFINITY` as incomplete type (compatible with winnt.h in either
 * include order); use our own au_group_affinity_t (identical layout) for
 * storage, cast at call boundary. */
struct _GROUP_AFFINITY; /* incomplete; completed by winnt.h iff present */

typedef struct au_group_affinity
{
    AU_KAFFINITY   Mask;
    unsigned short Group;
    unsigned short Reserved[3];
} au_group_affinity_t;

__declspec(dllimport) void* __stdcall
GetCurrentThread(void);
__declspec(dllimport) AU_DWORD_PTR __stdcall
SetThreadAffinityMask(void* hThread, AU_DWORD_PTR dwThreadAffinityMask);

/* Multi-group enumeration + group-aware get/set. GetActiveProcessorCount takes
 * ALL_PROCESSOR_GROUPS (0xffff) or a specific group. GROUP_AFFINITY-taking
 * calls use `struct _GROUP_AFFINITY*` (== SDK's PGROUP_AFFINITY), compatible in
 * either include order. */
#define AU_ALL_PROCESSOR_GROUPS ((unsigned short)0xffff)
__declspec(dllimport) unsigned short __stdcall
GetActiveProcessorGroupCount(void);
__declspec(dllimport) unsigned long __stdcall
GetActiveProcessorCount(unsigned short GroupNumber);
__declspec(dllimport) int __stdcall
GetThreadGroupAffinity(void* hThread, struct _GROUP_AFFINITY* GroupAffinity);
__declspec(dllimport) int __stdcall
SetThreadGroupAffinity(void*                         hThread,
                       const struct _GROUP_AFFINITY* GroupAffinity,
                       struct _GROUP_AFFINITY*       PreviousGroupAffinity);

typedef struct au_affinity
{
    au_group_affinity_t prev; /* previous group-affinity captured on pin */
    bool                valid;
} au_affinity_t;

typedef struct au_affinity_mask
{
    unsigned long w[AU_AFFINITY_NWORDS];
    bool          valid;
} au_affinity_mask_t;

/* Global-index ↔ (group, bit) mapping. Global index = flat enumeration across
 * groups: group 0 owns [0, size0), group 1 [size0, size0+size1), etc. */
static inline int
au_affinity_win_group_base(unsigned short group)
{
    unsigned short g;
    int            base = 0;
    for (g = 0; g < group; g++)
        base += (int)GetActiveProcessorCount(g);
    return base;
}

/* Split a global index into (group, bit). Returns true if within an active
 * group, false if past the last group. */
static inline bool
au_affinity_win_global_to_group(int             global_core,
                                unsigned short* out_group,
                                unsigned short* out_bit)
{
    unsigned short g;
    unsigned short ngroups;
    int            base = 0;
    if (global_core < 0)
        return false;
    ngroups = GetActiveProcessorGroupCount();
    for (g = 0; g < ngroups; g++) {
        int size = (int)GetActiveProcessorCount(g);
        if (global_core < base + size) {
            *out_group = g;
            *out_bit   = (unsigned short)(global_core - base);
            return true;
        }
        base += size;
    }
    return false;
}

/* Capture the calling thread's current group-affinity for au_affinity_restore.
 * au_affinity_pin passes NULL for previous-affinity out-param, so save must
 * read via GetThreadGroupAffinity (mirrors Linux sched_getaffinity). */
static inline bool
au_affinity_save(au_affinity_t* saved)
{
    int i;
    saved->prev.Mask  = 0;
    saved->prev.Group = 0;
    for (i = 0; i < 3; i++)
        saved->prev.Reserved[i] = 0;
    saved->valid = false;
    if (!GetThreadGroupAffinity(GetCurrentThread(),
                                (struct _GROUP_AFFINITY*)&saved->prev))
        return false;
    saved->valid = true;
    return true;
}

/* Read the calling thread's FULL allowed set across ALL groups into flat
 * global-index word array. A Windows thread lives in ONE group; only that
 * group's bits are marked (matches Linux behavior). */
static inline bool
au_affinity_read_mask(au_affinity_mask_t* out)
{
    au_group_affinity_t ga;
    int                 base;
    unsigned short      bit;
    int                 i;
    for (i = 0; i < AU_AFFINITY_NWORDS; i++)
        out->w[i] = 0;
    out->valid = false;
    if (!GetThreadGroupAffinity(GetCurrentThread(),
                                (struct _GROUP_AFFINITY*)&ga))
        return false;
    base = au_affinity_win_group_base(ga.Group);
    for (bit = 0; bit < (unsigned short)(8 * sizeof(AU_KAFFINITY)); bit++) {
        if (ga.Mask & ((AU_KAFFINITY)1 << bit)) {
            int gi = base + (int)bit;
            if (gi >= 0 && gi < AU_AFFINITY_MAX_CPUS)
                out->w[gi / (int)(8 * sizeof(unsigned long))] |=
                    ((unsigned long)1
                     << (gi % (int)(8 * sizeof(unsigned long))));
        }
    }
    out->valid = true;
    return true;
}

/* Group-aware pin to a GLOBAL logical index. Splits into (group, bit), builds
 * single-bit GROUP_AFFINITY, applies with SetThreadGroupAffinity (crosses
 * groups). Fallback to legacy path if group enumeration fails. */
static inline bool
au_affinity_pin(int global_core)
{
    au_group_affinity_t ga;
    unsigned short      group, bit;
    int                 i;
    if (global_core < 0)
        return false;
    if (!au_affinity_win_global_to_group(global_core, &group, &bit)) {
        /* Legacy single-group fallback for group 0 only. */
        AU_DWORD_PTR prev;
        if (global_core >= (int)(8 * sizeof(AU_DWORD_PTR)))
            return false;
        prev = SetThreadAffinityMask(GetCurrentThread(),
                                     ((AU_DWORD_PTR)1 << global_core));
        return prev != 0;
    }
    ga.Mask  = ((AU_KAFFINITY)1 << bit);
    ga.Group = group;
    for (i = 0; i < 3; i++)
        ga.Reserved[i] = 0;
    return SetThreadGroupAffinity(GetCurrentThread(),
                                  (struct _GROUP_AFFINITY*)&ga,
                                  (struct _GROUP_AFFINITY*)0)
           != 0;
}

/* Legacy single-group set for tests. Prefer au_affinity_pin(); this only
 * reaches cores 0..63 in the calling thread's current group. */
static inline bool
au_affinity_set(int core)
{
    AU_DWORD_PTR prev;
    if (core < 0 || core >= (int)(8 * sizeof(AU_DWORD_PTR)))
        return false;
    prev = SetThreadAffinityMask(GetCurrentThread(), ((AU_DWORD_PTR)1 << core));
    return prev != 0;
}

static inline void
au_affinity_restore(const au_affinity_t* saved)
{
    if (!saved->valid)
        return;
    (void)SetThreadGroupAffinity(GetCurrentThread(),
                                 (const struct _GROUP_AFFINITY*)&saved->prev,
                                 (struct _GROUP_AFFINITY*)0);
}

#else /* neither Linux nor Windows: affinity unsupported -- always degrade */

typedef struct au_affinity
{
    bool valid;
} au_affinity_t;

typedef struct au_affinity_mask
{
    bool valid;
} au_affinity_mask_t;

static inline bool
au_affinity_save(au_affinity_t* saved)
{
    saved->valid = false;
    return false;
}
static inline bool
au_affinity_read_mask(au_affinity_mask_t* out)
{
    out->valid = false;
    return false;
}
static inline bool
au_affinity_set(int core)
{
    (void)core;
    return false;
}
static inline bool
au_affinity_pin(int global_core)
{
    (void)global_core;
    return false;
}
static inline void
au_affinity_restore(const au_affinity_t* saved)
{
    (void)saved;
}

#endif /* affinity primitives */

    /* ---- mask query helpers (operate on the flat global-index word array) ---
     */
#if AU_OS_IS_LINUX || AU_OS_IS_WINDOWS
    /* Is the global logical index `core` set in the allowed mask? */
    static inline bool au_affinity_mask_test(const au_affinity_mask_t* m,
                                             int                       core)
    {
        if (!m->valid || core < 0 || core >= AU_AFFINITY_MAX_CPUS)
            return false;
        return (m->w[core / (int)(8 * sizeof(unsigned long))]
                >> (core % (int)(8 * sizeof(unsigned long))))
               & 1u;
    }

    /* Lowest global logical index set in the mask, or -1 if none/invalid. C
     * analogue of X86Cpu::getFirstCore. */
    static inline int au_affinity_mask_first(const au_affinity_mask_t* m)
    {
        int i, b;
        if (!m->valid)
            return -1;
        for (i = 0; i < AU_AFFINITY_NWORDS; i++) {
            if (m->w[i] == 0)
                continue;
            for (b = 0; b < (int)(8 * sizeof(unsigned long)); b++) {
                if (m->w[i] & ((unsigned long)1 << b))
                    return i * (int)(8 * sizeof(unsigned long)) + b;
            }
        }
        return -1;
    }
#else
static inline bool
au_affinity_mask_test(const au_affinity_mask_t* m, int core)
{
    (void)m;
    (void)core;
    return false;
}
static inline int
au_affinity_mask_first(const au_affinity_mask_t* m)
{
    (void)m;
    return -1;
}
#endif

    /* ---------------------------------------------------------------------- *
     *                       State: the resolved handle                       *
     * ---------------------------------------------------------------------- */

    /* Sentinel cpu number meaning "the current CPU". */
#define AU_CPUID_CURRENT_CPU (-1)

    /* Flag bitmap: dense, indexed directly by au_cpuid_flag_t. Replaces
     * std::map<EFlag,bool>. */
#define AU_CPUID_BITMAP_WORDS (((int)AU_FLAG_MAX / 64) + 1)
    typedef struct au_flag_set
    {
        uint64_t w[AU_CPUID_BITMAP_WORDS];
    } au_flag_set_t;

    static inline void au_flag_set(au_flag_set_t* s, unsigned flag)
    {
        s->w[flag >> 6] |= ((uint64_t)1 << (flag & 63));
    }

    static inline bool au_flag_get(const au_flag_set_t* s, unsigned flag)
    {
        return (s->w[flag >> 6] >> (flag & 63)) & 1u;
    }

    /* Feature table row: run cpuid with `req`; au_cpuid_has_bits(&expected,
     * &response) tells whether `flag` is present. */
    typedef struct au_cpuid_entry
    {
        au_cpuid_regs_t req;
        au_cpuid_regs_t expected;
        uint16_t        flag;
    } au_cpuid_entry_t;

    /* Injectable XGETBV: returns XCR[xcr]. Same role as au_cpuid_raw_fn. */
    typedef uint64_t (*au_xgetbv_fn)(uint32_t xcr, void* ctx);

    /* Fully-resolved CPU descriptor. au_cpuid_init() materializes it once;
     * surfaces are pure decoders over these fields. */
    typedef struct au_cpu_info
    {
        int           cpu_num;
        au_vendor_t   vendor;
        uint16_t      family;
        uint16_t      model;
        uint16_t      stepping;
        au_uarch_t    uarch;
        au_flag_set_t avail;  /* was m_avail_flags  */
        au_flag_set_t usable; /* was m_usable_flags */
        bool          is_x86_64_v2;
        bool          is_x86_64_v3;
        bool          is_x86_64_v4;
        bool          is_zen_family;
        /* True when requested core was pinned, OR when AU_CPUID_CURRENT_CPU, OR
         * mock/trampoline (raw_fn set). False only when specific core pin
         * failed (graceful degrade to current core). */
        bool affinity_honored;
        /* Mock/override hook: when non-NULL, used instead of real cpuid.
         * Replaces virtual CpuidUtils* injection. Caller sets before
         * au_cpuid_init(); init preserves it. */
        void (*raw_fn)(uint32_t         eax,
                       uint32_t         ecx,
                       au_cpuid_regs_t* out,
                       void*            ctx);
        void* raw_ctx;
        /* Callers that build this on the stack must zero-initialize it, because
         * au_cpuid_init() reads xgetbv_fn on every resolve. Mock/override hook
         * for XGETBV(0) (OS-enabled register state). Read only when CPUID
         * reports OSXSAVE. NULL means: real XGETBV when raw_fn is NULL;
         * otherwise (mocked CPUID) assume all state is enabled, so CPUID-only
         * mocks do not depend on the host OS. */
        au_xgetbv_fn xgetbv_fn;
        void*        xgetbv_ctx;
        /* Hybrid package bit, CPUID.(EAX=7,ECX=0):EDX[15], read from the
         * capture CPU by au_cpuid_init(). Package-wide on Intel: it does not
         * say which CPUs in the allowed set are P or E cores. Appended last
         * (ABI). */
        bool is_hybrid;
    } au_cpu_info_t;

    /* ---------------------------------------------------------------------- *
     *   Feature table (bit -> flag). 1:1 port of CPUID_MAP in X86RawData.cc.  *
     *   A row {a,b,c,d} for req means eax=a, ebx=b, ecx=c (subleaf), edx=d.   *
     * ---------------------------------------------------------------------- */
    static const au_cpuid_entry_t au_cpuid_map[] = {
        /* leaf 1, ECX feature identifiers */
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00000001, 0 }, AU_FLAG_sse3 },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00000002, 0 }, AU_FLAG_pclmulqdq },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00000004, 0 }, AU_FLAG_dtes64 },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00000008, 0 }, AU_FLAG_monitor },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00000010, 0 }, AU_FLAG_dscpl },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00000020, 0 }, AU_FLAG_vmx },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00000040, 0 }, AU_FLAG_smx },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00000080, 0 }, AU_FLAG_est },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00000100, 0 }, AU_FLAG_tm2 },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00000200, 0 }, AU_FLAG_ssse3 },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00000400, 0 }, AU_FLAG_cid },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00001000, 0 }, AU_FLAG_fma },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00002000, 0 }, AU_FLAG_cx16 },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00004000, 0 }, AU_FLAG_xtpr },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00008000, 0 }, AU_FLAG_pdcm },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00020000, 0 }, AU_FLAG_pcid },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00040000, 0 }, AU_FLAG_dca },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00080000, 0 }, AU_FLAG_sse4_1 },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00100000, 0 }, AU_FLAG_sse4_2 },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00200000, 0 }, AU_FLAG_x2apic },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00400000, 0 }, AU_FLAG_movbe },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x00800000, 0 }, AU_FLAG_popcnt },
        { { 0x00000001, 0, 0, 0 },
          { 0, 0, 0x01000000, 0 },
          AU_FLAG_tsc_deadline },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x02000000, 0 }, AU_FLAG_aes },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x04000000, 0 }, AU_FLAG_xsave },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x08000000, 0 }, AU_FLAG_osxsave },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x10000000, 0 }, AU_FLAG_avx },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x20000000, 0 }, AU_FLAG_f16c },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0x40000000, 0 }, AU_FLAG_rdrand },
        { { 0x00000001, 0, 0, 0 },
          { 0, 0, 0x80000000, 0 },
          AU_FLAG_hypervisor },
        /* leaf 1, EDX feature identifiers */
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00000001 }, AU_FLAG_fpu },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00000002 }, AU_FLAG_vme },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00000004 }, AU_FLAG_de },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00000008 }, AU_FLAG_pse },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00000010 }, AU_FLAG_tsc },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00000020 }, AU_FLAG_msr },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00000040 }, AU_FLAG_pae },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00000080 }, AU_FLAG_mce },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00000100 }, AU_FLAG_cx8 },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00000200 }, AU_FLAG_apic },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00000800 }, AU_FLAG_sep },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00001000 }, AU_FLAG_mtrr },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00002000 }, AU_FLAG_pge },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00004000 }, AU_FLAG_mca },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00008000 }, AU_FLAG_cmov },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00010000 }, AU_FLAG_pat },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00020000 }, AU_FLAG_pse36 },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00040000 }, AU_FLAG_pn },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00080000 }, AU_FLAG_clflush },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00200000 }, AU_FLAG_ds },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00400000 }, AU_FLAG_acpi },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x00800000 }, AU_FLAG_mmx },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x01000000 }, AU_FLAG_fxsr },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x02000000 }, AU_FLAG_sse },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x04000000 }, AU_FLAG_sse2 },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x08000000 }, AU_FLAG_ss },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x10000000 }, AU_FLAG_ht },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x20000000 }, AU_FLAG_tm },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x40000000 }, AU_FLAG_ia64 },
        { { 0x00000001, 0, 0, 0 }, { 0, 0, 0, 0x80000000 }, AU_FLAG_pbe },

        { { 0x00000006, 0, 0, 0 }, { 0x00000004, 0, 0, 0 }, AU_FLAG_arat },
        /* leaf 7 subleaf 0, structured extended feature identifiers (EBX) */
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00000001, 0, 0 }, AU_FLAG_fsgsbase },
        { { 0x00000007, 0, 0, 0 },
          { 0, 0x00000002, 0, 0 },
          AU_FLAG_tsc_adjust },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00000008, 0, 0 }, AU_FLAG_bmi1 },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00000010, 0, 0 }, AU_FLAG_hle },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00000020, 0, 0 }, AU_FLAG_avx2 },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00000080, 0, 0 }, AU_FLAG_smep },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00000100, 0, 0 }, AU_FLAG_bmi2 },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00000200, 0, 0 }, AU_FLAG_erms },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00000400, 0, 0 }, AU_FLAG_invpcid },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00000800, 0, 0 }, AU_FLAG_rtm },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00004000, 0, 0 }, AU_FLAG_mpx },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00010000, 0, 0 }, AU_FLAG_avx512f },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00020000, 0, 0 }, AU_FLAG_avx512dq },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00040000, 0, 0 }, AU_FLAG_rdseed },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00080000, 0, 0 }, AU_FLAG_adx },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00100000, 0, 0 }, AU_FLAG_smap },
        { { 0x00000007, 0, 0, 0 },
          { 0, 0x00200000, 0, 0 },
          AU_FLAG_avx512ifma },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x00400000, 0, 0 }, AU_FLAG_pcommit },
        { { 0x00000007, 0, 0, 0 },
          { 0, 0x00800000, 0, 0 },
          AU_FLAG_clflushopt },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x01000000, 0, 0 }, AU_FLAG_clwb },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x04000000, 0, 0 }, AU_FLAG_avx512pf },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x08000000, 0, 0 }, AU_FLAG_avx512er },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x10000000, 0, 0 }, AU_FLAG_avx512cd },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x20000000, 0, 0 }, AU_FLAG_sha_ni },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x40000000, 0, 0 }, AU_FLAG_avx512bw },
        { { 0x00000007, 0, 0, 0 }, { 0, 0x80000000, 0, 0 }, AU_FLAG_avx512vl },
        /* leaf 7 subleaf 0 (ECX) */
        { { 0x00000007, 0, 0, 0 },
          { 0, 0, 0x00000002, 0 },
          AU_FLAG_avx512vbmi },
        { { 0x00000007, 0, 0, 0 }, { 0, 0, 0x00000004, 0 }, AU_FLAG_umip },
        { { 0x00000007, 0, 0, 0 }, { 0, 0, 0x00000008, 0 }, AU_FLAG_pku },
        { { 0x00000007, 0, 0, 0 }, { 0, 0, 0x00000010, 0 }, AU_FLAG_ospke },
        { { 0x00000007, 0, 0, 0 },
          { 0, 0, 0x00000040, 0 },
          AU_FLAG_avx512vbmi2 },
        { { 0x00000007, 0, 0, 0 }, { 0, 0, 0x00000200, 0 }, AU_FLAG_vaes },
        { { 0x00000007, 0, 0, 0 },
          { 0, 0, 0x00000400, 0 },
          AU_FLAG_vpclmulqdq },
        { { 0x00000007, 0, 0, 0 },
          { 0, 0, 0x00000800, 0 },
          AU_FLAG_avx512_vnni },
        { { 0x00000007, 0, 0, 0 },
          { 0, 0, 0x00001000, 0 },
          AU_FLAG_avx512_bitalg },
        { { 0x00000007, 0, 0, 0 },
          { 0, 0, 0x00004000, 0 },
          AU_FLAG_avx512_vpopcntdq },
        { { 0x00000007, 0, 0, 0 }, { 0, 0, 0x00010000, 0 }, AU_FLAG_la57 },
        { { 0x00000007, 0, 0, 0 }, { 0, 0, 0x00400000, 0 }, AU_FLAG_rdpid },
        { { 0x00000007, 0, 0, 0 }, { 0, 0, 0x08000000, 0 }, AU_FLAG_movdiri },
        { { 0x00000007, 0, 0, 0 }, { 0, 0, 0x00000100, 0 }, AU_FLAG_gfni },
        { { 0x00000007, 0, 0, 0 }, { 0, 0, 0x10000000, 0 }, AU_FLAG_movdir64b },
        /* leaf 7 subleaf 0 (EDX) */
        { { 0x00000007, 0, 0, 0 },
          { 0, 0, 0, 0x00000004 },
          AU_FLAG_avx512_4vnniw },
        { { 0x00000007, 0, 0, 0 },
          { 0, 0, 0, 0x00000008 },
          AU_FLAG_avx512_4fmaps },
        { { 0x00000007, 0, 0, 0 },
          { 0, 0, 0, 0x00000100 },
          AU_FLAG_avx512_vpintersect },
        /* leaf 0xd subleaf 1, XSAVE feature bits: EAX[0] XSAVEOPT, EAX[1]
           XSAVEC, EAX[2] XGETBV1, EAX[3] XSAVES. */
        { { 0x0000000d, 0, 0x00000001, 0 },
          { 0x00000001, 0, 0, 0 },
          AU_FLAG_xsaveopt },
        { { 0x0000000d, 0, 0x00000001, 0 },
          { 0x00000002, 0, 0, 0 },
          AU_FLAG_xsavec },
        { { 0x0000000d, 0, 0x00000001, 0 },
          { 0x00000004, 0, 0, 0 },
          AU_FLAG_xgetbv1 },
        { { 0x0000000d, 0, 0x00000001, 0 },
          { 0x00000008, 0, 0, 0 },
          AU_FLAG_xsaves },
        /* leaf 0x80000001 (ECX) feature identifiers */
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00000001, 0 }, AU_FLAG_lahf_lm },
        { { 0x80000001, 0, 0, 0 },
          { 0, 0, 0x00000002, 0 },
          AU_FLAG_cmp_legacy },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00000004, 0 }, AU_FLAG_svm },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00000008, 0 }, AU_FLAG_extapic },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00000010, 0 }, AU_FLAG_cr8legacy },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00000020, 0 }, AU_FLAG_abm },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00000040, 0 }, AU_FLAG_sse4a },
        { { 0x80000001, 0, 0, 0 },
          { 0, 0, 0x00000080, 0 },
          AU_FLAG_misalignsse },
        { { 0x80000001, 0, 0, 0 },
          { 0, 0, 0x00000100, 0 },
          AU_FLAG__3dnowprefetch },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00000200, 0 }, AU_FLAG_osvw },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00000400, 0 }, AU_FLAG_ibs },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00000800, 0 }, AU_FLAG_xop },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00001000, 0 }, AU_FLAG_skinit },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00002000, 0 }, AU_FLAG_wdt },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00008000, 0 }, AU_FLAG_lwp },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00010000, 0 }, AU_FLAG_fma4 },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00020000, 0 }, AU_FLAG_tce },
        { { 0x80000001, 0, 0, 0 },
          { 0, 0, 0x00080000, 0 },
          AU_FLAG_nodeid_msr },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00200000, 0 }, AU_FLAG_tbm },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0x00400000, 0 }, AU_FLAG_topoext },
        { { 0x80000001, 0, 0, 0 },
          { 0, 0, 0x00800000, 0 },
          AU_FLAG_perfctr_core },
        { { 0x80000001, 0, 0, 0 },
          { 0, 0, 0x01000000, 0 },
          AU_FLAG_perfctr_nb },
        /* leaf 0x80000001 (EDX) */
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0, 0x00000800 }, AU_FLAG_syscall },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0, 0x00100000 }, AU_FLAG_nxxd },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0, 0x00400000 }, AU_FLAG_mmxext },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0, 0x02000000 }, AU_FLAG_fxsr_opt },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0, 0x04000000 }, AU_FLAG_pdpe1gb },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0, 0x08000000 }, AU_FLAG_rdtscp },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0, 0x20000000 }, AU_FLAG_lmi64 },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0, 0x40000000 }, AU_FLAG__3dnowext },
        { { 0x80000001, 0, 0, 0 }, { 0, 0, 0, 0x80000000 }, AU_FLAG__3dnow },

        { { 0x80000007, 0, 0, 0 }, { 0, 0, 0, 0x00000100 }, AU_FLAG_invtsc },

        { { 0x8000000A, 0, 0, 0 }, { 0, 0, 0, 0x00000001 }, AU_FLAG_npt },
        { { 0x8000000A, 0, 0, 0 }, { 0, 0, 0, 0x00000002 }, AU_FLAG_lbrv },
        { { 0x8000000A, 0, 0, 0 }, { 0, 0, 0, 0x00000004 }, AU_FLAG_svm_lock },
        { { 0x8000000A, 0, 0, 0 }, { 0, 0, 0, 0x00000008 }, AU_FLAG_nrip_save },
        { { 0x8000000A, 0, 0, 0 }, { 0, 0, 0, 0x00000010 }, AU_FLAG_tsc_scale },
        { { 0x8000000A, 0, 0, 0 },
          { 0, 0, 0, 0x00000020 },
          AU_FLAG_vmcb_clean },
        { { 0x8000000A, 0, 0, 0 },
          { 0, 0, 0, 0x00000040 },
          AU_FLAG_flushbyasid },
        { { 0x8000000A, 0, 0, 0 },
          { 0, 0, 0, 0x00000080 },
          AU_FLAG_decodeassists },
        { { 0x8000000A, 0, 0, 0 },
          { 0, 0, 0, 0x00000400 },
          AU_FLAG_pause_filter },
        { { 0x8000000A, 0, 0, 0 },
          { 0, 0, 0, 0x00001000 },
          AU_FLAG_pfthreshold },
        { { 0x8000000A, 0, 0, 0 }, { 0, 0, 0, 0x00080000 }, AU_FLAG_x2avic },

        { { 0xC0000001, 0, 0, 0 }, { 0, 0, 0, 0x00000004 }, AU_FLAG_xstore },
        { { 0xC0000001, 0, 0, 0 }, { 0, 0, 0, 0x00000008 }, AU_FLAG_xstore_en },
        { { 0xC0000001, 0, 0, 0 }, { 0, 0, 0, 0x00000040 }, AU_FLAG_xcrypt },
        { { 0xC0000001, 0, 0, 0 }, { 0, 0, 0, 0x00000080 }, AU_FLAG_xcrypt_en },
        { { 0xC0000001, 0, 0, 0 }, { 0, 0, 0, 0x00000100 }, AU_FLAG_ace2 },
        { { 0xC0000001, 0, 0, 0 }, { 0, 0, 0, 0x00000200 }, AU_FLAG_ace2_en },
        { { 0xC0000001, 0, 0, 0 }, { 0, 0, 0, 0x00000400 }, AU_FLAG_phe },
        { { 0xC0000001, 0, 0, 0 }, { 0, 0, 0, 0x00000800 }, AU_FLAG_phe_en },
        { { 0xC0000001, 0, 0, 0 }, { 0, 0, 0, 0x00001000 }, AU_FLAG_pmm },
        { { 0xC0000001, 0, 0, 0 }, { 0, 0, 0, 0x00002000 }, AU_FLAG_pmm_en },

        /* leaf 7 subleaf 1 (EAX) */
        { { 0x00000007, 0, 1, 0 },
          { 0x00000020, 0, 0, 0 },
          AU_FLAG_avx512_bf16 },
        { { 0x00000007, 0, 1, 0 }, { 0x00000010, 0, 0, 0 }, AU_FLAG_avxvnni },
        /* AVX512_FP16 - leaf 7 subleaf 0 EDX bit 23 */
        { { 0x00000007, 0, 0, 0 },
          { 0, 0, 0, 0x00800000 },
          AU_FLAG_avx512_fp16 },
        /* AVX_IFMA - leaf 7 subleaf 1 EAX bit 23 */
        { { 0x00000007, 0, 1, 0 }, { 0x00800000, 0, 0, 0 }, AU_FLAG_avx_ifma },
        /* AVX_VNNI_INT8 - leaf 7 subleaf 1 EDX bit 4 */
        { { 0x00000007, 0, 1, 0 },
          { 0, 0, 0, 0x00000010 },
          AU_FLAG_avx_vnni_int8 },
        /* AVX_NE_CONVERT - leaf 7 subleaf 1 EDX bit 5 */
        { { 0x00000007, 0, 1, 0 },
          { 0, 0, 0, 0x00000020 },
          AU_FLAG_avx_ne_convert },
        /* AVX_VNNI_INT16 - leaf 7 subleaf 1 EDX bit 10 */
        { { 0x00000007, 0, 1, 0 },
          { 0, 0, 0, 0x00000400 },
          AU_FLAG_avx_vnni_int16 },
        /* AVX10 - leaf 7 subleaf 1 EDX bit 19 */
        { { 0x00000007, 0, 1, 0 }, { 0, 0, 0, 0x00080000 }, AU_FLAG_avx10 },

        /* CLZERO - leaf 0x80000008 EBX bit 0 */
        { { 0x80000008, 0, 0, 0 }, { 0, 0x00000001, 0, 0 }, AU_FLAG_clzero },
        /* AVX512_BMM - leaf 0x80000021 EAX bit 23 */
        { { 0x80000021, 0, 0, 0 },
          { 0x00800000, 0, 0, 0 },
          AU_FLAG_avx512_bmm },
    };

    enum
    {
        AU_CPUID_MAP_COUNT =
            (int)(sizeof(au_cpuid_map) / sizeof(au_cpuid_map[0]))
    };

    /* ---------------------------------------------------------------------- *
     *                         Resolver + queries                             *
     * ---------------------------------------------------------------------- */

    /* Read a leaf, honoring the mock hook if installed. */
    static inline void au_cpuid_read(const au_cpu_info_t* c,
                                     uint32_t             eax,
                                     uint32_t             ecx,
                                     au_cpuid_regs_t*     out)
    {
        if (c->raw_fn) {
            c->raw_fn(eax, ecx, out, c->raw_ctx);
        } else {
            au_cpuid_raw(eax, ecx, out);
        }
    }

    /* Injectable-raw signature (same as au_cpu_info_t::raw_fn). Pass NULL for
     * real CPUID; pass hook+ctx to route through mock / SimNow trampoline. */
    typedef void (*au_cpuid_raw_fn)(uint32_t         eax,
                                    uint32_t         ecx,
                                    au_cpuid_regs_t* out,
                                    void*            ctx);

    /* One-shot read of a single leaf via the injectable-raw path. */
    static inline void au_cpuid_read_leaf(au_cpuid_raw_fn  raw_fn,
                                          void*            raw_ctx,
                                          uint32_t         eax,
                                          uint32_t         ecx,
                                          au_cpuid_regs_t* out)
    {
        if (raw_fn) {
            raw_fn(eax, ecx, out, raw_ctx);
        } else {
            au_cpuid_raw(eax, ecx, out);
        }
    }

    /* Intel hybrid core-type values from CPUID.1A:EAX[31:24]. */
#define AU_CPUID_CORE_TYPE_ATOM 0x20 /* E-core (Atom). */
#define AU_CPUID_CORE_TYPE_CORE 0x40 /* P-core (Core).  */

    /* Whether the package is hybrid (heterogeneous): CPUID leaf 0x7 subleaf 0
     * EDX bit 15. Zero on all AMD and pre-Alder-Lake Intel. Reports
     * package-level mixing; use au_cpuid_read_core_type() per-core.
     * raw_fn==NULL reads real hardware; hook routes through mock/SimNow. */
    static inline bool au_cpuid_read_is_hybrid(au_cpuid_raw_fn raw_fn,
                                               void*           raw_ctx)
    {
        au_cpuid_regs_t r;
        au_cpuid_read_leaf(raw_fn, raw_ctx, 0x00000007, 0, &r);
        return au_extract32(r.edx, 15, 1) != 0;
    }

    /* Core type of the core this runs on: CPUID leaf 0x1A subleaf 0 EAX[31:24].
     * Per-core query; must execute on the core being probed (caller pins
     * first). Intel: 0x40=Core (P-core), 0x20=Atom (E-core); 0 if unsupported.
     * raw_fn==NULL reads real hardware; hook routes through mock/SimNow. */
    static inline uint32_t au_cpuid_read_core_type(au_cpuid_raw_fn raw_fn,
                                                   void*           raw_ctx)
    {
        au_cpuid_regs_t r;
        au_cpuid_read_leaf(raw_fn, raw_ctx, 0x0000001A, 0, &r);
        return au_extract32(r.eax, 24, 8);
    }

    /* ---------------------------------------------------------------------- *
     *   OS-enabled register state (XCR0) * CPUID reports what the processor
     * implements; XCR0 reports which        * register state the OS has
     * enabled. A feature whose state is disabled   * cannot execute, so
     * `usable` is masked by it. `avail` stays the raw     * CPUID view. *
     * ---------------------------------------------------------------------- */

#define AU_XCR0_X87          (1ULL << 0)
#define AU_XCR0_SSE          (1ULL << 1) /* XMM state */
#define AU_XCR0_AVX          (1ULL << 2) /* upper YMM state */
#define AU_XCR0_OPMASK       (1ULL << 5) /* k0-k7 */
#define AU_XCR0_ZMM_HI256    (1ULL << 6) /* upper halves of ZMM0-15 */
#define AU_XCR0_HI16_ZMM     (1ULL << 7) /* ZMM16-31 */
#define AU_XCR0_YMM_REQUIRED (AU_XCR0_SSE | AU_XCR0_AVX)
#define AU_XCR0_ZMM_REQUIRED                                                   \
    (AU_XCR0_YMM_REQUIRED | AU_XCR0_OPMASK | AU_XCR0_ZMM_HI256                 \
     | AU_XCR0_HI16_ZMM)
/* XCR0 assumed when CPUID is mocked and no XGETBV hook is installed. */
#define AU_XCR0_ASSUMED_ENABLED (AU_XCR0_X87 | AU_XCR0_ZMM_REQUIRED)
/* Without OSXSAVE no XSAVE-managed state can be enabled; legacy SSE/x87
 * remains. */
#define AU_XCR0_WITHOUT_XSAVE (AU_XCR0_X87 | AU_XCR0_SSE)

    /* Real XGETBV(xcr). Caller must have checked OSXSAVE (XGETBV faults
     * otherwise). Emitted as raw bytes so no -mxsave flag is needed; MSVC uses
     * the intrinsic. */
    static inline uint64_t au_xgetbv_raw(uint32_t xcr)
    {
#if AU_OS_IS_WINDOWS
        return (uint64_t)_xgetbv(xcr);
#else
    uint32_t low_word;
    uint32_t high_word;
    __asm__ volatile(".byte 0x0F, 0x01, 0xD0"
                     : "=a"(low_word), "=d"(high_word)
                     : "c"(xcr));
    return ((uint64_t)high_word << 32) | low_word;
#endif
    }

    /* Source of XCR0: hook if installed; else assumed-enabled for a mocked
     * CPUID; else the real XGETBV. */
    static inline uint64_t au_cpuid_read_xcr0(const au_cpu_info_t* c)
    {
        if (c->xgetbv_fn != NULL)
            return c->xgetbv_fn(0, c->xgetbv_ctx);
        if (c->raw_fn != NULL)
            return AU_XCR0_ASSUMED_ENABLED;
        return au_xgetbv_raw(0);
    }

    static inline void au_flag_clear(au_flag_set_t* s, unsigned flag)
    {
        s->w[flag >> 6] &= ~((uint64_t)1 << (flag & 63));
    }

    /* Mask `usable` by the OS-enabled register state. Reads c->avail (raw
     * CPUID) and writes only c->usable. Must run after the feature table walk.
     */
    static inline void au_cpuid_apply_os_state(au_cpu_info_t* c)
    {
        /* Encodings that need YMM state (XCR0 bits 1,2). */
        static const uint16_t k_ymm_features[] = { AU_FLAG_avx,
                                                   AU_FLAG_avx2,
                                                   AU_FLAG_fma,
                                                   AU_FLAG_fma4,
                                                   AU_FLAG_avxvnni };
        /* Encodings that need ZMM state (XCR0 bits 1,2,5,6,7): every AVX-512
         * flag, plus GFNI. */
        static const uint16_t k_zmm_features[] = { AU_FLAG_avx512f,
                                                   AU_FLAG_avx512dq,
                                                   AU_FLAG_avx512cd,
                                                   AU_FLAG_avx512pf,
                                                   AU_FLAG_avx512er,
                                                   AU_FLAG_avx512bw,
                                                   AU_FLAG_avx512vl,
                                                   AU_FLAG_avx512ifma,
                                                   AU_FLAG_avx512vbmi,
                                                   AU_FLAG_avx512vbmi2,
                                                   AU_FLAG_avx512_vnni,
                                                   AU_FLAG_avx512_bitalg,
                                                   AU_FLAG_avx512_vpopcntdq,
                                                   AU_FLAG_avx512_4vnniw,
                                                   AU_FLAG_avx512_4fmaps,
                                                   AU_FLAG_avx512_bf16,
                                                   AU_FLAG_avx512_vpintersect,
                                                   AU_FLAG_avx512_fp16,
                                                   AU_FLAG_avx512_bmm,
                                                   AU_FLAG_gfni };
        uint64_t              xcr0;
        size_t                idx;

        xcr0 = au_flag_get(&c->avail, AU_FLAG_osxsave) ? au_cpuid_read_xcr0(c)
                                                       : AU_XCR0_WITHOUT_XSAVE;

        /* No XMM state: nothing is usable. */
        if ((xcr0 & AU_XCR0_SSE) == 0) {
            for (idx = 0; idx < AU_CPUID_BITMAP_WORDS; idx++)
                c->usable.w[idx] = 0;
            return;
        }
        if ((xcr0 & AU_XCR0_YMM_REQUIRED) != AU_XCR0_YMM_REQUIRED)
            for (idx = 0;
                 idx < sizeof(k_ymm_features) / sizeof(k_ymm_features[0]);
                 idx++)
                au_flag_clear(&c->usable, k_ymm_features[idx]);
        if ((xcr0 & AU_XCR0_ZMM_REQUIRED) != AU_XCR0_ZMM_REQUIRED)
            for (idx = 0;
                 idx < sizeof(k_zmm_features) / sizeof(k_zmm_features[0]);
                 idx++)
                au_flag_clear(&c->usable, k_zmm_features[idx]);
    }

    /* AMD microarchitecture range registry: (family, model_lo, model_hi) ->
     * uarch. Gap models use per-family feature-flag fallback in
     * au_cpuid_setuarch(). Cross-checked against LLVM/GCC/kernel; ground truth
     * is MockTest.hh. NOTE: 19h 0x80-0x9F (MI300) is WIDER than LLVM; do not
     * trim. */
#define AU_UARCH_TABLE(X)                                                      \
    /* Family 17h -- Zen/Zen+/Zen2. Gap 0x20-0x2F -> CLWB fallback. */         \
    X(AU_FAMILY_17H,                                                           \
      0x00,                                                                    \
      0x1F,                                                                    \
      AU_UARCH_ZEN) /* Summit Ridge/Naples/Picasso (Zen,Zen+) */               \
    X(AU_FAMILY_17H,                                                           \
      0x30,                                                                    \
      0xFF,                                                                    \
      AU_UARCH_ZEN2) /* Rome/Castle Peak/Renoir/Matisse/Mendocino */           \
    /* Family 19h -- Zen3/Zen4. Gaps -> AVX512F fallback. */                   \
    X(AU_FAMILY_19H,                                                           \
      0x00,                                                                    \
      0x0F,                                                                    \
      AU_UARCH_ZEN3) /* Milan/Genesis/Chagall (server) */                      \
    X(AU_FAMILY_19H,                                                           \
      0x10,                                                                    \
      0x1F,                                                                    \
      AU_UARCH_ZEN4) /* Genoa "Stones" + Storm Peak (server/HEDT) */           \
    X(AU_FAMILY_19H,                                                           \
      0x60,                                                                    \
      0x6F,                                                                    \
      AU_UARCH_ZEN4) /* Raphael/Dragon Range (desktop/mobile) */               \
    X(AU_FAMILY_19H,                                                           \
      0x70,                                                                    \
      0x7F,                                                                    \
      AU_UARCH_ZEN4) /* Phoenix/Phoenix2 (Hawk Point, APU) */                  \
    X(AU_FAMILY_19H,                                                           \
      0x80,                                                                    \
      0x9F,                                                                    \
      AU_UARCH_ZEN4) /* MI300A/MI300C (data-center APU) */                     \
    X(AU_FAMILY_19H,                                                           \
      0xA0,                                                                    \
      0xAF,                                                                    \
      AU_UARCH_ZEN4) /* Bergamo/Siena "Stones-Dense" (Zen4c) */                \
    /* Family 1Ah -- Zen5/Zen6. Gaps 0x78-0x7F,0xE8-0xFF -> BMM/VPINTERSECT    \
     * fallback. */                                                            \
    X(AU_FAMILY_1AH,                                                           \
      0x00,                                                                    \
      0x4F,                                                                    \
      AU_UARCH_ZEN5) /* Turin/Granite Ridge/Strix/Shimada/Fire Range */        \
    X(AU_FAMILY_1AH,                                                           \
      0x50,                                                                    \
      0x5F,                                                                    \
      AU_UARCH_ZEN6) /* Venice/Venice-Dense (server) */                        \
    X(AU_FAMILY_1AH,                                                           \
      0x60,                                                                    \
      0x77,                                                                    \
      AU_UARCH_ZEN5) /* Krackan Point/Strix Halo v2/Sarlak */                  \
    X(AU_FAMILY_1AH, 0x80, 0xCF, AU_UARCH_ZEN6) /* Zen6 (client/APU) */        \
    X(AU_FAMILY_1AH, 0xD0, 0xD7, AU_UARCH_ZEN5) /* reserved Zen5 */            \
    X(AU_FAMILY_1AH, 0xD8, 0xE7, AU_UARCH_ZEN6) /* Zen6 */                     \
    /* Family 1Bh (future) -- whole family -> Zen6. */                         \
    X(AU_FAMILY_1BH, 0x00, 0xFF, AU_UARCH_ZEN6) /* future Zen6 (Family 1Bh) */

    typedef struct au_uarch_range
    {
        uint16_t   family;
        uint16_t   model_lo;
        uint16_t   model_hi;
        au_uarch_t uarch;
    } au_uarch_range_t;

    /* setUarch: 1:1 behavior of X86Cpu::Impl::setUarch (Zen6-aware). Resolves
     * uarch from range registry; gap models use per-family feature-flag
     * heuristic. */
    static inline void au_cpuid_setuarch(au_cpu_info_t* c)
    {
        static const au_uarch_range_t k_uarch_ranges[] = {
#define X(fam, lo, hi, u)                                                      \
    { (uint16_t)(fam), (uint16_t)(lo), (uint16_t)(hi), (u) },
            AU_UARCH_TABLE(X)
#undef X
        };
        const uint16_t model = c->model;
        size_t         i;

        if (c->vendor != AU_VENDOR_AMD) {
            c->uarch = AU_UARCH_UNKNOWN;
            return;
        }

        /* 1) exact range match from the registry. */
        for (i = 0; i < sizeof(k_uarch_ranges) / sizeof(k_uarch_ranges[0]);
             ++i) {
            if (c->family == k_uarch_ranges[i].family
                && model >= k_uarch_ranges[i].model_lo
                && model <= k_uarch_ranges[i].model_hi) {
                c->uarch = k_uarch_ranges[i].uarch;
                return;
            }
        }

        /* 2) gap models: per-family feature-flag fallback. */
        switch (c->family) {
            case AU_FAMILY_17H:
                /* 0x20-0x2F: CLWB is present on Zen2+, absent on Zen1. */
                c->uarch = au_flag_get(&c->avail, AU_FLAG_clwb) ? AU_UARCH_ZEN2
                                                                : AU_UARCH_ZEN;
                break;
            case AU_FAMILY_19H:
                /* AVX512F is present on Zen4, absent on Zen3. */
                c->uarch = au_flag_get(&c->avail, AU_FLAG_avx512f)
                               ? AU_UARCH_ZEN4
                               : AU_UARCH_ZEN3;
                break;
            case AU_FAMILY_1AH:
                /* AVX512_BMM (Zen6-only) marks Zen6; otherwise Zen5 (including
                 * when AVX512_VPINTERSECT is present). */
                c->uarch =
                    (au_flag_get(&c->avail, AU_FLAG_avx512_bmm)
                     && !au_flag_get(&c->avail, AU_FLAG_avx512_vpintersect))
                        ? AU_UARCH_ZEN6
                        : AU_UARCH_ZEN5;
                break;
            default:
                /* Families above AU_FAMILY_MAX are intentionally UNKNOWN.
                 * au_cpuid_family() clamps them (also rejecting garbage all-Fs
                 * reads). */
                c->uarch = AU_UARCH_UNKNOWN;
                break;
        }
    }

    /* CPU target selection: ported from X86Cpu's
     * resolveSentinelTarget/selectHybridTarget. Returns GLOBAL logical index to
     * pin for CPUID sweep, or -1 for "no pin". Sets *out_err=true ONLY on
     * strict failure (specific core not in allowed mask). Specific core: in
     * mask → that core; not in → strict ? error : first-allowed. CURRENT on
     * non-hybrid → first-allowed. CURRENT on hybrid → walk candidates
     * ascending, return FIRST E-core (crash-safe intersection); if none
     * pinnable, fall back to first-allowed (print notice for unverified cores).
     * Re-entrancy safe: is_hybrid read unpinned; core_type read while pinned;
     * both use au_cpuid_raw directly (no au_cpuid_init recursion). */
    /* Injectable seam for the selection walk. Hybrid E-core path only triggers
     * on hybrid packages (absent on non-hybrid CI). These ops let tests drive
     * the REAL walk with mocked hybrid mask + per-core types. read_mask/pin
     * carry ctx; CPUID probes (is_hybrid, core_type) route through raw_fn/ctx.
     * raw_fn==NULL reads real hardware; production wrapper is byte-for-byte the
     * old behavior. */
    typedef struct au_affinity_ops
    {
        bool (*read_mask)(au_affinity_mask_t* out, void* ctx);
        bool (*pin)(int core, void* ctx);
        au_cpuid_raw_fn raw_fn; /* is_hybrid (leaf 7) + core_type (leaf 0x1A) */
        void*           ctx;    /* shared by read_mask, pin and raw_fn */
    } au_affinity_ops_t;

    /* Real-primitive adapters (signature-match the ops; ignore ctx). */
    static inline bool au_affinity_ops_real_read_mask(au_affinity_mask_t* out,
                                                      void*               ctx)
    {
        (void)ctx;
        return au_affinity_read_mask(out);
    }
    static inline bool au_affinity_ops_real_pin(int core, void* ctx)
    {
        (void)ctx;
        return au_affinity_pin(core);
    }

    /* Selection brain, parameterized on affinity/CPUID primitives.
     * au_affinity_select_target (below) binds real primitives; tests bind
     * mocks. */
    static inline int au_affinity_select_target_ex(int   cpu_num,
                                                   bool  strict,
                                                   bool* out_err,
                                                   const au_affinity_ops_t* ops)
    {
        au_affinity_mask_t mask;
        int                first;

        *out_err = false;

        if (!ops->read_mask(&mask, ops->ctx)) {
            /* No mask available (unsupported platform / read failed): specific
             * core cannot be validated. Strict → error; otherwise degrade to
             * "stay put" (-1, no pin). */
            if (cpu_num != AU_CPUID_CURRENT_CPU && strict)
                *out_err = true;
            return -1;
        }

        first = au_affinity_mask_first(&mask);

        /* Specific-core request: must be in the allowed mask. */
        if (cpu_num != AU_CPUID_CURRENT_CPU) {
            // cppcheck-suppress knownConditionTrueFalse
            if (au_affinity_mask_test(&mask, cpu_num))
                return cpu_num;
            if (strict) {
                *out_err = true;
                return -1;
            }
            return first; /* non-strict degrade */
        }

        /* CURRENT: non-hybrid short-circuit (read is_hybrid UNPINNED). */
        if (!au_cpuid_read_is_hybrid(ops->raw_fn, ops->ctx))
            return first;

        /* CURRENT on hybrid: probe candidates for a crash-safe E-core. Walk
         * allowed set ascending across ALL groups. */
        {
            int  core;
            bool had_unpinnable = false;
            for (core = 0; core < AU_AFFINITY_MAX_CPUS; core++) {
                // cppcheck-suppress knownConditionTrueFalse
                if (!au_affinity_mask_test(&mask, core))
                    continue;
                if (!ops->pin(core, ops->ctx)) {
                    had_unpinnable = true;
                    continue; /* best effort; skip unpinnable cores */
                }
                /* core_type is per-core -> valid now that we are pinned here.
                 */
                if (au_cpuid_read_core_type(ops->raw_fn, ops->ctx)
                    == AU_CPUID_CORE_TYPE_ATOM)
                    return core; /* E-core: crash-safe, thread pinned here */
            }
            /* No pinnable E-core: mask is P-only or has unverified cores. Print
             * notice for unverified case (fallback P-core features may be wider
             * than an E-core the thread could migrate onto). Silence with
             * AU_CPUID_NO_DIAGNOSTICS. */
            if (had_unpinnable) {
#ifndef AU_CPUID_NO_DIAGNOSTICS
                fprintf(stderr,
                        "aoclutils: could not pin to every core in a hybrid "
                        "CPU's affinity mask; falling back to core %d. CPUID "
                        "feature flags may be wider than an unverified E-core "
                        "in the mask supports.\n",
                        first);
#endif
            }
            return first;
        }
    }

    /* Production entry: real mask/pin primitives and real CPUID (raw_fn==NULL).
     * Behaviorally identical to pre-seam implementation. */
    static inline int au_affinity_select_target(int   cpu_num,
                                                bool  strict,
                                                bool* out_err)
    {
        au_affinity_ops_t ops;
        ops.read_mask = au_affinity_ops_real_read_mask;
        ops.pin       = au_affinity_ops_real_pin;
        ops.raw_fn    = NULL; /* real CPUID for is_hybrid / core_type */
        ops.ctx       = NULL;
        return au_affinity_select_target_ex(cpu_num, strict, out_err, &ops);
    }

    /* Resolver: issues CPUID and parses it, fully materializing the handle.
     * raw_fn/raw_ctx must be set before calling; preserved. Real-HW path
     * (raw_fn==NULL) runs au_affinity_select_target (reads mask, chooses
     * target, pins group-aware, restores original affinity at end). strict=true
     * + specific core not in mask → returns false (C++ buildFromCore →
     * StatusInvalidArgument); non-strict degrades to first-allowed.
     * AU_CPUID_CURRENT_CPU never fails strict. Pin/select/mask gated on
     * raw_fn==NULL: mock/SimNow/trampoline paths do NOT pin (avoid
     * double-pin/re-entrancy). Pin failure → graceful degrade (proceed on
     * current core), record via affinity_honored. Returns true on success
     * (including non-strict degrade); false ONLY on strict failure. */
    static inline bool au_cpuid_init(au_cpu_info_t* c, int cpu_num, bool strict)
    {
        au_cpuid_regs_t r0, r1;
        int             i;
        au_affinity_t   saved;
        bool            pinned      = false;
        bool            saved_valid = false;
        // cppcheck-suppress variableScope
        int  target;
        bool sel_err = false;
        /* Small leaf cache (was std::map<RequestT,ResponseT> in update()). */
        struct
        {
            uint32_t        eax, ecx;
            au_cpuid_regs_t resp;
        } cache[AU_CPUID_MAP_COUNT];
        int ncache = 0;

        c->cpu_num = cpu_num;
        for (i = 0; i < AU_CPUID_BITMAP_WORDS; i++) {
            c->avail.w[i]  = 0;
            c->usable.w[i] = 0;
        }

        /* Mock / SimNow / C++ trampoline path (raw_fn != NULL): NEVER pin, read
         * no mask, run no selection. honored=true (nothing to honor), go
         * straight to sweep. */
        if (c->raw_fn != NULL) {
            c->affinity_honored = true;
        } else {
            /* Real-HW path: save ORIGINAL affinity first (restored ONCE at end;
             * must survive probe walk), then select + pin target. */
            // cppcheck-suppress knownConditionTrueFalse
            saved_valid = au_affinity_save(&saved);

            target = au_affinity_select_target(cpu_num, strict, &sel_err);

            if (strict && sel_err) {
                /* Requested specific core not in allowed mask. Undo any probe
                 * pin from selection and report strict failure. */
                // cppcheck-suppress knownConditionTrueFalse
                if (saved_valid)
                    au_affinity_restore(&saved);
                return false;
            }

            pinned = (target >= 0) ? au_affinity_pin(target) : false;

            /* CURRENT request (first-allowed / crash-safe-E) counts as honored
             * even if pin failed (resolver satisfied "a stable safe
             * representative"). SPECIFIC-core request only honored when pin
             * succeeded. */
            c->affinity_honored = pinned || (cpu_num == AU_CPUID_CURRENT_CPU);
        }

        /* vendor + family/model/stepping (leaf 0 and leaf 1) */
        au_cpuid_read(c, 0x00000001, 0, &r1);
        au_cpuid_read(c, 0x00000000, 0, &r0);
        c->vendor   = au_cpuid_vendor(&r0);
        c->family   = au_cpuid_family(r1.eax);
        c->model    = au_cpuid_model(r1.eax);
        c->stepping = au_cpuid_stepping(r1.eax);

        /* walk the feature table, caching each distinct (eax,ecx) leaf */
        for (i = 0; i < AU_CPUID_MAP_COUNT; i++) {
            const au_cpuid_entry_t* e   = &au_cpuid_map[i];
            uint32_t                eax = e->req.eax;
            uint32_t                ecx = e->req.ecx;
            au_cpuid_regs_t         resp;
            int                     j;
            int                     found = -1;

            for (j = 0; j < ncache; j++) {
                // cppcheck-suppress uninitvar
                if (cache[j].eax == eax && cache[j].ecx == ecx) {
                    found = j;
                    break;
                }
            }
            if (found < 0) {
                au_cpuid_read(c, eax, ecx, &resp);
                cache[ncache].eax  = eax;
                cache[ncache].ecx  = ecx;
                cache[ncache].resp = resp;
                found              = ncache;
                ncache++;
            }

            if (au_cpuid_has_bits(&e->expected, &cache[found].resp)) {
                au_flag_set(&c->avail, e->flag);
                au_flag_set(&c->usable, e->flag);
            }
        }

        /* Hybrid bit. Reuse the (7,0) response the table walk cached (same
         * capture CPU, same raw_fn). Fall back to a fresh read only on a miss.
         * Not au_cpuid_is_hybrid(), which reads the current thread. */
        {
            au_cpuid_regs_t leaf7;
            int             k;

            for (k = 0; k < ncache; k++) {
                if (cache[k].eax == 0x00000007 && cache[k].ecx == 0x00000000)
                    break;
            }
            if (k < ncache)
                leaf7 = cache[k].resp;
            else
                au_cpuid_read(c, 0x00000007, 0, &leaf7);
            c->is_hybrid = au_extract32(leaf7.edx, 15, 1) != 0;
        }

        /* OS-enabled register state masks `usable` only; `avail` keeps the raw
         * CPUID view. */
        au_cpuid_apply_os_state(c);

        au_cpuid_setuarch(c);

        /* precompute the x86-64 levels (was recomputed per call) */
        {
            static const uint16_t v2[] = { AU_FLAG_cx16,
                                           AU_FLAG_lahf_lm,
                                           AU_FLAG_popcnt,
                                           AU_FLAG_sse4_2,
                                           AU_FLAG_ssse3 };
            static const uint16_t v3[] = { AU_FLAG_avx,  AU_FLAG_avx2,
                                           AU_FLAG_bmi1, AU_FLAG_bmi2,
                                           AU_FLAG_f16c, AU_FLAG_fma,
                                           AU_FLAG_abm,  AU_FLAG_movbe,
                                           AU_FLAG_xsave };
            static const uint16_t v4[] = { AU_FLAG_avx512f,
                                           AU_FLAG_avx512bw,
                                           AU_FLAG_avx512cd,
                                           AU_FLAG_avx512dq,
                                           AU_FLAG_avx512vl };
            bool                  ok;
            size_t                k;

            ok = true;
            for (k = 0; k < sizeof(v2) / sizeof(v2[0]); k++)
                ok = ok && au_flag_get(&c->usable, v2[k]);
            c->is_x86_64_v2 = ok;

            for (k = 0; k < sizeof(v3) / sizeof(v3[0]); k++)
                ok = ok && au_flag_get(&c->usable, v3[k]);
            c->is_x86_64_v3 = ok; /* v2 flags AND v3 flags */

            for (k = 0; k < sizeof(v4) / sizeof(v4[0]); k++)
                ok = ok && au_flag_get(&c->usable, v4[k]);
            c->is_x86_64_v4 = ok; /* v3 AND v4 flags */
        }

        c->is_zen_family = (c->vendor == AU_VENDOR_AMD
                            && c->family >= (uint16_t)AU_FAMILY_17H);

        /* Restore the ORIGINAL affinity captured before selection. This must
         * run whenever we saved it (real-HW path), because the hybrid probe
         * walk in au_affinity_select_target pins candidates and may have moved
         * the thread even when our final explicit pin did not take. Restore
         * the saved original, never a probe pin. (void)pinned silences the
         * unused-variable warning on paths where nothing further reads it. */
        (void)pinned;
        if (saved_valid)
            au_affinity_restore(&saved);
        return true;
    }

    /* ---- query helpers: pure reads of the resolved handle ---- */

    static inline bool au_cpuid_info_is_amd(const au_cpu_info_t* c)
    {
        return c->vendor == AU_VENDOR_AMD;
    }

    static inline bool au_cpuid_info_is_intel(const au_cpu_info_t* c)
    {
        return c->vendor == AU_VENDOR_INTEL;
    }

    /* True when the capture's package reports a hybrid (mixed P/E-core) layout.
     * Package-wide on Intel: it does not say which CPUs in the allowed set are
     * P or E cores. Information only; a set bit is not a failure. */
    static inline bool au_cpuid_info_is_hybrid(const au_cpu_info_t* c)
    {
        return c->is_hybrid;
    }

    static inline bool au_cpuid_info_has_flag(const au_cpu_info_t* c,
                                              uint16_t             flag)
    {
        /* Guard against out-of-range flag ids (e.g. an unrecognized flag name
         * resolved to a sentinel). The C++ map-based path threw on such keys;
         * returning false is the safe, well-defined behavior across the C ABI.
         */
        if (flag == 0 || flag >= (uint16_t)AU_FLAG_MAX)
            return false;
        return au_flag_get(&c->avail, flag) && au_flag_get(&c->usable, flag);
    }

    /*
     * Map a flag name to its au_cpuid_flag_t value. Returns AU_FLAG_MIN (0)
     * when the name is unrecognized (au_cpuid_info_has_flag then reports it
     * absent). The name set + ids are generated from AU_CPUID_FLAG_LIST, so
     * they match the enum and ECpuidFlagfromString exactly.
     */
    static inline uint16_t au_cpuid_flag_from_string(const char* name)
    {
        static const struct
        {
            const char* name;
            uint16_t    flag;
        } table[] = {
#define AU_CPUID_FLAG_NAME(n) { #n, (uint16_t)AU_FLAG_##n },
            AU_CPUID_FLAG_LIST(AU_CPUID_FLAG_NAME)
#undef AU_CPUID_FLAG_NAME
        };
        size_t i;
        if (name == NULL)
            return (uint16_t)AU_FLAG_MIN;
        for (i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
            if (strcmp(table[i].name, name) == 0)
                return table[i].flag;
        }
        return (uint16_t)AU_FLAG_MIN;
    }

    static inline bool au_cpuid_info_is_x86_64v2(const au_cpu_info_t* c)
    {
        return c->is_x86_64_v2;
    }

    static inline bool au_cpuid_info_is_x86_64v3(const au_cpu_info_t* c)
    {
        return c->is_x86_64_v3;
    }

    static inline bool au_cpuid_info_is_x86_64v4(const au_cpu_info_t* c)
    {
        return c->is_x86_64_v4;
    }

    static inline au_uarch_t au_cpuid_info_get_uarch(const au_cpu_info_t* c)
    {
        return c->uarch;
    }

    static inline bool au_cpuid_info_is_uarch(const au_cpu_info_t* c,
                                              au_uarch_t           uarch,
                                              bool                 strict)
    {
        /* Temporary workaround until Zen+ is fully supported (matches C++). */
        if (uarch == AU_UARCH_ZENPLUS)
            uarch = AU_UARCH_ZEN;
        if (uarch > AU_UARCH_MAX)
            return false;
        if (strict)
            return uarch == c->uarch;
        return uarch <= c->uarch;
    }

    static inline bool au_cpuid_info_is_zen_family(const au_cpu_info_t* c)
    {
        return c->is_zen_family;
    }

    /* Whether the requested core was actually pinned for the CPUID sweep. True
     * for AU_CPUID_CURRENT_CPU / mock paths; false only when specific-core pin
     * failed (graceful degrade to current core). */
    static inline bool au_cpuid_info_affinity_honored(const au_cpu_info_t* c)
    {
        return c->affinity_honored;
    }

#ifdef __cplusplus
} /* extern "C" */
#endif
