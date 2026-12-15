if(NOT DEFINED MCVR_SOURCE_DIR)
    message(FATAL_ERROR "MCVR_SOURCE_DIR is required")
endif()

set(DEFAULT_ROOT "${MCVR_SOURCE_DIR}/src/shader/world/ray_tracing/internal/default")
set(DEFAULT_CONFIG "${DEFAULT_ROOT}/configs.json")
set(VERTEX_GLSL "${MCVR_SOURCE_DIR}/src/shader/util/vertex.glsl")

set(REQUIRED_TEXT_FILES
    "${DEFAULT_CONFIG}"
    "${DEFAULT_ROOT}/world/text.rahit"
    "${DEFAULT_ROOT}/world/default.rahit"
    "${DEFAULT_ROOT}/world/shadow.rahit"
    "${VERTEX_GLSL}"
    "${DEFAULT_ROOT}/priority/background.rgen"
    "${DEFAULT_ROOT}/priority/priority.rgen"
    "${DEFAULT_ROOT}/priority/composite.comp"
    "${MCVR_SOURCE_DIR}/src/shader/util/priority_image.glsl"
    "${MCVR_SOURCE_DIR}/src/shader/util/priority_surface.glsl"
    "${MCVR_SOURCE_DIR}/src/core/render/modules/world/post_render/post_render_module.cpp"
    "${MCVR_SOURCE_DIR}/src/core/render/modules/world/post_render/post_render_module.hpp"
    "${MCVR_SOURCE_DIR}/src/core/render/modules/world/shader_pack/shader_pack.hpp")

foreach(required_file IN LISTS REQUIRED_TEXT_FILES)
    if(NOT EXISTS "${required_file}")
        message(FATAL_ERROR "Missing upstream text-routing source: ${required_file}")
    endif()
endforeach()

file(READ "${DEFAULT_CONFIG}" metadata_source)
file(READ "${MCVR_SOURCE_DIR}/src/core/world_pipeline/primary_hit_stage.cpp" groups_source)
file(READ "${MCVR_SOURCE_DIR}/src/core/world_pipeline/priority_stage.cpp" priority_source)
file(READ "${MCVR_SOURCE_DIR}/src/core/render/hit_groups.hpp" canonical_source)
set(config_source "${metadata_source}\n${groups_source}\n${priority_source}\n${canonical_source}")

foreach(required_marker IN ITEMS
        "\"priority_background\""
        "\"priority_geometry\""
        "\"priority_composite\""
        "priority/priority.rgen"
        "priority/background.rgen"
        "priority/composite.comp"
        "\"priority_outline\""
        "\"text\""
        "\"text_intensity\""
        "\"text_background\""
        text_background_see_through
        text_see_through
        text_intensity_see_through
        text_polygon_offset
        text_intensity_polygon_offset)
    string(FIND "${config_source}" "${required_marker}" marker_index)
    if(marker_index EQUAL -1)
        message(FATAL_ERROR "Missing upstream text marker: ${required_marker}")
    endif()
endforeach()

foreach(forbidden_marker IN ITEMS
        post_render_text
        post_render_name_tag_see_through
        post_render/render_text.vert
        post_render/render_text.frag
        "\"content\": \"name_tag_see_through\""
        "\"post_render_name_tag\""
        "\"content\": \"name_tag_normal\""
        text_non_occluding.rahit
        "\"post_render_text\"")
    string(FIND "${config_source}" "${forbidden_marker}" marker_index)
    if(NOT marker_index EQUAL -1)
        message(FATAL_ERROR "Local world-text hit-group override remains: ${forbidden_marker}")
    endif()
endforeach()

foreach(text_any_hit IN ITEMS "${DEFAULT_ROOT}/world/text.rahit")
    file(READ "${text_any_hit}" text_any_hit_source)
    set(coverage_sample "coverageSample(geometryBufferIndex, uint(gl_PrimitiveID), rayBounce(mainRay))")
    foreach(required_marker IN ITEMS lodWithObjectCone resolveTextTextureColor resolveSourceAlpha
            sourceDrawColour getSourceAlphaRule "alpha <= 0.0" "${coverage_sample}" ignoreIntersectionEXT)
        string(FIND "${text_any_hit_source}" "${required_marker}" marker_index)
        if(marker_index EQUAL -1)
            message(FATAL_ERROR "${text_any_hit} is missing upstream marker: ${required_marker}")
        endif()
    endforeach()
    foreach(forbidden_marker IN ITEMS "uv, 0.0, false" "alpha < 0.1")
        string(FIND "${text_any_hit_source}" "${forbidden_marker}" marker_index)
        if(NOT marker_index EQUAL -1)
            message(FATAL_ERROR "${text_any_hit} still contains a local glyph sampling override: ${forbidden_marker}")
        endif()
    endforeach()
endforeach()

foreach(default_any_hit IN ITEMS "${DEFAULT_ROOT}/world/default.rahit")
    file(READ "${default_any_hit}" default_any_hit_source)
    string(FIND "${default_any_hit_source}" "alphaLod = isCutoutAlphaMode" fixed_cutout_lod_index)
    if(NOT fixed_cutout_lod_index EQUAL -1)
        message(FATAL_ERROR "${default_any_hit} still forces base-level sampling for all cutout surfaces")
    endif()
endforeach()

file(READ "${VERTEX_GLSL}" vertex_source)
string(FIND "${vertex_source}" "TEXT_SURFACE_BIT" text_surface_bit_index)
if(NOT text_surface_bit_index EQUAL -1)
    message(FATAL_ERROR "Local TEXT_SURFACE_BIT remains in packed vertex data")
endif()

foreach(shadow_any_hit IN ITEMS "${DEFAULT_ROOT}/world/shadow.rahit")
    file(READ "${shadow_any_hit}" shadow_source)
    foreach(forbidden_marker IN ITEMS isTextSurface resolveTextCoverage)
        string(FIND "${shadow_source}" "${forbidden_marker}" marker_index)
        if(NOT marker_index EQUAL -1)
            message(FATAL_ERROR "${shadow_any_hit} still contains a local text-shadow branch: ${forbidden_marker}")
        endif()
    endforeach()
endforeach()

foreach(local_shader IN ITEMS "${DEFAULT_ROOT}/world/text.rchit")
    if(EXISTS "${local_shader}")
        message(FATAL_ERROR "Local text shader must not exist when following upstream: ${local_shader}")
    endif()
endforeach()

foreach(world_surface IN ITEMS "${DEFAULT_ROOT}/world/default.rchit")
    file(READ "${world_surface}" world_surface_source)
    foreach(required_marker IN ITEMS
            "isTextMode(alphaMode)"
            "resolveTextTextureColor"
            "bool usePbr = !textSurface"
            "specularValue = textureMap.specular >= 0 && usePbr ?"
            "textureMap.normal >= 0 && usePbr"
            "vec4 normalValue = vec4(0.5, 0.5, 1.0, 0.0)")
        string(FIND "${world_surface_source}" "${required_marker}" marker_index)
        if(marker_index EQUAL -1)
            message(FATAL_ERROR
                "World text does not default to a flat material in ${world_surface}: ${required_marker}")
        endif()
    endforeach()
endforeach()

file(READ
    "${MCVR_SOURCE_DIR}/src/core/render/modules/world/post_render/post_render_module.cpp"
    post_render_source)
file(READ
    "${MCVR_SOURCE_DIR}/src/core/render/modules/world/post_render/post_render_module.hpp"
    post_render_header)
file(READ
    "${MCVR_SOURCE_DIR}/src/core/render/modules/world/shader_pack/shader_pack.hpp"
    shader_pack_header)
set(native_source "${post_render_source}\n${post_render_header}\n${shader_pack_header}")

file(READ "${MCVR_SOURCE_DIR}/src/core/world_pipeline/primary_hit_stage.cpp" world_pt_source)
foreach(required_marker IN ITEMS
        "worldDir / \"text.rahit\""
        "groups.push_back({\"text\", defRchit, textRahit"
        "groups.push_back({\"text_background\", defRchit, textRahit"
        "if (isPriority) background[\"MCVR_PRIORITY_LAYER\"] = \"2\"")
    string(FIND "${world_pt_source}" "${required_marker}" marker_index)
    if(marker_index EQUAL -1)
        message(FATAL_ERROR "World path tracing is missing text hit-group routing: ${required_marker}")
    endif()
endforeach()

foreach(forbidden_native_marker IN ITEMS
        "Target::NameTagSeeThrough"
        nameTagSeeThroughPostFlag
        "Target::NameTagNormal"
        "Target::NameTag,"
        nameTagNormalPostFlag)
    string(FIND "${native_source}" "${forbidden_native_marker}" marker_index)
    if(NOT marker_index EQUAL -1)
        message(FATAL_ERROR "Unnecessary normal/name-tag post target remains: ${forbidden_native_marker}")
    endif()
endforeach()

file(READ "${MCVR_SOURCE_DIR}/src/shader/util/text_mode.glsl" text_mode_source)
foreach(text_mode_marker IN ITEMS
        "POST_TEXT_MODE_BACKGROUND = TEXT_BACKGROUND"
        "POST_TEXT_MODE_RGBA_POLYGON_OFFSET = TEXT_RGBA_POLYGON_OFFSET")
    string(FIND "${text_mode_source}" "${text_mode_marker}" marker_index)
    if(marker_index EQUAL -1)
        message(FATAL_ERROR "Text mode namespace is not isolated from material alpha modes: ${text_mode_marker}")
    endif()
endforeach()

foreach(packed_marker IN ITEMS
        "ALPHA_MODE_MASK = PACKED_ALPHA_MASK"
        "COORDINATE_SHIFT = PACKED_COORDINATE_SHIFT"
        "NO_HEIGHT_SURFACE_BIT = PACKED_NO_HEIGHT_BIT")
    string(FIND "${vertex_source}" "${packed_marker}" marker_index)
    if(marker_index EQUAL -1)
        message(FATAL_ERROR "Packed material field layout is missing widened alpha contract: ${packed_marker}")
    endif()
endforeach()

file(READ "${DEFAULT_ROOT}/priority/priority.rgen" priority_raygen_source)
foreach(priority_visibility_marker IN ITEMS
        "tracePriorityLayer("
        "origin = hitPosition + direction * 0.00001")
    string(FIND "${priority_raygen_source}" "${priority_visibility_marker}" marker_index)
    if(marker_index EQUAL -1)
        message(FATAL_ERROR
            "Priority geometry is missing camera-entity visibility contract: ${priority_visibility_marker}")
    endif()
endforeach()

foreach(forbidden_priority_marker IN ITEMS "imageLoad(firstHitDepthImage" hiddenByWorld worldDepth)
    string(FIND "${priority_raygen_source}" "${forbidden_priority_marker}" marker_index)
    if(NOT marker_index EQUAL -1)
        message(FATAL_ERROR
            "Priority geometry still depends on world occlusion: ${forbidden_priority_marker}")
    endif()
endforeach()

file(READ "${MCVR_SOURCE_DIR}/src/common/mapping.hpp" mapping_source)
foreach(priority_mask_marker IN ITEMS
        "#    define PRIORITY_MASK QUERY_PRIORITY")
    string(FIND "${mapping_source}" "${priority_mask_marker}" marker_index)
    if(marker_index EQUAL -1)
        message(FATAL_ERROR
            "Priority-only geometry is missing its isolated visibility mask: ${priority_mask_marker}")
    endif()
endforeach()

foreach(world_ray_source IN ITEMS "${DEFAULT_ROOT}/world/world_trace.glsl")
    file(READ "${world_ray_source}" world_ray_source_text)
    string(FIND "${world_ray_source_text}" "#include \"world_raygen_state.glsl\"" state_include)
    if(state_include EQUAL -1)
        message(FATAL_ERROR "Default world raygen must include the common ray state")
    endif()
    file(READ "${DEFAULT_ROOT}/world/world_raygen_state.glsl" state_source)
    string(APPEND world_ray_source_text "${state_source}")
    foreach(required_marker IN ITEMS
            "void preparePrimary"
            "void prepareSecondary"
            "receiverQueryMask(purpose, worldUBO.isFirstPerson > 0"
            "rayAdvanceQuery(")
        string(FIND "${world_ray_source_text}" "${required_marker}" marker_index)
        if(marker_index EQUAL -1)
            message(FATAL_ERROR
                "Physical priority geometry is missing from secondary rays: ${world_ray_source} ${required_marker}")
        endif()
    endforeach()
endforeach()

# Check actual Native registration and recording order instead of retired JSON graph text.
string(FIND "${groups_source}" "std::unordered_map<std::string, std::string> background;" background_start)
string(FIND "${groups_source}" "groups.push_back({\"transparent_only\"" background_end)
if(background_start LESS 0 OR background_end LESS background_start)
    message(FATAL_ERROR "Native priority text-background registration is missing")
endif()
math(EXPR background_length "${background_end} - ${background_start}")
string(SUBSTRING "${groups_source}" ${background_start} ${background_length} background_registration)
foreach(marker IN ITEMS
        "background[\"MCVR_PRIORITY_LAYER\"] = \"2\""
        "groups.push_back({\"text_background\", defRchit, textRahit, std::nullopt, std::move(background)})")
    string(FIND "${background_registration}" "${marker}" marker_index)
    if(marker_index EQUAL -1)
        message(FATAL_ERROR "Native normal name-tag background route changed: ${marker}")
    endif()
endforeach()
string(FIND "${priority_source}" "recordRtPass(backgroundPass_" background_index)
string(FIND "${priority_source}" "recordRtPass(geometryPass_" geometry_index)
string(FIND "${priority_source}" "GpuStageScope gpuScope(frame, \"priority_composite\")" composite_index)
if(background_index LESS 0 OR geometry_index LESS background_index OR composite_index LESS geometry_index)
    message(FATAL_ERROR "Native priority background/foreground/composition recording order changed")
endif()

foreach(priority_rgen IN ITEMS
        "${DEFAULT_ROOT}/priority/priority.rgen"
        "${DEFAULT_ROOT}/priority/background.rgen")
    file(READ "${priority_rgen}" priority_rgen_text)
    string(FIND "${priority_rgen_text}" "specularHitDepthImage, pixel, vec4(INF_DISTANCE)" bad_spec_depth_index)
    if(NOT bad_spec_depth_index EQUAL -1)
        message(FATAL_ERROR "Priority pass must not overwrite specularHitDepthImage with INF_DISTANCE: ${priority_rgen}")
    endif()
endforeach()

file(READ "${DEFAULT_ROOT}/priority/composite.comp" priority_composite_source)
foreach(required_marker IN ITEMS
        priorityBackgroundImage
        firstHitClearImage
        priorityCompositeImage
        "base.rgb * (1.0 - clamp(background.a"
        "composed * (1.0 - clamp(foreground.a")
    string(FIND "${priority_composite_source}" "${required_marker}" marker_index)
    if(marker_index EQUAL -1)
        message(FATAL_ERROR
            "Priority compositor is missing premultiplied ordered blending: ${required_marker}")
    endif()
endforeach()

file(READ "${MCVR_SOURCE_DIR}/../../versions/1.21.1-neoforge/src/main/java/com/radiance/adapter/vanilla/VanillaEmissionAdapter.java" emission_adapter)
foreach(marker IN ITEMS "Role.NAME_TAG" "!background" "RENDERTYPE_TEXT_BACKGROUND_SHADER" "RENDERTYPE_TEXT_BACKGROUND_SEE_THROUGH_SHADER")
    string(FIND "${emission_adapter}" "${marker}" marker_index)
    if(marker_index EQUAL -1)
        message(FATAL_ERROR "Name-tag glyph/background policy missing: ${marker}")
    endif()
endforeach()

file(READ "${MCVR_SOURCE_DIR}/src/common/render_abi.def" render_abi_source)
foreach(marker IN ITEMS
        "RENDER_ABI(QUERY_PRIORITY, 4u)"
        "RENDER_ABI(TEXT_BACKGROUND, 12u)"
        "RENDER_ABI(TEXT_RGBA_POLYGON_OFFSET, 19u)"
        "RENDER_ABI(PACKED_ALPHA_MASK, 31u)"
        "RENDER_ABI(PACKED_COORDINATE_SHIFT, 13u)"
        "RENDER_ABI(PACKED_NO_HEIGHT_BIT, 131072u)"
)
    string(FIND "${render_abi_source}" "${marker}" marker_index)
    if(marker_index EQUAL -1)
        message(FATAL_ERROR "Canonical ABI wire value changed: ${marker}")
    endif()
endforeach()
