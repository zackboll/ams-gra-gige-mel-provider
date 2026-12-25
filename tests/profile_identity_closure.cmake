# The matched-C++ module identity covers optional interfaces and default state
# inheritance/layout headers, including both legacy and product FOV contracts
# and comment-only changes. Runs on a
# private copy of the closure; never edits the checkout or a generated ID.
# Usage: cmake -DSOURCE_ROOT=<checkout> -DWORK=<scratch dir> -P profile_identity_closure.cmake
cmake_minimum_required(VERSION 3.24)
include("${SOURCE_ROOT}/cmake/ProfileBuildIdentity.cmake")
file(GLOB_RECURSE headers RELATIVE "${SOURCE_ROOT}" "${SOURCE_ROOT}/include/gige_mel/profile/*.hpp")
list(APPEND headers include/gige_mel/backend.hpp include/gige_mel/pixel_representation.hpp
  include/gige_mel/navigation.hpp include/gige_mel/line_of_sight.hpp include/gige_mel/image_field_of_view.hpp
  include/gige_mel/static_defect_list.hpp)
file(REMOVE_RECURSE "${WORK}")
foreach(path IN LISTS headers)
  get_filename_component(directory "${WORK}/tree/${path}" DIRECTORY)
  file(MAKE_DIRECTORY "${directory}")
  file(COPY_FILE "${SOURCE_ROOT}/${path}" "${WORK}/tree/${path}")
endforeach()
# Extract the interface-closure revision hash from the generated identity.
function(identity output)
  gige_mel_profile_identity("${WORK}/tree/include" "${WORK}/${output}")
  file(READ "${WORK}/${output}/profile_build_identity.hpp" text)
  if(NOT text MATCHES "GIGE_MEL_PROFILE_BUILD_ID \"v1;archive-match-v1;([0-9a-f][0-9a-f]+);")
    message(FATAL_ERROR "unexpected generated identity form in ${output}")
  endif()
  set(${output} "${CMAKE_MATCH_1}" PARENT_SCOPE)
endfunction()
identity(original)
identity(repeat)
if(NOT original STREQUAL repeat)
  message(FATAL_ERROR "profile identity is not deterministic")
endif()
foreach(path IN LISTS headers)
  file(APPEND "${WORK}/tree/${path}" "\n// comment-only change\n")
  identity(changed)
  if(original STREQUAL changed)
    message(FATAL_ERROR "${path} is not part of the profile identity closure")
  endif()
  file(COPY_FILE "${SOURCE_ROOT}/${path}" "${WORK}/tree/${path}")
  identity(restored)
  if(NOT original STREQUAL restored)
    message(FATAL_ERROR "profile identity did not recover after restoring ${path}")
  endif()
  message(STATUS "Profile identity covers ${path} (comment-only change detected)")
endforeach()
