# The official Windows Vulkan loader selects a provider supported by the device.
if(WIN32)
    set(MCVR_FFX_ROOT "${PROJECT_SOURCE_DIR}/third_party/FidelityFX-SDK/Kits/FidelityFX")
    add_library(mcvr_ffx INTERFACE)
    target_include_directories(mcvr_ffx INTERFACE
        "${MCVR_FFX_ROOT}/api/include" "${MCVR_FFX_ROOT}/upscalers/include")
    foreach(name amd_fidelityfx_loader_vk amd_fidelityfx_upscaler_vk)
        install(FILES "${MCVR_FFX_ROOT}/signedbin/${name}.dll" DESTINATION "${MCVR_INSTALL_LIB_DIR}/fsr")
    endforeach()
    install(FILES "${MCVR_FFX_ROOT}/docs/license.md"
        DESTINATION "${MCVR_INSTALL_LIB_DIR}/fsr" RENAME FidelityFX-LICENSE.txt)
else()
    message(STATUS "FidelityFX official prebuilt Vulkan SDK is Windows-only; FSR upscaler backend disabled on non-Windows.")
    set(MCVR_ENABLE_FFX_UPSCALER OFF)
endif()
