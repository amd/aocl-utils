#
# Copyright (C) 2022-2026, Advanced Micro Devices. All rights reserved.
#
# Redistribution and use in source and binary forms, with or without
# modification, are permitted provided that the following conditions are met:
# 1. Redistributions of source code must retain the above copyright notice,
#    this list of conditions and the following disclaimer.
# 2. Redistributions in binary form must reproduce the above copyright notice,
#    this list of conditions and the following disclaimer in the documentation
#    and/or other materials provided with the distribution.
# 3. Neither the name of the copyright holder nor the names of its contributors
#    may be used to endorse or promote products derived from this software
# without specific prior written permission.
#
# THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
# AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
# IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
# ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
# LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
# CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
# SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
# INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
# CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
# ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
# POSSIBILITY OF SUCH DAMAGE.
#

set(BASE_TEST_FILES "")

# Only add Status tests if feature is enabled
if(au_core_Status)
    list(APPEND BASE_TEST_FILES
        ErrorTest.cc
        StatusTest.cc
        StatusOrTest.cc
    )
endif()

# Always include these core tests
list(APPEND BASE_TEST_FILES
    EnvTest.cc
    BitMapTest.cc
)

# Only add ThreadPinning tests if feature is enabled
if(au_core_ThreadPinning)
    set(THREAD_PINNING_TEST_FILES
        ThreadPinning/ThreadPinningTest.cc
        ThreadPinning/ThreadPinningCapiTest.cc
        ThreadPinning/ThreadPinningMockTest.cc
    )
endif()

# Only add Logger tests if feature is enabled
if(au_core_Logger)
    set(LOGGER_TEST_FILES
        Logger/LoggerTest.cc
        Logger/MessageTest.cc
    )
endif()

set(MEMORY_TEST_FILES
    #Memory/LocalBufferTest.cc
    #Memory/BufferViewTest.cc
)

set(CPUID_TEST_FILES
    Cpuid/CpuidTest.cc
    Cpuid/CapiTest.cc
    Cpuid/Mock/CpuidUtilsTest.cc
    Cpuid/Mock/X86CpuTest.cc
    Cpuid/Mock/AffinitySelectTest.cc
    Cpuid/Mock/XsaveSubleafTest.cc
    Cpuid/Mock/OsStateTest.cc
    Cpuid/Mock/HybridAccessorTest.cc
    Cpuid/CpuidQemuTest.cc
)

set(OTHER_TEST_FILES
)

set(ALL_TEST_FILES
    ${MEMORY_TEST_FILES}
    ${BASE_TEST_FILES}
    ${OTHER_TEST_FILES}
    ${THREAD_PINNING_TEST_FILES}
    ${LOGGER_TEST_FILES}
)

# Single test Files gets added in a Loop, more complex ones are below
# message(" Total Test Files: " ${ALL_TEST_FILES})
foreach(testFile IN LISTS ALL_TEST_FILES)
    get_filename_component(__TestName ${testFile} NAME_WE)
    get_filename_component(__TestFile ${testFile} NAME)

    #cmake_path(GET testFile ROOT_NAME __path_root_name)
    #message("path_root_name - " ${__path_root_name})
    #cmake_path(GET testFile ROOT_DIRECTORY __path_root_dir)
    #message("path_root_dir - " ${__path_root_dir})
    #cmake_path(GET testFile ROOT_PATH __path_root_path)
    #message("path_root_path - " ${__path_root_path})
    #cmake_path(GET testFile FILENAME __path_filename)
    #message("path_filename - " ${__path_filename})
    #cmake_path(GET testFile STEM LAST_ONLY __path_stem)
    #message("path_stem - " ${__path_stem})
    #cmake_path(GET testFile RELATIVE_PART __path_relative)
    #message("path_relative - " ${__path_relative})
    #cmake_path(GET testFile PARENT_PATH __path_parent)
    #message("path_parent - " ${__path_parent})

    cmake_path(GET testFile PARENT_PATH __parent_path)
    #message("parent_path - " ${__parent_path})
    cmake_path(
        RELATIVE_PATH __parent_path
        BASE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE __TestDir
    )
    # message("Test-> " ${__TestName}
    #        " file-> " ${__TestFile}
    #        " dir -> " ${__TestDir}
    # )
    au_cc_test(${__TestName}
        SOURCES  "${__TestFile}"
        DIRECTORY ${__parent_path}
        DEPENDS
        au::aoclutils
        #au_provider
    )
endforeach()

##########
# Provider Tests
##########

#list(FIND "provider" AU_MODULES_LIST EXISTS__)
#if (${EXISTS__} GREATER -1)
au_module_exists("provider" EXISTS__)
# message("Exists " ${EXISTS__})
if (${EXISTS__})
    set(PROVIDER_TEST_FILES
        ProviderTest.cc
    )
    set(PROVIDER_DIR "Provider")
    set(PRVDR_FILES ${PROVIDER_TEST_FILES})
    list(TRANSFORM PRVDR_FILES PREPEND "${PROVIDER_DIR}/")
    set_source_files_properties(
        ${PRVDR_FILES}
        PROPERTIES
        #DIRECTORY "Provider"
        INCLUDE_DIRECTORIES "${PROJECT_SOURCE_DIR}/Library"
    )

    au_cc_test(ProviderTest
        DIRECTORY
        ${PROVIDER_DIR}
        SOURCES
        ${PROVIDER_TEST_FILES}
        DEPENDS
        au::provider
    )
endif()

if(au_cpuid_cpuid)
    au_cc_test(CpuidTest
    SOURCES
    ${CPUID_TEST_FILES}
    HEADERS Mock/MockTest.hh QemuTest.hh
    DEPENDS
    au::cpuid
    EXTLIBRARY
    Python3
    )

    # ---------------------------------------------------------------------
    # Standalone CPUID solidity test (assert-based, not gtest): the single
    # justified new file. It drives the pure-C core via the raw_fn mock hook
    # replaying simnow data and asserts decoded values against the
    # authoritative Mock/MockTest.hh table, including ONLY the amalgamated
    # au_cpuid_header_only.h header (no other Capi/au/cpuid header, no
    # libaoclutils, no libstdc++) to prove the amalgamation is self-contained.
    # Takes the repo source dir as argv[1] to locate simnowdata.
    # Coverage/Zen56/Affinity/Parity/C++-unified checks are NOT separate
    # categories -- they are folded into the existing CpuidTest gtest target
    # (see CapiTest.cc and Mock/X86CpuTest.cc).
    # ---------------------------------------------------------------------
    set(AU_CPUID_STANDALONE_C_TESTS
        Cpuid/Unified/UnifiedHeaderTest.c
    )
    foreach(__caseFile IN LISTS AU_CPUID_STANDALONE_C_TESTS)
        get_filename_component(__caseName ${__caseFile} NAME_WE)
        add_executable(${__caseName} ${__caseFile})
        set_target_properties(${__caseName} PROPERTIES
            C_STANDARD 11 C_STANDARD_REQUIRED ON)
        target_include_directories(${__caseName} PRIVATE ${AU_INCLUDE_DIRS})
        add_test(NAME ${__caseName}
            COMMAND ${__caseName} ${PROJECT_SOURCE_DIR})
    endforeach()
endif()

if(AU_BUILD_MOCKCPUID_SHIM AND au_cpuid_cpuid)
    add_subdirectory(MockCpuid)
endif()
##########
# Dynamic Loader Tests
##########

# au_cc_test(DynLoadTest
#         #WINDOWS_DISABLED
#         DIRECTORY   tests/
#         SOURCES     tests/DynamicLoaderTest.cc
#         #HEADERS DynamicLoader.hh
#         DEPENDS     _module_lib
# )

if(au_core_Status)
    add_subdirectory(Status)
endif()
