# Axiom S3 - guest side, built for Android x86_64 by the NDK.
#
# The host (spike_s3.cpp) is built by the Makefile in this directory with the
# OpenOrbis toolchain; this CMake project builds ONLY the guest .so that gets
# embedded into the eboot. CI invokes it with the NDK's CMake toolchain file:
#
#   cmake -S spikes/S3 -B build/s3-guest -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
#     -DANDROID_ABI=x86_64 -DANDROID_PLATFORM=android-23 \
#     -DANDROID_STL=c++_static
#
# android-23 is the first bionic with __cxa_thread_atexit_impl, the function
# thread_local destructors use at thread exit (the host provides it). At
# android-21 the runtime falls back to process-exit registration, which cannot
# pass a per-thread destructor test.
#   cmake --build build/s3-guest
#
# c++_static mirrors libroblox.so: S4 found no libc++_shared.so among its
# DT_NEEDED entries, so the C++ runtime (and its unwinder) lives inside the
# guest library - which is exactly what S3 has to exercise.
cmake_minimum_required(VERSION 3.16)

project(axiom_s3_guest CXX)

add_library(axiom_s3_guest SHARED guest_s3.cpp)
target_compile_features(axiom_s3_guest PRIVATE cxx_std_17)
target_compile_options(axiom_s3_guest PRIVATE
    -fexceptions -frtti -fstack-protector-strong
    -fno-omit-frame-pointer -fvisibility=default
    -mtls-dialect=gnu -fno-emulated-tls
    -ftls-model=global-dynamic)
target_link_options(axiom_s3_guest PRIVATE -Wl,--eh-frame-hdr -Wl,-z,undefs)
set_target_properties(axiom_s3_guest PROPERTIES
    OUTPUT_NAME axiom_s3_guest)
