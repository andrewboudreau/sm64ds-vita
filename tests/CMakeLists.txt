# Hardware tests from the first phase. Built with -DSM64DS_BUILD_TESTS=ON.

add_executable(probe probe.c)
target_link_libraries(probe SceCtrl_stub SceDisplay_stub SceSysmem_stub)
vita_create_self(probe.self probe)
vita_create_vpk(sm64ds-probe.vpk SMDSPR001 probe.self NAME "SM64DS Display Test" VERSION "01.00")

set(PC_PORT_ROOT "/pc-port" CACHE PATH "Playable PC port checkout")
set(ntr "${PC_PORT_ROOT}/port/ntr")
set(opening_assets "${PC_PORT_ROOT}/decomp/extracted/dsd/files/data/2D_cad")
if(EXISTS "${opening_assets}/d_2d_op_bg_cl01_ncg.bin")
    include(opening/scene-sources.cmake)
    set(opening_sources opening/opening_vita.cpp opening/opening_background.cpp "${ntr}/lz77.cpp")
    add_executable(opening ${opening_sources})
    target_include_directories(opening PRIVATE "${ntr}/include" opening)
    target_compile_features(opening PRIVATE cxx_std_11)
    target_link_libraries(opening sm64ds_scene SceCtrl_stub SceDisplay_stub SceSysmem_stub)
    vita_create_self(opening.self opening)
    set(package_files)
    foreach(asset IN ITEMS d_2d_op_bg_cl01_ncg.bin d_2d_op_bg_cl02_nsc.bin
            d_2d_op_bg_cl01_nsc.bin d_2d_op_bg_cl_ncl.bin)
        list(APPEND package_files FILE "${opening_assets}/${asset}" "opening/${asset}")
    endforeach()
    # Private: this VPK carries extracted game files. Keep it local.
    vita_create_vpk(sm64ds-opening.vpk SMDSOP001 opening.self NAME "SM64DS Opening Background"
                    VERSION "01.00" ${package_files})
else()
    message(STATUS "Local opening assets unavailable: building the display probe only")
endif()
