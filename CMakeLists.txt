cmake_minimum_required(VERSION 3.24)
option(ASMSH_NATIVE "Build the native asmsh command instead of EX-word Toybox" OFF)
option(ASMSH_BUILD_TEST_EDL "Build the large oracle-only asmtest.edl (not packaged)" OFF)
set(ASMSH_ARCHIVE "" CACHE FILEPATH "Optional supplied asmsh-c ZIP to import")
if(ASMSH_ARCHIVE)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/import_asmsh.py"
    "${ASMSH_ARCHIVE}" RESULT_VARIABLE import_status)
  if(NOT import_status EQUAL 0)
    message(FATAL_ERROR "asmsh source import failed")
  endif()
endif()
set(asmsh_default OFF)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/asmsh/core.inc")
  set(asmsh_default ON)
endif()
option(ASMSH_BUILD "Include asmsh.edl in the EX-word package" ${asmsh_default})
if(ASMSH_BUILD OR ASMSH_NATIVE OR ASMSH_BUILD_TEST_EDL)
  foreach(f IN ITEMS core.inc dsp.inc vectors.inc)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/asmsh/${f}")
      message(FATAL_ERROR "Missing asmsh/${f}; run tools/import_asmsh.py on the supplied ZIP")
    endif()
  endforeach()
endif()
if(ASMSH_NATIVE)
  project(AsmshNative LANGUAGES C)
  set(CMAKE_C_STANDARD 11)
  add_executable(asmsh src/asmsh.c)
  target_compile_definitions(asmsh PRIVATE ASMSH_NATIVE)
  add_executable(asmsh-selftest src/asmsh.c)
  target_compile_definitions(asmsh-selftest PRIVATE ASMSH_NATIVE ASMSH_SELFTEST)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_target_properties(asmsh asmsh-selftest PROPERTIES SUFFIX ".elf")
  endif()
  enable_testing()
  add_test(NAME asmsh-oracle COMMAND asmsh-selftest --self-test)
  add_test(NAME asmsh-asm COMMAND asmsh asm "MOV #42,R0")
  set_tests_properties(asmsh-asm PROPERTIES PASS_REGULAR_EXPRESSION "E02A")
  add_test(NAME asmsh-dis COMMAND asmsh dis F800 B107)
  set_tests_properties(asmsh-dis PROPERTIES PASS_REGULAR_EXPRESSION "PADD X0 Y0 A0")
  add_test(NAME asmsh-invalid COMMAND asmsh dis ZZZZ)
  set_tests_properties(asmsh-invalid PROPERTIES WILL_FAIL TRUE)
  return()
endif()
project(ExwordToybox LANGUAGES C ASM)
if(NOT FXSDK_PLATFORM_LONG STREQUAL "exword")
  message(FATAL_ERROR "Configure with the fxSDK EXWORD.cmake toolchain")
endif()

# SH4CC SON5H provides sh4cc.edl, shlink.edl, asmsh.edl and edlrt.obj. It is on
# unless a prebuilt shecc sh4cc.edl was given. The instruction codec in
# src/asmsh.c is still built as build/asmsh.edl, but SH4CC's assembler takes the
# asmsh.edl name in the install package.
if(DEFINED CACHE{SH4CC_EDL} AND NOT "$CACHE{SH4CC_EDL}" STREQUAL "")
  set(sh4cc_tools_default OFF)
else()
  set(sh4cc_tools_default ON)
endif()
option(SH4CC_TOOLS "Package the SH4CC compiler, linker and assembler" ${sh4cc_tools_default})
set(EDELWEISS_REF "takeover" CACHE STRING "Edelweiss branch/tag/commit")
set(EXWORD_APP_ID "TOYBX" CACHE STRING "5-character EX-word install ID")
set(EXWORD_MODULE "toybox" CACHE STRING "D01 filename, <=6 characters for elf2d01")
set(EXWORD_APP_TITLE "Toybox Shell" CACHE STRING "Dictionary add-in title")
option(SHELL_BUILD_PACKAGES "Build localized install packages" ON)
set(SH4CC_EDL "" CACHE FILEPATH "Prebuilt compatibility-profile sh4cc.edl")
set(SH4CC_LICENSE "" CACHE FILEPATH "License accompanying sh4cc.edl")
if(SH4CC_EDL AND (NOT EXISTS "${SH4CC_EDL}" OR NOT EXISTS "${SH4CC_LICENSE}"))
  message(FATAL_ERROR "SH4CC_EDL requires a valid EDL and SH4CC_LICENSE")
endif()
if(SH4CC_EDL AND SH4CC_TOOLS)
  message(FATAL_ERROR "SH4CC_EDL and SH4CC_TOOLS both provide sh4cc.edl; set only one")
endif()
if(NOT EXWORD_APP_ID MATCHES "^[A-Z0-9][A-Z0-9][A-Z0-9][A-Z0-9][A-Z0-9]$")
  message(FATAL_ERROR "EXWORD_APP_ID must be 5 uppercase letters/digits")
endif()
string(LENGTH "${EXWORD_MODULE}" module_len)
if(NOT EXWORD_MODULE MATCHES "^[a-z][a-z0-9_]*$" OR module_len GREATER 6)
  message(FATAL_ERROR "EXWORD_MODULE must be a lowercase 8.3-compatible name")
endif()

include(FetchContent)
set(EDL_BUILD_PAYLOADS OFF CACHE BOOL "Disable upstream example payloads" FORCE)
set(EDL_BUILD_PACKAGES OFF CACHE BOOL "Disable upstream packages" FORCE)
set(EDL_APPID "${EXWORD_APP_ID}" CACHE STRING "Edelweiss bootstrap fallback ID" FORCE)
FetchContent_Declare(edelweiss GIT_REPOSITORY https://github.com/TheRainbowPhoenix/Edelweiss.git
  GIT_TAG "${EDELWEISS_REF}")
FetchContent_MakeAvailable(edelweiss)
include(GenerateD01)
include(GenerateEXWORDPackage)
include("${edelweiss_SOURCE_DIR}/sdk/GenerateEDL.cmake")
find_package(Gint 2.11 REQUIRED)

# Keep .edl.cmd in the non-ALLOC section table, not the executable arena.
# This patch changes only our generated linker script, not upstream sources.
set(EDL_LINKER "${CMAKE_CURRENT_BINARY_DIR}/edl.ld")
file(READ "${EDL_LINKER}" edl_script)
set(marker "    .edl.meta 0 (INFO) : { KEEP(*(.edl.meta)) } :NONE")
string(FIND "${edl_script}" "${marker}" marker_offset)
if(marker_offset EQUAL -1)
  message(FATAL_ERROR "Unsupported Edelweiss SDK linker script: .edl.meta missing")
endif()
string(REPLACE "${marker}" "${marker}\n    .edl.cmd 0 (INFO) : { KEEP(*(.edl.cmd)) } :NONE"
  edl_script "${edl_script}")
file(WRITE "${EDL_LINKER}" "${edl_script}")

# The D01 is an alternative resident to Edelweiss's EBrew main.c; all ELF,
# firmware gating, cache coordination and native service sources are reused.
set(EDL_HOST_DIR "${edelweiss_SOURCE_DIR}/exword")
add_executable(toybox
  src/host.c src/host_fs.c src/io_bridge.c src/keymap.c src/terminal.c
  src/names.c src/manifest.c src/parser.c src/history.c
  "${EDL_HOST_DIR}/fs.c" "${EDL_HOST_DIR}/paths.c"
  "${EDL_HOST_DIR}/profile.c" "${EDL_HOST_DIR}/firmware.c"
  "${EDL_HOST_DIR}/scratch.c" "${EDL_HOST_DIR}/read_cache.c"
  "${EDL_HOST_DIR}/gint_exports.c" "${EDL_HOST_DIR}/native.S"
  "${edelweiss_SOURCE_DIR}/sdk/reboot.S"
  "${EDL_HOST_DIR}/elf.c" "${EDL_HOST_DIR}/memory.c")
target_include_directories(toybox PRIVATE include "${EDL_HOST_DIR}" "${edelweiss_SOURCE_DIR}/sdk")
target_compile_definitions(toybox PRIVATE EDL_APPID="${EXWORD_APP_ID}"
  EDL_HOSTED_RAM_BYTES=${EDL_HOSTED_RAM_BYTES})
target_compile_options(toybox PRIVATE -Wall -Wextra -Os -flto=auto
  -fno-pic -fno-pie -fno-stack-protector)
target_link_options(toybox PRIVATE -flto=auto -nostdlib -no-pie
  -Wl,--build-id=none -Wl,--no-warn-rwx-segments
  "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/toybox.map")
target_link_libraries(toybox PRIVATE Gint::Gint)
set_target_properties(toybox PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
generate_d01(TARGET toybox OUTPUT "${CMAKE_BINARY_DIR}/${EXWORD_MODULE}.d01"
  MODULE "${EXWORD_MODULE}")

foreach(bundle IN ITEMS base editors text utils)
  add_edl(${bundle} "src/${bundle}.c")
  target_include_directories(${bundle} PRIVATE include src)
endforeach()
target_sources(text PRIVATE src/busybox_text.c src/posix_tools.c)
target_sources(utils PRIVATE src/utils_io.c src/utils_text.c src/utils_misc.c)
target_sources(base PRIVATE src/posix.c)
target_sources(editors PRIVATE src/editor_syntax.c)
target_sources(text PRIVATE src/posix.c)

if(ASMSH_BUILD)
  add_edl(asmsh src/asmsh.c)
  target_include_directories(asmsh PRIVATE include src)
endif()
if(ASMSH_BUILD_TEST_EDL)
  add_edl(asmtest src/asmsh.c)
  target_include_directories(asmtest PRIVATE include src)
  target_compile_definitions(asmtest PRIVATE ASMSH_SELFTEST)
endif()

# The tools are built by SH4CC itself, so they only need a host C compiler.
set(sh4cc_tool_files)
if(SH4CC_TOOLS)
  find_program(SH4CC_HOSTCC NAMES gcc cc clang REQUIRED)
  find_program(SH4CC_MAKE NAMES make gmake REQUIRED)
  set(sh4cc_out "${CMAKE_BINARY_DIR}/sh4cc-tools")
  foreach(f IN ITEMS sh4cc.edl shlink.edl asmsh.edl edlrt.obj)
    list(APPEND sh4cc_tool_files "${sh4cc_out}/${f}")
  endforeach()
  file(GLOB_RECURSE sh4cc_sources CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/sh4cc/*.c" "${CMAKE_CURRENT_SOURCE_DIR}/src/sh4cc/*.h")
  add_custom_command(OUTPUT ${sh4cc_tool_files}
    COMMAND "${SH4CC_MAKE}" -C "${CMAKE_CURRENT_SOURCE_DIR}/src/sh4cc"
      "OUT=${sh4cc_out}" "HOSTCC=${SH4CC_HOSTCC}"
    DEPENDS ${sh4cc_sources} "${CMAKE_CURRENT_SOURCE_DIR}/src/sh4cc/Makefile"
    VERBATIM COMMENT "Building the SH4CC tools")
  add_custom_target(sh4cc_tools ALL DEPENDS ${sh4cc_tool_files})
endif()

if(SH4CC_EDL)
  configure_file("${SH4CC_EDL}" "${CMAKE_BINARY_DIR}/sh4cc.edl" COPYONLY)
  configure_file("${SH4CC_LICENSE}" "${CMAKE_BINARY_DIR}/SH4CC.TXT" COPYONLY)
endif()

if(SHELL_BUILD_PACKAGES)
  if(NOT EXWORD_METADATA_SOURCE)
    message(FATAL_ERROR "EXWORD_METADATA_SOURCE must point to the EX-word metadata repository")
  endif()
  generate_exword_package(TARGET toybox
    D01 "${CMAKE_BINARY_DIR}/${EXWORD_MODULE}.d01"
    APPID "${EXWORD_APP_ID}" TITLE "${EXWORD_APP_TITLE}"
    HTML_DIR "${EXWORD_METADATA_SOURCE}/html"
    OUTPUT_DIR "${CMAKE_BINARY_DIR}/packages" LOCALES ja cn)
  foreach(locale IN ITEMS ja cn)
    add_custom_target(toybox_modules_${locale} ALL
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:base>" "${CMAKE_BINARY_DIR}/packages/${locale}/${EXWORD_APP_ID}/base.edl"
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:editors>" "${CMAKE_BINARY_DIR}/packages/${locale}/${EXWORD_APP_ID}/editors.edl"
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:text>" "${CMAKE_BINARY_DIR}/packages/${locale}/${EXWORD_APP_ID}/text.edl"
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:utils>" "${CMAKE_BINARY_DIR}/packages/${locale}/${EXWORD_APP_ID}/utils.edl"
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/COPYING.BUSYBOX"
        "${CMAKE_BINARY_DIR}/packages/${locale}/${EXWORD_APP_ID}/COPYING.TXT"
      DEPENDS toybox_package_${locale} base editors text utils VERBATIM)
    if(SH4CC_EDL)
      add_custom_target(toybox_sh4cc_${locale} ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${CMAKE_BINARY_DIR}/sh4cc.edl" "${CMAKE_BINARY_DIR}/packages/${locale}/${EXWORD_APP_ID}/sh4cc.edl"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${CMAKE_BINARY_DIR}/SH4CC.TXT" "${CMAKE_BINARY_DIR}/packages/${locale}/${EXWORD_APP_ID}/SH4CC.TXT"
        DEPENDS toybox_modules_${locale} VERBATIM)
    endif()
    if(SH4CC_TOOLS)
      add_custom_target(toybox_sh4cc_tools_${locale} ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${sh4cc_tool_files}
          "${CMAKE_BINARY_DIR}/packages/${locale}/${EXWORD_APP_ID}"
        DEPENDS toybox_modules_${locale} sh4cc_tools VERBATIM)
    endif()
    if(ASMSH_BUILD AND NOT SH4CC_TOOLS)
      add_custom_target(toybox_asmsh_${locale} ALL
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "$<TARGET_FILE:asmsh>" "${CMAKE_BINARY_DIR}/packages/${locale}/${EXWORD_APP_ID}/asmsh.edl"
        DEPENDS toybox_modules_${locale} asmsh VERBATIM)
    endif()
  endforeach()
endif()
