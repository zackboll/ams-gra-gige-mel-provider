cmake_minimum_required(VERSION 3.24)
project(installed_camera_profile LANGUAGES CXX)

include(GNUInstallDirs)
find_package(GigeMelProfileSDK CONFIG REQUIRED)
set(GIGE_MEL_SANITIZERS "" CACHE STRING "Match the native provider's sanitizer configuration")

add_library(demo_mono_profile MODULE profile.cpp)
gige_mel_configure_profile_module(demo_mono_profile)
target_compile_options(demo_mono_profile PRIVATE -Wall -Wextra -Wpedantic)
set(exports "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
target_link_options(demo_mono_profile PRIVATE "LINKER:-z,defs" "LINKER:--version-script=${exports}")
set_property(TARGET demo_mono_profile APPEND PROPERTY LINK_DEPENDS "${exports}")
install(TARGETS demo_mono_profile LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}/gige-mel/profiles")