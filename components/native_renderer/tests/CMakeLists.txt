if(MSVC)
    add_compile_options(/UNDEBUG)
else()
    add_compile_options(-UNDEBUG)
endif()

add_executable(mcvr_staging_ring_ranges_test staging_ring_ranges_test.cpp)
target_compile_features(mcvr_staging_ring_ranges_test PRIVATE cxx_std_23)
target_include_directories(mcvr_staging_ring_ranges_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.staging-ring-ranges COMMAND mcvr_staging_ring_ranges_test)
add_executable(mcvr_primary_relocations_test primary_relocations_test.cpp)
target_compile_features(mcvr_primary_relocations_test PRIVATE cxx_std_23)
target_include_directories(mcvr_primary_relocations_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.primary-relocations COMMAND mcvr_primary_relocations_test)
add_executable(mcvr_spaces_snapshot_test spaces_snapshot_test.cpp)
target_compile_features(mcvr_spaces_snapshot_test PRIVATE cxx_std_23)
target_include_directories(mcvr_spaces_snapshot_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.spaces-snapshot COMMAND mcvr_spaces_snapshot_test)
add_executable(mcvr_partitioned_scene_layout_test partitioned_scene_layout_test.cpp)
target_compile_features(mcvr_partitioned_scene_layout_test PRIVATE cxx_std_23)
target_include_directories(mcvr_partitioned_scene_layout_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.partitioned-scene-layout COMMAND mcvr_partitioned_scene_layout_test)

add_executable(mcvr_replay_hit_partitions_test replay_hit_partitions_test.cpp)
target_compile_features(mcvr_replay_hit_partitions_test PRIVATE cxx_std_23)
target_include_directories(mcvr_replay_hit_partitions_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(mcvr_replay_hit_partitions_test PRIVATE nlohmann_json::nlohmann_json)
add_test(NAME mcvr.replay-hit-partitions COMMAND mcvr_replay_hit_partitions_test)

add_executable(mcvr_model_partitions_test model_partitions_test.cpp)
target_compile_features(mcvr_model_partitions_test PRIVATE cxx_std_23)
target_include_directories(mcvr_model_partitions_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.model-partitions COMMAND mcvr_model_partitions_test)

add_executable(mcvr_contract_test contract_test.cpp)
add_executable(mcvr_display_profile_test display_profile_test.cpp)
target_compile_features(mcvr_display_profile_test PRIVATE cxx_std_23)
target_include_directories(mcvr_display_profile_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include")
add_test(NAME mcvr.display-profile COMMAND mcvr_display_profile_test)
add_executable(mcvr_material_palette_test material_palette_test.cpp)
target_compile_features(mcvr_material_palette_test PRIVATE cxx_std_23)
target_include_directories(mcvr_material_palette_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.material-palette COMMAND mcvr_material_palette_test)
add_executable(mcvr_scene_spaces_test scene_spaces_test.cpp)
target_compile_features(mcvr_scene_spaces_test PRIVATE cxx_std_23)
target_include_directories(mcvr_scene_spaces_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.scene-spaces COMMAND mcvr_scene_spaces_test)
add_executable(mcvr_scene_resource_release_test scene_resource_release_test.cpp)
target_compile_features(mcvr_scene_resource_release_test PRIVATE cxx_std_23)
target_include_directories(mcvr_scene_resource_release_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include")
add_test(NAME mcvr.scene-resource-release COMMAND mcvr_scene_resource_release_test)
add_executable(mcvr_overlay_buffer_reuse_test overlay_buffer_reuse_test.cpp)
target_compile_features(mcvr_overlay_buffer_reuse_test PRIVATE cxx_std_23)
target_include_directories(mcvr_overlay_buffer_reuse_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(mcvr_overlay_buffer_reuse_test PRIVATE Vulkan::Vulkan)
add_test(NAME mcvr.overlay-buffer-reuse COMMAND mcvr_overlay_buffer_reuse_test)

add_executable(mcvr_buffer_range_test buffer_range_test.cpp)
target_compile_features(mcvr_buffer_range_test PRIVATE cxx_std_23)
target_include_directories(mcvr_buffer_range_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include")
add_test(NAME mcvr.buffer-range COMMAND mcvr_buffer_range_test)
target_compile_features(mcvr_contract_test PRIVATE cxx_std_23)
target_include_directories(mcvr_contract_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src"
    "${MCVR_JNI_INCLUDE_DIR}"
    "${JNI_INCLUDE_DIRS}"
)
target_compile_definitions(mcvr_contract_test PRIVATE
    MCVR_EXPECTED_JNI_HEADER_COUNT=${MCVR_JNI_HEADER_COUNT}
)

add_test(NAME mcvr.contract COMMAND mcvr_contract_test)

add_executable(mcvr_line_geometry_test line_geometry_test.cpp)
target_compile_features(mcvr_line_geometry_test PRIVATE cxx_std_23)
target_include_directories(mcvr_line_geometry_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.line-geometry COMMAND mcvr_line_geometry_test)

add_executable(mcvr_frame_profile_test frame_profile_test.cpp)
target_compile_features(mcvr_frame_profile_test PRIVATE cxx_std_23)
target_include_directories(mcvr_frame_profile_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.frame-profile COMMAND mcvr_frame_profile_test)

find_package(Threads REQUIRED)
add_executable(mcvr_cpu_preparation_batch_test cpu_preparation_batch_test.cpp)
target_compile_features(mcvr_cpu_preparation_batch_test PRIVATE cxx_std_23)
target_compile_definitions(mcvr_cpu_preparation_batch_test PRIVATE VK_NO_PROTOTYPES)
target_include_directories(mcvr_cpu_preparation_batch_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include" "${VOLK_INCLUDE_DIR}"
    "${VMA_INCLUDE_DIR}" "${GLFW_INCLUDE_DIR}" "${GLM_INCLUDE_DIR}" "${STB_INCLUDE_DIR}")
target_link_libraries(mcvr_cpu_preparation_batch_test PRIVATE Threads::Threads)
add_test(NAME mcvr.cpu-preparation-batch COMMAND mcvr_cpu_preparation_batch_test)
set_tests_properties(mcvr.cpu-preparation-batch PROPERTIES TIMEOUT 30)

add_executable(mcvr_chunk_build_submission_test chunk_build_submission_test.cpp)
target_compile_features(mcvr_chunk_build_submission_test PRIVATE cxx_std_23)
target_include_directories(mcvr_chunk_build_submission_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.chunk-build-submission COMMAND mcvr_chunk_build_submission_test)
add_executable(mcvr_gpu_profile_test gpu_profile_test.cpp)
target_compile_features(mcvr_gpu_profile_test PRIVATE cxx_std_23)
target_compile_definitions(mcvr_gpu_profile_test PRIVATE VK_NO_PROTOTYPES)
target_include_directories(mcvr_gpu_profile_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include" "${VOLK_INCLUDE_DIR}")
add_test(NAME mcvr.gpu-profile COMMAND mcvr_gpu_profile_test)

add_executable(mcvr_texture_upload_region_test texture_upload_region_test.cpp)
target_compile_features(mcvr_texture_upload_region_test PRIVATE cxx_std_23)
target_include_directories(mcvr_texture_upload_region_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include")
add_test(NAME mcvr.texture-upload-region COMMAND mcvr_texture_upload_region_test)

add_executable(mcvr_submitted_geometry_cache_test submitted_geometry_cache_test.cpp)
target_compile_features(mcvr_submitted_geometry_cache_test PRIVATE cxx_std_23)
target_include_directories(mcvr_submitted_geometry_cache_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.submitted-geometry-cache COMMAND mcvr_submitted_geometry_cache_test)

add_executable(mcvr_compact_pbr_source_test compact_pbr_source_test.cpp)
target_compile_features(mcvr_compact_pbr_source_test PRIVATE cxx_std_23)
target_compile_definitions(mcvr_compact_pbr_source_test PRIVATE VK_NO_PROTOTYPES)
target_include_directories(mcvr_compact_pbr_source_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include" "${VOLK_INCLUDE_DIR}"
    "${VMA_INCLUDE_DIR}" "${GLFW_INCLUDE_DIR}" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.compact-pbr-source COMMAND mcvr_compact_pbr_source_test)

add_executable(mcvr_entity_direct_input_test entity_direct_input_test.cpp)
target_compile_features(mcvr_entity_direct_input_test PRIVATE cxx_std_23)
target_compile_definitions(mcvr_entity_direct_input_test PRIVATE VK_NO_PROTOTYPES)
target_include_directories(mcvr_entity_direct_input_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include" "${VOLK_INCLUDE_DIR}"
    "${VMA_INCLUDE_DIR}" "${GLFW_INCLUDE_DIR}" "${GLM_INCLUDE_DIR}" "${STB_INCLUDE_DIR}")
add_test(NAME mcvr.entity-direct-input COMMAND mcvr_entity_direct_input_test)

add_executable(mcvr_entity_vertex_packing_test entity_vertex_packing_test.cpp
    "${PROJECT_SOURCE_DIR}/src/core/vulkan/vertex.cpp")
target_compile_features(mcvr_entity_vertex_packing_test PRIVATE cxx_std_23)
target_compile_definitions(mcvr_entity_vertex_packing_test PRIVATE VK_NO_PROTOTYPES)
target_include_directories(mcvr_entity_vertex_packing_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include" "${VOLK_INCLUDE_DIR}"
    "${VMA_INCLUDE_DIR}" "${GLFW_INCLUDE_DIR}" "${GLM_INCLUDE_DIR}" "${STB_INCLUDE_DIR}" "${SHADERC_INCLUDE_DIR}")
if(MSVC)
    target_compile_options(mcvr_entity_vertex_packing_test PRIVATE /utf-8)
endif()
add_test(NAME mcvr.entity-vertex-packing COMMAND mcvr_entity_vertex_packing_test)

add_executable(mcvr_entity_conversion_gpu_test entity_conversion_gpu_test.cpp
    "${PROJECT_SOURCE_DIR}/src/core/vulkan/vertex.cpp")
target_compile_features(mcvr_entity_conversion_gpu_test PRIVATE cxx_std_23)
target_compile_definitions(mcvr_entity_conversion_gpu_test PRIVATE VK_NO_PROTOTYPES)
target_include_directories(mcvr_entity_conversion_gpu_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${VMA_INCLUDE_DIR}" "${GLFW_INCLUDE_DIR}" "${GLM_INCLUDE_DIR}" "${STB_INCLUDE_DIR}")
target_link_libraries(mcvr_entity_conversion_gpu_test PRIVATE volk::volk)
add_dependencies(mcvr_entity_conversion_gpu_test shaders)
add_test(NAME mcvr.entity-conversion-gpu COMMAND mcvr_entity_conversion_gpu_test
    "${PROJECT_BINARY_DIR}/src/shader/shaders/world/entity_convert_comp.spv")
set_tests_properties(mcvr.entity-conversion-gpu PROPERTIES SKIP_RETURN_CODE 77)

add_executable(mcvr_instancing_contract_test instancing_contract_test.cpp)
target_compile_features(mcvr_instancing_contract_test PRIVATE cxx_std_23)
target_include_directories(mcvr_instancing_contract_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.instancing-contract COMMAND mcvr_instancing_contract_test)

add_executable(mcvr_framebuffer_readback_contract_test framebuffer_readback_contract_test.cpp)
target_compile_features(mcvr_framebuffer_readback_contract_test PRIVATE cxx_std_23)
target_include_directories(mcvr_framebuffer_readback_contract_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.framebuffer-readback-contract COMMAND mcvr_framebuffer_readback_contract_test)

add_executable(mcvr_pipeline_cache_header_test pipeline_cache_header_test.cpp)
target_compile_features(mcvr_pipeline_cache_header_test PRIVATE cxx_std_23)
target_include_directories(mcvr_pipeline_cache_header_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include"
)
add_test(NAME mcvr.pipeline-cache-header COMMAND mcvr_pipeline_cache_header_test)

add_executable(mcvr_framebuffer_contract_test framebuffer_contract_test.cpp)
target_compile_features(mcvr_framebuffer_contract_test PRIVATE cxx_std_23)
target_compile_definitions(mcvr_framebuffer_contract_test PRIVATE VK_NO_PROTOTYPES)
target_include_directories(mcvr_framebuffer_contract_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include"
    "${VOLK_INCLUDE_DIR}"
    "${VMA_INCLUDE_DIR}"
    "${GLFW_INCLUDE_DIR}"
    "${GLM_INCLUDE_DIR}"
    "${STB_INCLUDE_DIR}"
)
add_test(NAME mcvr.framebuffer-contract COMMAND mcvr_framebuffer_contract_test)

find_package(Vulkan REQUIRED)
find_program(MCVR_TEST_GLSLANG NAMES glslangValidator HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)
find_program(MCVR_TEST_GLSLC NAMES glslc HINTS "$ENV{VULKAN_SDK}/Bin" NO_CACHE REQUIRED)
find_program(MCVR_TEST_SPIRV_VAL NAMES spirv-val HINTS "$ENV{VULKAN_SDK}/Bin" NO_CACHE REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(MCVR_TESSELLATION_TEST_SPIRV)
foreach(STAGE IN ITEMS vert tesc tese frag)
    set(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/tessellation_patch.${STAGE}")
    set(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/shaders/tessellation_patch_${STAGE}.spv")
    add_custom_command(OUTPUT "${OUTPUT}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND "${MCVR_TEST_GLSLANG}" -V "${SOURCE}" --target-env vulkan1.2 -o "${OUTPUT}"
        DEPENDS "${SOURCE}" VERBATIM)
    list(APPEND MCVR_TESSELLATION_TEST_SPIRV "${OUTPUT}")
endforeach()
add_custom_target(mcvr_tessellation_test_shaders DEPENDS ${MCVR_TESSELLATION_TEST_SPIRV})
add_executable(mcvr_tessellation_gpu_test tessellation_gpu_test.cpp)
target_compile_features(mcvr_tessellation_gpu_test PRIVATE cxx_std_23)
target_link_libraries(mcvr_tessellation_gpu_test PRIVATE Vulkan::Vulkan)
add_dependencies(mcvr_tessellation_gpu_test mcvr_tessellation_test_shaders)
add_test(NAME mcvr.tessellation-gpu COMMAND mcvr_tessellation_gpu_test ${MCVR_TESSELLATION_TEST_SPIRV})
set_tests_properties(mcvr.tessellation-gpu PROPERTIES SKIP_RETURN_CODE 77)
foreach(STAGE IN ITEMS vert frag)
    set(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/custom_vertex_array.${STAGE}")
    set(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/shaders/custom_vertex_array_${STAGE}.spv")
    add_custom_command(OUTPUT "${OUTPUT}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND "${MCVR_TEST_GLSLANG}" -V "${SOURCE}" --target-env vulkan1.2 -o "${OUTPUT}"
        DEPENDS "${SOURCE}" VERBATIM)
    list(APPEND MCVR_CUSTOM_VERTEX_ARRAY_TEST_SPIRV "${OUTPUT}")
endforeach()
add_custom_target(mcvr_custom_vertex_array_test_shaders DEPENDS ${MCVR_CUSTOM_VERTEX_ARRAY_TEST_SPIRV})
add_executable(mcvr_custom_vertex_array_gpu_test custom_vertex_array_gpu_test.cpp)
target_compile_features(mcvr_custom_vertex_array_gpu_test PRIVATE cxx_std_23)
target_link_libraries(mcvr_custom_vertex_array_gpu_test PRIVATE Vulkan::Vulkan)
add_dependencies(mcvr_custom_vertex_array_gpu_test mcvr_custom_vertex_array_test_shaders)
add_test(NAME mcvr.custom-vertex-array-gpu COMMAND mcvr_custom_vertex_array_gpu_test ${MCVR_CUSTOM_VERTEX_ARRAY_TEST_SPIRV})
set_tests_properties(mcvr.custom-vertex-array-gpu PROPERTIES SKIP_RETURN_CODE 77)

add_executable(mcvr_exposure_gpu_test exposure_gpu_test.cpp)
target_compile_features(mcvr_exposure_gpu_test PRIVATE cxx_std_23)
target_link_libraries(mcvr_exposure_gpu_test PRIVATE Vulkan::Vulkan)
if(TARGET shaders)
    add_dependencies(mcvr_exposure_gpu_test shaders)
endif()
add_test(NAME mcvr.exposure-gpu
    COMMAND mcvr_exposure_gpu_test
        "${PROJECT_BINARY_DIR}/src/shader/shaders/world/tone_mapping/exposure_comp.spv"
)
set_tests_properties(mcvr.exposure-gpu PROPERTIES SKIP_RETURN_CODE 77)

add_executable(mcvr_framebuffer_gpu_test framebuffer_gpu_test.cpp)
target_compile_features(mcvr_framebuffer_gpu_test PRIVATE cxx_std_23)
target_include_directories(mcvr_framebuffer_gpu_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
target_link_libraries(mcvr_framebuffer_gpu_test PRIVATE Vulkan::Vulkan)

# Explicitly parameterized spring replay uses saved ignored-run inputs; it is
# deliberately not registered as a default CTest that needs this host's files.
add_executable(mcvr_spring_raster_gpu_test spring_raster_gpu_test.cpp
    "${PROJECT_SOURCE_DIR}/src/core/render/vertex_formats.cpp")
target_compile_features(mcvr_spring_raster_gpu_test PRIVATE cxx_std_23)
if(MSVC)
    target_compile_options(mcvr_spring_raster_gpu_test PRIVATE /utf-8)
endif()
target_include_directories(mcvr_spring_raster_gpu_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${VOLK_INCLUDE_DIR}" "${VMA_INCLUDE_DIR}" "${GLFW_INCLUDE_DIR}" "${GLM_INCLUDE_DIR}"
    "${STB_INCLUDE_DIR}")
target_link_libraries(mcvr_spring_raster_gpu_test PRIVATE volk::volk)
option(SPRING_RASTER_RENDERDOC_CAPTURE "Enable installed RenderDoc API only for spring raster test" OFF)
set(SPRING_RASTER_RENDERDOC_INCLUDE_DIR "" CACHE PATH "Installed RenderDoc API header directory")
if(SPRING_RASTER_RENDERDOC_CAPTURE)
    if(NOT EXISTS "${SPRING_RASTER_RENDERDOC_INCLUDE_DIR}/renderdoc_app.h")
        message(FATAL_ERROR "Spring raster RenderDoc test requires explicit installed renderdoc_app.h")
    endif()
    target_include_directories(mcvr_spring_raster_gpu_test PRIVATE "${SPRING_RASTER_RENDERDOC_INCLUDE_DIR}")
    target_compile_definitions(mcvr_spring_raster_gpu_test PRIVATE SPRING_RASTER_RENDERDOC_CAPTURE=1)
endif()
if(TARGET shaders)
    add_dependencies(mcvr_framebuffer_gpu_test shaders)
endif()
add_test(NAME mcvr.framebuffer-gpu
    COMMAND mcvr_framebuffer_gpu_test
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_vert.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_frag.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_2_frag.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/main_depth_frag.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/framebuffer_depth_blit_frag.spv"
)
set_tests_properties(mcvr.framebuffer-gpu PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME mcvr.fg-slot-isolation-gpu
    COMMAND mcvr_framebuffer_gpu_test
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_vert.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_frag.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_2_frag.spv"
        --slot-isolation unused)
set_tests_properties(mcvr.fg-slot-isolation-gpu PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)
add_test(NAME mcvr.post-color-sync-gpu
    COMMAND mcvr_framebuffer_gpu_test
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_vert.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_frag.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_2_frag.spv"
        --post-sync unused
)
set_tests_properties(mcvr.post-color-sync-gpu PROPERTIES SKIP_RETURN_CODE 77)

add_test(NAME mcvr.jni-coverage
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_JNI_INCLUDE_DIR=${MCVR_JNI_INCLUDE_DIR}
        -DMCVR_MIDDLEWARE_DIR=${PROJECT_SOURCE_DIR}/src/core/middleware
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_jni_coverage.cmake
)
add_test(NAME mcvr.queue-quiescence-contract
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/verify_queue_quiescence.py ${PROJECT_SOURCE_DIR}
)
add_test(NAME mcvr.persistent-buffer-ownership-contract
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/verify_persistent_buffer_ownership.py ${PROJECT_SOURCE_DIR}
)
add_test(NAME mcvr.vulkan-spec-hygiene
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/verify_vulkan_spec_hygiene.py
        --root ${PROJECT_SOURCE_DIR}/../..
)
add_test(NAME mcvr.shaders
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SHADER_DIR=${PROJECT_BINARY_DIR}/src/shader/shaders
        -DMCVR_INSTALL_DIR=${MCVR_INSTALL_LIB_DIR}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -DMCVR_HOT_SHADER_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/hot-path-spirv
        -DMCVR_TEST_GLSLC=${MCVR_TEST_GLSLC}
        -DMCVR_TEST_SPIRV_VAL=${MCVR_TEST_SPIRV_VAL}
        -DMCVR_TEST_PYTHON=${Python3_EXECUTABLE}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_shaders.cmake
)
add_test(NAME mcvr.borrowed-window
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_borrowed_window_contract.cmake
)
add_test(NAME mcvr.world-text-contract
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_world_text_contract.cmake
)
add_test(NAME mcvr.glint-contract
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_glint_contract.cmake
)
add_test(NAME mcvr.emissive-overlay-contract
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_emissive_overlay_contract.cmake
)
add_test(NAME mcvr.vanilla-effects-contract
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_vanilla_effects_contract.cmake
)
add_test(NAME mcvr.dlss-resource-contract
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_dlss_resource_contract.cmake
)
add_test(NAME mcvr.texture-lifecycle-contract
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_texture_lifecycle_contract.cmake
)
add_test(NAME mcvr.transparency-semantics-contract
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -DMCVR_JNI_INCLUDE_DIR=${MCVR_JNI_INCLUDE_DIR}
        -DRADIANCE_TARGET_DIR=${RADIANCE_TARGET_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_transparency_semantics_contract.cmake
)
add_test(NAME mcvr.particle-world-geometry-contract
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_particle_world_geometry_contract.cmake
)
add_test(NAME mcvr.entity-line-safety-contract
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_entity_line_safety_contract.cmake
)
add_test(NAME mcvr.native-image-upload-contract
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -DMCVR_JNI_INCLUDE_DIR=${MCVR_JNI_INCLUDE_DIR}
        -DRADIANCE_TARGET_DIR=${RADIANCE_TARGET_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_native_image_upload_contract.cmake
)
add_test(NAME mcvr.resource-reload-contract
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -DMCVR_JNI_INCLUDE_DIR=${MCVR_JNI_INCLUDE_DIR}
        -DRADIANCE_TARGET_DIR=${RADIANCE_TARGET_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_resource_reload_contract.cmake
)

add_executable(mcvr_world_mesh_contract_test world_mesh_contract_test.cpp)
target_compile_features(mcvr_world_mesh_contract_test PRIVATE cxx_std_23)
target_include_directories(mcvr_world_mesh_contract_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include"
    "${MCVR_JNI_INCLUDE_DIR}" "${JNI_INCLUDE_DIRS}")
add_test(NAME mcvr.world-mesh-contract COMMAND mcvr_world_mesh_contract_test)

# These executables use runtime assert() contracts; Release must execute them too.
foreach(CONTRACT_TARGET IN ITEMS mcvr_contract_test mcvr_pipeline_cache_header_test
        mcvr_framebuffer_contract_test mcvr_world_mesh_contract_test)
    if(TARGET ${CONTRACT_TARGET})
        if(MSVC)
            target_compile_options(${CONTRACT_TARGET} PRIVATE /UNDEBUG)
        else()
            target_compile_options(${CONTRACT_TARGET} PRIVATE -UNDEBUG)
        endif()
    endif()
endforeach()

add_executable(mcvr_scene_scope_test scene_scope_test.cpp)
target_compile_features(mcvr_scene_scope_test PRIVATE cxx_std_23)
target_include_directories(mcvr_scene_scope_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.scene-scope COMMAND mcvr_scene_scope_test)
add_executable(mcvr_scene_camera_test scene_camera_test.cpp)
target_compile_features(mcvr_scene_camera_test PRIVATE cxx_std_23)
target_include_directories(mcvr_scene_camera_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.scene-camera COMMAND mcvr_scene_camera_test)

add_executable(mcvr_scene_space_test scene_space_test.cpp)
target_compile_features(mcvr_scene_space_test PRIVATE cxx_std_23)
target_include_directories(mcvr_scene_space_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}" "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include")
add_test(NAME mcvr.scene-space COMMAND mcvr_scene_space_test)

add_executable(mcvr_ui_coverage_contract_test ui_coverage_contract_test.cpp)
target_link_libraries(mcvr_ui_coverage_contract_test PRIVATE Vulkan::Vulkan)
target_compile_features(mcvr_ui_coverage_contract_test PRIVATE cxx_std_23)
target_include_directories(mcvr_ui_coverage_contract_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.ui-coverage-contract COMMAND mcvr_ui_coverage_contract_test)

add_executable(mcvr_ponder_budget_test ponder_budget_test.cpp)
target_compile_features(mcvr_ponder_budget_test PRIVATE cxx_std_23)
target_include_directories(mcvr_ponder_budget_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.ponder-budget COMMAND mcvr_ponder_budget_test)

add_executable(mcvr_texture_name_pool_test texture_name_pool_test.cpp)
target_compile_features(mcvr_texture_name_pool_test PRIVATE cxx_std_23)
target_include_directories(mcvr_texture_name_pool_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.texture-name-pool COMMAND mcvr_texture_name_pool_test)

add_executable(mcvr_texture_binding_snapshots_test texture_binding_snapshots_test.cpp)
target_compile_features(mcvr_texture_binding_snapshots_test PRIVATE cxx_std_23)
target_include_directories(mcvr_texture_binding_snapshots_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.texture-binding-snapshots COMMAND mcvr_texture_binding_snapshots_test)

add_executable(mcvr_sampler_update_test sampler_update_test.cpp)
target_compile_features(mcvr_sampler_update_test PRIVATE cxx_std_23)
target_include_directories(mcvr_sampler_update_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.sampler-update COMMAND mcvr_sampler_update_test)

add_executable(mcvr_upload_staging_budget_test upload_staging_budget_test.cpp)
target_compile_features(mcvr_upload_staging_budget_test PRIVATE cxx_std_23)
target_include_directories(mcvr_upload_staging_budget_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.upload-staging-budget COMMAND mcvr_upload_staging_budget_test)

add_executable(mcvr_device_loss_trace_test device_loss_trace_test.cpp)
target_include_directories(mcvr_device_loss_trace_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include"
)
add_test(NAME mcvr.device-loss-trace COMMAND mcvr_device_loss_trace_test)
set_tests_properties(mcvr.device-loss-trace PROPERTIES ENVIRONMENT "MCVR_DEVICE_LOSS_TRACE=1;MCVR_AS_MEMBERSHIP_TRACE=1")
add_test(NAME mcvr.device-loss-trace-light COMMAND mcvr_device_loss_trace_test)
set_tests_properties(mcvr.device-loss-trace-light PROPERTIES ENVIRONMENT "MCVR_DEVICE_LOSS_TRACE=1;MCVR_AS_MEMBERSHIP_TRACE=0")

add_executable(mcvr_failure_state_contract_test failure_state_contract_test.cpp)
target_compile_features(mcvr_failure_state_contract_test PRIVATE cxx_std_23)
target_include_directories(mcvr_failure_state_contract_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include"
)
target_compile_definitions(mcvr_failure_state_contract_test PRIVATE
    MCVR_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
add_test(NAME mcvr.camera-ray-contract
    COMMAND ${CMAKE_COMMAND}
        -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_camera_ray_contract.cmake
)
add_executable(mcvr_external_chunk_handle_test external_chunk_handle_test.cpp)
target_compile_features(mcvr_external_chunk_handle_test PRIVATE cxx_std_23)
target_include_directories(mcvr_external_chunk_handle_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.external-chunk-handle COMMAND mcvr_external_chunk_handle_test)
add_test(NAME mcvr.failure-state-contract COMMAND mcvr_failure_state_contract_test)
if(MSVC)
    target_compile_options(mcvr_failure_state_contract_test PRIVATE /UNDEBUG)
else()
    target_compile_options(mcvr_failure_state_contract_test PRIVATE -UNDEBUG)
endif()

if(WIN32)
    add_executable(mcvr_streamline_probe EXCLUDE_FROM_ALL streamline_probe.cpp
        "${PROJECT_SOURCE_DIR}/src/core/render/streamline_runtime.cpp")
    target_link_libraries(mcvr_streamline_probe PRIVATE volk::volk dbghelp)
    target_compile_definitions(mcvr_streamline_probe PRIVATE VK_NO_PROTOTYPES NOMINMAX WIN32_LEAN_AND_MEAN)
    target_include_directories(mcvr_streamline_probe PRIVATE "${MCVR_STREAMLINE_INCLUDE_DIR}"
        "${GLM_INCLUDE_DIR}" "${VMA_INCLUDE_DIR}" "${GLFW_INCLUDE_DIR}" "${VOLK_INCLUDE_DIR}" "${STB_INCLUDE_DIR}")
endif()

add_executable(mcvr_ui_frame_batch_test ui_frame_batch_test.cpp)
target_compile_features(mcvr_ui_frame_batch_test PRIVATE cxx_std_23)
target_include_directories(mcvr_ui_frame_batch_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.ui-frame-batch COMMAND mcvr_ui_frame_batch_test)

add_executable(mcvr_pending_uploads_test pending_uploads_test.cpp)
target_compile_features(mcvr_pending_uploads_test PRIVATE cxx_std_23)
target_include_directories(mcvr_pending_uploads_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include")
add_test(NAME mcvr.pending-uploads COMMAND mcvr_pending_uploads_test)

add_executable(mcvr_persistent_write_batch_test persistent_write_batch_test.cpp)
target_compile_features(mcvr_persistent_write_batch_test PRIVATE cxx_std_23)
target_include_directories(mcvr_persistent_write_batch_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.persistent-write-batch COMMAND mcvr_persistent_write_batch_test)

add_executable(mcvr_ui_geometry_cache_test ui_geometry_cache_test.cpp)
target_compile_features(mcvr_ui_geometry_cache_test PRIVATE cxx_std_23)
target_include_directories(mcvr_ui_geometry_cache_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.ui-geometry-cache COMMAND mcvr_ui_geometry_cache_test)

add_test(NAME mcvr.fg-ui-gpu
    COMMAND mcvr_framebuffer_gpu_test
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_vert.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_frag.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_2_frag.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/main_depth_frag.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/framebuffer_depth_blit_frag.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/world/upscaler/dlss_ui_coverage_comp.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/world/upscaler/fg_hudless_blur_comp.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/world/upscaler/dlss_ui_reset_comp.spv"
        "${PROJECT_BINARY_DIR}/src/shader/shaders/world/upscaler/fg_hudless_weight_comp.spv"
)
set_tests_properties(mcvr.fg-ui-gpu PROPERTIES SKIP_RETURN_CODE 77)

set(EXECUTION_PROBE_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/execution_probe.spv")
add_custom_command(OUTPUT "${EXECUTION_PROBE_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/execution_probe.comp"
        --target-env vulkan1.2 -o "${EXECUTION_PROBE_SPIRV}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/execution_probe.comp" VERBATIM)
add_custom_target(mcvr_execution_probe_shader DEPENDS "${EXECUTION_PROBE_SPIRV}")
add_dependencies(mcvr_framebuffer_gpu_test mcvr_execution_probe_shader)
add_test(NAME mcvr.execution-buffer-gpu COMMAND mcvr_framebuffer_gpu_test
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_vert.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_frag.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_2_frag.spv"
    --execution "${EXECUTION_PROBE_SPIRV}")
set_tests_properties(mcvr.execution-buffer-gpu PROPERTIES SKIP_RETURN_CODE 77)

add_executable(mcvr_streamline_evaluate_result_test streamline_evaluate_result_test.cpp)
target_compile_features(mcvr_streamline_evaluate_result_test PRIVATE cxx_std_23)
target_include_directories(mcvr_streamline_evaluate_result_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src" "${MCVR_STREAMLINE_INCLUDE_DIR}")
add_test(NAME mcvr.streamline-evaluate-result COMMAND mcvr_streamline_evaluate_result_test)

add_executable(mcvr_material_faces_test material_faces_test.cpp)
target_compile_features(mcvr_material_faces_test PRIVATE cxx_std_23)
target_include_directories(mcvr_material_faces_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include")
add_test(NAME mcvr.material-faces COMMAND mcvr_material_faces_test)
add_executable(mcvr_query_policy_test query_policy_test.cpp)
target_compile_features(mcvr_query_policy_test PRIVATE cxx_std_23)
target_include_directories(mcvr_query_policy_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/third_party/glm")
add_test(NAME mcvr.query-policy COMMAND mcvr_query_policy_test)

set(MATERIAL_FACES_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/material_faces.spv")
add_custom_command(OUTPUT "${MATERIAL_FACES_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/material_faces.comp"
        "-I${PROJECT_SOURCE_DIR}/src/shader" "-I${PROJECT_SOURCE_DIR}/src" --target-env vulkan1.2 -o "${MATERIAL_FACES_SPIRV}"
    DEPENDS shaders/material_faces.comp "${PROJECT_SOURCE_DIR}/src/shader/util/material_faces.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/source_draw_colour.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/ui_primary_visibility.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/ray_origin.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/opaque_receiver.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/water_clip.glsl"
        "${PROJECT_SOURCE_DIR}/src/common/query_policy.hpp" VERBATIM)
add_executable(mcvr_material_faces_gpu_test material_faces_gpu_test.cpp "${MATERIAL_FACES_SPIRV}")
target_compile_features(mcvr_material_faces_gpu_test PRIVATE cxx_std_23)
target_compile_definitions(mcvr_material_faces_gpu_test PRIVATE VK_NO_PROTOTYPES)
target_include_directories(mcvr_material_faces_gpu_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
target_link_libraries(mcvr_material_faces_gpu_test PRIVATE volk::volk)
add_test(NAME mcvr.material-faces-gpu COMMAND mcvr_material_faces_gpu_test "${MATERIAL_FACES_SPIRV}")
set_tests_properties(mcvr.material-faces-gpu PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME mcvr.query-policy-gpu COMMAND mcvr_material_faces_gpu_test "${MATERIAL_FACES_SPIRV}" --query-policy)
set_tests_properties(mcvr.query-policy-gpu PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

find_program(MCVR_TEST_PYTHON NAMES python python3 REQUIRED)
set(QUERY_CONTINUATION_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/shaders/query_continuation.comp")
set(QUERY_CONTINUATION_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/query_continuation.spv")
set(QUERY_CONTINUATION_GENERATOR "${PROJECT_SOURCE_DIR}/../render_diagnostics/benchmark/query_continuation_fixture.py")
set(QUERY_CONTINUATION_WORLD "${PROJECT_SOURCE_DIR}/src/shader/world/ray_tracing/internal/default/world/world_trace.glsl")
set(QUERY_CONTINUATION_BRANCH "${PROJECT_SOURCE_DIR}/src/shader/world/ray_tracing/internal/default/world/transparent_branch.glsl")
add_custom_command(OUTPUT "${QUERY_CONTINUATION_SOURCE}"
    COMMAND "${MCVR_TEST_PYTHON}" "${QUERY_CONTINUATION_GENERATOR}" "${QUERY_CONTINUATION_WORLD}"
        "${QUERY_CONTINUATION_BRANCH}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/query_continuation.comp" "${QUERY_CONTINUATION_SOURCE}"
    DEPENDS "${QUERY_CONTINUATION_GENERATOR}" "${QUERY_CONTINUATION_WORLD}" "${QUERY_CONTINUATION_BRANCH}"
        shaders/query_continuation.comp VERBATIM)
add_custom_command(OUTPUT "${QUERY_CONTINUATION_SPIRV}"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${QUERY_CONTINUATION_SOURCE}"
        "-I${PROJECT_SOURCE_DIR}/src/shader" "-I${PROJECT_SOURCE_DIR}/src" --target-env vulkan1.2 -o "${QUERY_CONTINUATION_SPIRV}"
    DEPENDS "${QUERY_CONTINUATION_SOURCE}" "${PROJECT_SOURCE_DIR}/src/shader/util/priority_image.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/dielectric.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/ray_medium.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/ray.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/imaging_trace.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/imaging_distance.glsl"
        "${PROJECT_SOURCE_DIR}/src/common/query_policy.hpp" VERBATIM)
add_custom_target(mcvr_query_continuation_shader DEPENDS "${QUERY_CONTINUATION_SPIRV}")
add_dependencies(mcvr_material_faces_gpu_test mcvr_query_continuation_shader)
add_test(NAME mcvr.query-continuation-gpu COMMAND mcvr_material_faces_gpu_test "${QUERY_CONTINUATION_SPIRV}" --continuation)
set_tests_properties(mcvr.query-continuation-gpu PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

set(SPRING_MATERIAL_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/spring_material.spv")
add_custom_command(OUTPUT "${SPRING_MATERIAL_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/spring_material.comp"
        "-I${PROJECT_SOURCE_DIR}/src/shader" "-I${PROJECT_SOURCE_DIR}/src" --target-env vulkan1.2 -o "${SPRING_MATERIAL_SPIRV}"
    DEPENDS "${PROJECT_SOURCE_DIR}/src/common/render_abi.hpp" "${PROJECT_SOURCE_DIR}/src/common/render_abi.def"
        shaders/spring_material.comp
        "${PROJECT_SOURCE_DIR}/src/shader/util/vertex_shading_normal.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/vertex_shading_cache.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/alpha_mode.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/surface_overlay.glsl" VERBATIM)
add_executable(mcvr_spring_material_gpu_test spring_material_gpu_test.cpp "${SPRING_MATERIAL_SPIRV}")
target_compile_features(mcvr_spring_material_gpu_test PRIVATE cxx_std_23)
target_compile_definitions(mcvr_spring_material_gpu_test PRIVATE VK_NO_PROTOTYPES)
target_include_directories(mcvr_spring_material_gpu_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/glm")
target_link_libraries(mcvr_spring_material_gpu_test PRIVATE volk::volk)
add_test(NAME mcvr.spring-material-gpu COMMAND mcvr_spring_material_gpu_test "${SPRING_MATERIAL_SPIRV}")
set_tests_properties(mcvr.spring-material-gpu PROPERTIES SKIP_RETURN_CODE 77)

add_executable(mcvr_chunk_scheduling_test chunk_scheduling_test.cpp)
target_compile_features(mcvr_chunk_scheduling_test PRIVATE cxx_std_23)
target_include_directories(mcvr_chunk_scheduling_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.chunk-scheduling COMMAND mcvr_chunk_scheduling_test)

add_executable(mcvr_chunk_trace_test chunk_trace_test.cpp)
target_compile_features(mcvr_chunk_trace_test PRIVATE cxx_std_23)
target_include_directories(mcvr_chunk_trace_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.chunk-trace-disabled COMMAND mcvr_chunk_trace_test)
set_tests_properties(mcvr.chunk-trace-disabled PROPERTIES ENVIRONMENT "RADIANCE_CHUNK_TRACE=0")
add_test(NAME mcvr.chunk-trace-enabled COMMAND mcvr_chunk_trace_test)
set_tests_properties(mcvr.chunk-trace-enabled PROPERTIES ENVIRONMENT "RADIANCE_CHUNK_TRACE=1")

set(PREVIEW_COVERAGE_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/preview_coverage.spv")
add_custom_command(OUTPUT "${PREVIEW_COVERAGE_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/preview_coverage.comp"
        --target-env vulkan1.2 -o "${PREVIEW_COVERAGE_SPIRV}"
    DEPENDS shaders/preview_coverage.comp VERBATIM)
add_custom_target(mcvr_preview_coverage_shader DEPENDS "${PREVIEW_COVERAGE_SPIRV}")
add_dependencies(mcvr_framebuffer_gpu_test mcvr_preview_coverage_shader)
add_test(NAME mcvr.ponder-coverage-gpu COMMAND mcvr_framebuffer_gpu_test
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_vert.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_frag.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_2_frag.spv"
    --ponder-coverage "${PREVIEW_COVERAGE_SPIRV}")
set_tests_properties(mcvr.ponder-coverage-gpu PROPERTIES SKIP_RETURN_CODE 77)

add_executable(mcvr_ui_history_retirement_test ui_history_retirement_test.cpp)
target_compile_features(mcvr_ui_history_retirement_test PRIVATE cxx_std_23)
target_include_directories(mcvr_ui_history_retirement_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.ui-history-retirement COMMAND mcvr_ui_history_retirement_test)

add_executable(mcvr_deferred_frame_commands_test deferred_frame_commands_test.cpp)
target_compile_features(mcvr_deferred_frame_commands_test PRIVATE cxx_std_23)
target_include_directories(mcvr_deferred_frame_commands_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.deferred-frame-commands COMMAND mcvr_deferred_frame_commands_test)

set(DIAGRAM_SURFACE_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/diagram_surface.spv")
add_custom_command(OUTPUT "${DIAGRAM_SURFACE_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/diagram_surface.comp"
        "-I${PROJECT_SOURCE_DIR}/src/shader" "-I${PROJECT_SOURCE_DIR}/src" --target-env vulkan1.2 -o "${DIAGRAM_SURFACE_SPIRV}"
    DEPENDS "${PROJECT_SOURCE_DIR}/src/common/render_abi.hpp" "${PROJECT_SOURCE_DIR}/src/common/render_abi.def"
        shaders/diagram_surface.comp shaders/diagram_math.glsl
        "${PROJECT_SOURCE_DIR}/src/common/final_position.hpp"
        "${PROJECT_SOURCE_DIR}/src/shader/util/primitive_history.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/material_decode.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/celestial_math.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/surface_geometry.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/disney.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/labpbr.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/height_map.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/surface_overlay.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/source_draw_colour.glsl"
        "${PROJECT_SOURCE_DIR}/src/common/render_abi.def"
        "${PROJECT_SOURCE_DIR}/src/shader/util/priority_coverage.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/text_mode.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/alpha_mode.glsl" VERBATIM)
add_custom_target(mcvr_diagram_surface_shader DEPENDS "${DIAGRAM_SURFACE_SPIRV}")
add_dependencies(mcvr_framebuffer_gpu_test mcvr_diagram_surface_shader)
add_test(NAME mcvr.diagram-surface-gpu COMMAND mcvr_framebuffer_gpu_test
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_vert.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_frag.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_2_frag.spv"
    --diagram-surface "${DIAGRAM_SURFACE_SPIRV}")
set_tests_properties(mcvr.diagram-surface-gpu PROPERTIES SKIP_RETURN_CODE 77)

add_executable(mcvr_audit_sink_test audit_sink_test.cpp)
target_compile_features(mcvr_audit_sink_test PRIVATE cxx_std_23)
target_include_directories(mcvr_audit_sink_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.audit-sink COMMAND mcvr_audit_sink_test)

add_executable(mcvr_chunk_scene_metadata_test chunk_scene_metadata_test.cpp)
target_compile_features(mcvr_chunk_scene_metadata_test PRIVATE cxx_std_23)
target_include_directories(mcvr_chunk_scene_metadata_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.chunk-scene-metadata COMMAND mcvr_chunk_scene_metadata_test)

add_executable(mcvr_static_chunk_scene_test static_chunk_scene_test.cpp)
target_compile_features(mcvr_static_chunk_scene_test PRIVATE cxx_std_23)
target_include_directories(mcvr_static_chunk_scene_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.static-chunk-scene COMMAND mcvr_static_chunk_scene_test)

set(RIGID_MODEL_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/rigid_model.spv")
add_custom_command(OUTPUT "${RIGID_MODEL_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/rigid_model.comp"
        "-I${PROJECT_SOURCE_DIR}/src/shader" --target-env vulkan1.2 -o "${RIGID_MODEL_SPIRV}"
    DEPENDS shaders/rigid_model.comp "${PROJECT_SOURCE_DIR}/src/shader/util/ray_cone.glsl" VERBATIM)
add_custom_target(mcvr_rigid_model_shader DEPENDS "${RIGID_MODEL_SPIRV}")
add_dependencies(mcvr_framebuffer_gpu_test mcvr_rigid_model_shader)
add_test(NAME mcvr.rigid-model-gpu COMMAND mcvr_framebuffer_gpu_test
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_vert.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_frag.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_2_frag.spv"
    --rigid-model "${RIGID_MODEL_SPIRV}")
set_tests_properties(mcvr.rigid-model-gpu PROPERTIES SKIP_RETURN_CODE 77)
add_executable(mcvr_rigid_build_lifecycle_test rigid_build_lifecycle_test.cpp)
target_compile_features(mcvr_rigid_build_lifecycle_test PRIVATE cxx_std_23)
target_include_directories(mcvr_rigid_build_lifecycle_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.rigid-build-lifecycle COMMAND mcvr_rigid_build_lifecycle_test)
add_executable(mcvr_rigid_instances_test rigid_instances_test.cpp)
target_compile_features(mcvr_rigid_instances_test PRIVATE cxx_std_23)
target_include_directories(mcvr_rigid_instances_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.rigid-instances COMMAND mcvr_rigid_instances_test)
add_executable(mcvr_hit_groups_test hit_groups_test.cpp)
target_compile_features(mcvr_hit_groups_test PRIVATE cxx_std_23)
target_include_directories(mcvr_hit_groups_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.hit-groups COMMAND mcvr_hit_groups_test)
add_executable(mcvr_scene_table_test scene_table_test.cpp)
target_compile_features(mcvr_scene_table_test PRIVATE cxx_std_23)
target_include_directories(mcvr_scene_table_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include")
add_test(NAME mcvr.scene-table COMMAND mcvr_scene_table_test)
add_executable(mcvr_sbt_hit_table_test sbt_hit_table_test.cpp)
target_compile_features(mcvr_sbt_hit_table_test PRIVATE cxx_std_23)
target_include_directories(mcvr_sbt_hit_table_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.sbt-hit-table COMMAND mcvr_sbt_hit_table_test)
add_executable(mcvr_chunk_geometry_layout_test chunk_geometry_layout_test.cpp)
target_compile_features(mcvr_chunk_geometry_layout_test PRIVATE cxx_std_23)
target_include_directories(mcvr_chunk_geometry_layout_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.chunk-geometry-layout COMMAND mcvr_chunk_geometry_layout_test)
add_executable(mcvr_frame_retention_test frame_retention_test.cpp)
target_compile_features(mcvr_frame_retention_test PRIVATE cxx_std_23)
target_include_directories(mcvr_frame_retention_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.frame-retention COMMAND mcvr_frame_retention_test)
add_executable(mcvr_frame_execution_test frame_execution_test.cpp ../src/core/render/frame_execution.cpp)
target_compile_features(mcvr_frame_execution_test PRIVATE cxx_std_23)
target_include_directories(mcvr_frame_execution_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.frame-execution COMMAND mcvr_frame_execution_test)
add_executable(mcvr_ray_facing_contract_test ray_facing_contract_test.cpp)
target_compile_features(mcvr_ray_facing_contract_test PRIVATE cxx_std_23)
target_include_directories(mcvr_ray_facing_contract_test PRIVATE "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include")
add_test(NAME mcvr.ray-facing-contract COMMAND mcvr_ray_facing_contract_test)

add_executable(mcvr_quad_topology_test quad_topology_test.cpp)
target_compile_features(mcvr_quad_topology_test PRIVATE cxx_std_23)
target_include_directories(mcvr_quad_topology_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.quad-topology COMMAND mcvr_quad_topology_test)

set(QUAD_TWINS_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/quad_twins.spv")
add_custom_command(OUTPUT "${QUAD_TWINS_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/quad_twins.comp"
        --target-env vulkan1.2 -o "${QUAD_TWINS_SPIRV}"
    DEPENDS shaders/quad_twins.comp VERBATIM)
add_executable(mcvr_quad_twins_gpu_test quad_twins_gpu_test.cpp "${QUAD_TWINS_SPIRV}")
target_compile_features(mcvr_quad_twins_gpu_test PRIVATE cxx_std_23)
target_compile_definitions(mcvr_quad_twins_gpu_test PRIVATE VK_NO_PROTOTYPES)
target_include_directories(mcvr_quad_twins_gpu_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/third_party/glm")
target_link_libraries(mcvr_quad_twins_gpu_test PRIVATE volk::volk)
add_test(NAME mcvr.quad-twins-gpu COMMAND mcvr_quad_twins_gpu_test "${QUAD_TWINS_SPIRV}")
set_tests_properties(mcvr.quad-twins-gpu PROPERTIES SKIP_RETURN_CODE 77)

add_test(NAME mcvr.bilateral-faces-gpu COMMAND mcvr_material_faces_gpu_test "${MATERIAL_FACES_SPIRV}" --bilateral)
set_tests_properties(mcvr.bilateral-faces-gpu PROPERTIES SKIP_RETURN_CODE 77)

set(GUI_BACKGROUND_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/gui_background.spv")
add_custom_command(OUTPUT "${GUI_BACKGROUND_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/gui_background.frag"
        --target-env vulkan1.2 -o "${GUI_BACKGROUND_SPIRV}"
    DEPENDS shaders/gui_background.frag VERBATIM)
target_sources(mcvr_framebuffer_gpu_test PRIVATE "${GUI_BACKGROUND_SPIRV}")
add_test(NAME mcvr.gui-background-gpu COMMAND mcvr_framebuffer_gpu_test
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_vert.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_frag.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/overlay/clear_2_frag.spv"
    --gui-background "${GUI_BACKGROUND_SPIRV}")
set_tests_properties(mcvr.gui-background-gpu PROPERTIES SKIP_RETURN_CODE 77)

# GPU contracts are explicit opt-in; ordinary check never opens a Vulkan device.
get_property(MCVR_REGISTERED_TESTS DIRECTORY PROPERTY TESTS)
foreach(MCVR_TEST IN LISTS MCVR_REGISTERED_TESTS)
    if(MCVR_TEST MATCHES "-gpu$")
        set_tests_properties(${MCVR_TEST} PROPERTIES LABELS "gpu")
    endif()
endforeach()

add_executable(mcvr_surface_layers_test surface_layers_test.cpp)
target_compile_features(mcvr_surface_layers_test PRIVATE cxx_std_23)
target_include_directories(mcvr_surface_layers_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}" "${PROJECT_SOURCE_DIR}/third_party/vulkan_headers/include")
add_test(NAME mcvr.surface-layers COMMAND mcvr_surface_layers_test)

set(SURFACE_LAYER_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/surface_layer_sampling.spv")
add_custom_command(OUTPUT "${SURFACE_LAYER_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/surface_layer_sampling.comp"
        "-I${PROJECT_SOURCE_DIR}/src/shader" "-I${PROJECT_SOURCE_DIR}/src" --target-env vulkan1.2 -o "${SURFACE_LAYER_SPIRV}"
    DEPENDS shaders/surface_layer_sampling.comp "${PROJECT_SOURCE_DIR}/src/shader/util/surface_layer_sampling.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/alpha_mode.glsl" "${PROJECT_SOURCE_DIR}/src/common/render_abi.def" VERBATIM)
add_custom_target(mcvr_surface_layer_shader DEPENDS "${SURFACE_LAYER_SPIRV}")
add_dependencies(mcvr_spring_material_gpu_test mcvr_surface_layer_shader)
add_test(NAME mcvr.surface-layer-sampling-gpu COMMAND mcvr_spring_material_gpu_test "${SURFACE_LAYER_SPIRV}" --surface-layers)
set_tests_properties(mcvr.surface-layer-sampling-gpu PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

foreach(COVERAGE_FIXTURE IN ITEMS coverage_blend coverage_scene coverage_path)
    set(COVERAGE_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/${COVERAGE_FIXTURE}.spv")
    add_custom_command(OUTPUT "${COVERAGE_SPIRV}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${COVERAGE_FIXTURE}.comp"
            "-I${PROJECT_SOURCE_DIR}/src/shader" "-I${PROJECT_SOURCE_DIR}/src" --target-env vulkan1.2 -o "${COVERAGE_SPIRV}"
        DEPENDS "shaders/${COVERAGE_FIXTURE}.comp" "${PROJECT_SOURCE_DIR}/src/shader/util/coverage_blend.glsl"
            "${PROJECT_SOURCE_DIR}/src/shader/util/alpha_mode.glsl" "${PROJECT_SOURCE_DIR}/src/shader/util/ray_origin.glsl"
            "${PROJECT_SOURCE_DIR}/src/shader/util/coverage_raygen.glsl"
            "${PROJECT_SOURCE_DIR}/src/shader/util/ray_payloads.glsl"
            "${PROJECT_SOURCE_DIR}/src/shader/util/ray_medium.glsl"
            "${PROJECT_SOURCE_DIR}/src/common/render_abi.hpp"
            "${PROJECT_SOURCE_DIR}/src/shader/util/ui_primary_visibility.glsl"
            "${PROJECT_SOURCE_DIR}/src/shader/util/random.glsl"
        VERBATIM)
    add_custom_target(mcvr_${COVERAGE_FIXTURE}_shader DEPENDS "${COVERAGE_SPIRV}")
endforeach()
add_dependencies(mcvr_spring_material_gpu_test mcvr_coverage_blend_shader)
add_dependencies(mcvr_material_faces_gpu_test mcvr_coverage_scene_shader)
add_test(NAME mcvr.coverage-blend-gpu COMMAND mcvr_spring_material_gpu_test "${CMAKE_CURRENT_BINARY_DIR}/shaders/coverage_blend.spv" --coverage-blend)
add_test(NAME mcvr.coverage-scene-gpu COMMAND mcvr_material_faces_gpu_test "${CMAKE_CURRENT_BINARY_DIR}/shaders/coverage_scene.spv" --coverage-blend)
set_tests_properties(mcvr.coverage-blend-gpu mcvr.coverage-scene-gpu PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_dependencies(mcvr_spring_material_gpu_test mcvr_coverage_path_shader)
add_test(NAME mcvr.coverage-path-gpu COMMAND mcvr_spring_material_gpu_test "${CMAKE_CURRENT_BINARY_DIR}/shaders/coverage_path.spv" --coverage-path)
set_tests_properties(mcvr.coverage-path-gpu PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

add_test(NAME mcvr.coverage-mode-configuration COMMAND ${CMAKE_COMMAND}
    -DMCVR_SOURCE_DIR=${PROJECT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/verify_coverage_modes.cmake)

add_test(NAME mcvr.voxy-conversion-gpu COMMAND mcvr_entity_conversion_gpu_test
    "${PROJECT_BINARY_DIR}/src/shader/shaders/world/voxy_convert_comp.spv" --voxy)
set_tests_properties(mcvr.voxy-conversion-gpu PROPERTIES LABELS "gpu" SKIP_RETURN_CODE 77)

add_executable(mcvr_voxy_layout_test voxy_layout_test.cpp)
target_compile_features(mcvr_voxy_layout_test PRIVATE cxx_std_23)
target_include_directories(mcvr_voxy_layout_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
add_test(NAME mcvr.voxy-layout COMMAND mcvr_voxy_layout_test)

add_executable(mcvr_state_bridge_audit_test state_bridge_audit_test.cpp)
target_compile_features(mcvr_state_bridge_audit_test PRIVATE cxx_std_23)
target_include_directories(mcvr_state_bridge_audit_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.state-bridge-audit COMMAND mcvr_state_bridge_audit_test)
set_tests_properties(mcvr.state-bridge-audit PROPERTIES ENVIRONMENT "RADIANCE_STATE_AUDIT=1")

add_executable(mcvr_chunk_build_worker_test chunk_build_worker_test.cpp)
target_compile_features(mcvr_chunk_build_worker_test PRIVATE cxx_std_23)
target_include_directories(mcvr_chunk_build_worker_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.chunk-build-worker COMMAND mcvr_chunk_build_worker_test)
set_tests_properties(mcvr.chunk-build-worker PROPERTIES TIMEOUT 15)

add_executable(mcvr_platform_scene_test platform_scene_test.cpp)
target_compile_features(mcvr_platform_scene_test PRIVATE cxx_std_23)
target_include_directories(mcvr_platform_scene_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.platform-scene COMMAND mcvr_platform_scene_test)



add_executable(mcvr_shader_definition_dependencies_test shader_definition_dependencies_test.cpp)
target_compile_features(mcvr_shader_definition_dependencies_test PRIVATE cxx_std_23)
target_include_directories(mcvr_shader_definition_dependencies_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.shader-definition-dependencies COMMAND mcvr_shader_definition_dependencies_test)

set(MEDIUM_OPTICS_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/medium_optics.spv")
add_custom_command(OUTPUT "${MEDIUM_OPTICS_SPIRV}"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/medium_optics.comp"
        "-I${PROJECT_SOURCE_DIR}/src/shader" "-I${PROJECT_SOURCE_DIR}/src" --target-env vulkan1.2 -o "${MEDIUM_OPTICS_SPIRV}"
    DEPENDS shaders/medium_optics.comp "${PROJECT_SOURCE_DIR}/src/shader/util/ray.glsl" "${PROJECT_SOURCE_DIR}/src/shader/util/sharc_query_math.glsl" "${PROJECT_SOURCE_DIR}/src/shader/util/ray_medium.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/water_material.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/material_faces.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/celestial_math.glsl"
        "${PROJECT_SOURCE_DIR}/src/common/render_abi.def"
        "${PROJECT_SOURCE_DIR}/src/shader/util/dielectric.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/layered_mask.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/imaging_distance.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/weather_optics.glsl" VERBATIM)
add_custom_target(mcvr_medium_optics_shader DEPENDS "${MEDIUM_OPTICS_SPIRV}")
add_dependencies(mcvr_material_faces_gpu_test mcvr_medium_optics_shader)
add_test(NAME mcvr.medium-optics-gpu COMMAND mcvr_material_faces_gpu_test "${MEDIUM_OPTICS_SPIRV}" --medium)
set_tests_properties(mcvr.medium-optics-gpu PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu)

set(COLOUR_FIELD_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/colour_field.spv")
add_custom_command(OUTPUT "${COLOUR_FIELD_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/colour_field.comp"
        "-I${PROJECT_SOURCE_DIR}/src/shader" --target-env vulkan1.2 -o "${COLOUR_FIELD_SPIRV}"
    DEPENDS shaders/colour_field.comp "${PROJECT_SOURCE_DIR}/src/shader/util/colour_transform.glsl")
add_custom_target(mcvr_colour_field_shader ALL DEPENDS "${COLOUR_FIELD_SPIRV}")
add_test(NAME mcvr.colour-field-gpu COMMAND mcvr_spring_material_gpu_test "${COLOUR_FIELD_SPIRV}" --colour-field)
set_tests_properties(mcvr.colour-field-gpu PROPERTIES LABELS "gpu" SKIP_RETURN_CODE 77)

set(MATERIAL_PALETTE_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/material_palette.spv")
add_custom_command(OUTPUT "${MATERIAL_PALETTE_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/material_palette.comp"
        "-I${PROJECT_SOURCE_DIR}/src/shader" "-I${PROJECT_SOURCE_DIR}/src" --target-env vulkan1.2 -o "${MATERIAL_PALETTE_SPIRV}"
    DEPENDS shaders/material_palette.comp "${PROJECT_SOURCE_DIR}/src/shader/util/material_palette.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/mesh_streams.glsl" "${PROJECT_SOURCE_DIR}/src/common/shared.hpp")
add_custom_target(mcvr_material_palette_shader ALL DEPENDS "${MATERIAL_PALETTE_SPIRV}")
add_test(NAME mcvr.material-palette-gpu COMMAND mcvr_spring_material_gpu_test "${MATERIAL_PALETTE_SPIRV}" --material-palette)
set_tests_properties(mcvr.material-palette-gpu PROPERTIES LABELS "gpu" SKIP_RETURN_CODE 77)

set(LAYERED_COORDINATES_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/layered_coordinates.spv")
add_custom_command(OUTPUT "${LAYERED_COORDINATES_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/layered_coordinates.comp"
        "-I${PROJECT_SOURCE_DIR}/src/shader" "-I${PROJECT_SOURCE_DIR}/src" --target-env vulkan1.2 -o "${LAYERED_COORDINATES_SPIRV}"
    DEPENDS shaders/layered_coordinates.comp "${PROJECT_SOURCE_DIR}/src/shader/util/layered_coordinates.glsl")
add_custom_target(mcvr_layered_coordinates_shader ALL DEPENDS "${LAYERED_COORDINATES_SPIRV}")
add_test(NAME mcvr.layered-coordinates-gpu COMMAND mcvr_spring_material_gpu_test "${LAYERED_COORDINATES_SPIRV}" --layered-coordinates)
set_tests_properties(mcvr.layered-coordinates-gpu PROPERTIES LABELS "gpu" SKIP_RETURN_CODE 77)

set(DISPLAY_COLOUR_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/display_colour.spv")
add_custom_command(OUTPUT "${DISPLAY_COLOUR_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/display_colour.comp"
        "-I${PROJECT_SOURCE_DIR}/src/shader" "-I${PROJECT_SOURCE_DIR}/src" --target-env vulkan1.2 -o "${DISPLAY_COLOUR_SPIRV}"
    DEPENDS shaders/display_colour.comp "${PROJECT_SOURCE_DIR}/src/shader/util/display_colour.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/util/source_radiance.glsl")
add_custom_target(mcvr_display_colour_shader ALL DEPENDS "${DISPLAY_COLOUR_SPIRV}")
add_test(NAME mcvr.display-colour-gpu COMMAND mcvr_spring_material_gpu_test "${DISPLAY_COLOUR_SPIRV}" --display-colour)
set_tests_properties(mcvr.display-colour-gpu PROPERTIES LABELS "gpu" SKIP_RETURN_CODE 77)

set(RECONSTRUCTION_MATERIAL_SPIRV "${CMAKE_CURRENT_BINARY_DIR}/shaders/reconstruction_material.spv")
add_custom_command(OUTPUT "${RECONSTRUCTION_MATERIAL_SPIRV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    COMMAND "${MCVR_TEST_GLSLANG}" -V "${CMAKE_CURRENT_SOURCE_DIR}/shaders/reconstruction_material.comp"
        "-I${PROJECT_SOURCE_DIR}/src/shader" --target-env vulkan1.2 -o "${RECONSTRUCTION_MATERIAL_SPIRV}"
    DEPENDS shaders/reconstruction_material.comp "${PROJECT_SOURCE_DIR}/src/shader/util/reconstruction_material.glsl" "${PROJECT_SOURCE_DIR}/src/shader/util/reconstruction_guides.glsl"
            "${PROJECT_SOURCE_DIR}/src/shader/util/labpbr.glsl"
        "${PROJECT_SOURCE_DIR}/src/shader/world/nrd/nrd_glsl_compat.glsl")
add_custom_target(mcvr_reconstruction_material_shader ALL DEPENDS "${RECONSTRUCTION_MATERIAL_SPIRV}")
add_dependencies(mcvr_spring_material_gpu_test mcvr_reconstruction_material_shader)
add_test(NAME mcvr.reconstruction-material-gpu COMMAND mcvr_spring_material_gpu_test "${RECONSTRUCTION_MATERIAL_SPIRV}" --reconstruction-material)
set_tests_properties(mcvr.reconstruction-material-gpu PROPERTIES LABELS "gpu" SKIP_RETURN_CODE 77)

add_executable(mcvr_medium_contacts_test medium_contacts_test.cpp)
target_compile_features(mcvr_medium_contacts_test PRIVATE cxx_std_23)
target_include_directories(mcvr_medium_contacts_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
target_link_libraries(mcvr_medium_contacts_test PRIVATE Threads::Threads)
add_test(NAME mcvr.medium-contacts COMMAND mcvr_medium_contacts_test)

add_executable(mcvr_scene_replay_test scene_replay_test.cpp)
target_compile_features(mcvr_scene_replay_test PRIVATE cxx_std_23)
target_include_directories(mcvr_scene_replay_test PRIVATE "${PROJECT_SOURCE_DIR}/src" "${GLM_INCLUDE_DIR}")
target_link_libraries(mcvr_scene_replay_test PRIVATE minizip)
add_test(NAME mcvr.scene-replay COMMAND mcvr_scene_replay_test)
set_tests_properties(mcvr.medium-contacts PROPERTIES TIMEOUT 15)

add_executable(mcvr_world_options_test world_options_test.cpp)
add_test(NAME mcvr.world-options COMMAND mcvr_world_options_test)
set_tests_properties(mcvr.world-options PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PROJECT_SOURCE_DIR}/third_party/xess/bin;PATH=path_list_prepend:${MCVR_INSTALL_LIB_DIR};PATH=path_list_prepend:$<TARGET_FILE_DIR:core>")

add_executable(mcvr_algorithm_pack_contract_test algorithm_pack_contract_test.cpp)
add_test(NAME mcvr.algorithm-pack-contract COMMAND mcvr_algorithm_pack_contract_test)
set_tests_properties(mcvr.algorithm-pack-contract PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PROJECT_SOURCE_DIR}/third_party/xess/bin;PATH=path_list_prepend:${MCVR_INSTALL_LIB_DIR};PATH=path_list_prepend:$<TARGET_FILE_DIR:core>")

add_executable(mcvr_native_instancing_staging_test native_instancing_staging_test.cpp)
add_test(NAME mcvr.native-instancing-staging COMMAND mcvr_native_instancing_staging_test)
set_tests_properties(mcvr.native-instancing-staging PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PROJECT_SOURCE_DIR}/third_party/xess/bin;PATH=path_list_prepend:${MCVR_INSTALL_LIB_DIR};PATH=path_list_prepend:$<TARGET_FILE_DIR:core>")

foreach(CONTRACT_TARGET IN ITEMS mcvr_world_options_test mcvr_algorithm_pack_contract_test
        mcvr_native_instancing_staging_test)
    target_compile_features(${CONTRACT_TARGET} PRIVATE cxx_std_23)
    target_compile_definitions(${CONTRACT_TARGET} PRIVATE
        MCVR_DEFAULT_PACK_DIR="${PROJECT_SOURCE_DIR}/src/shader/world/ray_tracing/internal/default")
    if(MSVC)
        target_compile_definitions(${CONTRACT_TARGET} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
        target_compile_options(${CONTRACT_TARGET} PRIVATE /utf-8 /UNDEBUG)
    else()
        target_compile_options(${CONTRACT_TARGET} PRIVATE -UNDEBUG)
    endif()
    target_link_libraries(${CONTRACT_TARGET} PRIVATE core)
endforeach()

set(MCVR_PAIRED_HIT_SPIRV "")
foreach(STAGE IN ITEMS rgen rmiss rchit)
    set(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/paired_hit.${STAGE}")
    set(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/shaders/paired_hit_${STAGE}.spv")
    add_custom_command(OUTPUT "${OUTPUT}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND "${MCVR_TEST_GLSLANG}" -V "${SOURCE}" --target-env vulkan1.2 -o "${OUTPUT}"
        DEPENDS "${SOURCE}" VERBATIM)
    list(APPEND MCVR_PAIRED_HIT_SPIRV "${OUTPUT}")
endforeach()
add_custom_target(mcvr_paired_hit_shaders DEPENDS ${MCVR_PAIRED_HIT_SPIRV})
add_executable(mcvr_paired_hit_gpu_test paired_hit_gpu_test.cpp)
target_compile_features(mcvr_paired_hit_gpu_test PRIVATE cxx_std_23)
target_link_libraries(mcvr_paired_hit_gpu_test PRIVATE core volk::volk)
add_dependencies(mcvr_paired_hit_gpu_test mcvr_paired_hit_shaders)
if(MSVC)
    target_compile_options(mcvr_paired_hit_gpu_test PRIVATE /utf-8 /UNDEBUG)
endif()
add_test(NAME mcvr.paired-hit-sbt-gpu COMMAND mcvr_paired_hit_gpu_test ${MCVR_PAIRED_HIT_SPIRV})
set_tests_properties(mcvr.paired-hit-sbt-gpu PROPERTIES LABELS gpu
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PROJECT_SOURCE_DIR}/third_party/xess/bin;PATH=path_list_prepend:${MCVR_INSTALL_LIB_DIR};PATH=path_list_prepend:$<TARGET_FILE_DIR:core>")

add_executable(mcvr_ui_mrt_source_test ui_mrt_source_test.cpp)
target_compile_features(mcvr_ui_mrt_source_test PRIVATE cxx_std_23)
target_include_directories(mcvr_ui_mrt_source_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME mcvr.ui-mrt-source COMMAND mcvr_ui_mrt_source_test)

add_executable(mcvr_queue_staging_gpu_test queue_staging_gpu_test.cpp)
target_compile_features(mcvr_queue_staging_gpu_test PRIVATE cxx_std_23)
target_link_libraries(mcvr_queue_staging_gpu_test PRIVATE core volk::volk)
if(MSVC)
    target_compile_options(mcvr_queue_staging_gpu_test PRIVATE /utf-8 /UNDEBUG)
endif()
add_test(NAME mcvr.queue-staging-gpu COMMAND mcvr_queue_staging_gpu_test
    "${PROJECT_BINARY_DIR}/src/shader/shaders/world/scene_static_instance_assemble_comp.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/world/upscaler/upscale_first_hit_depth_comp.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/world/upscaler/upscale_motion_vector_comp.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/world/upscaler/upscale_normal_roughness_comp.spv"
    "${PROJECT_BINARY_DIR}/src/shader/shaders/world/upscaler/upscale_guides_comp.spv")
set_tests_properties(mcvr.queue-staging-gpu PROPERTIES LABELS gpu SKIP_RETURN_CODE 77
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PROJECT_SOURCE_DIR}/third_party/xess/bin;PATH=path_list_prepend:${MCVR_INSTALL_LIB_DIR};PATH=path_list_prepend:$<TARGET_FILE_DIR:core>")

add_executable(mcvr_ui_mrt_gpu_test ui_mrt_gpu_test.cpp)
target_compile_features(mcvr_ui_mrt_gpu_test PRIVATE cxx_std_23)
target_link_libraries(mcvr_ui_mrt_gpu_test PRIVATE core volk::volk)
if(MSVC)
    target_compile_options(mcvr_ui_mrt_gpu_test PRIVATE /utf-8 /UNDEBUG)
endif()
add_test(NAME mcvr.ui-mrt-gpu COMMAND mcvr_ui_mrt_gpu_test
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ui_mrt.vert" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ui_mrt.frag")
set_tests_properties(mcvr.ui-mrt-gpu PROPERTIES LABELS gpu SKIP_RETURN_CODE 77
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PROJECT_SOURCE_DIR}/third_party/xess/bin;PATH=path_list_prepend:${MCVR_INSTALL_LIB_DIR};PATH=path_list_prepend:$<TARGET_FILE_DIR:core>")

add_executable(mcvr_nrd_activity_gpu_test nrd_activity_gpu_test.cpp)
target_compile_features(mcvr_nrd_activity_gpu_test PRIVATE cxx_std_23)
target_link_libraries(mcvr_nrd_activity_gpu_test PRIVATE core volk::volk)
if(MSVC)
    target_compile_options(mcvr_nrd_activity_gpu_test PRIVATE /utf-8 /UNDEBUG)
endif()
add_test(NAME mcvr.nrd-activity-gpu COMMAND mcvr_nrd_activity_gpu_test "${PROJECT_SOURCE_DIR}/src/shader/world/nrd/activity.comp")
set_tests_properties(mcvr.nrd-activity-gpu PROPERTIES LABELS gpu SKIP_RETURN_CODE 77
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PROJECT_SOURCE_DIR}/third_party/xess/bin;PATH=path_list_prepend:${MCVR_INSTALL_LIB_DIR};PATH=path_list_prepend:$<TARGET_FILE_DIR:core>")

if(WIN32)
    add_executable(mcvr_swapchain_acquire_gpu_test swapchain_acquire_gpu_test.cpp)
    target_compile_features(mcvr_swapchain_acquire_gpu_test PRIVATE cxx_std_23)
    target_compile_definitions(mcvr_swapchain_acquire_gpu_test PRIVATE VK_NO_PROTOTYPES)
    target_include_directories(mcvr_swapchain_acquire_gpu_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(mcvr_swapchain_acquire_gpu_test PRIVATE volk::volk user32)
    if(MSVC)
        target_compile_options(mcvr_swapchain_acquire_gpu_test PRIVATE /utf-8)
    endif()
    add_test(NAME mcvr.swapchain-acquire-gpu COMMAND mcvr_swapchain_acquire_gpu_test)
    set_tests_properties(mcvr.swapchain-acquire-gpu PROPERTIES LABELS gpu TIMEOUT 60)
endif()

# Validation diagnostics must fail GPU tests even when their pixel assertions pass.
get_property(MCVR_ALL_TEST_NAMES DIRECTORY PROPERTY TESTS)
foreach(MCVR_TEST_NAME IN LISTS MCVR_ALL_TEST_NAMES)
    if(MCVR_TEST_NAME MATCHES "-gpu$")
        set_property(TEST ${MCVR_TEST_NAME} APPEND PROPERTY FAIL_REGULAR_EXPRESSION
            "Validation Error" "SYNC-HAZARD-")
    endif()
endforeach()
