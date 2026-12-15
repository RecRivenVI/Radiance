if(NOT DEFINED MCVR_SHADER_DIR OR NOT DEFINED MCVR_INSTALL_DIR OR NOT DEFINED MCVR_SOURCE_DIR)
    message(FATAL_ERROR "Shader verification requires explicit shader, install and source directories")
endif()
file(GLOB_RECURSE SPIRV_FILES "${MCVR_SHADER_DIR}/*.spv")
foreach(ROOT_SHADER IN ITEMS full_screen_vert.spv rgb_bgr_fix_frag.spv)
    foreach(SHADER_ROOT IN ITEMS "${MCVR_SHADER_DIR}" "${MCVR_INSTALL_DIR}/shaders")
        if(NOT EXISTS "${SHADER_ROOT}/${ROOT_SHADER}")
            message(FATAL_ERROR "Required shader missing: ${SHADER_ROOT}/${ROOT_SHADER}")
        endif()
    endforeach()
endforeach()
if(NOT SPIRV_FILES)
    message(FATAL_ERROR "No compiled SPIR-V shaders found under ${MCVR_SHADER_DIR}")
endif()

foreach(SPIRV_FILE IN LISTS SPIRV_FILES)
    file(SIZE "${SPIRV_FILE}" SPIRV_SIZE)
    if(SPIRV_SIZE EQUAL 0)
        message(FATAL_ERROR "Compiled shader is empty: ${SPIRV_FILE}")
    endif()
endforeach()

foreach(OBSOLETE_SPIRV IN ITEMS
    "${MCVR_SHADER_DIR}/world/post_render/world_post_star_frag.spv"
    "${MCVR_SHADER_DIR}/world/post_render/world_post_star_vert.spv"
    "${MCVR_SHADER_DIR}/world/post_render/world_post_frag.spv"
    "${MCVR_SHADER_DIR}/world/post_render/world_post_vert.spv"
    "${MCVR_SHADER_DIR}/world/post_render/world_post_text_frag.spv"
    "${MCVR_SHADER_DIR}/world/post_render/world_post_text_vert.spv"
    "${MCVR_SHADER_DIR}/world/post_render/light_map_frag.spv"
    "${MCVR_SHADER_DIR}/world/post_render/light_map_vert.spv"
)
    if(EXISTS "${OBSOLETE_SPIRV}")
        message(FATAL_ERROR "Obsolete non-fullscreen post-render shader survived cleanup: ${OBSOLETE_SPIRV}")
    endif()
endforeach()

foreach(PACK_NAME IN ITEMS default)
    set(PACK_ARCHIVE "${MCVR_INSTALL_DIR}/shaders/world/ray_tracing/${PACK_NAME}.zip")
    if(NOT EXISTS "${PACK_ARCHIVE}")
        message(FATAL_ERROR "Missing built-in shader pack: ${PACK_ARCHIVE}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E tar tf "${PACK_ARCHIVE}"
        RESULT_VARIABLE PACK_LIST_RESULT
        OUTPUT_VARIABLE PACK_CONTENTS
        ERROR_VARIABLE PACK_LIST_ERROR
    )
    if(NOT PACK_LIST_RESULT EQUAL 0)
        message(FATAL_ERROR "Cannot inspect ${PACK_ARCHIVE}: ${PACK_LIST_ERROR}")
    endif()
    foreach(REQUIRED_ENTRY IN ITEMS
        "priority/priority.rgen"
        "util/priority_image.glsl"
        "util/priority_surface.glsl"
        "priority/composite.comp"
    )
        string(FIND "${PACK_CONTENTS}" "${REQUIRED_ENTRY}" ENTRY_INDEX)
        if(ENTRY_INDEX EQUAL -1)
            message(FATAL_ERROR "${PACK_NAME} is missing priority geometry shader: ${REQUIRED_ENTRY}")
        endif()
    endforeach()
    if(PACK_CONTENTS MATCHES "post_render/(render_(star|text|outline)|post_outline)")
        message(FATAL_ERROR "${PACK_NAME} still packages a legacy non-fullscreen post-render shader")
    endif()
endforeach()
file(READ "${MCVR_SOURCE_DIR}/src/shader/util/ray_payloads.glsl" ray_payload_source)
string(REGEX MATCH "rayStepLowBits = ([0-9]+)u" bounce_match "${ray_payload_source}")
if(NOT bounce_match)
    message(FATAL_ERROR "Missing low path step width in ray_payloads.glsl")
endif()
math(EXPR ray_used_bits "((1 << ${CMAKE_MATCH_1}) - 1) | (1 << ${CMAKE_MATCH_1}) | (3 << 12)")
if(NOT ray_payload_source MATCHES "rayThinWallBit = 1u << rayStepLowBits")
    message(FATAL_ERROR "Missing thin-wall bit above the low path step field")
endif()
foreach(state_file IN ITEMS ray.glsl ray_payloads.glsl ui_primary_visibility.glsl ray_medium.glsl)
    file(READ "${MCVR_SOURCE_DIR}/src/shader/util/${state_file}" state_source)
    string(REGEX MATCHALL "ray[A-Za-z]+Bit = 1u << [0-9]+u" state_flags "${state_source}")
    foreach(flag IN LISTS state_flags)
        string(REGEX MATCH "<< ([0-9]+)u" bit_index "${flag}")
        math(EXPR flag_mask "1 << ${CMAKE_MATCH_1}")
        math(EXPR collision "${flag_mask} & ${ray_used_bits}")
        if(collision)
            message(FATAL_ERROR "Overlapping ray state field: ${state_file}: ${flag}")
        endif()
        math(EXPR ray_used_bits "${ray_used_bits} | ${flag_mask}")
    endforeach()
endforeach()

execute_process(
    COMMAND "${MCVR_TEST_PYTHON}" -B "${CMAKE_CURRENT_LIST_DIR}/verify_hot_path_spirv.py"
        --pack "${MCVR_INSTALL_DIR}/shaders/world/ray_tracing/default.zip"
        --glslc "${MCVR_TEST_GLSLC}"
        --spirv-val "${MCVR_TEST_SPIRV_VAL}"
        --baseline "${CMAKE_CURRENT_LIST_DIR}/hot_path_spirv_baseline.json"
        --work-dir "${MCVR_HOT_SHADER_WORK_DIR}"
    RESULT_VARIABLE HOT_PATH_SPIRV_RESULT
)
if(NOT HOT_PATH_SPIRV_RESULT EQUAL 0)
    message(FATAL_ERROR "Built-in World PT hot-path SPIR-V size verification failed")
endif()
