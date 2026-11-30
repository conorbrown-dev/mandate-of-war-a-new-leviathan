# The build identity (sim/cmake/mow_build_identity.cmake): the same for the same sources with either
# line ending, and different when a rule file is edited, renamed or added. A file that is not a
# source, or is outside the listed folders, changes nothing.
#
#   cmake -DSCRIPT=<mow_build_identity.cmake> -DWORK=<scratch folder> -P tests/build_identity_test.cmake

function(identity tree result)
    execute_process(COMMAND ${CMAKE_COMMAND} -DROOT=${tree} -DOUT=${tree}.hpp -P ${SCRIPT} RESULT_VARIABLE code)
    if(NOT code EQUAL 0)
        message(FATAL_ERROR "the identity script failed for ${tree}")
    endif()
    file(READ "${tree}.hpp" text)
    string(REGEX MATCH "0x[0-9a-f]+u" found "${text}")
    set(${result} "${found}" PARENT_SCOPE)
endfunction()

# Each case is a tree of its own: the plain one, and one that differs in the stated way.
function(make_tree name rule_text rule_name)
    set(tree "${WORK}/${name}")
    file(WRITE "${tree}/sim/src/movement/${rule_name}" "${rule_text}")
    file(WRITE "${tree}/sim/include/mow/sim/a.hpp" "#pragma once\n")
    file(WRITE "${tree}/net/src/wire.cpp" "int wire();\n")
endfunction()

make_tree(plain "int speed = 1;\nint turn = 2;\n" rule.cpp)
make_tree(crlf "int speed = 1;\r\nint turn = 2;\r\n" rule.cpp)
make_tree(edited "int speed = 2;\nint turn = 2;\n" rule.cpp)
make_tree(renamed "int speed = 1;\nint turn = 2;\n" other.cpp)
make_tree(added "int speed = 1;\nint turn = 2;\n" rule.cpp)
file(WRITE "${WORK}/added/net/include/mow/net/new.hpp" "#pragma once\n")
make_tree(beside "int speed = 1;\nint turn = 2;\n" rule.cpp)
file(WRITE "${WORK}/beside/sim/src/notes.md" "not a source\n")
file(WRITE "${WORK}/beside/src/bridge/other.cpp" "int host();\n")

identity("${WORK}/plain" plain)
foreach(same crlf beside)
    identity("${WORK}/${same}" got)
    if(NOT got STREQUAL plain)
        message(FATAL_ERROR "${same}: expected ${plain}, got ${got}")
    endif()
endforeach()
foreach(other edited renamed added)
    identity("${WORK}/${other}" got)
    if(got STREQUAL plain OR got STREQUAL "")
        message(FATAL_ERROR "${other}: the identity did not change (${got})")
    endif()
endforeach()
message(STATUS "build identity: 5 cases passed (${plain})")
