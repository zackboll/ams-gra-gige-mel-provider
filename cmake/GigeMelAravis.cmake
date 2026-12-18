# Included only when GIGE_MEL_BUILD_ARAVIS=ON. Never downloads anything: the
# qualified SDK is provisioned explicitly (scripts/provision_aravis.sh) and
# located through pkg-config (PKG_CONFIG_PATH).
set(GIGE_MEL_QUALIFIED_ARAVIS_VERSION 0.8.36)

find_package(PkgConfig QUIET)
if(NOT PKG_CONFIG_FOUND)
  message(FATAL_ERROR "GIGE_MEL_BUILD_ARAVIS=ON requires pkg-config to locate aravis-0.8 ${GIGE_MEL_QUALIFIED_ARAVIS_VERSION}. "
    "Install pkg-config, provision the SDK with scripts/provision_aravis.sh PREFIX and set PKG_CONFIG_PATH, "
    "or configure with -DGIGE_MEL_BUILD_ARAVIS=OFF.")
endif()
pkg_check_modules(GIGE_MEL_ARAVIS QUIET IMPORTED_TARGET aravis-0.8=${GIGE_MEL_QUALIFIED_ARAVIS_VERSION})
if(NOT GIGE_MEL_ARAVIS_FOUND)
  pkg_check_modules(GIGE_MEL_ARAVIS_ANY QUIET aravis-0.8)
  if(GIGE_MEL_ARAVIS_ANY_FOUND)
    set(_found "found aravis-0.8 ${GIGE_MEL_ARAVIS_ANY_VERSION}, which is not qualified")
  else()
    set(_found "aravis-0.8 (or one of its GLib/libxml2 dependencies) was not found by pkg-config")
  endif()
  message(FATAL_ERROR "GIGE_MEL_BUILD_ARAVIS=ON requires exactly Aravis ${GIGE_MEL_QUALIFIED_ARAVIS_VERSION}; ${_found}. "
    "Provision it explicitly with scripts/provision_aravis.sh PREFIX, then set "
    "PKG_CONFIG_PATH=PREFIX/lib/pkgconfig. See docs/aravis-integration.md.")
endif()
message(STATUS "Aravis ${GIGE_MEL_QUALIFIED_ARAVIS_VERSION} (internal camera-control and acquisition adapter): ${GIGE_MEL_ARAVIS_LINK_LIBRARIES}")

if(GIGE_MEL_INSTALL_NATIVE_FACTORY)
  # Production deployment requires shared, uninstrumented SDK libraries. Keep
  # the instrumented qualification prefix out of the deployment configuration,
  # even if the host itself is built without -fsanitize=thread.
  gige_mel_validate_deployment_sdk(${GIGE_MEL_ARAVIS_LINK_LIBRARIES})
endif()

# Internal adapter. Not installed or exported; consumers of the installed
# package never see Aravis, GLib or this target.
set(aravis_sources
  src/backends/aravis/aravis_backend.cpp
  src/backends/aravis/aravis_features.cpp
  src/backends/aravis/aravis_stream.cpp
  src/backends/aravis/aravis_capture.cpp
  src/backends/aravis/aravis_time_probe.cpp)
function(gige_mel_aravis_adapter target)
  add_library(${target} STATIC ${aravis_sources})
  target_include_directories(${target} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/backends/aravis)
  target_compile_definitions(${target} PRIVATE GIGE_MEL_ARAVIS_PROVIDER_VERSION="${PROJECT_VERSION}")
  target_link_libraries(${target} PUBLIC gige_mel_backend gige_mel_camera_profiles PkgConfig::GIGE_MEL_ARAVIS
    PRIVATE gige_mel_build_options)
endfunction()
gige_mel_aravis_adapter(gige_mel_aravis)
if(GIGE_MEL_BUILD_NATIVE_QUALIFICATION)
  gige_mel_aravis_adapter(gige_mel_aravis_qualification)
  set_target_properties(gige_mel_aravis_qualification PROPERTIES POSITION_INDEPENDENT_CODE ON)
  target_compile_definitions(gige_mel_aravis_qualification PRIVATE GIGE_MEL_NATIVE_QUALIFICATION_TIME)
  target_include_directories(gige_mel_aravis_qualification PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/support)
endif()

# Uninstalled diagnostic tool. GigE interface only; no Fake fallback.
add_executable(gige_mel_aravis_diagnostic tools/aravis_diagnostic.cpp)
target_link_libraries(gige_mel_aravis_diagnostic PRIVATE gige_mel_aravis gige_mel_build_options)

if(BUILD_TESTING)
  # GIGE-MEL-QA-003: OPT-IN unsuppressed software qualification. When ON, the
  # software Aravis test executables are built WITHOUT either Aravis TSan
  # suppression unit (tsan_uninstrumented_sdk.cpp, tsan_gige_loopback_sdk.cpp)
  # and E3 gives its child processes no suppression file. Only meaningful under
  # GIGE_MEL_SANITIZERS=thread with the instrumented GLib/Aravis prefix, through
  # the named targets of scripts/instrumented_tsan_lane.py. OFF by default; the
  # ordinary stock-library configuration (and the physical-camera target) keep
  # their suppressions.
  option(GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE
    "Build the software Aravis tests without TSan suppressions (instrumented TSan lane only)" OFF)
  if(GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE)
    if(NOT GIGE_MEL_SANITIZERS STREQUAL "thread")
      message(FATAL_ERROR "GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE=ON requires GIGE_MEL_SANITIZERS=thread")
    endif()
    # The prefix must be the provisioned instrumented one (scripts/
    # provision_tsan_dependencies.sh writes PROVENANCE.txt); the runner checks
    # the actual loaded fingerprints. GLib must come from the same prefix.
    if(NOT EXISTS "${GIGE_MEL_ARAVIS_PREFIX}/PROVENANCE.txt")
      message(FATAL_ERROR "GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE=ON requires the instrumented GLib/Aravis prefix "
        "(no PROVENANCE.txt in ${GIGE_MEL_ARAVIS_PREFIX}); set PKG_CONFIG_PATH=PREFIX/lib/pkgconfig")
    endif()
    foreach(_lib IN LISTS GIGE_MEL_ARAVIS_LINK_LIBRARIES)
      cmake_path(IS_PREFIX GIGE_MEL_ARAVIS_PREFIX "${_lib}" NORMALIZE _inside)
      if(NOT _inside)
        message(FATAL_ERROR "GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE=ON: ${_lib} is not from ${GIGE_MEL_ARAVIS_PREFIX}")
      endif()
    endforeach()
  endif()
  # Adds the named Aravis TSan suppression unit to TARGET, except in the
  # unsuppressed software qualification configuration.
  function(gige_mel_aravis_tsan_suppression target unit)
    if(NOT GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE)
      target_sources(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/support/${unit})
    endif()
  endfunction()

  # Private test support: selects Aravis's in-process Fake interface.
  add_library(gige_mel_aravis_test_support STATIC tests/support/aravis_fake_support.cpp)
  target_include_directories(gige_mel_aravis_test_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/tests/support)
  target_link_libraries(gige_mel_aravis_test_support PUBLIC gige_mel_aravis ${CMAKE_DL_LIBS} PRIVATE gige_mel_build_options)

  add_executable(aravis_adapter_tests tests/aravis_adapter_tests.cpp)
  target_link_libraries(aravis_adapter_tests PRIVATE gige_mel_aravis_test_support gige_mel_build_options Threads::Threads)
  add_test(NAME aravis_adapter COMMAND aravis_adapter_tests)
  add_executable(aravis_register_tests tests/aravis_register_tests.cpp)
  target_link_libraries(aravis_register_tests PRIVATE gige_mel_aravis_test_support gige_mel_build_options Threads::Threads)
  add_test(NAME aravis_register_contract COMMAND aravis_register_tests)
  set_tests_properties(aravis_register_contract PROPERTIES TIMEOUT 30)

  add_executable(aravis_embedding_probe tests/aravis_embedding_probe.cpp)
  gige_mel_aravis_tsan_suppression(aravis_embedding_probe tsan_uninstrumented_sdk.cpp)
  target_link_libraries(aravis_embedding_probe PRIVATE gige_mel_provider gige_mel_aravis_test_support
    gige_mel_build_options Threads::Threads)
  add_test(NAME aravis_mel_embedding COMMAND aravis_embedding_probe)

  # GIGE-MEL-009 acquisition contract: real SDK Fake streams, pool, cancel,
  # lifetime, restart, failure cleanup and the shared direct-capture routine.
  add_executable(aravis_stream_contract_tests tests/aravis_stream_contract.cpp)
  gige_mel_aravis_tsan_suppression(aravis_stream_contract_tests tsan_uninstrumented_sdk.cpp)
  target_link_libraries(aravis_stream_contract_tests PRIVATE gige_mel_aravis_test_support gige_mel_build_options
    Threads::Threads)
  add_test(NAME aravis_stream_contract COMMAND aravis_stream_contract_tests)

  add_executable(aravis_mono12_tests tests/aravis_mono12_tests.cpp tests/support/aravis_virtual_clock.cpp)
  gige_mel_aravis_tsan_suppression(aravis_mono12_tests tsan_uninstrumented_sdk.cpp)
  target_link_libraries(aravis_mono12_tests PRIVATE gige_mel_provider gige_mel_aravis_test_support
    gige_mel_build_options Threads::Threads)
  add_test(NAME aravis_mono12_simulated COMMAND aravis_mono12_tests)
  add_test(NAME aravis_mono16_simulated COMMAND aravis_mono12_tests mono16)
  set_tests_properties(aravis_mono12_simulated aravis_mono16_simulated PROPERTIES TIMEOUT 30)

  # GIGE-MEL-010: native timestamp observation, the shared time-probe routine
  # against the private Fake, and positive/negative MEL publication through a
  # TEST-ONLY virtual integration-start clock (tests/support only; never
  # linked into the adapter library, provider or diagnostic).
  add_executable(aravis_timestamp_contract_tests tests/aravis_timestamp_contract.cpp
    tests/support/aravis_virtual_clock.cpp)
  gige_mel_aravis_tsan_suppression(aravis_timestamp_contract_tests tsan_uninstrumented_sdk.cpp)
  target_include_directories(aravis_timestamp_contract_tests SYSTEM PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann-json/include)
  target_link_libraries(aravis_timestamp_contract_tests PRIVATE gige_mel_provider gige_mel_aravis_test_support
    gige_mel_build_options Threads::Threads)
  add_test(NAME aravis_timestamp_contract COMMAND aravis_timestamp_contract_tests)

  # GIGE-MEL-011: the UNCHANGED production GigE backend (aravis::make_backend)
  # against the pinned SDK's in-process network camera simulator
  # ArvGvFakeCamera on 127.0.0.1: real GigE discovery, GVCP control and GVSP
  # over loopback UDP. The simulator fixture is test-only (tests/support) and
  # so is the virtual clock. Needs IPv4 loopback with UDP 3956 free; never
  # skipped. Its TSan suppressions are separate (tsan_gige_loopback_sdk.cpp).
  add_executable(aravis_gige_loopback_contract_tests tests/aravis_gige_loopback_contract.cpp
    tests/support/aravis_gv_loopback.cpp tests/support/aravis_virtual_clock.cpp)
  gige_mel_aravis_tsan_suppression(aravis_gige_loopback_contract_tests tsan_gige_loopback_sdk.cpp)
  target_include_directories(aravis_gige_loopback_contract_tests SYSTEM PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann-json/include)
  target_link_libraries(aravis_gige_loopback_contract_tests PRIVATE gige_mel_provider gige_mel_aravis_test_support
    gige_mel_build_options Threads::Threads)
  add_dependencies(aravis_gige_loopback_contract_tests gige_mel_aravis_diagnostic)
  target_compile_definitions(aravis_gige_loopback_contract_tests PRIVATE
    GIGE_EVIDENCE_PYTHON="${Python3_EXECUTABLE}"
    GIGE_EVIDENCE_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/scripts/aravis_evidence.py"
    GIGE_EVIDENCE_DIAGNOSTIC="$<TARGET_FILE:gige_mel_aravis_diagnostic>")
  if(GIGE_MEL_SANITIZERS MATCHES "thread" AND NOT GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE)
    # Stock-library TSan: E3 hands the embedded list to its children as a file.
    target_compile_definitions(aravis_gige_loopback_contract_tests PRIVATE GIGE_EVIDENCE_TSAN=1)
  endif()
  if(GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE)
    # QA-003: no child suppression file. Under the qualification runner E3
    # retains a uniquely named record of every child launch.
    target_compile_definitions(aravis_gige_loopback_contract_tests PRIVATE GIGE_LOOPBACK_UNSUPPRESSED_SOFTWARE=1)
  endif()
  add_test(NAME aravis_gige_loopback_contract COMMAND aravis_gige_loopback_contract_tests)
  # Uses the fixed GVCP port 3956 on loopback: never run concurrently with
  # another process that binds it (ctest -j).
  set_tests_properties(aravis_gige_loopback_contract PROPERTIES TIMEOUT 600 RESOURCE_LOCK gige_gvcp_loopback_3956)

  # GIGE-MEL-QA-002: OPT-IN unsuppressed qualification build of the SAME
  # loopback sources without tsan_gige_loopback_sdk.cpp. It runs only the
  # fixed in-process selection (every scenario except E3, whose diagnostic
  # child processes are outside it) and accepts no arguments. Meaningful only
  # under GIGE_MEL_SANITIZERS=thread with the instrumented GLib/Aravis prefix
  # through scripts/instrumented_tsan_lane.py --target aravis-loopback-fixture.
  # Not registered with CTest: stock-library TSan is not its qualification.
  option(GIGE_MEL_ARAVIS_UNSUPPRESSED_LOOPBACK
    "Build the opt-in unsuppressed loopback fixture qualification executable (instrumented TSan lane only)" OFF)
  if(GIGE_MEL_ARAVIS_UNSUPPRESSED_LOOPBACK)
    if(NOT GIGE_MEL_SANITIZERS STREQUAL "thread")
      message(FATAL_ERROR "GIGE_MEL_ARAVIS_UNSUPPRESSED_LOOPBACK=ON requires GIGE_MEL_SANITIZERS=thread")
    endif()
    add_executable(aravis_gige_loopback_unsuppressed_tests tests/aravis_gige_loopback_contract.cpp
      tests/support/aravis_gv_loopback.cpp tests/support/aravis_virtual_clock.cpp)
    target_include_directories(aravis_gige_loopback_unsuppressed_tests SYSTEM PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann-json/include)
    target_link_libraries(aravis_gige_loopback_unsuppressed_tests PRIVATE gige_mel_provider
      gige_mel_aravis_test_support gige_mel_build_options Threads::Threads)
    target_compile_definitions(aravis_gige_loopback_unsuppressed_tests PRIVATE GIGE_LOOPBACK_UNSUPPRESSED_SELECTION=1
      GIGE_EVIDENCE_PYTHON="${Python3_EXECUTABLE}"
      GIGE_EVIDENCE_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/scripts/aravis_evidence.py"
      GIGE_EVIDENCE_DIAGNOSTIC="$<TARGET_FILE:gige_mel_aravis_diagnostic>")
  endif()

  add_executable(aravis_multistream_contract_tests tests/aravis_multistream_contract.cpp
    tests/support/aravis_multistream_wire.cpp tests/support/aravis_virtual_clock.cpp)
  gige_mel_aravis_tsan_suppression(aravis_multistream_contract_tests tsan_gige_loopback_sdk.cpp)
  target_link_libraries(aravis_multistream_contract_tests PRIVATE gige_mel_provider gige_mel_aravis_test_support
    gige_mel_build_options Threads::Threads)
  add_test(NAME aravis_multistream_contract COMMAND aravis_multistream_contract_tests)
  target_include_directories(aravis_multistream_contract_tests SYSTEM PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann-json/include)
  add_test(NAME aravis_selected_timing COMMAND ${Python3_EXECUTABLE} -B
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/aravis_selected_timing_compatibility.py
    $<TARGET_FILE:aravis_multistream_contract_tests>)
  set_tests_properties(aravis_selected_timing PROPERTIES TIMEOUT 45 RESOURCE_LOCK gige_gvcp_loopback_3956)
  add_test(NAME aravis_auxiliary_payload COMMAND aravis_multistream_contract_tests auxiliary)
  add_test(NAME aravis_product_image_fov COMMAND aravis_multistream_contract_tests optics)
  set_tests_properties(aravis_product_image_fov PROPERTIES TIMEOUT 45 RESOURCE_LOCK gige_gvcp_loopback_3956)
  # Includes the GIGE-MEL-MSTREAM-007 native timing path and its marker.
  set_tests_properties(aravis_auxiliary_payload PROPERTIES TIMEOUT 60 RESOURCE_LOCK gige_gvcp_loopback_3956)
  set_tests_properties(aravis_multistream_contract PROPERTIES TIMEOUT 90 RESOURCE_LOCK gige_gvcp_loopback_3956)

  # GIGE-MEL-018: OPT-IN physical-camera MEL test. Default OFF; hosted CI
  # never enables it. Needs a reachable camera that already satisfies the
  # profile; the test writes no camera feature.
  option(GIGE_MEL_ARAVIS_HARDWARE_TESTS "Build and register the opt-in physical GigE camera test (needs hardware)" OFF)
  if(GIGE_MEL_ARAVIS_HARDWARE_TESTS)
    set(GIGE_MEL_HARDWARE_DEVICE_ID "" CACHE STRING "Exact Aravis device ID of the physical camera")
    set(GIGE_MEL_HARDWARE_INTERFACE "" CACHE STRING "Optional GigE Vision discovery interface for the physical camera")
    if(GIGE_MEL_HARDWARE_DEVICE_ID STREQUAL "")
      message(FATAL_ERROR "GIGE_MEL_ARAVIS_HARDWARE_TESTS=ON requires -DGIGE_MEL_HARDWARE_DEVICE_ID=<exact device ID>")
    endif()
    add_executable(aravis_physical_camera_tests tests/aravis_physical_camera.cpp
      tests/support/aravis_virtual_clock.cpp tests/support/tsan_gige_loopback_sdk.cpp)
    target_link_libraries(aravis_physical_camera_tests PRIVATE gige_mel_provider gige_mel_aravis
      gige_mel_build_options Threads::Threads)
    target_include_directories(aravis_physical_camera_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests/support)
    add_test(NAME aravis_physical_camera COMMAND aravis_physical_camera_tests
      ${GIGE_MEL_HARDWARE_DEVICE_ID} ${GIGE_MEL_HARDWARE_INTERFACE})
    set_tests_properties(aravis_physical_camera PROPERTIES TIMEOUT 300 LABELS hardware
      RESOURCE_LOCK gige_physical_camera)
  endif()

  # --help must succeed without device I/O (no network discovery is started).
  add_test(NAME aravis_diagnostic_help COMMAND gige_mel_aravis_diagnostic --help)
  set_tests_properties(aravis_adapter aravis_mel_embedding aravis_stream_contract aravis_diagnostic_help
    PROPERTIES TIMEOUT 120)
  set_tests_properties(aravis_timestamp_contract PROPERTIES TIMEOUT 600)
endif()
