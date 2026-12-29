#pragma once
#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>

namespace HdMapLod::AtlasBinding {
// Canonical metadata captured when the application layout is created. No pointer
// into the application's VkDescriptorSetLayoutCreateInfo is retained.
struct Slot {
    uint32_t binding{}, count{};
    VkDescriptorType type{};
    bool immutableSampler{};
};
struct Layout {
    std::array<Slot,32> slots{};
    uint32_t count{}, dynamicOffsetCount{};
    static bool Read(const VkDescriptorSetLayoutCreateInfo&, Layout&) noexcept;
};
bool IsProxy(const VkImageCreateInfo&) noexcept;
bool IsProxyView(const VkImageViewCreateInfo&) noexcept;

struct Dispatch {
    PFN_vkCreateDescriptorPool createPool{};
    PFN_vkAllocateDescriptorSets allocate{};
    PFN_vkUpdateDescriptorSets update{};
    PFN_vkResetDescriptorPool resetPool{};
    PFN_vkDestroyDescriptorPool destroyPool{};
    PFN_vkCmdBindDescriptorSets bind{};
};

// The router produces this only for an exact terrain fragment pipeline and its
// actual bound set 1. It confirms the source descriptor currently points to
// the live, generation-matched proxy image/view (IsProxy + IsProxyView), and
// originalBindLayout is the same live layout as the active terrain pipeline.
struct TerrainDraw {
    VkPipelineLayout originalBindLayout{};
    VkDescriptorSet original{};
    VkDescriptorSetLayout setLayout{};
    const Layout* layout{};
    uint32_t dynamicOffsetCount{};
    const uint32_t* dynamicOffsets{}; // Original set 1 slice, in Vulkan order.
    VkImageView atlas{}; // Device-owned, fully uploaded, SHADER_READ_ONLY_OPTIMAL.
    // Obtained from the live original set's pool creation record. An ordinary
    // layout may be allocated from an update-after-bind pool.
    VkDescriptorPoolCreateFlags sourcePoolFlags{~VkDescriptorPoolCreateFlags{0}};
};

// Per command buffer. The caller must externally synchronize recording, reset
// only after the application command buffer was successfully reset / re-begun,
// and release on CB free, pool destruction, or device destruction.
struct Arena {
    VkDescriptorPool pool{};
    uint32_t used{};
    VkDescriptorPoolCreateFlags poolFlags{};
    void Reset(VkDevice, const Dispatch&) noexcept;
    void Release(VkDevice, const Dispatch&) noexcept;
};

VkDescriptorSet Clone(VkDevice, const Dispatch&, Arena&, const TerrainDraw&) noexcept;

// Exactly one original draw is forwarded on every path. Both temporary and
// restored binds use the original layout and dynamic offsets, changing set 1
// only. No changes are made to game descriptor sets or pipelines.
template<class Draw>
bool AroundDraw(VkDevice device, VkCommandBuffer cb, const Dispatch& api, Arena& arena,
                const TerrainDraw& state, Draw&& draw) noexcept {
    const auto clone = cb && api.bind ? Clone(device, api, arena, state) : VK_NULL_HANDLE;
    if (!clone) { draw(); return false; }
    api.bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, state.originalBindLayout, 1, 1,
             &clone, state.dynamicOffsetCount, state.dynamicOffsets);
    draw();
    api.bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, state.originalBindLayout, 1, 1,
             &state.original, state.dynamicOffsetCount, state.dynamicOffsets);
    return true;
}
}
