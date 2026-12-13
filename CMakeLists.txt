cmake_minimum_required(VERSION 3.20)
project(rts_simulation VERSION 0.1.0 LANGUAGES CXX)

# One C runtime for every target. godot-cpp (fetched below) links the runtime statically on
# Windows unless GODOTCPP_USE_STATIC_CPP is off, but it says so only partway through the first
# configure, after sim/ has been defined: a fresh build tree then compiled the simulation against
# the DLL runtime and everything that linked it failed. Say it here, before any target.
if(NOT DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
    if(NOT DEFINED GODOTCPP_USE_STATIC_CPP OR GODOTCPP_USE_STATIC_CPP)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    else()
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    endif()
endif()

# A sanitizer build (-DMOW_SANITIZE=ON, in a build folder of its own): see
# sim/cmake/mow_sanitizers.cmake. It must come before any target. It leaves out the Godot bridge.
option(MOW_SANITIZE "Build the simulation, content, network and their tests with sanitizers; no Godot bridge" OFF)
if(MOW_SANITIZE)
    include(${CMAKE_SOURCE_DIR}/sim/cmake/mow_sanitizers.cmake)
    mow_enable_sanitizers()
endif()

# mow_sim is its own CMake project (see sim/CMakeLists.txt). It is added first,
# before godot-cpp is fetched and before any directory-wide include path is set,
# so nothing Godot-related can ever be in its reach.
# Link-time optimization: Release and RelWithDebInfo builds of the simulation, its tests and
# benchmarks and the Godot bridge are optimised across files when they are linked. It measured 2
# to 5 percent faster on the benchmarks with every state hash identical (docs/PERFORMANCE.md). It
# is left off for godot-cpp, fetched below, and for sanitizer builds. -DMOW_LTO=OFF turns it off.
option(MOW_LTO "Link-time optimization in Release and RelWithDebInfo builds" ON)
if(MOW_LTO AND NOT MOW_SANITIZE)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT mow_lto_supported OUTPUT mow_lto_problem LANGUAGES CXX)
    if(mow_lto_supported)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO ON)
    else()
        message(STATUS "Link-time optimization is not available with this compiler: ${mow_lto_problem}")
    endif()
endif()

enable_testing()
add_subdirectory(sim)

if(NOT MOW_SANITIZE)
    include(FetchContent)

    # A clean checkout must not depend on an ignored, prebuilt vendor tree.  The
    # commit is intentionally exact so the generated GDExtension bindings remain
    # reproducible.  Godot 4.7.2 is the validated engine API for this project.
    set(GODOTCPP_API_VERSION "4.7" CACHE STRING "Godot API targeted by godot-cpp" FORCE)
    set(GODOTCPP_TARGET "template_debug" CACHE STRING "godot-cpp template target" FORCE)
    # The simulation reports bad content by throwing, so exceptions must stay on
    # when MSVC compiles the Windows bridge against the same standard library.
    if(MSVC)
        set(GODOTCPP_DISABLE_EXCEPTIONS OFF CACHE BOOL "Keep C++ exceptions enabled" FORCE)
    endif()
    FetchContent_Declare(
        godot-cpp
        GIT_REPOSITORY https://github.com/godotengine/godot-cpp.git
        GIT_TAG 9c8aeff0f58ad030f3d1030e8262de1322cd0ccd
        GIT_SHALLOW FALSE
    )
    # godot-cpp builds as its own project wants, without link-time optimization.
    set(mow_lto_release "${CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE}")
    set(mow_lto_relwithdebinfo "${CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO}")
    unset(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE)
    unset(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO)
    FetchContent_MakeAvailable(godot-cpp)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE "${mow_lto_release}")
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO "${mow_lto_relwithdebinfo}")
endif()

enable_testing()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    add_compile_definitions(NOMINMAX _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
    add_compile_options(/utf-8 /bigobj)
endif()

# === Source files ===

# The rules code lives in sim/ (target mow_sim_legacy): see sim/CMakeLists.txt.

# === Include directories ===

# There is deliberately no directory-wide include_directories(): every target
# names the include paths it needs, so a new layer cannot pick up src/ (or
# anything else) by accident. See docs/architecture/migration-plan.md, S3.

# === Simulation library ===

# rts_simulation is the name the rest of the build already links. The rules code
# itself is built by the sim/ project (mow_sim_legacy on top of mow_sim); this
# only adds the include path for the layers around it.
add_library(rts_simulation INTERFACE)
target_include_directories(rts_simulation INTERFACE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(rts_simulation INTERFACE mow_sim_legacy mow_sim)

# === Lockstep networking (mow_net) ===

# Moves commands and state hashes between peers, and nothing else (S26): the wire
# format, the Transport interface, the in-memory loopback and the lockstep session.
# No sockets and no src/ here. It depends on the simulation, never the reverse; the
# net_purity test below keeps floating point, clocks and sockets out of it.
add_library(mow_net STATIC
    net/src/wire.cpp
    net/src/lockstep.cpp
    net/src/loopback.cpp
    net/src/lobby.cpp
)
set_target_properties(mow_net PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(mow_net PUBLIC ${CMAKE_SOURCE_DIR}/net/include)
target_link_libraries(mow_net PUBLIC mow_sim_legacy mow_sim)
if(MSVC)
    target_compile_options(mow_net PRIVATE /W4 /WX)
else()
    target_compile_options(mow_net PRIVATE -Wall -Wextra)
endif()

# === Network library ===

# The sockets: the TCP stream and the adapter that makes it a mow_net Transport
# (tcp_link). The simulation does not know it exists.
add_library(rts_network STATIC
    src/network/tcp_transport.cpp
    src/network/tcp_link.cpp
)
set_target_properties(rts_network PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(rts_network PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(rts_network PUBLIC mow_net)
if(WIN32)
    target_link_libraries(rts_network PUBLIC ws2_32)
endif()

# === Content library ===

# Everything that touches the file system or the environment, and everything that
# reads data: the HostIo implementation the simulation calls through, the JSON
# reader and the definitions made from the data files (data/definition_source.hpp),
# the match/scenario loader (Skirmish), maps, mods, content ids and match history.
# It depends on the simulation, never the reverse. Migration steps S7 and S25a.
add_library(rts_content STATIC
    src/content/file_host_io.cpp
    src/content/environment.cpp
    src/content/skirmish.cpp
    src/content/scenario_loader.cpp
    src/content/save_file.cpp
    src/content/match_replay.cpp
    src/content/json/decimal.cpp
    src/content/json/json_parser.cpp
    src/content/definitions.cpp
    src/content/unit_data.cpp
    src/content/balance_data.cpp
    src/content/content_hash.cpp
    src/content/ai_doctrine_data.cpp
    src/content/ground_data.cpp
    src/content/heightfield_text.cpp
    src/content/match_record_reader.cpp
    src/content_id/content_id.cpp
    src/mod/mod_manifest.cpp
    src/map/heightfield_file.cpp
    src/map/map_loader.cpp
    src/stats/stats_manager.cpp
)
set_target_properties(rts_content PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(rts_content PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(rts_content PUBLIC rts_simulation)

# === Replay library ===

# The older replay container's file reading and writing. Nothing in the game uses it; matches
# are recorded in the simulation's own format (sim/src/simulation/replay_file.hpp).
add_library(rts_replay STATIC
    src/replay/replay_writer.cpp
    src/replay/replay_reader.cpp
)
set_target_properties(rts_replay PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(rts_replay PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(rts_replay PUBLIC rts_simulation)

# === Bridge core (Godot-free) ===

# The bridge's rules that need no engine: the frame clock that turns real time into ticks
# (S14). The GDExtension binds these to Godot types; tests and the runner use them directly.
# The identity two builds must share to play together over a network, made from the rule sources
# (sim/cmake/mow_build_identity.cmake) whenever one of them changes.
file(GLOB_RECURSE MOW_RULE_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/sim/include/* ${CMAKE_SOURCE_DIR}/sim/src/*
    ${CMAKE_SOURCE_DIR}/net/include/* ${CMAKE_SOURCE_DIR}/net/src/*)
set(MOW_GENERATED_DIR ${CMAKE_BINARY_DIR}/generated)
add_custom_command(
    OUTPUT ${MOW_GENERATED_DIR}/bridge/build_identity.stamp
    BYPRODUCTS ${MOW_GENERATED_DIR}/bridge/build_identity.hpp
    COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_SOURCE_DIR} -DOUT=${MOW_GENERATED_DIR}/bridge/build_identity.hpp
            -P ${CMAKE_SOURCE_DIR}/sim/cmake/mow_build_identity.cmake
    COMMAND ${CMAKE_COMMAND} -E touch ${MOW_GENERATED_DIR}/bridge/build_identity.stamp
    DEPENDS ${MOW_RULE_SOURCES} ${CMAKE_SOURCE_DIR}/sim/cmake/mow_build_identity.cmake
    COMMENT "Working out the build identity"
    VERBATIM)
add_custom_target(mow_build_identity DEPENDS ${MOW_GENERATED_DIR}/bridge/build_identity.stamp)

add_test(NAME build_identity
    COMMAND ${CMAKE_COMMAND} -DSCRIPT=${CMAKE_SOURCE_DIR}/sim/cmake/mow_build_identity.cmake
            -DWORK=${CMAKE_BINARY_DIR}/build_identity_test -P ${CMAKE_SOURCE_DIR}/tests/build_identity_test.cmake)

add_library(rts_bridge_core STATIC
    src/bridge/frame_clock.cpp
    src/bridge/snapshot.cpp
    src/bridge/session.cpp
    src/bridge/net_match.cpp
)
set_target_properties(rts_bridge_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(rts_bridge_core PUBLIC ${CMAKE_SOURCE_DIR}/src ${MOW_GENERATED_DIR})
add_dependencies(rts_bridge_core mow_build_identity)
target_link_libraries(rts_bridge_core PUBLIC rts_simulation rts_content rts_network mow_net)

if(NOT MOW_SANITIZE)

    # === GDExtension library ===

    add_library(rts_gdextension SHARED gdextension/gd_extension.cpp)
    target_include_directories(rts_gdextension PUBLIC
        ${CMAKE_SOURCE_DIR}/src
    )
    target_link_libraries(rts_gdextension
        rts_bridge_core
        rts_content
        rts_network
        rts_simulation
        godot::cpp
    )
    # The simulation is linked into the extension (static), so there is nothing else to find at load time.
    if(APPLE)
        set(RTS_LOADER_RPATH "@loader_path")
    else()
        set(RTS_LOADER_RPATH "$ORIGIN")
    endif()
    set_target_properties(rts_gdextension PROPERTIES
        BUILD_RPATH "${RTS_LOADER_RPATH}"
        INSTALL_RPATH "${RTS_LOADER_RPATH}"
    )

    # Keep the editor-facing binaries together so the extension's simulation
    # dependency resolves independently of the shell's working directory.
    add_custom_command(TARGET rts_gdextension POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory
            ${CMAKE_SOURCE_DIR}/godot/project/bin
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:rts_gdextension>
            ${CMAKE_SOURCE_DIR}/godot/project/bin/$<TARGET_FILE_NAME:rts_gdextension>
        COMMENT "Copying RTS native libraries into the Godot project"
    )

endif()

# === Benchmarks ===

# The accepted movement/formation harness (tools/validate.py simulation_scale_1000).
add_executable(rts_intel_benchmark benchmark/intel_benchmark.cpp)
target_link_libraries(rts_intel_benchmark rts_content rts_simulation)
target_include_directories(rts_intel_benchmark PUBLIC ${CMAKE_SOURCE_DIR}/src)

add_executable(rts_scale_benchmark benchmark/scale_benchmark.cpp)
target_link_libraries(rts_scale_benchmark rts_content rts_simulation)
target_include_directories(rts_scale_benchmark PUBLIC ${CMAKE_SOURCE_DIR}/src)
if(WIN32)
    target_link_libraries(rts_scale_benchmark psapi)
endif()

add_executable(rts_balance_benchmark benchmark/balance_benchmark.cpp)
target_link_libraries(rts_balance_benchmark rts_content rts_simulation)
target_include_directories(rts_balance_benchmark PUBLIC ${CMAKE_SOURCE_DIR}/src)

add_executable(rts_combat_benchmark benchmark/combat_benchmark.cpp)
target_link_libraries(rts_combat_benchmark rts_content rts_simulation)
target_include_directories(rts_combat_benchmark PUBLIC ${CMAKE_SOURCE_DIR}/src)

# A whole 40 km match with fog, AI on both sides and buildings going up (docs/PERFORMANCE.md).
add_executable(rts_match_benchmark benchmark/match_benchmark.cpp)
target_link_libraries(rts_match_benchmark rts_content rts_simulation)
target_include_directories(rts_match_benchmark PUBLIC ${CMAKE_SOURCE_DIR}/src)

# === Installation ===

install(TARGETS mow_sim_legacy mow_sim
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)

if(NOT MOW_SANITIZE)
    install(TARGETS rts_gdextension
        LIBRARY DESTINATION lib
        RUNTIME DESTINATION lib
        ARCHIVE DESTINATION lib
    )
endif()

# === Tests ===

# Main test executable
add_executable(rts_tests
    tests/test_ecs.cpp
    tests/test_network.cpp
)
target_link_libraries(rts_tests rts_content rts_network rts_simulation)
target_include_directories(rts_tests PUBLIC ${CMAKE_SOURCE_DIR}/src)
add_test(NAME rts_tests COMMAND rts_tests)
set_tests_properties(rts_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Integration tests using test framework
add_executable(rts_integration_tests
    tests/test_ecs.cpp
    tests/test_logistics_ecs.cpp
    tests/test_logistics_scenario.cpp
    tests/test_logistics_visibility.cpp
    tests/test_logistics_timing.cpp
    tests/test_ai.cpp
    tests/test_commands.cpp
    tests/test_control_point_timing.cpp
    tests/test_build_timing.cpp
    tests/test_structure_sites.cpp
    tests/test_production_ticks.cpp
    tests/test_roads.cpp
    tests/test_skirmish.cpp
    tests/test_pathfinding.cpp
    tests/test_content_id.cpp
    tests/test_combat.cpp
    tests/test_air_altitude.cpp
    tests/test_tactical_missile.cpp
    tests/test_naval_warships.cpp
    tests/test_build_grid.cpp
    tests/test_vtol_return.cpp
    tests/test_health.cpp
    tests/test_mod_manifest.cpp
    tests/test_map_loader.cpp
    tests/test_replay.cpp
    tests/test_economy.cpp
    tests/test_terrain.cpp
    tests/test_fixed_modules.cpp
    tests/test_airfield_approach_fixed.cpp
    tests/test_pathfinding_fixed.cpp
    tests/test_nav_grid_pins.cpp
    tests/test_terrain_vision_pins.cpp
    tests/test_economy_amounts.cpp
    tests/test_legacy_single.cpp
    tests/test_data_numbers.cpp
    tests/test_balance_data.cpp
    tests/test_content_hash.cpp
    tests/test_motion_math.cpp
    tests/test_combat_fixed.cpp
    tests/test_combat_timing.cpp
    tests/test_vision_fixed.cpp
    tests/test_fuel_supply.cpp
    tests/test_fuel_timing.cpp
    tests/test_power_grid.cpp
    tests/test_ports.cpp
    tests/test_radio_events.cpp
    tests/test_match_flow.cpp
    tests/test_transport_timing.cpp
    tests/test_ai_doctrine.cpp
    tests/test_territorial_control.cpp
    tests/test_stats.cpp
    tests/test_unit_cap.cpp
    tests/test_unit_groups.cpp
    tests/test_infantry.cpp
    tests/test_unit_data.cpp
    tests/test_unit_numbers.cpp
    tests/test_unit_separation.cpp
    tests/test_step.cpp
    tests/test_frame_clock.cpp
    tests/test_bridge_session.cpp
    tests/test_bridge_arguments.cpp
    tests/test_bridge_orders.cpp
    tests/test_command_encoding.cpp
    tests/test_edge_numbers.cpp
    tests/test_host_io.cpp
    tests/test_ecs_storage.cpp
    tests/test_ecs_views.cpp
    tests/test_order_components.cpp
    tests/test_errand_order.cpp
    tests/test_world_resources.cpp
    tests/test_world_reuse.cpp
    tests/test_systems.cpp
    tests/test_production_state.cpp
    tests/test_combat_state.cpp
    tests/test_ai_state.cpp
    tests/test_order_state.cpp
    tests/test_simulation_state.cpp
    tests/test_component_state.cpp
    tests/test_full_state_roundtrip.cpp
    tests/test_save_game.cpp
    tests/test_replay_game.cpp
    tests/test_manager_state.cpp
    tests/test_schedule.cpp
    tests/test_orders_as_commands.cpp
    tests/test_order_sink.cpp
    tests/test_query_purity.cpp
    tests/test_bridge_network.cpp
    tests/test_two_player_intelligence.cpp
    tests/test_engineer_builds.cpp
    tests/test_world_setup.cpp
    tests/test_debug_mode.cpp
    tests/test_world_builder.cpp
    tests/test_world_layout.cpp
    tests/test_lockstep_wire.cpp
    tests/test_lockstep.cpp
    tests/test_lobby.cpp
    tests/test_determinism.cpp
    tests/test_range_outline.cpp
    tests/test_host_access.cpp
    tests/test_framework.hpp
)
target_link_libraries(rts_integration_tests rts_bridge_core rts_content rts_network rts_replay rts_simulation mow_net)
target_include_directories(rts_integration_tests PUBLIC ${CMAKE_SOURCE_DIR}/src)
add_test(NAME rts_integration_tests COMMAND rts_integration_tests)
set_tests_properties(rts_integration_tests PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Who may write to a match directly (tools/check_host_access.py). The compiler's half is
# tests/test_host_access.cpp, in rts_integration_tests.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME host_write_access
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_host_access.py)
    add_test(NAME host_write_access_self_test
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_host_access.py --self-test)
else()
    message(WARNING "Python 3 not found: the host_write_access checks were not registered. They are required in CI.")
endif()

# Seeded mutation tests for every reader of untrusted bytes: saves, replays, commands, the
# lockstep wire and the older replay reader. A program of its own because it watches
# every allocation. Run it in the sanitizer builds too (-DMOW_SANITIZE=ON).
add_executable(mow_reader_mutation_tests tests/reader_mutations.cpp)
target_link_libraries(mow_reader_mutation_tests rts_content rts_network rts_replay rts_simulation mow_net)
target_include_directories(mow_reader_mutation_tests PUBLIC ${CMAKE_SOURCE_DIR}/src)
add_test(NAME reader_mutations COMMAND mow_reader_mutation_tests)
set_tests_properties(reader_mutations PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} TIMEOUT 3000
    PASS_REGULAR_EXPRESSION "Results: [1-9][0-9]* passed, 0 failed")

# Equal-budget faction matchups. Failing means a unit data change broke balance.
add_test(NAME faction_balance COMMAND rts_balance_benchmark)
set_tests_properties(faction_balance PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Logistics benchmark
# Prints the generated starting layout, for tools/layout_report.py.
add_executable(rts_layout_dump tools/layout_dump.cpp)
target_link_libraries(rts_layout_dump rts_content rts_simulation)
target_include_directories(rts_layout_dump PUBLIC ${CMAKE_SOURCE_DIR}/src)

add_executable(rts_logistics_benchmark benchmark/logistics_benchmark.cpp)
target_link_libraries(rts_logistics_benchmark rts_content rts_simulation)
target_include_directories(rts_logistics_benchmark PUBLIC ${CMAKE_SOURCE_DIR}/src)

add_executable(rts_skirmish_benchmark benchmark/skirmish_benchmark.cpp)
target_link_libraries(rts_skirmish_benchmark rts_content rts_simulation)
target_include_directories(rts_skirmish_benchmark PUBLIC ${CMAKE_SOURCE_DIR}/src)

# Legacy characterization (migration S1). Compares scripted-scenario fingerprints
# to tests/golden/legacy-<platform>.txt. Only the MSVC recording exists; exit 77
# (no recording for this platform) shows as Skipped.
add_executable(rts_legacy_golden tests/legacy_golden.cpp)
target_link_libraries(rts_legacy_golden rts_content rts_simulation)
target_include_directories(rts_legacy_golden PUBLIC ${CMAKE_SOURCE_DIR}/src)
add_test(NAME legacy_golden COMMAND rts_legacy_golden)
set_tests_properties(legacy_golden PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} SKIP_RETURN_CODE 77)

# The cross-platform golden (migration S27): scripted, seeded matches driven by commands, whose
# full-state hashes must be the same on every compiler, optimisation level and system. One
# checked-in file, tests/golden/scripted_match.hashes; it is written only by --record.
add_executable(mow_scripted_golden tests/scripted_golden.cpp)
target_link_libraries(mow_scripted_golden rts_content rts_simulation)
target_include_directories(mow_scripted_golden PUBLIC ${CMAKE_SOURCE_DIR}/src)
add_test(NAME scripted_golden COMMAND mow_scripted_golden)
set_tests_properties(scripted_golden PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} TIMEOUT 1800
    PASS_REGULAR_EXPRESSION "scripted_golden: MATCH")

# The same matches, saved and loaded into a new Simulation every 197 ticks (a prime, so the saves
# fall at every phase of the periodic refreshes): anything that decides a match and is missing
# from a save shows as a difference from the golden.
add_test(NAME scripted_golden_survives_save_and_load COMMAND mow_scripted_golden --reload-every 197)
set_tests_properties(scripted_golden_survives_save_and_load PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    TIMEOUT 1800 PASS_REGULAR_EXPRESSION "scripted_golden: MATCH")

# The same for what those matches do not reach: the native skirmish (its 320 m world, its own
# match checksum, which skirmish replays are checked against) and a bare Simulation with no
# scenario. One checked-in file, tests/golden/skirmish_match.hashes.
add_executable(mow_skirmish_golden tests/skirmish_golden.cpp)
target_link_libraries(mow_skirmish_golden rts_content rts_simulation)
target_include_directories(mow_skirmish_golden PUBLIC ${CMAKE_SOURCE_DIR}/src)
add_test(NAME skirmish_golden COMMAND mow_skirmish_golden)
set_tests_properties(skirmish_golden PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} TIMEOUT 1800
    PASS_REGULAR_EXPRESSION "skirmish_golden: MATCH")

# The headless runner (migration S13): runs the simulation with no Godot, and saves, loads,
# records and replays. Lands in build/tools/ (and build/tools/<config>/ with a multi-config generator).
add_executable(mow_runner tools/mow_runner.cpp)
target_link_libraries(mow_runner rts_content rts_simulation)
target_include_directories(mow_runner PUBLIC ${CMAKE_SOURCE_DIR}/src)
set_target_properties(mow_runner PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/tools)

# One machine of a network match with no Godot, through the bridge core: run twice on one
# machine, hosting and joining (the header of tools/mow_netplay.cpp). It uses 127.0.0.1 only.
add_executable(mow_netplay tools/mow_netplay.cpp)
target_link_libraries(mow_netplay rts_bridge_core rts_content rts_simulation)
target_include_directories(mow_netplay PUBLIC ${CMAKE_SOURCE_DIR}/src)
set_target_properties(mow_netplay PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/tools)

# Empty or corrupt executables must not be mistaken for passing suites.
set_tests_properties(rts_tests rts_integration_tests PROPERTIES PASS_REGULAR_EXPRESSION "Results: [1-9][0-9]* passed, 0 failed")

# Every method the Godot bridge binds must be classified (command, query, setup,
# driver, io) and mid-match mutations outside the command queue may only go down
# (migration S12). Needs Python, not Godot.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    # The banned-token check that guards the simulation, run over mow_net with no
    # allowlist (there is no net/purity_allowlist.txt, and there should not be one).
    add_test(NAME net_purity
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_sim_purity.py --root ${CMAKE_SOURCE_DIR}/net)
    add_test(NAME bridge_methods_classified
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_bridge_methods.py)
    add_test(NAME bridge_methods_checker_self_test
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_bridge_methods.py --self-test)
    add_test(NAME layout_dump_prints_a_layout
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_layout_dump.py $<TARGET_FILE:rts_layout_dump> ${CMAKE_SOURCE_DIR})
    # The cross-platform golden's comparison fails on a damaged copy, names the match and tick,
    # and never rewrites what it compares against.
    add_test(NAME scripted_golden_detects_a_change
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_scripted_golden.py $<TARGET_FILE:mow_scripted_golden> ${CMAKE_SOURCE_DIR})
    set_tests_properties(scripted_golden_detects_a_change PROPERTIES TIMEOUT 1800)
    add_test(NAME skirmish_golden_detects_a_change
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_scripted_golden.py $<TARGET_FILE:mow_skirmish_golden> ${CMAKE_SOURCE_DIR} skirmish)
    set_tests_properties(skirmish_golden_detects_a_change PROPERTIES TIMEOUT 1800)
    # Two processes play a network match over loopback TCP: identical hashes, a reported desync,
    # refused content and a silent peer given up.
    add_test(NAME netplay_two_processes
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_netplay.py $<TARGET_FILE:mow_netplay> ${CMAKE_SOURCE_DIR})
    set_tests_properties(netplay_two_processes PROPERTIES TIMEOUT 600
        PASS_REGULAR_EXPRESSION "netplay check passed")
    # mow_runner end to end: deterministic, save and load, record and replay, bad input refused.
    add_test(NAME runner_end_to_end
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/check_runner.py $<TARGET_FILE:mow_runner> ${CMAKE_SOURCE_DIR})
    set_tests_properties(runner_end_to_end PROPERTIES TIMEOUT 900)
endif()
