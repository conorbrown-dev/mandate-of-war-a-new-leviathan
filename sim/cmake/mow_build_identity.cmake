# Writes the header that holds this build's identity: a digest of every source file that can make
# two builds' rules or lockstep messages differ (sim/include, sim/src, net/). Two builds play
# together only if theirs agree. Run as a script, at build time, whenever one of those files has
# changed:
#
#   cmake -DROOT=<repository> -DOUT=<header> -P sim/cmake/mow_build_identity.cmake
#
# What goes in: each file's path from ROOT and the SHA-256 of its text with carriage returns taken
# out, in the order of the paths. So it is the same for a checkout with either line ending, on any
# system and compiler, and it changes when a file is edited, added, removed or renamed. A change
# that alters no behaviour (a comment) changes it too: it errs toward refusing a peer.
# Not covered, on purpose: data, which the content hash compares; and the compiler and its flags,
# which must not change results (the golden tests and the handshake's starting-state hash are what
# check that).

if(NOT ROOT OR NOT OUT)
    message(FATAL_ERROR "mow_build_identity: ROOT and OUT are required")
endif()

file(GLOB_RECURSE files RELATIVE "${ROOT}"
    "${ROOT}/sim/include/*" "${ROOT}/sim/src/*" "${ROOT}/net/include/*" "${ROOT}/net/src/*")
list(FILTER files INCLUDE REGEX "\\.(c|cc|cpp|h|hpp|inl)$")
list(SORT files COMPARE STRING)
list(LENGTH files count)
if(count EQUAL 0)
    message(FATAL_ERROR "mow_build_identity: no source files under ${ROOT}")
endif()

set(listing "")
foreach(name IN LISTS files)
    file(READ "${ROOT}/${name}" text)
    string(REPLACE "\r" "" text "${text}")
    string(SHA256 digest "${text}")
    string(APPEND listing "${name} ${digest}\n")
endforeach()
string(SHA256 identity "${listing}")
string(SUBSTRING "${identity}" 0 8 head)

set(header "#pragma once
// Written by sim/cmake/mow_build_identity.cmake. Do not edit.
#include <cstdint>

namespace rts::bridge {
// The first 32 bits of the digest of the rule sources.
inline constexpr std::uint32_t kNetworkBuildVersion = 0x${head}u;
}
")
# Only a change is written, so that an unchanged identity recompiles nothing.
set(previous "")
if(EXISTS "${OUT}")
    file(READ "${OUT}" previous)
endif()
if(NOT previous STREQUAL header)
    file(WRITE "${OUT}" "${header}")
endif()
