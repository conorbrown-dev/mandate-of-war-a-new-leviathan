# mow_sim: the deterministic, engine-independent simulation core.
#
# This is a complete CMake project on its own:
#     cmake -S sim -B build-sim && cmake --build build-sim && ctest --test-dir build-sim
# That configure fetches nothing and has no Godot, godot-cpp, glm or network in
# reach, so a Godot include cannot resolve. The root CMakeLists.txt adds this
# directory BEFORE it fetches godot-cpp or sets any global include directory.
# mow_sim links nothing: the standard library only.
cmake_minimum_required(VERSION 3.20)
project(mow_sim VERSION 0.1.0 LANGUAGES CXX)

if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
endif()

# Warnings are errors and floating-point shortcuts are off, as a safety net even
# though the rules use no floating point (see CLAUDE.md, "Determinism rules").
function(mow_sim_apply_strict_flags target)
    set_target_properties(${target} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /permissive- /fp:strict /utf-8)
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror
            -fno-fast-math -ffp-contract=off)
    endif()
endfunction()

add_library(mow_sim STATIC
    src/fixed.cpp
    src/sha256.cpp
    src/trig.cpp
    src/trig_tables.cpp)
add_library(mow::sim ALIAS mow_sim)
target_include_directories(mow_sim PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
mow_sim_apply_strict_flags(mow_sim)
# Linked into a shared library on non-Windows platforms.
set_target_properties(mow_sim PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_executable(mow_sim_tests
    tests/main.cpp
    tests/test_core.cpp
    tests/test_fixed.cpp
    tests/test_trig.cpp)
target_link_libraries(mow_sim_tests PRIVATE mow_sim)
mow_sim_apply_strict_flags(mow_sim_tests)
if(MSVC)
    # Tests assert on compile-time constants (kTicksPerSecond == 20); that is the point.
    target_compile_options(mow_sim_tests PRIVATE /wd4127)
endif()
add_test(NAME mow_sim_tests COMMAND mow_sim_tests)
set_tests_properties(mow_sim_tests PROPERTIES PASS_REGULAR_EXPRESSION "Results: [1-9][0-9]* passed, 0 failed")

# --- Build-level enforcement ---------------------------------------------------
# A positive control and a negative test. The control compiles with exactly the
# flags and include paths of mow_sim and must succeed; the negative test is the
# same compile plus `#include <godot_cpp/godot.hpp>` and must FAIL. If someone
# ever puts Godot on mow_sim's include path, the negative test starts passing
# the compile and this CTest goes red.
add_library(mow_sim_negative_control OBJECT EXCLUDE_FROM_ALL tests/negative/control.cpp)
target_link_libraries(mow_sim_negative_control PRIVATE mow_sim)
mow_sim_apply_strict_flags(mow_sim_negative_control)

add_library(mow_sim_negative_godot OBJECT EXCLUDE_FROM_ALL tests/negative/includes_godot.cpp)
target_link_libraries(mow_sim_negative_godot PRIVATE mow_sim)
mow_sim_apply_strict_flags(mow_sim_negative_godot)

add_test(NAME sim_negative_control
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --config $<CONFIG> --target mow_sim_negative_control)
add_test(NAME sim_cannot_include_godot
    COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --config $<CONFIG> --target mow_sim_negative_godot)
set_tests_properties(sim_cannot_include_godot PROPERTIES WILL_FAIL TRUE)

# --- Banned-token check --------------------------------------------------------
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME sim_purity
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/check_sim_purity.py --root ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME sim_purity_self_test
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/check_sim_purity.py --self-test)
    add_test(NAME sim_trig_tables_current
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/gen_trig_tables.py --check)
else()
    message(WARNING "Python 3 not found: the sim_purity checks were not registered. They are required in CI.")
endif()
