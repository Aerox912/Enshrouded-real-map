#include "atlas_binding.h"
#include <algorithm>

namespace HdMapLod::AtlasBinding {
namespace {
constexpr uint32_t ClonesPerRecording = 32;
constexpr uint32_t MaxDescriptors = 128;
constexpr uint32_t MapBinding = 3;
bool supported(VkDescriptorType type) noexcept {
    switch (type) {
    case VK_DESCRIPTOR_TYPE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC: return true;
    default: return false;
    }
}
bool identity(VkComponentSwizzle component, VkComponentSwizzle channel) noexcept {
    return component == VK_COMPONENT_SWIZZLE_IDENTITY || component == channel;
}

bool makePool(VkDevice device, const Dispatch& api, const Layout& layout,
              VkDescriptorPoolCreateFlags flags, Arena& arena) noexcept {
    std::array<VkDescriptorPoolSize,32> sizes{};
    uint32_t count = 0;
    for (uint32_t i = 0; i < layout.count; ++i) {
        const auto& slot = layout.slots[i];
        auto found = std::find_if(sizes.begin(), sizes.begin()+count,
                                 [&](auto& entry) { return entry.type == slot.type; });
        if (found == sizes.begin()+count) { found->type = slot.type; ++count; }
        found->descriptorCount += slot.count * ClonesPerRecording;
    }
    VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    info.flags = flags; info.maxSets = ClonesPerRecording; info.poolSizeCount = count; info.pPoolSizes = sizes.data();
    VkDescriptorPool pool{};
    if (api.createPool(device, &info, nullptr, &pool) != VK_SUCCESS) return false;
    arena.pool = pool;
    arena.poolFlags = flags;
    return pool != VK_NULL_HANDLE;
}
}

bool Layout::Read(const VkDescriptorSetLayoutCreateInfo& info, Layout& out) noexcept {
    out = {};
    if (info.sType != VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO || info.flags ||
        !info.pBindings || !info.bindingCount || info.bindingCount > out.slots.size()) return false;
    if (info.pNext) {
        const auto* extra = static_cast<const VkDescriptorSetLayoutBindingFlagsCreateInfo*>(info.pNext);
        if (extra->sType != VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO ||
            extra->pNext || (extra->bindingCount && (extra->bindingCount != info.bindingCount || !extra->pBindingFlags)))
            return false;
        for (uint32_t i = 0; i < extra->bindingCount; ++i) if (extra->pBindingFlags[i]) return false;
    }
    Layout result{};
    bool map = false;
    uint32_t total = 0;
    for (uint32_t i = 0; i < info.bindingCount; ++i) {
        const auto& b = info.pBindings[i];
        if (!supported(b.descriptorType) || !b.descriptorCount || b.descriptorCount > MaxDescriptors - total)
            return false;
        total += b.descriptorCount;
        if (b.binding == MapBinding) {
            if (b.descriptorType != VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || b.descriptorCount != 1 ||
                !(b.stageFlags & VK_SHADER_STAGE_FRAGMENT_BIT)) return false;
            map = true;
        }
        const bool immutable = (b.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER ||
                                b.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) && b.pImmutableSamplers;
        // A combined immutable YCbCr sampler may require more pool descriptors
        // than the binding count. Preserve that layout on its original path.
        if (immutable && b.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) return false;
        result.slots[result.count++] = {b.binding, b.descriptorCount, b.descriptorType, immutable};
        if (b.descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC ||
            b.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) result.dynamicOffsetCount += b.descriptorCount;
    }
    if (!map) return false;
    std::sort(result.slots.begin(), result.slots.begin()+result.count,
              [](auto& a, auto& b) { return a.binding < b.binding; });
    for (uint32_t i = 1; i < result.count; ++i) if (result.slots[i-1].binding == result.slots[i].binding) return false;
    out = result;
    return true;
}
bool IsProxy(const VkImageCreateInfo& i) noexcept {
    return i.sType == VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO && i.imageType == VK_IMAGE_TYPE_2D &&
           i.format == VK_FORMAT_BC7_UNORM_BLOCK && i.extent.width == 1025 && i.extent.height == 1024 &&
           i.extent.depth == 1 && i.mipLevels == 11 && i.arrayLayers == 1 && i.samples == VK_SAMPLE_COUNT_1_BIT &&
           i.tiling == VK_IMAGE_TILING_OPTIMAL && (i.usage & VK_IMAGE_USAGE_SAMPLED_BIT);
}
bool IsProxyView(const VkImageViewCreateInfo& i) noexcept {
    const auto& r = i.subresourceRange;
    const auto& c = i.components;
    if (i.pNext) {
        const auto* extra = static_cast<const VkImageViewUsageCreateInfo*>(i.pNext);
        if (extra->sType != VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO || extra->pNext ||
            !(extra->usage & VK_IMAGE_USAGE_SAMPLED_BIT)) return false;
    }
    return i.sType == VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO && i.image && !i.flags &&
           i.viewType == VK_IMAGE_VIEW_TYPE_2D && i.format == VK_FORMAT_BC7_UNORM_BLOCK &&
           r.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT && !r.baseMipLevel && !r.baseArrayLayer &&
           (r.levelCount == 11 || r.levelCount == VK_REMAINING_MIP_LEVELS) &&
           (r.layerCount == 1 || r.layerCount == VK_REMAINING_ARRAY_LAYERS) &&
           identity(c.r,VK_COMPONENT_SWIZZLE_R) && identity(c.g,VK_COMPONENT_SWIZZLE_G) &&
           identity(c.b,VK_COMPONENT_SWIZZLE_B) && identity(c.a,VK_COMPONENT_SWIZZLE_A);
}

VkDescriptorSet Clone(VkDevice device, const Dispatch& api, Arena& arena, const TerrainDraw& state) noexcept {
    if (!device || !api.createPool || !api.allocate || !api.update || !api.resetPool || !api.destroyPool ||
        !state.original || !state.originalBindLayout || !state.setLayout || !state.layout || !state.atlas ||
        !state.layout->count || state.layout->count > state.layout->slots.size() ||
        state.dynamicOffsetCount != state.layout->dynamicOffsetCount ||
        (state.dynamicOffsetCount && !state.dynamicOffsets) || arena.used >= ClonesPerRecording) return {};
    constexpr VkDescriptorPoolCreateFlags knownFlags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT |
                                                       VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    if (state.sourcePoolFlags & ~knownFlags) return {};
    const auto flags = state.sourcePoolFlags & VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    if (arena.pool && arena.poolFlags != flags) return {};
    if (!arena.pool && !makePool(device, api, *state.layout, flags, arena)) return {};
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = arena.pool; alloc.descriptorSetCount = 1; alloc.pSetLayouts = &state.setLayout;
    VkDescriptorSet clone{};
    if (api.allocate(device, &alloc, &clone) != VK_SUCCESS || !clone) return {};
    ++arena.used;
    std::array<VkCopyDescriptorSet,32> copies{};
    uint32_t count = 0;
    for (uint32_t i = 0; i < state.layout->count; ++i) {
        const auto& slot = state.layout->slots[i];
        if (slot.binding == MapBinding || (slot.immutableSampler && slot.type == VK_DESCRIPTOR_TYPE_SAMPLER))
            continue;
        auto& copy = copies[count++];
        copy.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET;
        copy.srcSet = state.original; copy.dstSet = clone;
        copy.srcBinding = slot.binding; copy.dstBinding = slot.binding; copy.descriptorCount = slot.count;
    }
    VkDescriptorImageInfo image{VK_NULL_HANDLE,state.atlas,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = clone; write.dstBinding = MapBinding; write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; write.pImageInfo = &image;
    api.update(device, 1, &write, count, copies.data());
    return clone;
}
void Arena::Reset(VkDevice device, const Dispatch& api) noexcept {
    if (pool && api.resetPool(device, pool, 0) != VK_SUCCESS) Release(device, api);
    used = 0;
}
void Arena::Release(VkDevice device, const Dispatch& api) noexcept {
    if (pool) api.destroyPool(device, pool, nullptr);
    pool = {}; used = 0;
}
}
