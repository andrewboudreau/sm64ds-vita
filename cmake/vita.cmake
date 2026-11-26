# sm64ds: the Vita app. The decomp's game code (sm64ds_game, cmake/game.cmake), mkds-vita's
# game-agnostic platform layer (platform/), and SM64DS's own SDK layer (port/sdk).
#
# Link-time glue, all generated from the decomp's config and the native objects' symbol tables,
# never from ROM bytes:
#   romdata.S   storage and load tables for the data that exists only in the ROM (gen_romdata.py)
#   aliases.ld  names the TUs use that the ROM binds elsewhere (gen_aliases.py)

set(P "${CMAKE_SOURCE_DIR}/platform")
file(GLOB PLATFORM_VITA CONFIGURE_DEPENDS "${P}/vita/*.c")
file(GLOB PLATFORM_GL CONFIGURE_DEPENDS "${P}/gl/*.c")
file(GLOB PORT_SDK CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/port/sdk/*.c")
set(PLATFORM_CORE
    "${P}/frame.c" "${P}/gpu2d.c" "${P}/gx3d.c" "${P}/soft3d.c" "${P}/tex.c" "${P}/vram_map.c"
    "${P}/libc.c" "${P}/hostside/direct.c")

add_library(sm64ds_platform STATIC ${PLATFORM_CORE} ${PLATFORM_VITA} ${PLATFORM_GL} ${PORT_SDK})
target_include_directories(sm64ds_platform PRIVATE "${P}/include" "${P}" "${P}/gl")
target_compile_definitions(sm64ds_platform PRIVATE PORT_PLATFORM_LAYER PORT_GUEST_STACK=524288)
target_compile_options(sm64ds_platform PRIVATE
    -O2 -fno-strict-aliasing -fwrapv -Wall -Wno-unused-function -std=gnu11)
set_source_files_properties(${PLATFORM_VITA} ${PLATFORM_GL} PROPERTIES COMPILE_OPTIONS -fshort-enums)
set_source_files_properties("${P}/gpu2d.c" "${P}/tex.c" "${P}/soft3d.c" "${P}/gx3d.c" PROPERTIES
    COMPILE_OPTIONS "-O3;-fomit-frame-pointer")

# The game lib as linked: the platform's replacements of decomp functions (port/replaced.txt) are
# made weak, and the game's private copies of C library functions (port/localized.txt) local.
# port/redefined.txt renames the game's operator new/delete so they serve only the game.
set(GAME_LINKED "${CMAKE_BINARY_DIR}/libsm64ds_game_linked.a")
add_custom_command(OUTPUT "${GAME_LINKED}"
    COMMAND "${CMAKE_OBJCOPY}"
        "--weaken-symbols=${CMAKE_SOURCE_DIR}/port/replaced.txt"
        "--localize-symbols=${CMAKE_SOURCE_DIR}/port/localized.txt"
        "--redefine-syms=${CMAKE_SOURCE_DIR}/port/redefined.txt"
        "$<TARGET_FILE:sm64ds_game>" "${GAME_LINKED}"
    DEPENDS sm64ds_game "${CMAKE_SOURCE_DIR}/port/replaced.txt" "${CMAKE_SOURCE_DIR}/port/localized.txt" "${CMAKE_SOURCE_DIR}/port/redefined.txt"
    COMMENT "Weakening replaced and localizing libc symbols in the game lib")

set(GEN "${CMAKE_BINARY_DIR}/gen")
set(DECOMP_CONFIG "${DECOMP_ROOT}/config")
add_custom_command(OUTPUT "${GEN}/romdata.S" "${GEN}/romdata.ld" "${GEN}/nm.txt"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${GEN}"
    COMMAND sh -c "'${CMAKE_NM}' -A -S '${GAME_LINKED}' '$<TARGET_FILE:sm64ds_platform>' > '${GEN}/nm.txt' 2>/dev/null"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/gen_romdata.py"
        --config "${DECOMP_CONFIG}/arm9" --nm "${GEN}/nm.txt"
        --out "${GEN}/romdata.S" --ld "${GEN}/romdata.ld" --report "${GEN}/romdata-report.txt"
    DEPENDS "${GAME_LINKED}" sm64ds_platform "${CMAKE_SOURCE_DIR}/tools/gen_romdata.py"
    COMMENT "Generating ROM data storage and load tables"
    VERBATIM)
add_custom_command(OUTPUT "${GEN}/aliases.ld"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${GEN}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/gen_aliases.py"
        --config "${DECOMP_CONFIG}" --nm "${GEN}/nm.txt" --out "${GEN}/aliases.ld"
    DEPENDS "${GEN}/nm.txt" "${CMAKE_SOURCE_DIR}/tools/gen_aliases.py"
    COMMENT "Generating linker aliases")
add_custom_target(sm64ds_gen DEPENDS "${GEN}/romdata.S" "${GEN}/romdata.ld" "${GEN}/aliases.ld")

add_executable(sm64ds "${GEN}/romdata.S")
add_dependencies(sm64ds sm64ds_gen)
set_source_files_properties("${GEN}/romdata.S" PROPERTIES GENERATED TRUE)
# romdata.S is the only source: link with the C++ driver, whose toolchain flags carry -Wl,-q. Without
# the relocations vita-elf-create cannot relocate the module and every absolute pointer stays at its link address.
set_target_properties(sm64ds PROPERTIES LINKER_LANGUAGE CXX LINK_DEPENDS "${GEN}/romdata.ld;${GEN}/aliases.ld;${CMAKE_SOURCE_DIR}/port/aliases.ld;${GAME_LINKED}")
target_link_options(sm64ds PRIVATE
    -Wl,--no-undefined -Wl,--no-wchar-size-warning -Wl,--no-enum-size-warning
    -Wl,--defsym,__sce_headroom=0x2000 -Wl,-Map,${CMAKE_BINARY_DIR}/sm64ds.map
    # abort(), exit() and raise() end the process with no core dump: platform/vita/exit.c logs them and makes one.
    -Wl,--wrap=abort -Wl,--wrap=exit -Wl,--wrap=_exit -Wl,--wrap=raise)
target_link_libraries(sm64ds PRIVATE
    -Wl,--whole-archive "${GAME_LINKED}" sm64ds_platform -Wl,--no-whole-archive
    "${GEN}/romdata.ld" "${GEN}/aliases.ld" "${CMAKE_SOURCE_DIR}/port/aliases.ld"
    vita2d_vgl freetype png bz2 z ScePgf_stub ScePvf_stub
    vitaGL vitashark SceShaccCgExt mathneon taihen_stub SceShaccCg_stub
    SceKernelDmacMgr_stub SceGxm_stub SceDisplay_stub SceCommonDialog_stub SceAppUtil_stub SceAppMgr_stub
    SceSysmodule_stub SceCtrl_stub SceTouch_stub SceAudio_stub ScePower_stub SceNet_stub SceNetCtl_stub
    SceRtc_stub SceIofilemgr_stub SceLibKernel_stub SceKernelThreadMgr_stub SceRazorCapture_stub
    stdc++ pthread m c)

set(VITA_APP_NAME "SM64DS Vita")
set(VITA_TITLEID "SMDS00001")
set(VITA_VERSION "01.00")
set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12")
vita_create_self(sm64ds.self sm64ds UNSAFE)
vita_create_vpk(sm64ds.vpk ${VITA_TITLEID} sm64ds.self VERSION ${VITA_VERSION} NAME "${VITA_APP_NAME}")
