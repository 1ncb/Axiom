# Axiom — spike S1v: Vulkan probe build (CMake).
#
# This target does NOT use the repo's GNU Makefile. It is built with the
# orbis-ports orbis-porting-kit toolchain file + vkloader, against the
# orbis-mesa bundle — the stack chosen in docs/GRAPHICS.md (pins in that
# file's section 2). The Phase 0 `make` build is untouched; this target has
# its own CI job and its own artifact.
#
# Configure (all four paths come from orbis-porting-kit's setup-orbis action
# or from a local checkout; see spikes/S1v/README.md for the local recipe):
#
#   cmake -S spikes/S1v -B build/s1v -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=<kit>/cmake/ps4-openorbis.cmake \
#     -DORBIS_KIT_DIR=<kit> \
#     -DORBIS_MESA_SRC=$ORBIS_MESA_SRC \
#     -DORBIS_MESA_BUILD=$ORBIS_MESA_BUILD
#   cmake --build build/s1v
#
# Outputs: eboot.bin + IV0000-AXIS00002_00-VULKANS1V0000000.pkg.
#
# TITLE_ID AXIS00002 follows the console-proven [A-Z]{4}[0-9]{5} rule
# (CE-32957-6, SPIKES S1 attempt 3) and differs from the main app (AXIM00001)
# and the S1 Piglet probe (AXIS00001).
cmake_minimum_required(VERSION 3.16)

project(axiom_s1v C)

if(NOT PS4)
  message(FATAL_ERROR
    "configure with -DCMAKE_TOOLCHAIN_FILE=<kit>/cmake/ps4-openorbis.cmake. "
    "Without it nothing here targets the PS4 and a 'successful' build means "
    "nothing.")
endif()

if(NOT ORBIS_MESA_SRC)
  if(DEFINED ENV{ORBIS_MESA_SRC})
    set(ORBIS_MESA_SRC "$ENV{ORBIS_MESA_SRC}")
  else()
    message(FATAL_ERROR
      "ORBIS_MESA_SRC is not set. It is the unpacked orbis-mesa bundle - the "
      "directory holding include/ and build-orbis/. See docs/GRAPHICS.md.")
  endif()
endif()
if(NOT EXISTS "${ORBIS_MESA_SRC}/include/vulkan/vulkan.h")
  message(FATAL_ERROR
    "no vulkan headers at ${ORBIS_MESA_SRC}/include - is ORBIS_MESA_SRC the "
    "unpacked bundle? A mismatched vulkan_core.h is a struct-layout bug that "
    "compiles cleanly and fails at run time; the probe must compile against "
    "the headers RADV in this bundle was built with.")
endif()

if(NOT ORBIS_KIT_DIR)
  if(DEFINED ENV{ORBIS_KIT_DIR})
    set(ORBIS_KIT_DIR "$ENV{ORBIS_KIT_DIR}")
  else()
    message(FATAL_ERROR
      "ORBIS_KIT_DIR is not set. Point it at an orbis-porting-kit checkout "
      "(pinned commit in docs/GRAPHICS.md); it carries cmake/ and vkloader/.")
  endif()
endif()
get_filename_component(ORBIS_KIT_DIR "${ORBIS_KIT_DIR}" ABSOLUTE)
if(NOT EXISTS "${ORBIS_KIT_DIR}/vkloader/CMakeLists.txt")
  message(FATAL_ERROR
    "ORBIS_KIT_DIR=${ORBIS_KIT_DIR} holds no vkloader/. Point it at the "
    "orbis-porting-kit checkout.")
endif()
if(NOT EXISTS "${ORBIS_KIT_DIR}/scripts/ps4/make-pkg.sh")
  message(FATAL_ERROR
    "ORBIS_KIT_DIR=${ORBIS_KIT_DIR} holds no scripts/ps4/make-pkg.sh - the "
    "checkout predates the 2026-09-18 scripts move or is wrong. Pin "
    "213b0c38ff25ea7ca402c8844a6494086d0f1cae (see docs/GRAPHICS.md).")
endif()

find_program(GLSLANG NAMES glslangValidator glslang REQUIRED)

# ------------------------------------------------------------------ shaders
#
# glslangValidator -V produces SPIR-V; --vn emits it as a C array in a header,
# which is how it gets into the image without the console reading a file. Two
# shaders, two headers, generated into the build tree.
function(axiom_spv stem)
  add_custom_command(
    OUTPUT  "${CMAKE_CURRENT_BINARY_DIR}/tri_${stem}_spv.h"
    COMMAND "${GLSLANG}" -V "${CMAKE_CURRENT_LIST_DIR}/tri.${stem}"
            --vn "tri_${stem}_spv" -o "${CMAKE_CURRENT_BINARY_DIR}/tri_${stem}_spv.h"
    DEPENDS "${CMAKE_CURRENT_LIST_DIR}/tri.${stem}"
    COMMENT "glslang: tri.${stem} -> tri_${stem}_spv.h")
endfunction()
axiom_spv(vert)
axiom_spv(frag)

add_executable(s1v
  spike_s1v.c
  "${CMAKE_CURRENT_BINARY_DIR}/tri_vert_spv.h"
  "${CMAKE_CURRENT_BINARY_DIR}/tri_frag_spv.h")
target_include_directories(s1v PRIVATE
  "${CMAKE_CURRENT_BINARY_DIR}"
  "${ORBIS_MESA_SRC}/include"
  "${CMAKE_CURRENT_LIST_DIR}/../../src")
# The extension/limit dumps are the point of this probe; give the log room
# (axiom_log.h defaults to 300 and packs lists several entries per line).
target_compile_definitions(s1v PRIVATE AXIOM_LOG_MAX_LINES=600)

# ps4-vkloader: the Vulkan C ABI over RADV's three ICD symbols (771 generated
# weak thunks). Its INTERFACE carries libvulkan_radeon.a (whole-archive), the
# zlib subproject archive, -lSceGnmDriver and -lSceVideoOut, and PUBLICly
# exposes ${ORBIS_MESA_SRC}/include — the headers the driver was built with.
add_subdirectory("${ORBIS_KIT_DIR}/vkloader" ps4-vkloader)
target_link_libraries(s1v PRIVATE ps4-vkloader)

# The overlay archive (liborbis-compat.a) is already on every executable link
# line, put there by the toolchain file with --whole-archive. Do not add it
# again: every member would load twice and every symbol in it is a duplicate.

# eboot.bin (create-fself; the toolchain file's default PAID 0x3800000000000011
# — the value the orbis-ports RADV stack is proven with) and then the .pkg.
ps4_create_eboot(s1v)
ps4_create_pkg(s1v
  TITLE_ID      AXIS00002
  TITLE         "Axiom S1v Vulkan Probe"
  VERSION       0.01
  CONTENT_LABEL VULKANS1V)
