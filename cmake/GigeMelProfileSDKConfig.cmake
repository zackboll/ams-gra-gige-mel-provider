include("${CMAKE_CURRENT_LIST_DIR}/GigeMelProfileSDKTargets.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/ProfileBuildIdentity.cmake")

# Configure a trusted matched-C++ MODULE, not a stable plugin ABI. Generate
# the descriptor identity in the consuming build, never from the SDK build's
# generated identity or compiler settings.
function(gige_mel_configure_profile_module target)
  get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  if(multi_config OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8
      OR NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$"
      OR NOT CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
    message(FATAL_ERROR "Matched profile modules require single-config CMake, Linux x86-64 and GCC or Clang with libstdc++")
  endif()
  get_target_property(kind ${target} TYPE)
  if(NOT kind STREQUAL "MODULE_LIBRARY")
    message(FATAL_ERROR "${target} must be a MODULE library")
  endif()
  get_target_property(include_root gige_mel::profile_sdk INTERFACE_INCLUDE_DIRECTORIES)
  set(generated "${CMAKE_CURRENT_BINARY_DIR}/profile-identity/${target}")
  gige_mel_profile_identity("${include_root}" "${generated}")
  # Compile the reference with the module target's settings. The actual archive
  # chosen by CMake must define the matching hidden symbol, even if CMake
  # selected it using an imported configuration fallback or mapping.
  target_sources(${target} PRIVATE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/profile_archive_match.cpp")
  set_target_properties(${target} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  target_include_directories(${target} PRIVATE "${generated}")
  target_link_libraries(${target} PRIVATE gige_mel::profile_sdk)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(${target} PRIVATE -fno-gnu-unique)
  endif()
  if(GIGE_MEL_SANITIZERS)
    target_compile_options(${target} PRIVATE -fsanitize=${GIGE_MEL_SANITIZERS} -fno-omit-frame-pointer)
    target_link_options(${target} PRIVATE -fsanitize=${GIGE_MEL_SANITIZERS})
  endif()
endfunction()