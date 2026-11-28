# Sanitizer builds (migration step S27): cmake ... -DMOW_SANITIZE=ON in a build folder of its own.
#
#   GCC and Clang   AddressSanitizer and UndefinedBehaviorSanitizer; the first finding ends the
#                   program with a failure.
#   MSVC            AddressSanitizer (/fsanitize=address). MSVC has no UndefinedBehaviorSanitizer.
#
# It covers the simulation, content, networking and bridge-core libraries and every program and
# test built from them. The Godot bridge is left out: godot-cpp is a large third-party library
# that would have to be built the same way, and under MOW_SANITIZE the root project neither
# fetches it nor defines the extension.
#
# mow_enable_sanitizers() must run before the targets it is to cover are defined. It changes the
# flags of the calling directory and everything added below it.
macro(mow_enable_sanitizers)
    if(MSVC)
        add_compile_options(/fsanitize=address /Zi)
        # /fsanitize=address does not go with run-time checks (a default of Debug builds) or with
        # incremental linking.
        foreach(mow_configuration DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
            string(REGEX REPLACE "/RTC(su|[1csu])" "" CMAKE_CXX_FLAGS_${mow_configuration}
                "${CMAKE_CXX_FLAGS_${mow_configuration}}")
        endforeach()
        add_link_options(/INCREMENTAL:NO)
    else()
        set(mow_sanitizer_flags -fsanitize=address,undefined)
        add_compile_options(${mow_sanitizer_flags} -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
        add_link_options(${mow_sanitizer_flags})
    endif()
endmacro()
