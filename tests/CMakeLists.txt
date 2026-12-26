cmake_minimum_required(VERSION 3.28)
project(aglio_tests)

include(FetchContent)

FetchContent_Declare(
    cmake_helpers
    GIT_REPOSITORY https://github.com/dominicpoeschko/cmake_helpers.git
    GIT_TAG master)

FetchContent_MakeAvailable(cmake_helpers)

include(${cmake_helpers_SOURCE_DIR}/FindOrFetch.cmake)

find_or_fetch_package(
    Catch2
    GIT_REPOSITORY
    https://github.com/catchorg/Catch2.git
    GIT_TAG
    v3.16.1
    GIT_BRANCH
    devel)

find_or_fetch_package(
    fmt
    GIT_REPOSITORY
    https://github.com/fmtlib/fmt
    GIT_TAG
    12.2.1
    GIT_BRANCH
    master)

include(${cmake_helpers_SOURCE_DIR}/BuildOptions.cmake)

# Not optional for the suite: the golden strings expect enums by name.
set(AGLIO_USE_ENCHANTUM
    ON
    CACHE BOOL "" FORCE)

# The suite covers the quantity serializer too.
set(AGLIO_USE_MP_UNITS
    ON
    CACHE BOOL "" FORCE)

add_subdirectory(../ ${CMAKE_CURRENT_BINARY_DIR}/aglio)

# See the ignorelist; harmless when those checks are not enabled.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(aglio_sanitizer_ignorelist -fsanitize-ignorelist=${CMAKE_CURRENT_SOURCE_DIR}/sanitizer_ignorelist.txt)
else()
    set(aglio_sanitizer_ignorelist)
endif()

add_executable(test_aglio test.cpp)
target_compile_options(test_aglio PRIVATE ${aglio_sanitizer_ignorelist})

set(USE_STD c++23)

# INTERFACE libraries are skipped: they compile nothing, and the helpers set non-INTERFACE properties, which is an error
# on those targets. SYSTEM for all of them: their headers are not warning-clean under -Weverything and not ours to fix
# (an imported target is SYSTEM already).
foreach(dep_target fmt Catch2 Catch2WithMain)
    if(TARGET ${dep_target})
        get_target_property(_imported ${dep_target} IMPORTED)
        get_target_property(_type ${dep_target} TYPE)
        if(NOT _imported)
            set_target_properties(${dep_target} PROPERTIES SYSTEM TRUE)
        endif()
        if(NOT _imported AND NOT _type STREQUAL "INTERFACE_LIBRARY")
            target_add_stdlib_flags(${dep_target})
            target_add_stdlib_debug_flags(${dep_target})
            target_add_sanitizer_flags(${dep_target} PUBLIC)
            target_add_optimizer_flags(${dep_target} PUBLIC)
        endif()
    endif()
endforeach()

target_add_default_build_options(test_aglio PRIVATE)
target_link_libraries(
    test_aglio PRIVATE aglio::aglio mp-units::systems fmt::fmt Catch2::Catch2WithMain) # si for the quantity tests

# Catch2's TEST_CASE/SECTION macros expand __COUNTER__, which Clang flags as a C2y extension under -pedantic. The usage
# is in Catch2, not our code, so silence it.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(test_aglio PRIVATE -Wno-c2y-extensions)
endif()

enable_testing()
add_test(NAME aglio_tests COMMAND test_aglio)

# shapeHash with plain char signed (x86-64) and unsigned (ARM): one file, both pinned to the same values at compile time
foreach(char_sign signed unsigned)
    add_executable(test_aglio_shape_${char_sign}_char shape_char_sign.cpp)
    target_add_default_build_options(test_aglio_shape_${char_sign}_char PRIVATE)
    target_link_libraries(test_aglio_shape_${char_sign}_char PRIVATE aglio::aglio)
    target_compile_options(test_aglio_shape_${char_sign}_char PRIVATE -f${char_sign}-char)
    add_test(NAME aglio_shape_${char_sign}_char COMMAND test_aglio_shape_${char_sign}_char)
endforeach()

# Fuzzing: enabled whenever the compiler ships libFuzzer (clang today, gcc once it supports -fsanitize=fuzzer).
include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_FLAGS -fsanitize=fuzzer-no-link)
set(CMAKE_REQUIRED_LINK_OPTIONS -fsanitize=fuzzer-no-link)
check_cxx_source_compiles("int main() { return 0; }" AGLIO_HAS_LIBFUZZER)
unset(CMAKE_REQUIRED_FLAGS)
unset(CMAKE_REQUIRED_LINK_OPTIONS)

if(NOT AGLIO_HAS_LIBFUZZER)
    message(STATUS "libFuzzer (-fsanitize=fuzzer) not supported by ${CMAKE_CXX_COMPILER_ID}; fuzz target disabled")
elseif("${USE_SANITIZER}" STREQUAL "thread")
    # libFuzzer's crash handling is incompatible with TSan (signal-unsafe malloc aborts at startup), and the packager is
    # single-threaded anyway.
    message(STATUS "fuzz target disabled in thread sanitizer builds")
else()
    add_executable(fuzz_packager fuzz_packager.cpp)
    target_link_libraries(fuzz_packager PRIVATE aglio::aglio)
    target_add_default_build_options(fuzz_packager PRIVATE)
    # -fno-sanitize-recover: without it UBSan findings print and continue, and the fuzzer sails past them.
    # -fno-sanitize-coverage=stack-depth: libFuzzer's stack-depth feature measures from the process's stack start, which
    # ASLR moves, so the same input gave a different feature set in every process and a seeded run took a different path
    # each time.
    target_compile_options(fuzz_packager PRIVATE -fsanitize=fuzzer,address,undefined -fno-sanitize-coverage=stack-depth
                                                 -fno-sanitize-recover=all ${aglio_sanitizer_ignorelist})
    target_link_options(fuzz_packager PRIVATE -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all)

    add_executable(fuzz_corpus_generator corpus_generator.cpp)
    target_link_libraries(fuzz_corpus_generator PRIVATE aglio::aglio)
    target_add_default_build_options(fuzz_corpus_generator PRIVATE)
    target_compile_options(fuzz_corpus_generator PRIVATE ${aglio_sanitizer_ignorelist})

    add_test(NAME fuzz_corpus_generate COMMAND fuzz_corpus_generator ${CMAKE_CURRENT_BINARY_DIR}/corpus)
    set_tests_properties(fuzz_corpus_generate PROPERTIES FIXTURES_SETUP fuzz_corpus)

    # libFuzzer writes new inputs into the FIRST corpus directory and only reads the others. That first one is emptied
    # before every run, so each run starts from the same generated corpus instead of the last run's findings.
    set(fuzz_smoke_new ${CMAKE_CURRENT_BINARY_DIR}/fuzz_smoke_new)
    add_test(NAME fuzz_smoke_clean COMMAND ${CMAKE_COMMAND} -E rm -rf ${fuzz_smoke_new})
    add_test(NAME fuzz_smoke_mkdir COMMAND ${CMAKE_COMMAND} -E make_directory ${fuzz_smoke_new})
    set_tests_properties(fuzz_smoke_clean fuzz_smoke_mkdir PROPERTIES FIXTURES_SETUP fuzz_corpus)
    set_tests_properties(fuzz_smoke_mkdir PROPERTIES DEPENDS fuzz_smoke_clean)

    # A fixed number of runs from a fixed seed, not -max_total_time: the same inputs on every machine and every run, so
    # a pass does not depend on how fast the machine is. -use_cmp=0: compare tracing also records pointer operands,
    # which ASLR changes, and feeds them into the mutations - with it the seed no longer fixes the inputs. -timeout only
    # guards a single hanging input.
    add_test(NAME fuzz_packager_smoke
             COMMAND fuzz_packager -runs=300000 -seed=1 -use_cmp=0 -timeout=10 ${fuzz_smoke_new}
                     ${CMAKE_CURRENT_BINARY_DIR}/corpus ${CMAKE_CURRENT_SOURCE_DIR}/corpus_regressions)
    set_tests_properties(fuzz_packager_smoke PROPERTIES FIXTURES_REQUIRED fuzz_corpus)
endif()

# Compile-fail tests: verify that types with reference members trigger a static_assert instead of silently serializing
# nothing.
set(COMPILE_FAIL_EXPECTED_MESSAGE "Described type has members but glaze reflects 0")

foreach(fail_test compile_fail_with_ref compile_fail_with_struct_ref)
    add_library(${fail_test} OBJECT EXCLUDE_FROM_ALL ${fail_test}.cpp)
    target_link_libraries(${fail_test} PRIVATE aglio::aglio)
    target_add_default_build_options(${fail_test} PRIVATE)

    add_test(
        NAME ${fail_test}
        COMMAND
            ${CMAKE_COMMAND} -DBINARY_DIR=${CMAKE_BINARY_DIR} -DTARGET=${fail_test}
            -DEXPECTED_MESSAGE=${COMPILE_FAIL_EXPECTED_MESSAGE} -P ${CMAKE_CURRENT_SOURCE_DIR}/compile_fail_test.cmake)
    # RESOURCE_LOCK: every compile-fail test drives the build system of this tree; two at once under "ctest -j" are two
    # ninja runs in one tree, which damages its .ninja_deps
    set_tests_properties(${fail_test} PROPERTIES RESOURCE_LOCK aglio_tree_build)
endforeach()

# Packager::requireAlwaysFits: a type too big for the frame, and one without a worst case, each fail with their own
# message. An enum without a fixed underlying type has no value for most of what a wire can hold: refused, with what to
# do. A BytesView read from a stream: nothing to point into. Inbox::unpack over a fixed storage shorter than the longest
# frame would wait for it forever (its max_size() static or a constexpr member). A TypeSerializer of one's own hashed
# without shapeTag or genericShape, or with genericShape on a type aglio has no shape for. bytesOf of a value its
# serializer refuses, in constant evaluation.
foreach(
    fail_case
    "compile_fail_frame_too_small|packs into a frame longer than the"
    "compile_fail_no_worst_case|has no worst-case wire size"
    "compile_fail_unfixed_enum|give the enum an underlying type"
    "compile_fail_bytesview_stream|stream has nothing to point into"
    "compile_fail_inbox_unpack_small|Storage holds fewer bytes than Packager::maxFrameSize"
    "compile_fail_inbox_unpack_member|Storage holds fewer bytes than Packager::maxFrameSize"
    "compile_fail_shape_no_tag|states shapeTag"
    "compile_fail_shape_generic_unknown|has no shape of its own for this type"
    "compile_fail_bytesof_refused|bytesOfRefusedValue")
    string(REPLACE "|" ";" fail_case "${fail_case}")
    list(GET fail_case 0 fail_test)
    list(GET fail_case 1 fail_message)
    add_library(${fail_test} OBJECT EXCLUDE_FROM_ALL ${fail_test}.cpp)
    target_link_libraries(${fail_test} PRIVATE aglio::aglio)
    target_add_default_build_options(${fail_test} PRIVATE)

    add_test(NAME ${fail_test}
             COMMAND ${CMAKE_COMMAND} -DBINARY_DIR=${CMAKE_BINARY_DIR} -DTARGET=${fail_test}
                     "-DEXPECTED_MESSAGE=${fail_message}" -P ${CMAKE_CURRENT_SOURCE_DIR}/compile_fail_test.cmake)
    set_tests_properties(${fail_test} PROPERTIES RESOURCE_LOCK aglio_tree_build)
endforeach()
