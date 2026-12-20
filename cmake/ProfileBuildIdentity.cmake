# Shared by the host, policy archive and independently configured modules. Hash the
# complete C++ interface closure; no MEL or SDK headers enter this contract.
function(gige_mel_profile_identity include_root output)
  set(closure "")
  # Module states may implement the optional navigation, legacy Image FOV and
  # product Image FOV companions (both FOV contracts share the same headers)
  # that the host loader cross-casts to. Any byte change (including comments)
  # in these interfaces or their value/layout dependencies needs a rebuild.
  # The default state base and the native snapshot it owns also cross the
  # source-extension boundary as inheritance/layout dependencies.
  foreach(header backend.hpp pixel_representation.hpp navigation.hpp line_of_sight.hpp image_field_of_view.hpp
      profile/image_field_of_view.hpp profile/device_features.hpp profile/frame_policy.hpp profile/camera_profile.hpp
      profile/mono_free_running_profile.hpp profile/mono_free_running.hpp profile/mono_free_running_device.hpp
      profile/profile_module.hpp profile/navigation_handler.hpp profile/image_timing.hpp)
    set(path "${include_root}/gige_mel/${header}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
    file(SHA256 "${path}" digest)
    string(APPEND closure "${digest}")
  endforeach()
  string(SHA256 revision "${closure}")
  string(TOUPPER "${CMAKE_BUILD_TYPE}" configuration)
  string(SHA256 flags "${CMAKE_CXX_FLAGS};${CMAKE_CXX_FLAGS_${configuration}};${CMAKE_BUILD_TYPE}")
  # The matched authoring helper only supports single-config generators. A
  # multi-config producer must not pass as a matching, unset single-config
  # build merely because CMAKE_BUILD_TYPE is empty in both projects.
  get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  if(multi_config)
    string(SHA256 flags "unsupported multi-config producer;${flags}")
  endif()
  file(MAKE_DIRECTORY "${output}")
  configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/profile_build_identity.hpp.in"
    "${output}/profile_build_identity.hpp" @ONLY)
endfunction()