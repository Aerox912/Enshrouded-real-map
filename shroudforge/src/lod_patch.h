#pragma once

#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace HdMapLod {

inline bool IsExactTargetShader(
    const VkShaderModuleCreateInfo* info,
    const std::uint8_t* target,
    std::size_t targetBytes) noexcept {
    if (info == nullptr || target == nullptr || targetBytes == 0) return false;
    if (info->sType != VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO ||
        info->pNext != nullptr ||
        info->flags != 0 ||
        info->codeSize != targetBytes ||
        info->pCode == nullptr) {
        return false;
    }
    const auto address = reinterpret_cast<std::uintptr_t>(info->pCode);
    if ((address % alignof(std::uint32_t)) != 0) return false;
    return std::memcmp(info->pCode, target, targetBytes) == 0;
}

template <typename Forward>
VkResult ForwardShaderModule(
    VkDevice device,
    const VkShaderModuleCreateInfo* info,
    const VkAllocationCallbacks* allocator,
    VkShaderModule* output,
    const std::uint8_t* target,
    std::size_t targetBytes,
    const std::uint8_t* replacement,
    Forward&& forward) {
    if (replacement != nullptr && IsExactTargetShader(info, target, targetBytes)) {
        VkShaderModuleCreateInfo effective = *info;
        effective.pCode = reinterpret_cast<const std::uint32_t*>(replacement);
        return forward(device, &effective, allocator, output);
    }
    return forward(device, info, allocator, output);
}

}  // namespace HdMapLod
