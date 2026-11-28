cmake_minimum_required(VERSION 3.20)
project(stratum LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "Stratum requires Linux")
endif()

add_executable(stratum src/main.cpp src/provision.cpp)
target_compile_features(stratum PRIVATE cxx_std_20)
set_target_properties(stratum PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(stratum PRIVATE -Wall -Wextra -Wpedantic -Werror)

include(CTest)
if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME cli COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli.py" "$<TARGET_FILE:stratum>")
endif()
