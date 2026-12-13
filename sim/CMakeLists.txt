# mow_sim: the deterministic, engine-independent simulation core.
#
# This is a complete CMake project on its own:
#     cmake -S sim -B build-sim && cmake --build build-sim && ctest --test-dir build-sim
# That configure fetches nothing and has no Godot, godot-cpp, glm or network in
# reach, so a Godot include cannot resolve. The root CMakeLists.txt adds this
# directory BEFORE it fetches godot-cpp or sets any global include directory.
# mow_sim links nothing: the standard library only. mow_sim_legacy (below) links mow_sim.
cmake_minimum_required(VERSION 3.20)
project(mow_sim VERSION 0.1.0 LANGUAGES CXX)

if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
    # -DMOW_SANITIZE=ON: sanitizers on everything here (the root project does this itself).
    option(MOW_SANITIZE "Build with sanitizers: address and undefined behaviour (MSVC: address only)" OFF)
    if(MOW_SANITIZE)
        include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/mow_sanitizers.cmake)
        mow_enable_sanitizers()
    endif()
endif()

# Warnings are errors and floating-point shortcuts are off, as a safety net even
# though the rules use no floating point (see CLAUDE.md, "Determinism rules").
# Both simulation libraries get these, so they hold for every file under src/.
# GCC and Clang also refuse an equality between floating-point numbers
# (-Wfloat-equal), a float widened to double unasked (-Wdouble-promotion) and an
# unmarked sign change (-Wsign-conversion: Clang's -Wconversion includes it, GCC's
# does not for C++). MSVC's /W4 has none of these three, so only a GCC or Clang
# build checks them.
function(mow_sim_apply_strict_flags target)
    set_target_properties(${target} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /permissive- /fp:strict /utf-8)
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wfloat-equal
            -Wdouble-promotion -Werror
            -fno-fast-math -ffp-contract=off)
    endif()
endfunction()

add_library(mow_sim STATIC
    src/amount.cpp
    src/fixed.cpp
    src/sha256.cpp
    src/trig.cpp
    src/trig_tables.cpp)
add_library(mow::sim ALIAS mow_sim)
target_include_directories(mow_sim PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
mow_sim_apply_strict_flags(mow_sim)
# Linked into a shared library on non-Windows platforms.
set_target_properties(mow_sim PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- Legacy simulation (shrinking) ---------------------------------------------
# The rules code that moved here in S11. Stage D converted its rules to Fixed,
# Amount and whole ticks, and S25a moved the reading of data files to the content
# layer. The single precision kept on purpose is listed in purity_allowlist.txt with a count, a
# reason and what removes each; tools/check_sim_purity.py scans it, and the list
# may only shrink.
# It is part of this project, so the standalone configure builds it with no
# Godot, godot-cpp, glm or network in reach.
set(MOW_SIM_LEGACY_SOURCES
    src/ecs/entity.cpp
    src/spatial/spatial_grid.cpp
    src/pathfinding/pathfinding.cpp
    src/util/host_io.cpp
    src/simulation/simulation.cpp
    src/simulation/simulation_ai_player.cpp
    src/simulation/schedule.cpp
    src/simulation/order_state.cpp
    src/simulation/simulation_state.cpp
    src/simulation/component_state.cpp
    src/simulation/save_game.cpp
    src/simulation/replay_file.cpp
    src/simulation/world_builder.cpp
    src/simulation/world_layout.cpp
    src/simulation/manager_state.cpp
    src/simulation/terrain.cpp
    src/simulation/road_network.cpp
    src/simulation/power_grid.cpp
    src/simulation/ports.cpp
    src/simulation/off_road.cpp
    src/simulation/command_manager.cpp
    src/simulation/control_point_battle.cpp
    src/simulation/reinforcement_delivery.cpp
    src/logistics/facility_lookup.cpp
    src/logistics/safe_return.cpp
    src/logistics/flight_deck_orders.cpp
    src/logistics/intelligence_records.cpp
    src/combat/shell_system.cpp
    src/combat/fire_pass.cpp
    src/combat/combat_state.cpp
    src/production/queue_orders.cpp
    src/economy/resource_sites.cpp
    src/economy/stores.cpp
    src/production/production_state.cpp
    src/production/requisition_system.cpp
    src/network/serializer.cpp
    src/ecs/components/factions.cpp
    src/territory/installations.cpp
    src/territory/zones.cpp
    src/data/definition_source.cpp
    src/data/balance_rules.cpp
    src/ai/ai_manager.cpp
    src/ai/ai_state.cpp
    src/ai/ai_doctrine.cpp
    src/simulation/match_record.cpp
    src/fog_of_war/sight.cpp
    src/simulation/presentation_events.cpp
    src/movement/movement_orders.cpp
    src/logistics/flight_deck.cpp
    src/logistics/flight_orders.cpp
    src/logistics/logistics_system.cpp
    src/production/construction_sites.cpp
    src/production/build_grid.cpp
    src/environment/road_system.cpp
    src/units/unit_roster.cpp
    src/units/unit_groups.cpp
    src/units/unit_removal.cpp
    src/movement/contact_grid_system.cpp
    src/movement/movement_system.cpp
    src/movement/separation_system.cpp
    src/combat/combat_system.cpp
    src/combat/casualty_system.cpp
    src/territory/control_point_system.cpp
    src/territory/forward_base_system.cpp
    src/transport/reinforcement_system.cpp
    src/environment/power_orders.cpp
    src/environment/power_work_system.cpp
    src/environment/power_grid_system.cpp
    src/environment/port_control_system.cpp
    src/environment/port_repair_system.cpp
    src/environment/port_facility_system.cpp
    src/transport/transport_rules.cpp
    src/transport/carrier_launch.cpp
    src/transport/delivery_orders.cpp
    src/transport/delivery_system.cpp
    src/economy/site_status.cpp
    src/economy/site_orders.cpp
    src/economy/fuel_orders.cpp
    src/economy/site_capture_system.cpp
    src/economy/fuel_depot_capture_system.cpp
    src/economy/fuel_shipment_system.cpp
    src/economy/unit_slot_system.cpp
    src/economy/harvest_system.cpp
    src/production/construction_system.cpp
    src/production/engineer_orders.cpp
    src/production/engineer_build_system.cpp
    src/logistics/recon_flight_system.cpp
    src/logistics/air_discipline_system.cpp
    src/logistics/ferry_flight_system.cpp
    src/logistics/return_leg_system.cpp
    src/logistics/grounded_aircraft_system.cpp
    src/logistics/aircraft_crash_system.cpp
    src/fog_of_war/vision_refresh_system.cpp
    src/fog_of_war/player_intelligence_system.cpp
    src/match/match_digest.cpp
    src/match/match_record_system.cpp
    src/match/match_result_system.cpp
    src/simulation/playback_system.cpp
    src/simulation/command_application.cpp
    src/simulation/command_validation.cpp
    src/logistics/return_order.cpp
    src/logistics/vtol_return.cpp
    src/movement/unit_orders.cpp
    src/production/production_system.cpp
    src/production/requisition_order.cpp
    src/territory/forward_base_order.cpp
    src/simulation/command_issue.cpp
    src/simulation/simulation_queries.cpp
    src/simulation/simulation_setup.cpp
    src/simulation/simulation_facade.cpp
    src/simulation/world_access.cpp
)

add_library(mow_sim_legacy STATIC ${MOW_SIM_LEGACY_SOURCES})
add_library(mow::sim_legacy ALIAS mow_sim_legacy)
target_include_directories(mow_sim_legacy PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mow_sim_legacy PUBLIC mow_sim)
mow_sim_apply_strict_flags(mow_sim_legacy)
set_target_properties(mow_sim_legacy PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_definitions(mow_sim_legacy PRIVATE NOMINMAX _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
    target_compile_options(mow_sim_legacy PRIVATE /bigobj)
endif()

add_executable(mow_sim_tests
    tests/main.cpp
    tests/test_amount.cpp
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

# The rules with no definition source, as a host without files starts: making a Simulation reads
# no data, and what needs a figure is refused. Its own program, because the figures, once read,
# are kept for the life of a process.
add_executable(mow_sim_no_data_tests tests/test_no_data.cpp)
target_link_libraries(mow_sim_no_data_tests PRIVATE mow_sim_legacy mow_sim)
set_target_properties(mow_sim_no_data_tests PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
if(MSVC)
    target_compile_definitions(mow_sim_no_data_tests PRIVATE NOMINMAX _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
    target_compile_options(mow_sim_no_data_tests PRIVATE /utf-8 /bigobj)
endif()
add_test(NAME mow_sim_no_data_tests COMMAND mow_sim_no_data_tests)
set_tests_properties(mow_sim_no_data_tests PROPERTIES PASS_REGULAR_EXPRESSION "Results: no-data host checks passed")

# --- Build-level enforcement ---------------------------------------------------
# A positive control and a negative test. The control compiles with exactly the
# flags and include paths of mow_sim and must succeed; the negative test is the
# same compile plus `#include <godot_cpp/godot.hpp>` and must FAIL. If someone
# ever puts Godot on mow_sim's include path, the negative test starts passing
# the compile and this CTest goes red.
add_library(mow_sim_negative_control OBJECT EXCLUDE_FROM_ALL tests/negative/control.cpp)
target_link_libraries(mow_sim_negative_control PRIVATE mow_sim mow_sim_legacy)
mow_sim_apply_strict_flags(mow_sim_negative_control)

add_library(mow_sim_negative_godot OBJECT EXCLUDE_FROM_ALL tests/negative/includes_godot.cpp)
target_link_libraries(mow_sim_negative_godot PRIVATE mow_sim mow_sim_legacy)
mow_sim_apply_strict_flags(mow_sim_negative_godot)

# log_message must refuse the number types. Each of these passes only when the compile fails with
# log_message's own message, so a file that fails for some other reason (or compiles) is red.
foreach(refused fixed amount)
    add_library(mow_sim_negative_logs_${refused} OBJECT EXCLUDE_FROM_ALL tests/negative/logs_${refused}.cpp)
    target_link_libraries(mow_sim_negative_logs_${refused} PRIVATE mow_sim mow_sim_legacy)
    mow_sim_apply_strict_flags(mow_sim_negative_logs_${refused})
    add_test(NAME sim_cannot_log_${refused}
        COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --config $<CONFIG> --target mow_sim_negative_logs_${refused})
    set_tests_properties(sim_cannot_log_${refused} PROPERTIES
        PASS_REGULAR_EXPRESSION "log_message cannot print this argument")
endforeach()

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
