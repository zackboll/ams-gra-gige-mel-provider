cmake_minimum_required(VERSION 3.24)
project(cognex_cic_5000r_profile LANGUAGES CXX)
set(GIGE_MEL_SANITIZERS "" CACHE STRING "Match host sanitizer configuration")
find_package(GigeMelProfileSDK CONFIG REQUIRED)
add_library(cognex_cic_5000r MODULE module.cpp profile.cpp)
gige_mel_configure_profile_module(cognex_cic_5000r)
set_target_properties(cognex_cic_5000r PROPERTIES SKIP_BUILD_RPATH TRUE
  BUILD_WITH_INSTALL_RPATH FALSE)
target_compile_options(cognex_cic_5000r PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)
target_link_options(cognex_cic_5000r PRIVATE "LINKER:-z,defs"
  "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/exports.map")
set_property(TARGET cognex_cic_5000r APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/exports.map")