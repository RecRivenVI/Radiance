if(NOT DEFINED MCVR_SOURCE_DIR)
    message(FATAL_ERROR "MCVR_SOURCE_DIR is required")
endif()

set(DEFAULT_WORLD_RGEN
    "${MCVR_SOURCE_DIR}/src/shader/world/ray_tracing/internal/default/world/world_trace.glsl")
set(DEFAULT_RAYGEN_STATE
    "${MCVR_SOURCE_DIR}/src/shader/world/ray_tracing/internal/default/world/world_raygen_state.glsl")

foreach(SHADER_PATH IN ITEMS
        "${DEFAULT_WORLD_RGEN}"
        "${DEFAULT_RAYGEN_STATE}")
    if(NOT EXISTS "${SHADER_PATH}")
        message(FATAL_ERROR "Missing particle world-geometry shader: ${SHADER_PATH}")
    endif()

    file(READ "${SHADER_PATH}" SHADER_TEXT)

    foreach(FORBIDDEN_MASK IN ITEMS
            "WORLD_MASK | PLAYER_MASK | PRIORITY_MASK | BOAT_WATER_MASK"
            "WORLD_MASK | PRIORITY_MASK | BOAT_WATER_MASK")
        string(FIND "${SHADER_TEXT}" "${FORBIDDEN_MASK}" FORBIDDEN_INDEX)
        if(NOT FORBIDDEN_INDEX EQUAL -1)
            message(FATAL_ERROR
                "Particle geometry is omitted from a continued camera ray in ${SHADER_PATH}: ${FORBIDDEN_MASK}")
        endif()
    endforeach()
endforeach()

foreach(WORLD_RGEN IN ITEMS "${DEFAULT_WORLD_RGEN}")
    file(READ "${WORLD_RGEN}" WORLD_RGEN_TEXT)
    file(READ "${DEFAULT_RAYGEN_STATE}" STATE_TEXT)
    string(APPEND WORLD_RGEN_TEXT "${STATE_TEXT}")

    foreach(REQUIRED_MASK IN ITEMS
            "receiverQueryMask(purpose, worldUBO.isFirstPerson > 0"
            "cacheUpdateMask(rayQueryPurpose(mainRay), worldUBO.isFirstPerson > 0)"
            "if (b != 0 && !rayAdvanceQuery(mainRay, mediumHistory)) break;")
        string(FIND "${WORLD_RGEN_TEXT}" "${REQUIRED_MASK}" MASK_INDEX)
        if(MASK_INDEX EQUAL -1)
            message(FATAL_ERROR "Particle queries bypass the shared channel policy: ${WORLD_RGEN}")
        endif()
    endforeach()
    string(FIND "${WORLD_RGEN_TEXT}" "raySetDirectImage(mainRay, false);" EARLY_TRANSPORT_INDEX)
    if(NOT EARLY_TRANSPORT_INDEX EQUAL -1)
        message(FATAL_ERROR "Camera cache training bypasses direct-image ownership: ${WORLD_RGEN}")
    endif()

endforeach()

message(STATUS "Particle world-geometry ray-mask contract verified")
