cmake_minimum_required(VERSION 3.16)
project(pomodoro VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(POMODORO_SIMDUTF_DIR "" CACHE PATH "Directory containing simdutf.h/simdutf.cpp")
set(POMODORO_FAST_FLOAT_DIR "" CACHE PATH "Directory containing fast_float/fast_float.h")
# For the comparison in the benchmark only: a directory containing toml++/toml.hpp.
set(POMODORO_TOMLPLUSPLUS_DIR "" CACHE PATH "Directory containing toml++/toml.hpp")
option(POMODORO_SANITIZE "Build tests with ASan and UBSan" OFF)
option(POMODORO_WERROR "Treat compiler warnings as errors" OFF)

add_library(pomodoro INTERFACE)
target_include_directories(pomodoro INTERFACE include)

if(POMODORO_SIMDUTF_DIR)
  add_library(pomodoro_simdutf STATIC ${POMODORO_SIMDUTF_DIR}/simdutf.cpp)
  target_include_directories(pomodoro_simdutf PUBLIC ${POMODORO_SIMDUTF_DIR})
  target_link_libraries(pomodoro INTERFACE pomodoro_simdutf)
  target_compile_definitions(pomodoro INTERFACE POMODORO_USE_SIMDUTF)
endif()
if(POMODORO_FAST_FLOAT_DIR)
  target_include_directories(pomodoro INTERFACE ${POMODORO_FAST_FLOAT_DIR})
  target_compile_definitions(pomodoro INTERFACE POMODORO_USE_FAST_FLOAT)
endif()

# Node.js builds without exceptions or RTTI; so do we.
if(MSVC)
  string(REGEX REPLACE "/EHsc|/GR" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
  set(POMODORO_FLAGS /W4 /GR- /EHs-c- /permissive- /utf-8
      /D_HAS_EXCEPTIONS=0 /D_CRT_SECURE_NO_WARNINGS)
  if(POMODORO_WERROR)
    list(APPEND POMODORO_FLAGS /WX)
  endif()
else()
  set(POMODORO_FLAGS -Wall -Wextra -Wpedantic -fno-exceptions -fno-rtti)
  if(POMODORO_WERROR)
    list(APPEND POMODORO_FLAGS -Werror)
  endif()
endif()
if(POMODORO_SANITIZE)
  list(APPEND POMODORO_FLAGS -fsanitize=address,undefined -fno-sanitize-recover=all)
  set(POMODORO_LINK -fsanitize=address,undefined)
endif()

function(pomodoro_executable name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE pomodoro ${POMODORO_LINK})
  target_compile_options(${name} PRIVATE ${POMODORO_FLAGS})
endfunction()

pomodoro_executable(pomodoro_unit test/unit.cc)
pomodoro_executable(pomodoro_emit test/emit.cc)
pomodoro_executable(pomodoro_json tools/json.cc)
pomodoro_executable(pomodoro_format tools/format.cc)
pomodoro_executable(pomodoro_bench bench/bench.cc)
if(POMODORO_TOMLPLUSPLUS_DIR)
  # toml++ needs exceptions off explicitly when they are disabled.
  target_include_directories(pomodoro_bench PRIVATE ${POMODORO_TOMLPLUSPLUS_DIR})
  target_compile_definitions(pomodoro_bench PRIVATE POMODORO_BENCH_TOMLPLUSPLUS
                             TOML_EXCEPTIONS=0)
endif()

# The fuzzer harnesses build with -fsanitize=fuzzer (clang only).
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  foreach(target pomodoro_fuzz pomodoro_fuzz_emit)
    string(REPLACE "pomodoro_" "" source ${target})
    add_executable(${target} test/${source}.cc)
    target_link_libraries(${target} PRIVATE pomodoro)
    target_compile_options(${target} PRIVATE
      -fsanitize=fuzzer,address,undefined -fno-exceptions -fno-rtti)
    target_link_options(${target} PRIVATE -fsanitize=fuzzer,address,undefined)
    set_target_properties(${target} PROPERTIES EXCLUDE_FROM_ALL ON)
  endforeach()
endif()

enable_testing()
add_test(NAME unit COMMAND pomodoro_unit)
add_test(NAME emit COMMAND pomodoro_emit ${CMAKE_SOURCE_DIR}/test/toml-test)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME suite COMMAND ${Python3_EXECUTABLE} -I
           ${CMAKE_SOURCE_DIR}/test/check_suite.py $<TARGET_FILE:pomodoro_json>
           ${CMAKE_SOURCE_DIR}/test/toml-test)
endif()
