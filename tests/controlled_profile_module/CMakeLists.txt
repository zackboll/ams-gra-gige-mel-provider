cmake_minimum_required(VERSION 3.24)
# TEST-ONLY (GIGE-MEL-DEPLOY-003): independently configured matched-C++ profile
# modules wrapping the controlled loopback wire-fixture policy. Never installed;
# no SDK, provider or MEL dependency; not a detector profile.
project(gige_mel_controlled_profile_modules LANGUAGES CXX)
set(CMAKE_CXX_EXTENSIONS OFF)
set(GIGE_MEL_SOURCE_ROOT "" CACHE PATH "Matching provider source/header revision")
set(GIGE_MEL_SANITIZERS "" CACHE STRING "Match host sanitizer configuration")
if(NOT EXISTS "${GIGE_MEL_SOURCE_ROOT}/src/profiles/profile_module.hpp")
  message(FATAL_ERROR "Set GIGE_MEL_SOURCE_ROOT to the matching provider checkout")
endif()
include("${GIGE_MEL_SOURCE_ROOT}/cmake/ProfileBuildIdentity.cmake")
gige_mel_profile_identity("${GIGE_MEL_SOURCE_ROOT}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
function(controlled_options target)
  target_compile_features(${target} PRIVATE cxx_std_20)
  target_include_directories(${target} PRIVATE "${GIGE_MEL_SOURCE_ROOT}/include" "${GIGE_MEL_SOURCE_ROOT}/src"
    "${GIGE_MEL_SOURCE_ROOT}/tests/support" "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror -fvisibility=hidden)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(${target} PRIVATE -fno-gnu-unique)
  endif()
  if(GIGE_MEL_SANITIZERS)
    target_compile_options(${target} PRIVATE -fsanitize=${GIGE_MEL_SANITIZERS} -fno-omit-frame-pointer)
    target_link_options(${target} PRIVATE -fsanitize=${GIGE_MEL_SANITIZERS})
  endif()
endfunction()
add_library(controlled_representation STATIC
  "${GIGE_MEL_SOURCE_ROOT}/src/profiles/camera_profile.cpp"
  "${GIGE_MEL_SOURCE_ROOT}/src/profiles/frame_policy.cpp"
  "${GIGE_MEL_SOURCE_ROOT}/src/profiles/mono_free_running.cpp"
  "${GIGE_MEL_SOURCE_ROOT}/src/profiles/mono_free_running_device.cpp")
set_target_properties(controlled_representation PROPERTIES POSITION_INDEPENDENT_CODE ON)
controlled_options(controlled_representation)
foreach(variant 0 1)
  if(variant EQUAL 0)
    set(target controlled_two_gvsp_profile)
  else()
    set(target controlled_mono16_gvsp_profile)
  endif()
  add_library(${target} MODULE module.cpp)
  controlled_options(${target})
  target_compile_definitions(${target} PRIVATE CONTROLLED_VARIANT=${variant})
  target_link_libraries(${target} PRIVATE controlled_representation)
  target_link_options(${target} PRIVATE "LINKER:-z,defs"
    "LINKER:--version-script=${GIGE_MEL_SOURCE_ROOT}/examples/profile_module/exports.map")
endforeach()
