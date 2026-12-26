cmake_minimum_required(VERSION 3.24)
project(installed_static_defects LANGUAGES CXX)
find_package(GigeMelProvider CONFIG REQUIRED)
find_package(GigeMelProfileSDK CONFIG REQUIRED)

add_library(static_defect_profile STATIC profile.cpp)
target_link_libraries(static_defect_profile PRIVATE gige_mel::profile_sdk)
target_compile_features(static_defect_profile PRIVATE cxx_std_20)
target_compile_options(static_defect_profile PRIVATE -Wall -Wextra -Wpedantic -Werror)

add_executable(installed_static_defects main.cpp)
target_link_libraries(installed_static_defects PRIVATE gige_mel::provider static_defect_profile)
target_compile_options(installed_static_defects PRIVATE -Wall -Wextra -Wpedantic -Werror)