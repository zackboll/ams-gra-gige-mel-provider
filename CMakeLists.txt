cmake_minimum_required(VERSION 3.24)
project(ams_gra_gige_mel_provider VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT UNIX OR APPLE)
  message(FATAL_ERROR "The bootstrap currently targets Linux. Other platforms need loader/export validation.")
endif()

include(CTest)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(Threads REQUIRED)
find_package(Python3 3.9 COMPONENTS Interpreter REQUIRED)

option(GIGE_MEL_BUILD_EXAMPLES "Build the native dynamically loaded capture example" ON)
option(GIGE_MEL_TEST_CONTROL_AUTHORITY "Build the uninstalled SDK-free control authority experiment" OFF)
option(GIGE_MEL_BUILD_DOCS "Enable the SDK-free Doxygen documentation target" OFF)
if(GIGE_MEL_BUILD_DOCS)
  find_package(Doxygen 1.14.0 EXACT REQUIRED COMPONENTS doxygen dot)
  add_custom_target(docs
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/scripts/build_docs.py"
      --doxygen "$<TARGET_FILE:Doxygen::doxygen>" --dot "$<TARGET_FILE:Doxygen::dot>"
      --output "${CMAKE_CURRENT_BINARY_DIR}/docs" --version "${PROJECT_VERSION}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Generating and validating SDK-free C++ documentation"
    VERBATIM)
endif()
option(GIGE_MEL_WARNINGS_AS_ERRORS "Treat warnings in project code as errors" ON)
option(GIGE_MEL_BUILD_ARAVIS "Build the optional, internal Aravis 0.8.36 camera-control adapter, its SDK tests and diagnostic tool" OFF)
option(GIGE_MEL_BUILD_PLEORA "Build the optional Pleora eBUS backend" OFF)
option(GIGE_MEL_BUILD_NATIVE_FACTORY "Build a separate MEL factory with the compiled native adapters" OFF)
option(GIGE_MEL_BUILD_NATIVE_QUALIFICATION "Build an uninstalled Aravis test-time factory" OFF)
option(GIGE_MEL_INSTALL_NATIVE_FACTORY "Enable the explicit NativeFactory install component" OFF)
option(GIGE_MEL_INSTALL_COGNEX_PROFILE "Enable the explicit CognexProfile install component" OFF)
if(GIGE_MEL_BUILD_NATIVE_QUALIFICATION AND NOT (BUILD_TESTING AND GIGE_MEL_BUILD_NATIVE_FACTORY AND
    GIGE_MEL_BUILD_ARAVIS AND NOT GIGE_MEL_BUILD_PLEORA))
  message(FATAL_ERROR "Native qualification requires BUILD_TESTING and the Aravis-only native factory")
endif()
if(GIGE_MEL_BUILD_NATIVE_FACTORY AND NOT (GIGE_MEL_BUILD_ARAVIS OR GIGE_MEL_BUILD_PLEORA))
  message(FATAL_ERROR "GIGE_MEL_BUILD_NATIVE_FACTORY requires at least one enabled Aravis or Pleora adapter")
endif()
if(GIGE_MEL_INSTALL_NATIVE_FACTORY AND NOT GIGE_MEL_BUILD_NATIVE_FACTORY)
  message(FATAL_ERROR "GIGE_MEL_INSTALL_NATIVE_FACTORY requires GIGE_MEL_BUILD_NATIVE_FACTORY")
endif()
if(GIGE_MEL_INSTALL_COGNEX_PROFILE AND NOT GIGE_MEL_INSTALL_NATIVE_FACTORY)
  message(FATAL_ERROR "GIGE_MEL_INSTALL_COGNEX_PROFILE requires GIGE_MEL_INSTALL_NATIVE_FACTORY")
endif()
if(GIGE_MEL_INSTALL_NATIVE_FACTORY)
  get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  if(multi_config)
    message(FATAL_ERROR "Native deployment requires a single-config generator for matched profile build identity")
  endif()
  if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}" OR IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}")
    message(FATAL_ERROR "Native deployment requires prefix-relative library and include install directories")
  endif()

  # Static SDK artifacts would be incorporated into the DSO, and shared
  # objects without a usable SONAME could bake an absolute path into NEEDED.
  function(gige_mel_validate_deployment_sdk)
    foreach(sdk_library IN LISTS ARGN)
      execute_process(COMMAND "${CMAKE_READELF}" -dWs "${sdk_library}"
        RESULT_VARIABLE elf_result OUTPUT_VARIABLE elf_info)
      if(NOT elf_result STREQUAL "0" OR NOT elf_info MATCHES "\\(SONAME\\)[^\n]*\\[[^/\n]+\\]")
        message(FATAL_ERROR "Native deployment requires external shared ELF SDK libraries with relative SONAMEs: ${sdk_library}")
      endif()
      if(elf_info MATCHES "libtsan|__tsan_(init|read|write|func_entry)")
        message(FATAL_ERROR "Native deployment does not accept a ThreadSanitizer-instrumented SDK: ${sdk_library}")
      endif()
    endforeach()
  endfunction()
endif()
option(GIGE_MEL_PLEORA_STREAM_TRAFFIC_AUDIT "Build the uninstalled, explicitly launched isolated native stream audit" OFF)
if(GIGE_MEL_PLEORA_STREAM_TRAFFIC_AUDIT AND NOT GIGE_MEL_BUILD_PLEORA)
  message(FATAL_ERROR "Stream audit requires explicit GIGE_MEL_BUILD_PLEORA and its pinned external runtime prerequisites")
endif()
set(GIGE_MEL_PLEORA_SDK_ROOT "" CACHE PATH "External Pleora SDK installation")
option(GIGE_MEL_BUILD_GENTL_PROBE "Build the uninstalled GIGE-MEL-GENTL-001 GenTL feasibility probe, its fixture producer and tests (requires the provisioned EMVA GenTL.h)" OFF)
option(GIGE_MEL_BUILD_GENTL_BACKEND "Build the internal, uninstalled GIGE-MEL-GENTL-002 GenTL camera backend (Aravis 0.8.36 GenApi; requires GIGE_MEL_BUILD_GENTL_PROBE)" OFF)
set(GIGE_MEL_SANITIZERS "" CACHE STRING "Compiler sanitizers, e.g. address,undefined or thread")

add_library(gige_mel_build_options INTERFACE)
target_compile_features(gige_mel_build_options INTERFACE cxx_std_20)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(gige_mel_build_options INTERFACE -Wall -Wextra -Wpedantic -Wconversion -Wshadow)
  if(GIGE_MEL_WARNINGS_AS_ERRORS)
    target_compile_options(gige_mel_build_options INTERFACE -Werror)
  endif()
  if(GIGE_MEL_SANITIZERS)
    target_compile_options(gige_mel_build_options INTERFACE -fsanitize=${GIGE_MEL_SANITIZERS} -fno-omit-frame-pointer)
    target_link_options(gige_mel_build_options INTERFACE -fsanitize=${GIGE_MEL_SANITIZERS})
  endif()
elseif(GIGE_MEL_SANITIZERS)
  message(FATAL_ERROR "Sanitizer options require GCC or Clang")
endif()

# Independent feasibility artifact: never linked to production or installed.
add_library(gige_mel_controlled_gvcp STATIC src/transport/controlled_gvcp.cpp
  src/transport/gvcp_control_owner.cpp)
target_include_directories(gige_mel_controlled_gvcp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(gige_mel_controlled_gvcp PRIVATE gige_mel_build_options Threads::Threads)
if(BUILD_TESTING)
  add_executable(controlled_gvcp_tests tests/controlled_gvcp_tests.cpp)
  target_link_libraries(controlled_gvcp_tests PRIVATE gige_mel_controlled_gvcp gige_mel_build_options Threads::Threads)
  add_test(NAME controlled_gvcp_parser COMMAND controlled_gvcp_tests parser)
  add_test(NAME controlled_gvcp_loopback COMMAND controlled_gvcp_tests loopback)
  set_tests_properties(controlled_gvcp_parser controlled_gvcp_loopback PROPERTIES TIMEOUT 30)
  add_executable(gvcp_control_owner_tests tests/gvcp_control_owner_tests.cpp)
  target_link_libraries(gvcp_control_owner_tests PRIVATE gige_mel_controlled_gvcp gige_mel_build_options Threads::Threads)
  add_test(NAME gvcp_single_owner COMMAND gvcp_control_owner_tests)
  set_tests_properties(gvcp_single_owner PROPERTIES TIMEOUT 90)
  if(GIGE_MEL_TEST_CONTROL_AUTHORITY)
    add_executable(control_authority_tests src/control/authority.cpp tests/control_authority_tests.cpp)
    target_include_directories(control_authority_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(control_authority_tests PRIVATE gige_mel_build_options Threads::Threads)
    add_test(NAME control_authority_contract COMMAND control_authority_tests)
    add_test(NAME control_authority_stale_gvcp_ack COMMAND controlled_gvcp_tests stale_session)
    set_tests_properties(control_authority_contract control_authority_stale_gvcp_ack PROPERTIES TIMEOUT 15)
  endif()
endif()

# Never fetch dependencies at configure/build time. The manifest is reviewed
# together with the code and covers the unmodified, minimal header closure.
add_custom_target(verify_upstream ALL
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/vendor_upstream.py --verify
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/verify_json.py
  WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
  COMMENT "Verify pinned MEL dependency bytes")

add_library(gige_mel_headers INTERFACE)
add_library(gige_mel::mel_headers ALIAS gige_mel_headers)
set_target_properties(gige_mel_headers PROPERTIES EXPORT_NAME mel_headers)
target_compile_features(gige_mel_headers INTERFACE cxx_std_20)
target_include_directories(gige_mel_headers SYSTEM INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/ir-mel/include>
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/common-mel/include>
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/third_party/ams-math/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

add_library(gige_mel_backend STATIC src/backends/synthetic/synthetic_backend.cpp)
add_library(gige_mel::backend ALIAS gige_mel_backend)
set_target_properties(gige_mel_backend PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME backend)
target_compile_features(gige_mel_backend PUBLIC cxx_std_20)
target_include_directories(gige_mel_backend PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(gige_mel_backend PUBLIC Threads::Threads PRIVATE $<BUILD_INTERFACE:gige_mel_build_options>)

# Matched profile authoring support. Statically linked into the host and into
# independent modules; no adapter, provider, MEL or SDK linkage.
include(cmake/ProfileBuildIdentity.cmake)
gige_mel_profile_identity("${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_BINARY_DIR}/profile-archive-include")
add_library(gige_mel_profile_sdk STATIC
  cmake/profile_archive_match.cpp
  src/profiles/camera_profile.cpp
  src/profiles/mono_free_running.cpp
  src/profiles/mono_free_running_device.cpp)
set_target_properties(gige_mel_profile_sdk PROPERTIES EXPORT_NAME profile_sdk
  CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON
  POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_compile_features(gige_mel_profile_sdk PUBLIC cxx_std_20)
target_include_directories(gige_mel_profile_sdk PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
  PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/profile-archive-include")
target_compile_definitions(gige_mel_profile_sdk PRIVATE GIGE_MEL_DEFINE_PROFILE_ARCHIVE_ID)
# Compile options only; the archive has no transitive link dependencies in
# either export. The module helper adds sanitizer compile/link flags itself.
target_compile_options(gige_mel_profile_sdk PRIVATE
  $<TARGET_PROPERTY:gige_mel_build_options,INTERFACE_COMPILE_OPTIONS>)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  # Otherwise a GNU-unique symbol pulled from the archive can prevent dlclose.
  target_compile_options(gige_mel_profile_sdk PRIVATE -fno-gnu-unique)
endif()

# Pool planning and multipart receive-side helpers are not authoring interfaces.
add_library(gige_mel_camera_profiles STATIC src/profiles/frame_policy.cpp)
set_target_properties(gige_mel_camera_profiles PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(gige_mel_camera_profiles PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(gige_mel_camera_profiles PUBLIC gige_mel_profile_sdk PRIVATE gige_mel_build_options)

# GIGE-MEL-047 host-side bridge from INavigationSink to an optional profile
# navigation handler. Uninstalled and linked by no production adapter or the
# MEL provider; only explicit compositions (currently tests) use it.
add_library(gige_mel_profile_navigation STATIC src/profiles/navigation_bridge.cpp)
target_link_libraries(gige_mel_profile_navigation PUBLIC gige_mel_camera_profiles Threads::Threads
  PRIVATE gige_mel_build_options)

# Private provider components shared by production and test-seam builds.
set(gige_mel_provider_sources
  src/provider.cpp
  src/factories.cpp
  src/config_parser.cpp
  src/provider/c2_channel.cpp
  src/provider/callback_context.cpp
  src/provider/capabilities.cpp
  src/provider/channel_core.cpp
  src/provider/control.cpp
  src/provider/frame_delivery.cpp
  src/provider/health_channel.cpp
  src/provider/health_snapshot.cpp
  src/provider/host_buffer.cpp
  src/provider/image_channel.cpp
  src/provider/navigation_translation.cpp
  src/provider/results.cpp
  src/provider/runtime.cpp
  src/provider/scheduling_channel.cpp
  src/provider/stacked_image_channel.cpp
  src/provider/tasking.cpp
  src/provider/test_hooks.cpp)

# Namespace visibility hides the component declarations. The narrow linker rule
# also localizes STL instantiations whose signatures contain those private types.
function(gige_mel_hide_provider_components target)
  set(private_symbols "${CMAKE_CURRENT_SOURCE_DIR}/src/provider/private_symbols.map")
  target_link_options(${target} PRIVATE "LINKER:--version-script=${private_symbols}")
  set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${private_symbols}")
endfunction()

add_library(gige_mel_provider SHARED ${gige_mel_provider_sources})
gige_mel_hide_provider_components(gige_mel_provider)
target_include_directories(gige_mel_provider SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann-json/include)
add_library(gige_mel::provider ALIAS gige_mel_provider)
set_target_properties(gige_mel_provider PROPERTIES
  OUTPUT_NAME gige_mel_provider VERSION ${PROJECT_VERSION} SOVERSION 0 EXPORT_NAME provider)
target_compile_features(gige_mel_provider PUBLIC cxx_std_20)
target_include_directories(gige_mel_provider PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(gige_mel_provider PUBLIC gige_mel_headers
  PRIVATE gige_mel_backend Threads::Threads gige_mel_build_options)
# Private provider software version (not the MEL API version or a dependency
# revision); reported as text and as the Health subsystem CSCI Version.
target_compile_definitions(gige_mel_provider PRIVATE
  GIGE_MEL_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
  GIGE_MEL_VERSION_MINOR=${PROJECT_VERSION_MINOR}
  GIGE_MEL_VERSION_PATCH=${PROJECT_VERSION_PATCH})
add_dependencies(gige_mel_provider verify_upstream)

if(GIGE_MEL_BUILD_EXAMPLES)
  add_executable(mel_capture examples/capture.cpp)
  target_link_libraries(mel_capture PRIVATE gige_mel_headers gige_mel_build_options Threads::Threads ${CMAKE_DL_LIBS})
  add_dependencies(mel_capture verify_upstream)
  add_executable(mel_capture_multi examples/installed_consumer/multi_image.cpp)
  target_link_libraries(mel_capture_multi PRIVATE gige_mel_provider gige_mel_backend gige_mel_build_options Threads::Threads)
  add_executable(mel_capture_mixed examples/installed_consumer/mixed_image.cpp)
  target_link_libraries(mel_capture_mixed PRIVATE gige_mel_provider gige_mel_backend gige_mel_build_options Threads::Threads)
  if(BUILD_TESTING)
    add_test(NAME provider_public_multistream_consumer COMMAND mel_capture_multi)
    set_tests_properties(provider_public_multistream_consumer PROPERTIES TIMEOUT 10)
    add_test(NAME provider_public_float32_consumer COMMAND mel_capture_mixed)
    set_tests_properties(provider_public_float32_consumer PROPERTIES TIMEOUT 10)
  endif()
endif()

if(BUILD_TESTING)
  add_executable(device_register_tests tests/device_register_tests.cpp)
  target_include_directories(device_register_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(device_register_tests PRIVATE gige_mel_backend gige_mel_build_options Threads::Threads)
  add_test(NAME device_register_contract COMMAND device_register_tests)
  set_tests_properties(device_register_contract PROPERTIES TIMEOUT 30)
  add_executable(backend_tests tests/backend_tests.cpp)
  target_link_libraries(backend_tests PRIVATE gige_mel_backend gige_mel_build_options)
  add_test(NAME backend_contract COMMAND backend_tests)
  add_executable(pixel_representation_tests tests/pixel_representation_tests.cpp)
  target_link_libraries(pixel_representation_tests PRIVATE gige_mel_backend gige_mel_build_options)
  add_test(NAME pixel_representation_contract COMMAND pixel_representation_tests)
  set_tests_properties(pixel_representation_contract PROPERTIES TIMEOUT 30)
  add_executable(synthetic_multistream_tests tests/synthetic_multistream_tests.cpp)
  target_link_libraries(synthetic_multistream_tests PRIVATE gige_mel_backend gige_mel_build_options)
  add_test(NAME synthetic_multistream COMMAND synthetic_multistream_tests)
  set_tests_properties(synthetic_multistream PROPERTIES TIMEOUT 30)
  add_test(NAME backend_source_layout COMMAND ${CMAKE_COMMAND}
    -DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/backend_source_layout.cmake)

  add_executable(camera_profile_tests tests/camera_profile_tests.cpp)
  target_link_libraries(camera_profile_tests PRIVATE gige_mel_camera_profiles gige_mel_build_options)
  add_test(NAME camera_profile_contract COMMAND camera_profile_tests)

  add_executable(device_feature_tests tests/device_feature_tests.cpp)
  target_link_libraries(device_feature_tests PRIVATE gige_mel_camera_profiles gige_mel_build_options)
  add_test(NAME device_feature_contract COMMAND device_feature_tests)

  add_executable(provider_tests tests/provider_tests.cpp tests/join_observer.cpp tests/clock_observer.cpp)
  target_link_libraries(provider_tests PRIVATE gige_mel_provider gige_mel_backend gige_mel_build_options Threads::Threads ${CMAKE_DL_LIBS})
  target_link_options(provider_tests PRIVATE -Wl,--export-dynamic-symbol=pthread_join -Wl,--export-dynamic-symbol=pthread_detach -Wl,--export-dynamic-symbol=clock_gettime)
  add_test(NAME provider_contract COMMAND provider_tests)

  add_executable(provider_task_tests tests/provider_task_tests.cpp)
  target_link_libraries(provider_task_tests PRIVATE gige_mel_provider gige_mel_backend gige_mel_build_options Threads::Threads)
  add_test(NAME provider_task_scheduling COMMAND provider_task_tests)
  add_test(NAME provider_scheduling_rejections COMMAND provider_task_tests rejections)

  add_executable(provider_buffer_contract_tests tests/provider_buffer_contract_tests.cpp)
  target_link_libraries(provider_buffer_contract_tests PRIVATE gige_mel_provider gige_mel_backend
    gige_mel_build_options Threads::Threads)
  add_test(NAME provider_non_frame_buffers COMMAND provider_buffer_contract_tests matrix)
  add_test(NAME provider_frame_buffer_isolation COMMAND provider_buffer_contract_tests isolation)
  set_tests_properties(provider_non_frame_buffers provider_frame_buffer_isolation PROPERTIES TIMEOUT 30)
  set_tests_properties(provider_task_scheduling provider_scheduling_rejections PROPERTIES TIMEOUT 30)
  add_executable(public_task_consumer tests/install_task_consumer/main.cpp tests/install_task_consumer/fixture.cpp)
  target_link_libraries(public_task_consumer PRIVATE gige_mel_provider gige_mel_backend gige_mel_build_options Threads::Threads)
  add_test(NAME provider_public_task_consumer COMMAND public_task_consumer)
  set_tests_properties(provider_public_task_consumer PROPERTIES TIMEOUT 30)
  add_executable(provider_stack_tests tests/provider_stack_tests.cpp tests/join_observer.cpp)
  target_link_libraries(provider_stack_tests PRIVATE gige_mel_provider gige_mel_backend
    gige_mel_build_options Threads::Threads ${CMAKE_DL_LIBS})
  target_link_options(provider_stack_tests PRIVATE -Wl,--export-dynamic-symbol=pthread_join -Wl,--export-dynamic-symbol=pthread_detach)
  add_test(NAME provider_stacked_image COMMAND provider_stack_tests)
  set_tests_properties(provider_stacked_image PROPERTIES TIMEOUT 45)
  add_executable(provider_mission_tests tests/provider_mission_tests.cpp)
  target_link_libraries(provider_mission_tests PRIVATE gige_mel_provider gige_mel_backend
    gige_mel_build_options Threads::Threads)
  add_test(NAME provider_mission_admission COMMAND provider_mission_tests admission)
  add_test(NAME provider_stack_metadata_boundary COMMAND provider_mission_tests metadata)
  set_tests_properties(provider_mission_admission provider_stack_metadata_boundary PROPERTIES TIMEOUT 30)
  add_executable(provider_los_tests tests/provider_los_tests.cpp tests/join_observer.cpp)
  target_link_libraries(provider_los_tests PRIVATE gige_mel_provider gige_mel_backend
    gige_mel_build_options Threads::Threads ${CMAKE_DL_LIBS})
  target_link_options(provider_los_tests PRIVATE -Wl,--export-dynamic-symbol=pthread_join -Wl,--export-dynamic-symbol=pthread_detach)
  add_test(NAME provider_los_metadata COMMAND provider_los_tests)
  set_tests_properties(provider_los_metadata PROPERTIES TIMEOUT 45)

  # GIGE-MEL-042-R1: deterministic CommandStatus admission versus detach. The
  # same provider sources are compiled again with test-only synchronization
  # points into an uninstalled library; the installed gige_mel_provider never
  # defines GIGE_MEL_PROVIDER_TEST_SEAMS.
  add_library(gige_mel_provider_test_seams SHARED EXCLUDE_FROM_ALL ${gige_mel_provider_sources})
  gige_mel_hide_provider_components(gige_mel_provider_test_seams)
  target_include_directories(gige_mel_provider_test_seams SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann-json/include)
  target_include_directories(gige_mel_provider_test_seams PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(gige_mel_provider_test_seams PUBLIC gige_mel_headers
    PRIVATE gige_mel_backend Threads::Threads gige_mel_build_options)
  target_compile_definitions(gige_mel_provider_test_seams PUBLIC GIGE_MEL_PROVIDER_TEST_SEAMS
    PRIVATE GIGE_MEL_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} GIGE_MEL_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    GIGE_MEL_VERSION_PATCH=${PROJECT_VERSION_PATCH})
  add_dependencies(gige_mel_provider_test_seams verify_upstream)
  add_executable(provider_discovery_tests tests/provider_discovery_tests.cpp)
  target_link_libraries(provider_discovery_tests PRIVATE gige_mel_provider_test_seams gige_mel_backend
    gige_mel_build_options Threads::Threads)
  add_test(NAME provider_discovery_publication COMMAND provider_discovery_tests)
  add_executable(provider_multistream_tests tests/provider_multistream_tests.cpp)
  target_link_libraries(provider_multistream_tests PRIVATE gige_mel_provider_test_seams gige_mel_backend
    gige_mel_build_options Threads::Threads)
  add_test(NAME provider_multistream COMMAND provider_multistream_tests)
  add_test(NAME provider_fixed_navigation COMMAND provider_multistream_tests navigation)
  add_test(NAME provider_optical_metadata_lifecycle COMMAND provider_multistream_tests optical-lifecycle)
  add_test(NAME provider_static_optical_metadata COMMAND provider_multistream_tests static-defects)
  set_tests_properties(provider_optical_metadata_lifecycle provider_static_optical_metadata PROPERTIES TIMEOUT 30)
  # GIGE-MEL-SURFACE-OPTIONAL: unsupported C2/Image metadata lifecycle-first rejection.
  # R1: run_with_marker.cmake requires both child exit 0 and the exact marker;
  # a PASS_REGULAR_EXPRESSION here would ignore the exit status.
  add_test(NAME provider_optional_metadata_lifecycle COMMAND ${CMAKE_COMMAND}
    "-DMARKER=SURFACE_OPTIONAL_METADATA_COMPLETE 4 scenarios" -DCHILD_TIMEOUT=25
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_with_marker.cmake
    -- $<TARGET_FILE:provider_multistream_tests> optional-metadata)
  set_tests_properties(provider_optional_metadata_lifecycle PROPERTIES TIMEOUT 30)
  set_tests_properties(provider_fixed_navigation PROPERTIES TIMEOUT 30)
  add_test(NAME provider_prepared_acquisition COMMAND provider_multistream_tests prepared)
  # GIGE-MEL-QA-PASS-REGEX: the next three completion markers also go through
  # run_with_marker.cmake (child exit 0 and the exact marker line once).
  add_test(NAME provider_multi_image_timing COMMAND ${CMAKE_COMMAND}
    "-DMARKER=MSTREAM007_TIMING_COMPLETE 13 scenarios" -DCHILD_TIMEOUT=25
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_with_marker.cmake
    -- $<TARGET_FILE:provider_multistream_tests> timing)
  target_compile_definitions(provider_multistream_tests PRIVATE
    GIGE_MEL_TIMING_EXAMPLE="${CMAKE_CURRENT_SOURCE_DIR}/examples/multi-image-timing.json")
  set_tests_properties(provider_multistream provider_prepared_acquisition provider_multi_image_timing PROPERTIES TIMEOUT 30)
  # GIGE-MEL-DEPLOY-003-R1: causal Health observation and observer/barrier cleanup.
  add_test(NAME provider_timing_health_observation COMMAND ${CMAKE_COMMAND}
    "-DMARKER=DEPLOY003R1_TIMING_HEALTH_COMPLETE 2 scenarios" -DCHILD_TIMEOUT=25
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_with_marker.cmake
    -- $<TARGET_FILE:provider_multistream_tests> timing-health-r1)
  set_tests_properties(provider_timing_health_observation PROPERTIES TIMEOUT 30)
  # GIGE-MEL-DEPLOY-003: version 3 agreements through the factories' composition.
  add_test(NAME provider_deployment_image_agreements COMMAND ${CMAKE_COMMAND}
    "-DMARKER=DEPLOY003_AGREEMENTS_COMPLETE 7 scenarios" -DCHILD_TIMEOUT=25
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_with_marker.cmake
    -- $<TARGET_FILE:provider_multistream_tests> deployment)
  set_tests_properties(provider_deployment_image_agreements PROPERTIES TIMEOUT 30)
  add_executable(native_payload_tests tests/native_payload_tests.cpp)
  target_link_libraries(native_payload_tests PRIVATE gige_mel_camera_profiles gige_mel_build_options)
  add_test(NAME native_payload_bounds COMMAND native_payload_tests)
  add_executable(provider_task_admission_tests tests/provider_task_tests.cpp)
  target_link_libraries(provider_task_admission_tests PRIVATE gige_mel_provider_test_seams gige_mel_backend
    gige_mel_build_options Threads::Threads)
  add_test(NAME provider_task_admission COMMAND provider_task_admission_tests)
  set_tests_properties(provider_task_admission PROPERTIES TIMEOUT 30)
  add_executable(provider_status_admission_tests tests/provider_status_admission_tests.cpp)
  target_link_libraries(provider_status_admission_tests PRIVATE gige_mel_provider_test_seams gige_mel_backend
    gige_mel_build_options Threads::Threads)
  add_test(NAME provider_status_admission COMMAND provider_status_admission_tests)
  add_executable(provider_configuration_response_tests tests/provider_configuration_response_tests.cpp
    tests/support/contract_fixture_camera.cpp)
  target_link_libraries(provider_configuration_response_tests PRIVATE gige_mel_provider_test_seams gige_mel_backend
    gige_mel_build_options Threads::Threads)
  add_test(NAME provider_configuration_response COMMAND provider_configuration_response_tests)
  set_tests_properties(provider_configuration_response PROPERTIES TIMEOUT 30)
  add_executable(provider_stack_admission_tests tests/provider_stack_tests.cpp tests/join_observer.cpp)
  target_link_libraries(provider_stack_admission_tests PRIVATE gige_mel_provider_test_seams gige_mel_backend
    gige_mel_build_options Threads::Threads ${CMAKE_DL_LIBS})
  target_link_options(provider_stack_admission_tests PRIVATE -Wl,--export-dynamic-symbol=pthread_join -Wl,--export-dynamic-symbol=pthread_detach)
  add_test(NAME provider_stack_admission COMMAND provider_stack_admission_tests)
  set_tests_properties(provider_stack_admission PROPERTIES TIMEOUT 45)

  # Backend portability: the same MEL-facing scenarios against the synthetic
  # backend and an independent test-only fixture backend. The fixture source is
  # compiled only into this test executable and is never installed.
  add_executable(provider_backend_contract_tests tests/provider_backend_contract_tests.cpp
    tests/support/contract_fixture_camera.cpp tests/join_observer.cpp)
  target_link_libraries(provider_backend_contract_tests PRIVATE gige_mel_provider gige_mel_backend
    gige_mel_build_options Threads::Threads ${CMAKE_DL_LIBS})
  target_link_options(provider_backend_contract_tests PRIVATE -Wl,--export-dynamic-symbol=pthread_join)
  add_test(NAME provider_backend_portability COMMAND provider_backend_contract_tests)

  add_executable(configuration_probe tests/configuration_probe.cpp)
  target_link_libraries(configuration_probe PRIVATE gige_mel_provider gige_mel_build_options)
  add_test(NAME configuration_public_api COMMAND configuration_probe)

  add_executable(loader_tests tests/loader_tests.cpp)
  target_link_libraries(loader_tests PRIVATE gige_mel_headers gige_mel_build_options Threads::Threads ${CMAKE_DL_LIBS})
  add_dependencies(loader_tests gige_mel_provider)
  add_test(NAME native_loader COMMAND loader_tests $<TARGET_FILE:gige_mel_provider>)
  # GIGE-MEL-041: blocked required Health metadata through published MEL only.
  add_test(NAME native_loader_required_metadata COMMAND loader_tests $<TARGET_FILE:gige_mel_provider> --required-metadata-only)
  # GIGE-MEL-042: five unsupported C2 commands and their rejection status through published MEL only.
  add_test(NAME native_loader_c2_unsupported COMMAND loader_tests $<TARGET_FILE:gige_mel_provider> --c2-unsupported-only)
  add_test(NAME upstream_integrity COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/vendor_upstream.py --verify)
  add_test(NAME json_integrity COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/verify_json.py)
  add_test(NAME aravis_timing_analysis COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/aravis_timing_analysis_test.py)
  # Fixture-based regressions for the package-isolation verifier (no SDK needed).
  add_test(NAME package_isolation_verifier
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/verify_package_isolation_tests.py)
  set_tests_properties(package_isolation_verifier PROPERTIES TIMEOUT 120)
  add_test(NAME native_install_isolation_verifier
    COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/qualify_native_install_tests.py)
  set_tests_properties(native_install_isolation_verifier PROPERTIES TIMEOUT 30)
  add_test(NAME proprietary_guard_contract
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/proprietary_guard_tests.py)
  set_tests_properties(proprietary_guard_contract PROPERTIES TIMEOUT 30)
  add_test(NAME pleora_tooling_contract
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/pleora_tooling_tests.py)
  set_tests_properties(pleora_tooling_contract PROPERTIES TIMEOUT 30)
  add_test(NAME pleora_stream_audit_tooling_contract
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/pleora_stream_audit_tests.py)
  set_tests_properties(pleora_stream_audit_tooling_contract PROPERTIES TIMEOUT 30)
  # GIGE-MEL-040-R2 SDK-free orchestration checks; never launches the native audit.
  add_test(NAME pleora_tsan_stage_audit_tooling_contract
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/pleora_tsan_stage_audit_tests.py)
  set_tests_properties(pleora_tsan_stage_audit_tooling_contract PROPERTIES TIMEOUT 30)
  add_test(NAME pleora_tsan_exception_guard
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/pleora_tsan_exception_tests.py)
  set_tests_properties(pleora_tsan_exception_guard PROPERTIES TIMEOUT 30)
  # GIGE-MEL-QA-001 SDK-free fail-closed checks for the opt-in instrumented
  # Aravis/GLib TSan lane runner; never launches a native test. QA-003-R1 adds
  # bounded process-tree retirement cases (about 35 s locally in total), so
  # the bound allows slower hosted runners.
  add_test(NAME instrumented_tsan_lane_guard
    COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/instrumented_tsan_lane_tests.py)
  set_tests_properties(instrumented_tsan_lane_guard PROPERTIES TIMEOUT 120)
  # GIGE-MEL-QA-004: selection, acceptance and fresh-evidence checks of the
  # complete-matrix orchestrator (SDK-free, synthetic records).
  add_test(NAME instrumented_tsan_matrix_guard
    COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/instrumented_tsan_matrix_tests.py)
  set_tests_properties(instrumented_tsan_matrix_guard PROPERTIES TIMEOUT 180)
  # GIGE-MEL-QA-PASS-REGEX: the fail-closed launcher's controls (deterministic
  # disposable children, about 3 s) and this build tree's effective launcher
  # registrations (ctest --show-only=json-v1); SDK-free.
  add_test(NAME run_with_marker_contract
    COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_with_marker_tests.py
    --cmake ${CMAKE_COMMAND} --ctest ${CMAKE_CTEST_COMMAND} --build ${CMAKE_BINARY_DIR})
  set_tests_properties(run_with_marker_contract PROPERTIES TIMEOUT 60)
  add_test(NAME gentl_default_isolation
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/gentl_isolation_tests.py)
  set_tests_properties(gentl_default_isolation PROPERTIES TIMEOUT 30)
  add_test(NAME gentl_qualification_supervisor
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/gentl_qualification_tests.py)
  set_tests_properties(gentl_qualification_supervisor PROPERTIES TIMEOUT 30)
  add_test(NAME gentl_wire_safety
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/gentl_wire_tests.py)
  set_tests_properties(gentl_wire_safety PROPERTIES TIMEOUT 30)
  add_test(NAME aravis_evidence_offline
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/aravis_evidence_tests.py)
  set_tests_properties(aravis_evidence_offline PROPERTIES TIMEOUT 60)
  set_tests_properties(backend_contract camera_profile_contract device_feature_contract provider_contract provider_backend_portability configuration_public_api
    native_loader native_loader_required_metadata native_loader_c2_unsupported provider_status_admission PROPERTIES TIMEOUT 30)
endif()

# Optional Aravis camera-control foundation (GIGE-MEL-008). OFF by default:
# when OFF nothing below searches for Aravis, pkg-config or GLib. Everything
# here is internal; selectable only through the separate native composition.
if(GIGE_MEL_BUILD_ARAVIS)
  include(cmake/GigeMelAravis.cmake)
endif()
if(GIGE_MEL_BUILD_PLEORA)
  include(cmake/GigeMelPleora.cmake)
endif()
# GenTL feasibility only (GIGE-MEL-GENTL-001): never a backend, never selected.
if(GIGE_MEL_BUILD_GENTL_PROBE)
  include(cmake/GigeMelGenTL.cmake)
endif()

# Selection contracts are uninstalled. Only SDK-free selection code is linked
# into the common provider; the opt-in native DSO also uses the native builtins.
gige_mel_profile_identity("${CMAKE_CURRENT_SOURCE_DIR}/include" "${CMAKE_CURRENT_BINARY_DIR}/profile-include")
add_library(gige_mel_selection STATIC
  src/selection/backend_catalog.cpp src/selection/session_selection.cpp src/selection/profile_loader.cpp)
set_target_properties(gige_mel_selection PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(gige_mel_selection PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_BINARY_DIR}/profile-include)
target_link_libraries(gige_mel_selection PUBLIC gige_mel_backend gige_mel_headers gige_mel_camera_profiles
  PRIVATE gige_mel_build_options ${CMAKE_DL_LIBS})
add_library(gige_mel_selection_builtins STATIC src/selection/builtin_backends.cpp)
set_target_properties(gige_mel_selection_builtins PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(gige_mel_selection_builtins PUBLIC gige_mel_selection PRIVATE gige_mel_build_options)
if(GIGE_MEL_BUILD_ARAVIS)
  target_compile_definitions(gige_mel_selection_builtins PRIVATE GIGE_MEL_SELECT_ARAVIS=1)
  target_link_libraries(gige_mel_selection_builtins PRIVATE gige_mel_aravis)
endif()
if(GIGE_MEL_BUILD_PLEORA)
  target_compile_definitions(gige_mel_selection_builtins PRIVATE GIGE_MEL_SELECT_PLEORA=1)
  target_link_libraries(gige_mel_selection_builtins PRIVATE gige_mel_pleora)
endif()

add_library(gige_mel_deployment STATIC src/selection/deployment.cpp src/selection/session_manager.cpp)
set_target_properties(gige_mel_deployment PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(gige_mel_deployment SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann-json/include)
target_link_libraries(gige_mel_deployment PUBLIC gige_mel_selection PRIVATE gige_mel_build_options)
add_dependencies(gige_mel_deployment verify_upstream)
target_link_libraries(gige_mel_selection_builtins PRIVATE gige_mel_deployment)

function(gige_mel_attach_deployment target)
  target_link_libraries(${target} PRIVATE gige_mel_deployment)
  target_link_options(${target} PRIVATE "LINKER:--exclude-libs,libgige_mel_deployment.a:libgige_mel_selection.a:libgige_mel_camera_profiles.a:libgige_mel_profile_sdk.a")
endfunction()
gige_mel_attach_deployment(gige_mel_provider)
if(BUILD_TESTING)
  gige_mel_attach_deployment(gige_mel_provider_test_seams)
endif()

function(gige_mel_native_factory target builtins native_exports)
  add_library(${target} SHARED ${gige_mel_provider_sources})
  set_target_properties(${target} PROPERTIES
    VERSION ${PROJECT_VERSION} SOVERSION 0
    INSTALL_RPATH "" INSTALL_RPATH_USE_LINK_PATH FALSE BUILD_WITH_INSTALL_RPATH FALSE)
  target_link_options(${target} PRIVATE "LINKER:--version-script=${native_exports}")
  set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${native_exports}")
  gige_mel_attach_deployment(${target})
  target_include_directories(${target} SYSTEM PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann-json/include)
  target_include_directories(${target} PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
  target_link_libraries(${target} PUBLIC gige_mel_headers
    PRIVATE ${builtins} Threads::Threads gige_mel_build_options)
  target_link_options(${target} PRIVATE
    "LINKER:--exclude-libs,libgige_mel_selection_builtins.a:libgige_mel_aravis.a:libgige_mel_pleora.a:libgige_mel_backend.a")
  target_compile_definitions(${target} PRIVATE GIGE_MEL_NATIVE_FACTORY
    GIGE_MEL_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} GIGE_MEL_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    GIGE_MEL_VERSION_PATCH=${PROJECT_VERSION_PATCH})
  add_dependencies(${target} verify_upstream)
endfunction()

set(native_exports "${CMAKE_CURRENT_SOURCE_DIR}/src/provider/native_exports.map")
if(GIGE_MEL_BUILD_NATIVE_FACTORY)
  foreach(adapter gige_mel_aravis gige_mel_pleora)
    if(TARGET ${adapter})
      set_target_properties(${adapter} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
  endforeach()
  gige_mel_native_factory(gige_mel_provider_native gige_mel_selection_builtins "${native_exports}")
  add_library(gige_mel::provider_native ALIAS gige_mel_provider_native)
  set_target_properties(gige_mel_provider_native PROPERTIES EXPORT_NAME provider_native)
endif()
if(GIGE_MEL_BUILD_NATIVE_QUALIFICATION)
  add_library(gige_mel_qualification_builtins STATIC src/selection/builtin_backends.cpp)
  set_target_properties(gige_mel_qualification_builtins PROPERTIES POSITION_INDEPENDENT_CODE ON)
  target_compile_definitions(gige_mel_qualification_builtins PRIVATE GIGE_MEL_SELECT_ARAVIS=1)
  target_link_libraries(gige_mel_qualification_builtins PUBLIC gige_mel_selection
    PRIVATE gige_mel_build_options gige_mel_aravis_qualification gige_mel_deployment)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${native_exports}")
  file(READ "${native_exports}" qualification_exports)
  string(REPLACE "getAPI_Manager;" "getAPI_Manager;\n    gige_mel_select_qualification_time;"
    qualification_exports "${qualification_exports}")
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/qualification_exports.map" CONTENT "${qualification_exports}")
  gige_mel_native_factory(gige_mel_provider_native_qualification gige_mel_qualification_builtins
    "${CMAKE_CURRENT_BINARY_DIR}/qualification_exports.map")
  target_sources(gige_mel_provider_native_qualification PRIVATE tests/support/native_qualification_time.cpp)
endif()
set(profile_package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/GigeMelProfileSDK")
set(profile_sdk_files cmake/GigeMelProfileSDKConfig.cmake cmake/ProfileBuildIdentity.cmake
  cmake/profile_build_identity.hpp.in cmake/profile_archive_match.cpp)
install(TARGETS gige_mel_profile_sdk EXPORT GigeMelProfileSDKTargets
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(EXPORT GigeMelProfileSDKTargets NAMESPACE gige_mel:: DESTINATION "${profile_package_dir}")
install(FILES ${profile_sdk_files} DESTINATION "${profile_package_dir}")

if(BUILD_TESTING OR GIGE_MEL_INSTALL_COGNEX_PROFILE)
  # Use the independent authoring build in production as well as in tests.
  # Compute the identity independently from the actual compiler, flags and
  # interface headers. Never pass a host-generated identity to the child.
  include(ExternalProject)
  set(profile_package_build_dir "${CMAKE_CURRENT_BINARY_DIR}/profile-package")
  export(EXPORT GigeMelProfileSDKTargets NAMESPACE gige_mel::
    FILE "${profile_package_build_dir}/GigeMelProfileSDKTargets.cmake")
  foreach(file IN LISTS profile_sdk_files)
    get_filename_component(name "${file}" NAME)
    configure_file("${file}" "${profile_package_build_dir}/${name}" COPYONLY)
  endforeach()
  ExternalProject_Add(gige_mel_cognex_profile
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/camera_profiles/cognex_cic_5000r
    BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/cognex-profile
    DEPENDS gige_mel_profile_sdk
    CMAKE_ARGS -DGigeMelProfileSDK_DIR=${profile_package_build_dir}
      -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER} -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
      -DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}
      -DCMAKE_CXX_FLAGS_DEBUG=${CMAKE_CXX_FLAGS_DEBUG}
      -DCMAKE_CXX_FLAGS_RELEASE=${CMAKE_CXX_FLAGS_RELEASE}
      -DCMAKE_CXX_FLAGS_RELWITHDEBINFO=${CMAKE_CXX_FLAGS_RELWITHDEBINFO}
      -DCMAKE_CXX_FLAGS_MINSIZEREL=${CMAKE_CXX_FLAGS_MINSIZEREL}
      -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}
      -DCMAKE_CXX_COMPILER_TARGET=${CMAKE_CXX_COMPILER_TARGET}
      -DCMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN=${CMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN}
      -DCMAKE_SYSROOT=${CMAKE_SYSROOT}
      -DGIGE_MEL_SANITIZERS=${GIGE_MEL_SANITIZERS}
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel 2
    BUILD_ALWAYS TRUE INSTALL_COMMAND "")
  set(cognex_module "${CMAKE_CURRENT_BINARY_DIR}/cognex-profile/libcognex_cic_5000r.so")
endif()
if(GIGE_MEL_BUILD_EXAMPLES)
  add_executable(gige_mel_select examples/select_session.cpp)
  target_link_libraries(gige_mel_select PRIVATE gige_mel_selection_builtins gige_mel_provider gige_mel_build_options)
endif()
if(BUILD_TESTING)
  add_executable(deployment_tests tests/deployment_tests.cpp)
  target_link_libraries(deployment_tests PRIVATE gige_mel_deployment gige_mel_provider gige_mel_build_options)
  add_test(NAME deployment_contract COMMAND deployment_tests)
  add_test(NAME native_loader_named COMMAND loader_tests $<TARGET_FILE:gige_mel_provider> --named)
  set_tests_properties(deployment_contract native_loader_named PROPERTIES TIMEOUT 30)
  if(GIGE_MEL_BUILD_NATIVE_FACTORY)
    set(named_mode --named)
    if(GIGE_MEL_BUILD_ARAVIS)
      string(APPEND named_mode "+aravis")
    endif()
    if(GIGE_MEL_BUILD_PLEORA)
      string(APPEND named_mode "+pleora")
    endif()
    add_dependencies(loader_tests gige_mel_provider_native)
    add_test(NAME native_loader_named_sdk COMMAND loader_tests $<TARGET_FILE:gige_mel_provider_native> ${named_mode})
    set_tests_properties(native_loader_named_sdk PROPERTIES TIMEOUT 30)
    if(GIGE_MEL_BUILD_PLEORA)
      set_tests_properties(native_loader_named_sdk PROPERTIES ENVIRONMENT
        "LD_LIBRARY_PATH=${pleora_runtime};GENICAM_ROOT_V3_4=${pleora_root}/lib/genicam;GENICAM_CACHE_V3_4=${CMAKE_CURRENT_BINARY_DIR}/genicam-cache")
    endif()
  endif()
  # A separate configure/build, not a target linked into the host executable.
  include(ExternalProject)
  ExternalProject_Add(gige_mel_external_test_profile
    SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/examples/profile_module
    BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/external-profile
    CMAKE_ARGS -DGIGE_MEL_SOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
      -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER} -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
      -DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}
      -DCMAKE_CXX_FLAGS_DEBUG=${CMAKE_CXX_FLAGS_DEBUG}
      -DCMAKE_CXX_FLAGS_RELEASE=${CMAKE_CXX_FLAGS_RELEASE}
      -DCMAKE_CXX_FLAGS_RELWITHDEBINFO=${CMAKE_CXX_FLAGS_RELWITHDEBINFO}
      -DCMAKE_CXX_FLAGS_MINSIZEREL=${CMAKE_CXX_FLAGS_MINSIZEREL}
      -DGIGE_MEL_SANITIZERS=${GIGE_MEL_SANITIZERS} -DGIGE_MEL_MODULE_NEGATIVE_TESTS=ON
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel 2
    BUILD_ALWAYS TRUE INSTALL_COMMAND "")
  set(profile_test_module "${CMAKE_CURRENT_BINARY_DIR}/external-profile/librate_limited_profile.so")
  add_dependencies(loader_tests gige_mel_external_test_profile)
  add_test(NAME deployment_modules_common COMMAND loader_tests $<TARGET_FILE:gige_mel_provider>
    --deployment-modules "${CMAKE_CURRENT_BINARY_DIR}/external-profile" common)
  set_tests_properties(deployment_modules_common PROPERTIES TIMEOUT 30)
  if(GIGE_MEL_BUILD_NATIVE_FACTORY)
    foreach(adapter aravis pleora)
      string(TOUPPER "${adapter}" adapter_upper)
      if(GIGE_MEL_BUILD_${adapter_upper})
        add_test(NAME deployment_modules_${adapter} COMMAND loader_tests $<TARGET_FILE:gige_mel_provider_native>
          --deployment-modules "${CMAKE_CURRENT_BINARY_DIR}/external-profile" ${adapter})
        set_tests_properties(deployment_modules_${adapter} PROPERTIES TIMEOUT 30
          FAIL_REGULAR_EXPRESSION "gige-mel getAPI_Manager:[^\n]*(missing\\.so|invalid_profile|expected factory error|OFFLINE_ONLY|different_profile)")
        if(GIGE_MEL_BUILD_PLEORA)
          set_tests_properties(deployment_modules_${adapter} PROPERTIES ENVIRONMENT
            "LD_LIBRARY_PATH=${pleora_runtime};GENICAM_ROOT_V3_4=${pleora_root}/lib/genicam;GENICAM_CACHE_V3_4=${CMAKE_CURRENT_BINARY_DIR}/genicam-cache")
        endif()
      endif()
    endforeach()
    if(GIGE_MEL_BUILD_ARAVIS)
      # GIGE-MEL-DEPLOY-003: real exported native factory + version 3 file +
      # test-only matched modules over the controlled loopback wire fixture.
      # Admission only. Registered here, not in cmake/GigeMelAravis.cmake;
      # GIGE-MEL-DEPLOY-003-R1 adds it to the unsuppressed instrumented matrix
      # as target native-deployment-image-agreements (instrumented_tsan_lane.py
      # CTEST_SOURCES), with the same executable and build-tree arguments.
      # GIGE-MEL-QA-PASS-REGEX: CTest runs it through run_with_marker.cmake
      # (exit 0 and the matrix's exact completion line); the matrix still
      # launches the consumer itself and accepts only this launcher form.
      ExternalProject_Add(gige_mel_controlled_test_profiles
        SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/tests/controlled_profile_module
        BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR}/controlled-profiles
        CMAKE_ARGS -DGIGE_MEL_SOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
          -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER} -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
          -DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}
          -DCMAKE_CXX_FLAGS_DEBUG=${CMAKE_CXX_FLAGS_DEBUG}
          -DCMAKE_CXX_FLAGS_RELEASE=${CMAKE_CXX_FLAGS_RELEASE}
          -DCMAKE_CXX_FLAGS_RELWITHDEBINFO=${CMAKE_CXX_FLAGS_RELWITHDEBINFO}
          -DCMAKE_CXX_FLAGS_MINSIZEREL=${CMAKE_CXX_FLAGS_MINSIZEREL}
          -DGIGE_MEL_SANITIZERS=${GIGE_MEL_SANITIZERS}
        BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --parallel 2
        BUILD_ALWAYS TRUE INSTALL_COMMAND "")
      # Standalone MEL consumer: links neither the provider nor Aravis.
      add_executable(native_agreement_consumer tests/native_agreement_consumer/main.cpp
        tests/support/aravis_multistream_wire.cpp)
      target_include_directories(native_agreement_consumer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/support)
      target_link_libraries(native_agreement_consumer PRIVATE gige_mel_headers gige_mel_build_options
        Threads::Threads ${CMAKE_DL_LIBS})
      add_dependencies(native_agreement_consumer gige_mel_provider_native gige_mel_controlled_test_profiles)
      add_test(NAME native_deployment_image_agreements COMMAND ${CMAKE_COMMAND}
        "-DMARKER=DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE (admission only; no Image delivery or timestamp claim)"
        -DCHILD_TIMEOUT=110 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_with_marker.cmake
        -- $<TARGET_FILE:native_agreement_consumer>
        $<TARGET_FILE:gige_mel_provider_native> ${CMAKE_CURRENT_BINARY_DIR}/controlled-profiles)
      set_tests_properties(native_deployment_image_agreements PROPERTIES TIMEOUT 120
        RESOURCE_LOCK gige_gvcp_loopback_3956)
      if(GIGE_MEL_BUILD_NATIVE_QUALIFICATION)
        add_executable(native_qualification_consumer tests/native_qualification_consumer/main.cpp
          tests/support/aravis_multistream_wire.cpp)
        target_include_directories(native_qualification_consumer PRIVATE
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/support ${CMAKE_CURRENT_SOURCE_DIR}/include)
        target_link_libraries(native_qualification_consumer PRIVATE gige_mel_headers gige_mel_build_options
          Threads::Threads ${CMAKE_DL_LIBS})
        add_dependencies(native_qualification_consumer gige_mel_provider_native_qualification gige_mel_controlled_test_profiles)
        add_test(NAME native_qualification_image_delivery COMMAND native_qualification_consumer
          $<TARGET_FILE:gige_mel_provider_native_qualification> ${CMAKE_CURRENT_BINARY_DIR}/controlled-profiles)
        set_tests_properties(native_qualification_image_delivery PROPERTIES TIMEOUT 120
          RESOURCE_LOCK gige_gvcp_loopback_3956)
      endif()
    endif()
  endif()
  target_link_libraries(provider_multistream_tests PRIVATE gige_mel_selection gige_mel_deployment)
  target_compile_definitions(provider_multistream_tests PRIVATE
    GIGE_MEL_TEST_PRODUCT_OPTICS_MODULE="${CMAKE_CURRENT_BINARY_DIR}/external-profile/libvirtual_product_optics_profile.so")
  add_dependencies(provider_multistream_tests gige_mel_external_test_profile)
  add_test(NAME provider_product_image_fov COMMAND provider_multistream_tests optics)
  add_test(NAME provider_product_image_fov_geometry_negative COMMAND provider_multistream_tests optics-geometry-only)
  set_tests_properties(provider_product_image_fov provider_product_image_fov_geometry_negative PROPERTIES TIMEOUT 30)
  add_executable(profile_policy_mel_tests tests/profile_policy_mel_tests.cpp)
  target_link_libraries(profile_policy_mel_tests PRIVATE gige_mel_selection gige_mel_provider gige_mel_build_options)
  add_test(NAME profile_policy_mel_contract COMMAND profile_policy_mel_tests)
  set_tests_properties(profile_policy_mel_contract PROPERTIES TIMEOUT 30)
  foreach(target device_feature_tests profile_policy_mel_tests aravis_adapter_tests aravis_stream_contract_tests pleora_contract_tests)
    if(TARGET ${target})
      target_compile_definitions(${target} PRIVATE GIGE_MEL_COGNEX_MODULE="${cognex_module}")
      add_dependencies(${target} gige_mel_cognex_profile)
    endif()
  endforeach()
  target_link_libraries(device_feature_tests PRIVATE gige_mel_selection)
  target_compile_definitions(device_feature_tests PRIVATE
    GIGE_MEL_TEST_PROFILE_MODULE="${profile_test_module}"
    GIGE_MEL_TEST_PROFILE_DIR="${CMAKE_CURRENT_BINARY_DIR}/external-profile")
  add_dependencies(device_feature_tests gige_mel_external_test_profile)
  # GIGE-MEL-047: optional profile navigation handler through the bridge, the
  # unchanged MEL entry point and separately built modules. SDK-free.
  add_executable(profile_navigation_tests tests/profile_navigation_tests.cpp)
  target_include_directories(profile_navigation_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests
    ${CMAKE_CURRENT_SOURCE_DIR}/examples/profile_module)
  target_compile_definitions(profile_navigation_tests PRIVATE
    GIGE_MEL_TEST_PROFILE_MODULE="${profile_test_module}"
    GIGE_MEL_TEST_NAVIGATION_MODULE="${CMAKE_CURRENT_BINARY_DIR}/external-profile/libnavigation_record_profile.so"
    GIGE_MEL_TEST_PROFILE_DIR="${CMAKE_CURRENT_BINARY_DIR}/external-profile")
  target_link_libraries(profile_navigation_tests PRIVATE gige_mel_profile_navigation gige_mel_selection
    gige_mel_provider gige_mel_build_options Threads::Threads)
  add_dependencies(profile_navigation_tests gige_mel_external_test_profile)
  foreach(scenario bridge_capability_discovery bridge_preparation_and_mapping bridge_signed_zero_representation
      bridge_uncertainty_and_control_loss
      bridge_concurrency_and_teardown mel_profile_a_receipt_only mel_profile_b_dispatch mel_profile_b_uncertainty
      mel_profile_b_lifecycle dynamic_module_navigation)
    add_test(NAME profile_navigation_${scenario} COMMAND profile_navigation_tests ${scenario})
    set_tests_properties(profile_navigation_${scenario} PROPERTIES TIMEOUT 60)
  endforeach()
  add_test(NAME profile_identity_closure COMMAND ${CMAKE_COMMAND} -DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/identity-closure-check -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/profile_identity_closure.cmake)
  set_tests_properties(profile_identity_closure PROPERTIES TIMEOUT 30)
  add_executable(profile_image_fov_tests tests/profile_image_fov_tests.cpp tests/support/contract_fixture_camera.cpp)
  target_compile_definitions(profile_image_fov_tests PRIVATE
    GIGE_MEL_TEST_PROFILE_DIR="${CMAKE_CURRENT_BINARY_DIR}/external-profile"
    GIGE_MEL_COGNEX_MODULE="${cognex_module}")
  target_link_libraries(profile_image_fov_tests PRIVATE gige_mel_selection gige_mel_provider
    gige_mel_build_options Threads::Threads)
  add_dependencies(profile_image_fov_tests gige_mel_external_test_profile gige_mel_cognex_profile)
  add_test(NAME profile_image_timing_authority COMMAND profile_image_fov_tests timing_authority)
  set_tests_properties(profile_image_timing_authority PROPERTIES TIMEOUT 30)
  foreach(scenario module_and_bridge image_delivery product_readback enable_failures)
    add_test(NAME profile_image_fov_${scenario} COMMAND profile_image_fov_tests ${scenario})
    set_tests_properties(profile_image_fov_${scenario} PROPERTIES TIMEOUT 30)
  endforeach()
  add_test(NAME dynamic_profile_module_contract COMMAND device_feature_tests --dynamic-module-only)
  add_test(NAME cognex_profile_contract COMMAND device_feature_tests --cognex-only)
  set_tests_properties(cognex_profile_contract PROPERTIES TIMEOUT 30)
  set_tests_properties(dynamic_profile_module_contract PROPERTIES TIMEOUT 30)
  add_executable(selection_tests tests/selection_tests.cpp)
  target_link_libraries(selection_tests PRIVATE gige_mel_selection gige_mel_provider gige_mel_build_options)
  add_test(NAME selection_contract COMMAND selection_tests)
  add_executable(builtin_selection_tests tests/builtin_selection_tests.cpp)
  target_compile_definitions(builtin_selection_tests PRIVATE
    GIGE_MEL_TEST_PROFILE_MODULE="${profile_test_module}"
    GIGE_MEL_TEST_PROFILE_DIR="${CMAKE_CURRENT_BINARY_DIR}/external-profile"
    GIGE_MEL_EXPECT_ARAVIS=$<BOOL:${GIGE_MEL_BUILD_ARAVIS}>
    GIGE_MEL_EXPECT_PLEORA=$<BOOL:${GIGE_MEL_BUILD_PLEORA}>)
  target_link_libraries(builtin_selection_tests PRIVATE gige_mel_selection_builtins gige_mel_deployment gige_mel_build_options)
  add_dependencies(builtin_selection_tests gige_mel_external_test_profile)
  add_test(NAME builtin_selection_contract COMMAND builtin_selection_tests)
  set_tests_properties(selection_contract builtin_selection_contract PROPERTIES TIMEOUT 30)
  if(GIGE_MEL_BUILD_EXAMPLES)
    add_test(NAME selection_example_list COMMAND gige_mel_select --list)
    add_test(NAME selection_example_bind COMMAND gige_mel_select synthetic synthetic-0 mono_free_running_v1)
    add_test(NAME selection_example_inspect COMMAND gige_mel_select synthetic synthetic-0 mono_free_running_v1 --inspect)
    add_test(NAME selection_example_module_list COMMAND gige_mel_select --profile-module ${profile_test_module} --list)
    add_test(NAME selection_example_module_no_fallback COMMAND gige_mel_select --profile-module ${profile_test_module} synthetic synthetic-0 test_rate_limited_v1)
    set_tests_properties(selection_example_module_no_fallback PROPERTIES WILL_FAIL TRUE)
  endif()
  if(GIGE_MEL_BUILD_ARAVIS)
    target_link_libraries(aravis_adapter_tests PRIVATE gige_mel_selection)
    target_link_libraries(aravis_stream_contract_tests PRIVATE gige_mel_selection)
    foreach(target aravis_adapter_tests aravis_stream_contract_tests)
      target_compile_definitions(${target} PRIVATE GIGE_MEL_TEST_PROFILE_MODULE="${profile_test_module}")
      add_dependencies(${target} gige_mel_external_test_profile)
    endforeach()
  endif()
  if(GIGE_MEL_BUILD_PLEORA)
    target_link_libraries(pleora_contract_tests PRIVATE gige_mel_selection)
    target_compile_definitions(pleora_contract_tests PRIVATE GIGE_MEL_TEST_PROFILE_MODULE="${profile_test_module}")
    add_dependencies(pleora_contract_tests gige_mel_external_test_profile)
  endif()
endif()
# Internal GenTL backend (GIGE-MEL-GENTL-002): never in the default catalog,
# the installed package or a public MEL factory.
if(GIGE_MEL_BUILD_GENTL_BACKEND)
  include(cmake/GigeMelGenTLBackend.cmake)
  if(BUILD_TESTING)
    target_compile_definitions(gentl_backend_tests PRIVATE GIGE_MEL_COGNEX_MODULE="${cognex_module}")
    add_dependencies(gentl_backend_tests gige_mel_cognex_profile)
  endif()
endif()
if(GIGE_MEL_BUILD_PLEORA)
  foreach(target gige_mel_select builtin_selection_tests gige_mel_provider_native)
    if(TARGET ${target})
      target_link_options(${target} PRIVATE "LINKER:-rpath-link,${pleora_root}/lib"
        "LINKER:-rpath-link,${pleora_root}/lib/genicam/bin/Linux64_x64")
    endif()
  endforeach()
  if(BUILD_TESTING)
    set_tests_properties(builtin_selection_contract PROPERTIES ENVIRONMENT
      "LD_LIBRARY_PATH=${pleora_runtime};GENICAM_ROOT_V3_4=${pleora_root}/lib/genicam;GENICAM_CACHE_V3_4=${CMAKE_CURRENT_BINARY_DIR}/genicam-cache")
    if(GIGE_MEL_BUILD_EXAMPLES)
      set_tests_properties(selection_example_list selection_example_bind selection_example_inspect selection_example_module_list selection_example_module_no_fallback PROPERTIES ENVIRONMENT
        "LD_LIBRARY_PATH=${pleora_runtime};GENICAM_ROOT_V3_4=${pleora_root}/lib/genicam;GENICAM_CACHE_V3_4=${CMAKE_CURRENT_BINARY_DIR}/genicam-cache")
    endif()
  endif()
endif()

configure_package_config_file(cmake/GigeMelProviderConfig.cmake.in
  ${CMAKE_CURRENT_BINARY_DIR}/GigeMelProviderConfig.cmake
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/GigeMelProvider)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/GigeMelProviderConfigVersion.cmake
  VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion)
install(TARGETS gige_mel_provider gige_mel_backend gige_mel_headers EXPORT GigeMelProviderTargets
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/ third_party/ir-mel/include/ third_party/common-mel/include/ third_party/ams-math/include/
  DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT GigeMelProviderTargets NAMESPACE gige_mel:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/GigeMelProvider)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/GigeMelProviderConfig.cmake
  ${CMAKE_CURRENT_BINARY_DIR}/GigeMelProviderConfigVersion.cmake
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/GigeMelProvider)
if(GIGE_MEL_INSTALL_NATIVE_FACTORY)
  set(native_package_dir ${CMAKE_INSTALL_LIBDIR}/cmake/GigeMelProviderNative)
  configure_package_config_file(cmake/GigeMelProviderNativeConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/GigeMelProviderNativeConfig.cmake INSTALL_DESTINATION ${native_package_dir})
  write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/GigeMelProviderNativeConfigVersion.cmake
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMinorVersion)
  install(TARGETS gige_mel_provider_native EXPORT GigeMelProviderNativeTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT NativeFactory EXCLUDE_FROM_ALL)
  install(EXPORT GigeMelProviderNativeTargets NAMESPACE gige_mel:: DESTINATION ${native_package_dir}
    COMPONENT NativeFactory EXCLUDE_FROM_ALL)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/GigeMelProviderNativeConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/GigeMelProviderNativeConfigVersion.cmake
    DESTINATION ${native_package_dir} COMPONENT NativeFactory EXCLUDE_FROM_ALL)
endif()
if(GIGE_MEL_INSTALL_COGNEX_PROFILE)
  install(FILES "${cognex_module}" DESTINATION ${CMAKE_INSTALL_LIBDIR}/gige-mel/profiles
    COMPONENT CognexProfile EXCLUDE_FROM_ALL)
endif()
foreach(component ir-mel common-mel ams-math)
  install(FILES third_party/${component}/LICENSE third_party/${component}/INTENT.md
    DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/ams-gra-gige-mel-provider/third_party/${component})
endforeach()
install(FILES third_party/manifest.json third_party/README.md DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/ams-gra-gige-mel-provider/third_party)
install(FILES third_party/nlohmann-json/LICENSE.MIT DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/ams-gra-gige-mel-provider/third_party/nlohmann-json)
install(FILES third_party/json-manifest.json DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/ams-gra-gige-mel-provider/third_party)
install(FILES LICENSE NOTICE README.md DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/ams-gra-gige-mel-provider)
install(DIRECTORY docs/ DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/ams-gra-gige-mel-provider/docs)
