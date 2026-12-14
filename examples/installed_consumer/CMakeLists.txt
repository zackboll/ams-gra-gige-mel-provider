cmake_minimum_required(VERSION 3.24)
project(gige_mel_consumer LANGUAGES CXX)

find_package(GigeMelProvider 0.1 CONFIG REQUIRED)
option(GIGE_MEL_DYNAMIC_ONLY "Build only the MEL dynamic-loading consumer" OFF)
option(GIGE_MEL_REQUIRE_NATIVE_PACKAGE "Also verify the optional native package is available" OFF)
if(GIGE_MEL_REQUIRE_NATIVE_PACKAGE)
  find_package(GigeMelProviderNative 0.1 CONFIG REQUIRED)
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/native-location.txt"
    CONTENT "$<TARGET_FILE:gige_mel::provider_native>\n")
endif()

add_executable(capture_dynamic main.cpp)
target_compile_definitions(capture_dynamic PRIVATE GIGE_MEL_DYNAMIC_CONSUMER)
target_link_libraries(capture_dynamic PRIVATE gige_mel::mel_headers Threads::Threads ${CMAKE_DL_LIBS})
if(GIGE_MEL_DYNAMIC_ONLY)
  return()
endif()

add_executable(capture_one main.cpp)
target_compile_features(capture_one PRIVATE cxx_std_20)
target_link_libraries(capture_one PRIVATE gige_mel::provider Threads::Threads)

add_executable(capture_multi multi_image.cpp)
target_compile_features(capture_multi PRIVATE cxx_std_20)
target_link_libraries(capture_multi PRIVATE gige_mel::provider gige_mel::backend Threads::Threads)

add_executable(capture_mixed mixed_image.cpp)
target_compile_features(capture_mixed PRIVATE cxx_std_20)
target_link_libraries(capture_mixed PRIVATE gige_mel::provider gige_mel::backend Threads::Threads)