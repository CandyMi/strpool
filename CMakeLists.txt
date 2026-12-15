cmake_minimum_required(VERSION 3.20)

project(strpool VERSION 0.1.0 LANGUAGES C)

option(STRPOOL_BUILD_TESTS "Build tests" ON)
option(STRPOOL_BUILD_BENCHMARKS "Build benchmarks (POSIX only)" ON)
option(STRPOOL_BUILD_FUZZ "Build standalone fuzz driver (POSIX only)" OFF)
option(STRPOOL_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(STRPOOL_INSTALL "Generate install rules" ON)
option(STRPOOL_FUZZ_SANITIZE "Build the standalone fuzzer with ASan/UBSan" ON)
option(STRPOOL_SHARD_PADDING "Pad shard strides to cache lines" ON)
option(STRPOOL_BUILD_LIBFUZZER "Build libFuzzer target (Clang only)" OFF)

set(STRPOOL_SHARD_COUNT "16" CACHE STRING
    "Default number of string pool shards (power of two)")
set(STRPOOL_CACHELINE_SIZE "64" CACHE STRING
    "Cache line size used for shard padding")
set(STRPOOL_SANITIZERS "" CACHE STRING
    "Sanitizer list for GCC/Clang, e.g. address,undefined or thread")
set(STRPOOL_FUZZ_RUNS "100000" CACHE STRING "Fuzz iterations")
set(STRPOOL_FUZZ_MAX_LEN "4096" CACHE STRING
    "libFuzzer maximum input length")

if(WIN32)
  # The full test/benchmark/fuzz suite uses POSIX threads and clock_gettime.
  set(STRPOOL_BUILD_BENCHMARKS OFF CACHE BOOL
      "Build benchmarks (POSIX only)" FORCE)
  set(STRPOOL_BUILD_FUZZ OFF CACHE BOOL
      "Build standalone fuzz driver (POSIX only)" FORCE)
  set(STRPOOL_BUILD_LIBFUZZER OFF CACHE BOOL
      "Build libFuzzer target (Clang only)" FORCE)
endif()

if(NOT STRPOOL_SHARD_COUNT MATCHES "^[1-9][0-9]*$")
  message(FATAL_ERROR "STRPOOL_SHARD_COUNT must be a positive integer")
endif()

set(_strpool_pow2 1)
while(_strpool_pow2 LESS STRPOOL_SHARD_COUNT)
  math(EXPR _strpool_pow2 "${_strpool_pow2} * 2")
endwhile()
if(NOT _strpool_pow2 EQUAL STRPOOL_SHARD_COUNT)
  message(FATAL_ERROR "STRPOOL_SHARD_COUNT must be a power of two")
endif()

if(NOT STRPOOL_CACHELINE_SIZE MATCHES "^[1-9][0-9]*$")
  message(FATAL_ERROR "STRPOOL_CACHELINE_SIZE must be a positive integer")
endif()
set(_strpool_cacheline 1)
while(_strpool_cacheline LESS STRPOOL_CACHELINE_SIZE)
  math(EXPR _strpool_cacheline "${_strpool_cacheline} * 2")
endwhile()
if(NOT _strpool_cacheline EQUAL STRPOOL_CACHELINE_SIZE)
  message(FATAL_ERROR "STRPOOL_CACHELINE_SIZE must be a power of two")
endif()

if(STRPOOL_SHARD_PADDING)
  set(_strpool_shard_padding 1)
else()
  set(_strpool_shard_padding 0)
endif()

if(STRPOOL_SANITIZERS)
  if(MSVC)
    message(FATAL_ERROR "STRPOOL_SANITIZERS is not supported with MSVC")
  endif()
  add_compile_options(
    -fsanitize=${STRPOOL_SANITIZERS} -fno-omit-frame-pointer)
  add_link_options(-fsanitize=${STRPOOL_SANITIZERS})
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)

add_library(strpool src/strpool.c)
add_library(strpool::strpool ALIAS strpool)

target_include_directories(strpool
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_definitions(strpool PRIVATE
  STRPOOL_SHARD_COUNT=${STRPOOL_SHARD_COUNT}
  STRPOOL_SHARD_PADDING=${_strpool_shard_padding}
  STRPOOL_CACHELINE_SIZE=${STRPOOL_CACHELINE_SIZE})

if(WIN32 AND NOT BUILD_SHARED_LIBS)
  target_compile_definitions(strpool PUBLIC STRPOOL_STATIC)
endif()

function(strpool_enable_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4)
    if(STRPOOL_WARNINGS_AS_ERRORS)
      target_compile_options(${target} PRIVATE /WX)
    endif()
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    if(STRPOOL_WARNINGS_AS_ERRORS)
      target_compile_options(${target} PRIVATE -Werror)
    endif()
  endif()
endfunction()

strpool_enable_warnings(strpool)

if(STRPOOL_BUILD_TESTS)
  enable_language(CXX)
  enable_testing()

  # Compile the implementation through a generated C++ TU. This keeps the
  # normal CMake sysroot/flags while checking that strpool.c is C++-clean.
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/strpool_cpp_check.cpp"
       "#include \"${CMAKE_CURRENT_SOURCE_DIR}/src/strpool.c\"\n")
  add_library(strpool_cpp_compile OBJECT
    "${CMAKE_CURRENT_BINARY_DIR}/strpool_cpp_check.cpp")
  target_include_directories(strpool_cpp_compile PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_definitions(strpool_cpp_compile PRIVATE
    STRPOOL_SHARD_COUNT=${STRPOOL_SHARD_COUNT}
    STRPOOL_SHARD_PADDING=${_strpool_shard_padding}
    STRPOOL_CACHELINE_SIZE=${STRPOOL_CACHELINE_SIZE})
  if(WIN32 AND NOT BUILD_SHARED_LIBS)
    target_compile_definitions(strpool_cpp_compile PRIVATE STRPOOL_STATIC)
  endif()
  strpool_enable_warnings(strpool_cpp_compile)

  add_executable(strpool_test_smoke tests/test_smoke.c)
  target_link_libraries(strpool_test_smoke PRIVATE strpool)
  strpool_enable_warnings(strpool_test_smoke)
  add_test(NAME strpool.smoke COMMAND $<TARGET_FILE:strpool_test_smoke>)

  add_executable(strpool_test_cchashmap_alloc tests/test_cchashmap_alloc.c)
  target_include_directories(strpool_test_cchashmap_alloc PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
  strpool_enable_warnings(strpool_test_cchashmap_alloc)
  add_test(NAME strpool.cchashmap_alloc
    COMMAND $<TARGET_FILE:strpool_test_cchashmap_alloc>)

  add_executable(strpool_test_cpp tests/test_cpp.cpp)
  target_link_libraries(strpool_test_cpp PRIVATE strpool)
  strpool_enable_warnings(strpool_test_cpp)
  add_test(NAME strpool.cpp COMMAND $<TARGET_FILE:strpool_test_cpp>)

  add_executable(strpool_hash_digest tests/hash_digest.c)
  target_include_directories(strpool_hash_digest PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
  strpool_enable_warnings(strpool_hash_digest)

  add_executable(strpool_hash_digest_no128 tests/hash_digest.c)
  target_include_directories(strpool_hash_digest_no128 PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_definitions(strpool_hash_digest_no128 PRIVATE
    STRHASH_NO_INT128=1)
  strpool_enable_warnings(strpool_hash_digest_no128)

  add_test(NAME strpool.hash_fallback
    COMMAND ${CMAKE_COMMAND}
      -DDIGEST_DEFAULT=$<TARGET_FILE:strpool_hash_digest>
      -DDIGEST_FALLBACK=$<TARGET_FILE:strpool_hash_digest_no128>
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/RunHashFallback.cmake)

  if(NOT WIN32)
    find_package(Threads REQUIRED)

    foreach(shards IN ITEMS 1 16 32)
      set(target strpool_test_strpool_${shards})
      add_executable(${target}
        tests/test_strpool.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/strpool.c)
      target_include_directories(${target} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
      target_compile_definitions(${target} PRIVATE
        STRPOOL_TEST=1
        STRPOOL_SHARD_COUNT=${shards}
        STRPOOL_SHARD_PADDING=${_strpool_shard_padding}
        STRPOOL_CACHELINE_SIZE=${STRPOOL_CACHELINE_SIZE})
      target_link_libraries(${target} PRIVATE Threads::Threads)
      strpool_enable_warnings(${target})
      add_test(NAME strpool.strpool_${shards}
        COMMAND $<TARGET_FILE:${target}>)
    endforeach()

    add_executable(strpool_test_rwlock_c11 tests/test_rwlock.c)
    target_include_directories(strpool_test_rwlock_c11 PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(strpool_test_rwlock_c11 PRIVATE Threads::Threads)
    strpool_enable_warnings(strpool_test_rwlock_c11)
    add_test(NAME strpool.rwlock_c11
      COMMAND $<TARGET_FILE:strpool_test_rwlock_c11>)

    add_executable(strpool_test_rwlock_sync tests/test_rwlock.c)
    target_include_directories(strpool_test_rwlock_sync PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(strpool_test_rwlock_sync PRIVATE Threads::Threads)
    set_target_properties(strpool_test_rwlock_sync PROPERTIES
      C_STANDARD 99
      C_EXTENSIONS ON)
    strpool_enable_warnings(strpool_test_rwlock_sync)
    add_test(NAME strpool.rwlock_sync
      COMMAND $<TARGET_FILE:strpool_test_rwlock_sync>)

    if(STRPOOL_BUILD_BENCHMARKS)
      set(STRPOOL_BENCH_KEYS "100000" CACHE STRING "Benchmark key count")
      set(STRPOOL_BENCH_ITERS "2000000" CACHE STRING "Benchmark iterations")

      add_executable(strpool_bench tests/bench_strpool.c)
      target_link_libraries(strpool_bench PRIVATE strpool Threads::Threads)
      target_compile_definitions(strpool_bench PRIVATE
        STRPOOL_SHARD_COUNT=${STRPOOL_SHARD_COUNT}
        STRPOOL_SHARD_PADDING=${_strpool_shard_padding}
        STRPOOL_CACHELINE_SIZE=${STRPOOL_CACHELINE_SIZE})
      strpool_enable_warnings(strpool_bench)

      add_custom_target(strpool_bench_matrix
        COMMAND $<TARGET_FILE:strpool_bench>
          ${STRPOOL_BENCH_KEYS} ${STRPOOL_BENCH_ITERS} 1
        COMMAND $<TARGET_FILE:strpool_bench>
          ${STRPOOL_BENCH_KEYS} ${STRPOOL_BENCH_ITERS} 2
        COMMAND $<TARGET_FILE:strpool_bench>
          ${STRPOOL_BENCH_KEYS} ${STRPOOL_BENCH_ITERS} 4
        COMMAND $<TARGET_FILE:strpool_bench>
          ${STRPOOL_BENCH_KEYS} ${STRPOOL_BENCH_ITERS} 8
        DEPENDS strpool_bench
        USES_TERMINAL)

      set(STRPOOL_BENCH_RWLOCK_THREADS "8" CACHE STRING
          "rwlock benchmark maximum thread count")
      set(STRPOOL_BENCH_RWLOCK_ITERS "50000" CACHE STRING
          "rwlock benchmark iterations per thread")

      add_executable(strpool_bench_rwlock tests/bench_rwlock.c)
      target_include_directories(strpool_bench_rwlock PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
      target_compile_definitions(strpool_bench_rwlock PRIVATE
        RWLOCK_STATS=1)
      target_link_libraries(strpool_bench_rwlock PRIVATE Threads::Threads)
      strpool_enable_warnings(strpool_bench_rwlock)

      add_custom_target(strpool_bench_rwlock_run
        COMMAND $<TARGET_FILE:strpool_bench_rwlock>
          ${STRPOOL_BENCH_RWLOCK_THREADS} ${STRPOOL_BENCH_RWLOCK_ITERS}
        DEPENDS strpool_bench_rwlock
        USES_TERMINAL)

      set(STRPOOL_BENCH_PADDING_THREADS "8" CACHE STRING
          "Shard-padding benchmark thread count")

      add_executable(strpool_bench_padded
        tests/bench_strpool.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/strpool.c)
      target_include_directories(strpool_bench_padded PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
      target_compile_definitions(strpool_bench_padded PRIVATE
        STRPOOL_SHARD_COUNT=${STRPOOL_SHARD_COUNT}
        STRPOOL_SHARD_PADDING=1
        STRPOOL_CACHELINE_SIZE=${STRPOOL_CACHELINE_SIZE})
      target_link_libraries(strpool_bench_padded PRIVATE Threads::Threads)
      strpool_enable_warnings(strpool_bench_padded)

      add_executable(strpool_bench_unpadded
        tests/bench_strpool.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/strpool.c)
      target_include_directories(strpool_bench_unpadded PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
      target_compile_definitions(strpool_bench_unpadded PRIVATE
        STRPOOL_SHARD_COUNT=${STRPOOL_SHARD_COUNT}
        STRPOOL_SHARD_PADDING=0
        STRPOOL_CACHELINE_SIZE=${STRPOOL_CACHELINE_SIZE})
      target_link_libraries(strpool_bench_unpadded PRIVATE Threads::Threads)
      strpool_enable_warnings(strpool_bench_unpadded)

      add_custom_target(strpool_bench_padding
        COMMAND ${CMAKE_COMMAND} -E echo "--- padding=1 ---"
        COMMAND $<TARGET_FILE:strpool_bench_padded>
          ${STRPOOL_BENCH_KEYS} ${STRPOOL_BENCH_ITERS}
          ${STRPOOL_BENCH_PADDING_THREADS}
        COMMAND ${CMAKE_COMMAND} -E echo "--- padding=0 ---"
        COMMAND $<TARGET_FILE:strpool_bench_unpadded>
          ${STRPOOL_BENCH_KEYS} ${STRPOOL_BENCH_ITERS}
          ${STRPOOL_BENCH_PADDING_THREADS}
        DEPENDS strpool_bench_padded strpool_bench_unpadded
        USES_TERMINAL)
    endif()

    if(STRPOOL_BUILD_FUZZ)
      add_executable(strpool_fuzz
        tests/fuzz_strpool.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/strpool.c)
      target_include_directories(strpool_fuzz PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
      target_compile_definitions(strpool_fuzz PRIVATE
        STRPOOL_STANDALONE_FUZZ=1
        STRPOOL_SHARD_COUNT=${STRPOOL_SHARD_COUNT}
        STRPOOL_SHARD_PADDING=${_strpool_shard_padding}
        STRPOOL_CACHELINE_SIZE=${STRPOOL_CACHELINE_SIZE})
      if(STRPOOL_FUZZ_SANITIZE)
        target_compile_options(strpool_fuzz PRIVATE
          -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(strpool_fuzz PRIVATE
          -fsanitize=address,undefined)
      endif()
      strpool_enable_warnings(strpool_fuzz)
      add_custom_target(strpool_fuzz_run
        COMMAND $<TARGET_FILE:strpool_fuzz> ${STRPOOL_FUZZ_RUNS}
        DEPENDS strpool_fuzz
        USES_TERMINAL)
    endif()

    if(STRPOOL_BUILD_LIBFUZZER)
      if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "STRPOOL_BUILD_LIBFUZZER requires Clang")
      endif()
      add_executable(strpool_fuzz_libfuzzer
        tests/fuzz_strpool.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/strpool.c)
      target_include_directories(strpool_fuzz_libfuzzer PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
      target_compile_definitions(strpool_fuzz_libfuzzer PRIVATE
        STRPOOL_SHARD_COUNT=${STRPOOL_SHARD_COUNT}
        STRPOOL_SHARD_PADDING=${_strpool_shard_padding}
        STRPOOL_CACHELINE_SIZE=${STRPOOL_CACHELINE_SIZE})
      target_compile_options(strpool_fuzz_libfuzzer PRIVATE
        -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
      target_link_options(strpool_fuzz_libfuzzer PRIVATE
        -fsanitize=fuzzer,address,undefined)
      strpool_enable_warnings(strpool_fuzz_libfuzzer)
      add_custom_target(strpool_fuzz_libfuzzer_run
        COMMAND $<TARGET_FILE:strpool_fuzz_libfuzzer>
          -runs=${STRPOOL_FUZZ_RUNS} -max_len=${STRPOOL_FUZZ_MAX_LEN}
        DEPENDS strpool_fuzz_libfuzzer
        USES_TERMINAL)
    endif()
  else()
    message(STATUS
      "strpool: POSIX-only tests, benchmarks and fuzzing are disabled on Windows")
  endif()
endif()

if(STRPOOL_INSTALL)
  install(TARGETS strpool
    EXPORT strpoolTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(FILES src/strpool.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
  install(EXPORT strpoolTargets
    NAMESPACE strpool::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/strpool)

  include(CMakePackageConfigHelpers)
  configure_package_config_file(
    cmake/strpoolConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/strpoolConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/strpool)
  write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/strpoolConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)
  install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/strpoolConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/strpoolConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/strpool)

  configure_file(cmake/strpool.pc.in
    ${CMAKE_CURRENT_BINARY_DIR}/strpool.pc @ONLY)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/strpool.pc
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
endif()
