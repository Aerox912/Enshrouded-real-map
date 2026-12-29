#pragma once
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include <cstdint>

namespace HdMapLod::OwnedAtlas {
enum class Status {
    Ready, UnsupportedDevice, UnsupportedQueues, MissingDispatch, AssetUnavailable,
    AssetMismatch, AllocationFailed, UploadFailed, UploadPending, OutOfMemory
};
struct Context {
    VkInstance instance;
    std::uint32_t apiVersion;
    VkPhysicalDevice physical;
    VkDevice device;
    const VkDeviceCreateInfo& info;
    PFN_vkGetInstanceProcAddr gipa;
    PFN_vkGetDeviceProcAddr gdpa;
    PFN_vkSetDeviceLoaderData setLoaderData;
};
// Called once, after downstream CreateDevice succeeds and before publishing the device.
Status Create(const Context&, const wchar_t* asset) noexcept;
Status CreateFromModule(const Context&) noexcept;
// Only a completely initialized atlas is visible to descriptor writers.
VkImageView Find(VkDevice) noexcept;
// Called immediately before downstream DestroyDevice on the synchronized device.
void Destroy(VkDevice) noexcept;
// Process-local key used only for bounded telemetry. Ambiguous device selection
// yields a null handle and cannot be used as positive submission evidence.
VkDevice SoleReadyDevice() noexcept;
#ifdef ESM_ATLAS_FIXTURE
VkImage ImageForReadback(VkDevice) noexcept;
#endif
}
