cmake_minimum_required(VERSION 3.24)
project(aravis_glib_tsan_repro LANGUAGES C CXX)

# GIGE-MEL-QA-001 independent reproducer. Intentionally standalone: no provider,
# adapter, profile, MEL, Pleora or project test-support target, and no TSan
# suppression translation unit or suppression file. Never part of ordinary
# CTest, install or CI. The dependency prefix (stock or experimental TSan) is
# selected only at run time; see README.md.
set(REPRO_SANITIZERS "thread" CACHE STRING "Sanitizers; empty for an uninstrumented control build")
find_package(PkgConfig REQUIRED)
pkg_check_modules(GLIB REQUIRED IMPORTED_TARGET glib-2.0 gio-2.0 gobject-2.0)
pkg_check_modules(ARAVIS REQUIRED IMPORTED_TARGET aravis-0.8=0.8.36)
find_package(Threads REQUIRED)

add_executable(glib_cancellable_lifetime glib_cancellable_lifetime.cpp)
target_link_libraries(glib_cancellable_lifetime PRIVATE PkgConfig::GLIB Threads::Threads)

add_executable(aravis_gv_close aravis_gv_close.cpp)
target_link_libraries(aravis_gv_close PRIVATE PkgConfig::ARAVIS Threads::Threads)

foreach(target glib_cancellable_lifetime aravis_gv_close)
  target_compile_features(${target} PRIVATE cxx_std_20)
  target_compile_options(${target} PRIVATE -g -O0 -Wall -Wextra -Wpedantic -Werror -fno-omit-frame-pointer)
  if(REPRO_SANITIZERS)
    target_compile_options(${target} PRIVATE "-fsanitize=${REPRO_SANITIZERS}")
    target_link_options(${target} PRIVATE "-fsanitize=${REPRO_SANITIZERS}")
  endif()
endforeach()