cmake_minimum_required(VERSION 3.24)
# GIGE-MEL-DEPLOY-003 standalone native admission consumer, buildable against an
# installed (and relocated) provider prefix. Uses only the installed MEL headers
# and the SDK-free wire/deployment fixtures from GIGE_MEL_SOURCE_ROOT; it links
# neither the provider nor a camera SDK. Test-only; never installed.
project(gige_mel_native_agreement_consumer LANGUAGES CXX)
find_package(GigeMelProvider 0.1 CONFIG REQUIRED)
set(GIGE_MEL_SOURCE_ROOT "" CACHE PATH "Provider checkout supplying the SDK-free test fixtures")
if(NOT EXISTS "${GIGE_MEL_SOURCE_ROOT}/tests/support/aravis_multistream_wire.cpp")
  message(FATAL_ERROR "Set GIGE_MEL_SOURCE_ROOT to the matching provider checkout")
endif()
add_executable(native_agreement_consumer main.cpp "${GIGE_MEL_SOURCE_ROOT}/tests/support/aravis_multistream_wire.cpp")
target_compile_features(native_agreement_consumer PRIVATE cxx_std_20)
target_include_directories(native_agreement_consumer PRIVATE "${GIGE_MEL_SOURCE_ROOT}/tests/support")
target_link_libraries(native_agreement_consumer PRIVATE gige_mel::mel_headers Threads::Threads ${CMAKE_DL_LIBS})
