# sm64ds_game: the decomp's game code compiled natively for the Vita.
#
# tools/portify.py copies the read-only decomp into the build tree and makes the GCC-compatibility
# changes there (see its header). Every TU is compiled except those in port/exclude.txt, which the
# toolchain or the platform layer replaces.

find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(PORTIFIED "${CMAKE_BINARY_DIR}/portified")
file(GLOB_RECURSE decomp_inputs CONFIGURE_DEPENDS
     "${DECOMP_ROOT}/src/*.c" "${DECOMP_ROOT}/src/*.cpp" "${DECOMP_ROOT}/src/*.h" "${DECOMP_ROOT}/src/*.inc"
     "${DECOMP_ROOT}/include/*.h" "${DECOMP_ROOT}/include/*.hpp" "${DECOMP_ROOT}/include/*.inc")
if(NOT decomp_inputs)
    message(FATAL_ERROR "No decomp sources under DECOMP_ROOT=${DECOMP_ROOT}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${CMAKE_SOURCE_DIR}/tools/portify.py" "${CMAKE_SOURCE_DIR}/tools/portify_externs.py"
             "${CMAKE_SOURCE_DIR}/tools/portify_fixes.py" "${CMAKE_SOURCE_DIR}/port/exclude.txt"
             "${CMAKE_SOURCE_DIR}/port/replaced.txt")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/portify.py" "${DECOMP_ROOT}" "${PORTIFIED}"
    RESULT_VARIABLE portify_rc)
if(portify_rc)
    message(FATAL_ERROR "tools/portify.py failed (${portify_rc})")
endif()

file(GLOB_RECURSE game_sources "${PORTIFIED}/src/*.c" "${PORTIFIED}/src/*.cpp")
file(STRINGS "${CMAKE_SOURCE_DIR}/port/exclude.txt" excluded REGEX "^[^#].")
foreach(rel IN LISTS excluded)
    list(REMOVE_ITEM game_sources "${PORTIFIED}/src/${rel}")
endforeach()

# The decomp's rule (its tools/build_pin.py): a file whose first line is //cpp is C++ whatever
# its extension.
foreach(src IN LISTS game_sources)
    if(src MATCHES "\\.c$")
        file(READ "${src}" head LIMIT 8)
        if(head MATCHES "^//cpp")
            set_source_files_properties("${src}" PROPERTIES LANGUAGE CXX)
        endif()
    endif()
endforeach()

# Static initializers run when their DS module starts, not before main (tools/gen_modmap.py).
set(MODMAP "${CMAKE_BINARY_DIR}/modmap.txt")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tools/gen_modmap.py")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/gen_modmap.py" "${DECOMP_ROOT}/config/arm9" "${MODMAP}"
    RESULT_VARIABLE modmap_rc)
if(modmap_rc)
    message(FATAL_ERROR "tools/gen_modmap.py failed (${modmap_rc})")
endif()

add_library(sm64ds_game STATIC ${game_sources})
set(ctor_launcher sh "${CMAKE_SOURCE_DIR}/tools/ctor_launcher.sh" "${CMAKE_OBJCOPY}" "${MODMAP}")
set_target_properties(sm64ds_game PROPERTIES
    C_COMPILER_LAUNCHER "${ctor_launcher}" CXX_COMPILER_LAUNCHER "${ctor_launcher}")
target_include_directories(sm64ds_game PUBLIC "${PORTIFIED}/include")
target_compile_options(sm64ds_game PRIVATE
    # mwcc's ABI choices: int-sized enums, 16-bit wchar_t, signed char.
    -fno-short-enums -fshort-wchar -fsigned-char
    # Decompiled code: type punning, signed overflow, tentative definitions.
    -fno-strict-aliasing -fwrapv
    -include "${CMAKE_SOURCE_DIR}/port/include/port_prefix.h"
    -O2 -w
    $<$<COMPILE_LANGUAGE:C>:-std=gnu17 -fpermissive -fcommon>
    $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17 -fno-exceptions -fno-rtti -fpermissive -Wno-narrowing
    # About 30 decomp functions are declared non-void and fall off their end, leaving the last call's r0 as the
    # result, which is legal for mwccarm. GCC's C++ front end marks such an end unreachable and emits no return, so
    # the code runs on into the next function (SoundEngine.cpp func_0204fa2c into func_0204f9c4, which then
    # "returns" into itself forever: the title froze as it stopped the music). With the unreachable sanitizer on,
    # GCC inserts no such marker and the function returns with r0 as it is, as on the DS. It traps only at an
    # explicit __builtin_unreachable.
    -fsanitize=unreachable -fsanitize-trap=unreachable
    # The decomp calls virtual methods through stand-in classes declared on the spot (a local `struct VTable4 {
    # virtual ... }` cast over a real object). No such class is ever constructed, so GCC's devirtualizer concludes
    # the call has no possible target and replaces the whole path with a trap (daPly_c::func_ov002_020e4768: Mario's
    # head model update, the moment a stage starts).
    -fno-devirtualize>)
list(LENGTH game_sources game_count)
message(STATUS "sm64ds_game: ${game_count} decomp TUs")
