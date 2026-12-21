# Engine tests, not part of the default build.
# Build one with: cmake --build . --config Release --target <name>

AddTestTarget(PhysicsBreakTest Physics/PhysicsBreakTest.cpp)
AddTestTarget(PhysicsMovingShelfTest Physics/PhysicsMovingShelfTest.cpp)
AddTestTarget(PhysicsDrawerTest Physics/PhysicsDrawerTest.cpp)

if(HPL2_VULKAN)
    AddTestTarget(VulkanDeviceTest Vulkan/VulkanDeviceTest.cpp)
    target_include_directories(VulkanDeviceTest PRIVATE ${VMA_INCLUDE_DIR})

    AddTestTarget(VulkanShaderTranslatorTest Vulkan/VulkanShaderTranslatorTest.cpp)
    AddTestTarget(VulkanSwapChainTest Vulkan/VulkanSwapChainTest.cpp)
    AddTestTarget(VulkanRenderTest Vulkan/VulkanRenderTest.cpp)
    AddTestTarget(VulkanComputeTest Vulkan/VulkanComputeTest.cpp)
    AddTestTarget(VulkanLightingTest Vulkan/VulkanLightingTest.cpp)
    AddTestTarget(VulkanRayTraceTest Vulkan/VulkanRayTraceTest.cpp)
    AddTestTarget(VulkanAmbientOcclusionTest Vulkan/VulkanAmbientOcclusionTest.cpp)
    AddTestTarget(VulkanToneMappingTest Vulkan/VulkanToneMappingTest.cpp)
    AddTestTarget(VulkanAntiAliasingTest Vulkan/VulkanAntiAliasingTest.cpp)
    AddTestTarget(VulkanLightingBenchmark Vulkan/VulkanLightingBenchmark.cpp)
endif()
