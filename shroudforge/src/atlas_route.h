#pragma once
#include <vulkan/vulkan.h>
#include <cstdint>

namespace HdMapLod::AtlasRoute {
struct Counters {
    std::uint64_t deviceGeneration{}, routed{}, submitted{}, lastSubmittedUtc{}, rejected{};
    std::uint64_t targetDraws{}, missingSet{}, missingProxy{}, missingLayout{}, cloneFailures{};
};
void Attach(VkDevice, PFN_vkGetDeviceProcAddr downstream, VkImageView uploadedAtlas) noexcept;
void Detach(VkDevice) noexcept;
void Pipeline(VkDevice, VkPipeline, VkPipelineLayout, bool exactCandidateFragment) noexcept;
void RetirePipeline(VkDevice, VkPipeline) noexcept;
PFN_vkVoidFunction Proc(const char* name, PFN_vkVoidFunction downstream) noexcept;
Counters Read(VkDevice) noexcept;
}
