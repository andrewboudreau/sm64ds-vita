# ARM EABI uses the compiler's size_t for operator new. The retail header
# explicitly spells the Metrowerks type; preinclude a build-local copy so all
# nested includes see the same TYPES_H guard.
set(game_src "${PC_PORT_ROOT}/decomp/src")
set(game_headers "${PC_PORT_ROOT}/decomp/include")
set(scene_dir "${CMAKE_CURRENT_BINARY_DIR}/scene-source")
file(MAKE_DIRECTORY "${scene_dir}")
set(actor_src "${game_src}/game/actors/d_a_demo.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${game_headers}/types.h" "${actor_src}")
file(READ "${game_headers}/types.h" types)
string(REPLACE "typedef unsigned long size_t;" "typedef __SIZE_TYPE__ size_t;" types "${types}")
file(CONFIGURE OUTPUT "${scene_dir}/game_types.h" CONTENT "${types}" @ONLY)

# The definitions use C linkage. Match their three earlier declarations.
file(READ "${actor_src}" actor)
foreach(declaration IN ITEMS "StaffRollCue data_ov002_02110f34"
        "StaffRollStep data_ov002_02110e4c" "StaffRollStep data_ov002_02110ebc")
    string(REPLACE "extern ${declaration}[]" "extern \"C\" ${declaration}[]" actor "${actor}")
endforeach()
file(CONFIGURE OUTPUT "${scene_dir}/d_a_demo.cpp" CONTENT "${actor}" @ONLY)

# Build the contiguous player script handlers and their dispatcher. Later
# player states in this TU have conflicting block-scope declarations on EABI.
# Retain the upstream declarations and member-function table element type.
set(player_src "${game_src}/game/player/d_a_ply_methods.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${player_src}")
file(READ "${player_src}" player)
set(dispatch_end "return (this->*data_ov002_02110794[cmd[6]])(cmd + 7, beginFrame, endFrame);\n}")
string(FIND "${player}" "${dispatch_end}" dispatch_offset)
if(dispatch_offset LESS 0)
    message(FATAL_ERROR "Player script dispatch changed; review the player source boundary")
endif()
string(LENGTH "${dispatch_end}" dispatch_length)
math(EXPR player_length "${dispatch_offset} + ${dispatch_length}")
string(SUBSTRING "${player}" 0 ${player_length} player_dispatch)
foreach(definition IN ITEMS "ScriptCommand data_ov002_02110794[14]" "unsigned int data_ov002_0210e158")
    string(FIND "${player}" "\n${definition};" position)
    if(position LESS 0)
        message(FATAL_ERROR "Missing upstream player script storage: ${definition}")
    endif()
    string(APPEND player_dispatch "\nextern \"C\" { ${definition}; }\n")
endforeach()
file(CONFIGURE OUTPUT "${scene_dir}/player_script.cpp" CONTENT "${player_dispatch}" @ONLY)

add_library(sm64ds_scene STATIC
    "${game_src}/ApproachAngle.cpp"
    "${game_src}/KuppaScript.cpp"
    "${scene_dir}/d_a_demo.cpp"
    "${scene_dir}/player_script.cpp"
    "${game_src}/game/stages/d_scene.cpp"
    "${game_src}/game/stages/d_s_stage_methods.cpp"
    "${game_src}/engine/view/d_camera.cpp"
    "${game_src}/runtime/actor/ActorBase.cpp"
    "${game_src}/runtime/actor/ActorBase_SceneNode.cpp"
    "${game_src}/runtime/actor/ActorDerived.cpp"
    "${game_src}/runtime/actor/d_actor.cpp"
    "${game_src}/runtime/graphics/fader/d_fader.cpp"
    "${game_src}/SetSubBg0Offset.c"
    "${game_src}/SetSubBg1Offset.c"
    "${game_src}/SetSubBg2Offset.c"
    "${game_src}/SetSubBg3Offset.c"
    "${game_src}/GetSoundMode.c"
    "${game_src}/SetSoundMode.c"
    "${game_src}/func_0203b244.c")
# The recovered C headers declare bool as an int. GCC 15 defaults to C23,
# where bool is a keyword and the declaration is ill-formed.
set_target_properties(sm64ds_scene PROPERTIES C_STANDARD 17 C_STANDARD_REQUIRED YES)
target_include_directories(sm64ds_scene PRIVATE "${game_headers}")
target_compile_options(sm64ds_scene PRIVATE -include "${scene_dir}/game_types.h"
    -ffunction-sections -fdata-sections
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti;-Wno-narrowing>)
