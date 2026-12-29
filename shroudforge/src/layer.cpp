#define VK_NO_PROTOTYPES
#include <windows.h>
#include <bcrypt.h>
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#include "lod_patch.h"
#include "atlas.h"
#include "atlas_shaders.h"
#include "atlas_route.h"



#include "route_table.h"
#include "hd_map_lod_payload.h"


#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <limits>
#include <utility>
#include <vector>

namespace HdMapLod::Layer {
static_assert(sizeof(void*) == 8);
static_assert(sizeof(VkNegotiateLayerInterface) == 48);
static_assert(sizeof(VkLayerInstanceCreateInfo) == 40);
static_assert(sizeof(VkLayerDeviceCreateInfo) == 32);

constexpr std::uint64_t ExpectedImageBytes = 35510216;
constexpr char ExpectedImageSha256[] =
    "189a2b130a91ebcd87a5735c48e54ec6f6e29f8c91db6d49c3fece672add8478";

struct InstanceDispatch {
    std::uint32_t apiVersion{};
    PFN_vkGetInstanceProcAddr gipa{};
    PFN_GetPhysicalDeviceProcAddr physicalGpa{};
    mutable std::atomic<PFN_vkVoidFunction> observedNext[4]{};
};

RouteTable<VkInstance, InstanceDispatch*> instanceRoutes;
RouteTable<VkPhysicalDevice, VkInstance> physicalDeviceRoutes;
RouteTable<VkDevice, PFN_vkGetDeviceProcAddr> deviceRoutes;
INIT_ONCE imageIdentityOnce = INIT_ONCE_STATIC_INIT;
BOOL expectedImage = FALSE;

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance, const char*);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice, const char*);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetPhysicalDeviceProcAddr(VkInstance, const char*);
VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(
    VkPhysicalDevice, const VkDeviceCreateInfo*, const VkAllocationCallbacks*, VkDevice*);

bool HasExpectedImageIdentity() noexcept {
    wchar_t path[32768]{};
    const DWORD pathLength = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (pathLength == 0 || pathLength >= std::size(path)) return false;

    HANDLE file = CreateFileW(
        path,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    bool match = false;
    LARGE_INTEGER fileBytes{};
    if (!GetFileSizeEx(file, &fileBytes) ||
        fileBytes.QuadPart != static_cast<LONGLONG>(ExpectedImageBytes)) {
        CloseHandle(file);
        return false;
    }

    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    std::array<UCHAR, 1024> hashObject{};
    std::array<UCHAR, 32> digest{};
    DWORD objectBytes{};
    DWORD digestBytes{};
    DWORD propertyBytes{};
    NTSTATUS status = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (!BCRYPT_SUCCESS(status)) {
        CloseHandle(file);
        return false;
    }
    status = BCryptGetProperty(
        algorithm,
        BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&objectBytes),
        sizeof(objectBytes),
        &propertyBytes,
        0);
    if (!BCRYPT_SUCCESS(status) || objectBytes > hashObject.size()) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        CloseHandle(file);
        return false;
    }
    status = BCryptGetProperty(
        algorithm,
        BCRYPT_HASH_LENGTH,
        reinterpret_cast<PUCHAR>(&digestBytes),
        sizeof(digestBytes),
        &propertyBytes,
        0);
    if (!BCRYPT_SUCCESS(status) || digestBytes != digest.size()) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        CloseHandle(file);
        return false;
    }
    status = BCryptCreateHash(
        algorithm,
        &hash,
        hashObject.data(),
        objectBytes,
        nullptr,
        0,
        0);
    if (!BCRYPT_SUCCESS(status)) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        CloseHandle(file);
        return false;
    }

    std::array<UCHAR, 64 * 1024> buffer{};
    std::uint64_t totalBytes = 0;
    for (;;) {
        DWORD readBytes{};
        if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &readBytes, nullptr)) {
            status = static_cast<NTSTATUS>(0xC0000001L);
            break;
        }
        if (readBytes == 0) break;
        totalBytes += readBytes;
        status = BCryptHashData(hash, buffer.data(), readBytes, 0);
        if (!BCRYPT_SUCCESS(status)) break;
    }
    if (BCRYPT_SUCCESS(status) && totalBytes == ExpectedImageBytes) {
        status = BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0);
        if (BCRYPT_SUCCESS(status)) {
            static constexpr char hex[] = "0123456789abcdef";
            char actual[65]{};
            for (std::size_t index = 0; index < digest.size(); ++index) {
                actual[index * 2] = hex[digest[index] >> 4];
                actual[index * 2 + 1] = hex[digest[index] & 0x0f];
            }
            match = std::memcmp(actual, ExpectedImageSha256, sizeof(actual)) == 0;
        }
    }

    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    CloseHandle(file);
    return match;
}

BOOL CALLBACK CheckExpectedImage(PINIT_ONCE, PVOID, PVOID*) noexcept {
    expectedImage = HasExpectedImageIdentity() ? TRUE : FALSE;
    return TRUE;
}

bool ProcessImageIsAdmitted() noexcept {
    if (!InitOnceExecuteOnce(&imageIdentityOnce, CheckExpectedImage, nullptr, nullptr)) return false;
    return expectedImage == TRUE;
}

VkLayerInstanceCreateInfo* FindInstanceLinkInfo(const VkInstanceCreateInfo* info) noexcept {
    if (info == nullptr) return nullptr;
    auto* next = reinterpret_cast<const VkBaseInStructure*>(info->pNext);
    while (next != nullptr) {
        if (next->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO) {
            auto* candidate = reinterpret_cast<const VkLayerInstanceCreateInfo*>(next);
            if (candidate->function == VK_LAYER_LINK_INFO) {
                return const_cast<VkLayerInstanceCreateInfo*>(candidate);
            }
        }
        next = next->pNext;
    }
    return nullptr;
}

PFN_vkSetDeviceLoaderData FindLoaderCallback(const VkDeviceCreateInfo& info) noexcept {
    for (auto* item = static_cast<const VkBaseInStructure*>(info.pNext); item; item = item->pNext) {
        if (item->sType != VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO) continue;
        const auto* link = reinterpret_cast<const VkLayerDeviceCreateInfo*>(item);
        if (link->function == VK_LOADER_DATA_CALLBACK) return link->u.pfnSetDeviceLoaderData;
    }
    return nullptr;
}

VkLayerDeviceCreateInfo* FindDeviceLinkInfo(const VkDeviceCreateInfo* info) noexcept {
    if (info == nullptr) return nullptr;
    auto* next = reinterpret_cast<const VkBaseInStructure*>(info->pNext);
    while (next != nullptr) {
        if (next->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO) {
            auto* candidate = reinterpret_cast<const VkLayerDeviceCreateInfo*>(next);
            if (candidate->function == VK_LAYER_LINK_INFO) {
                return const_cast<VkLayerDeviceCreateInfo*>(candidate);
            }
        }
        next = next->pNext;
    }
    return nullptr;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(
    const VkInstanceCreateInfo* info,
    const VkAllocationCallbacks* allocator,
    VkInstance* output) {
    auto* linkInfo = FindInstanceLinkInfo(info);
    if (linkInfo == nullptr || linkInfo->u.pLayerInfo == nullptr) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    auto* link = linkInfo->u.pLayerInfo;
    const auto nextGipa = link->pfnNextGetInstanceProcAddr;
    const auto nextPhysicalGpa = link->pfnNextGetPhysicalDeviceProcAddr;
    if (nextGipa == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    const auto nextCreate = reinterpret_cast<PFN_vkCreateInstance>(
        nextGipa(VK_NULL_HANDLE, "vkCreateInstance"));
    if (nextCreate == nullptr) return VK_ERROR_INITIALIZATION_FAILED;

    std::unique_ptr<InstanceDispatch> dispatch(new (std::nothrow) InstanceDispatch{
        info->pApplicationInfo ? info->pApplicationInfo->apiVersion : VK_API_VERSION_1_0, nextGipa, nextPhysicalGpa});
    if (!dispatch) return VK_ERROR_OUT_OF_HOST_MEMORY;
    std::unique_ptr<decltype(instanceRoutes)::Reservation> reservation(instanceRoutes.Reserve());
    if (!reservation) return VK_ERROR_OUT_OF_HOST_MEMORY;

    linkInfo->u.pLayerInfo = link->pNext;
    const auto result = nextCreate(info, allocator, output);
    if (result != VK_SUCCESS || output == nullptr || *output == VK_NULL_HANDLE) return result;
    if (!instanceRoutes.Insert(reservation.get(), *output, dispatch.get())) {
        const auto nextDestroy = reinterpret_cast<PFN_vkDestroyInstance>(
            nextGipa(*output, "vkDestroyInstance"));
        if (nextDestroy != nullptr) nextDestroy(*output, allocator);
        *output = VK_NULL_HANDLE;
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    reservation.release();
    dispatch.release();
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(
    VkPhysicalDevice physicalDevice,
    const VkDeviceCreateInfo* info,
    const VkAllocationCallbacks* allocator,
    VkDevice* output) {
    auto* linkInfo = FindDeviceLinkInfo(info);
    if (linkInfo == nullptr || linkInfo->u.pLayerInfo == nullptr) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    auto* link = linkInfo->u.pLayerInfo;
    const auto nextGipa = link->pfnNextGetInstanceProcAddr;
    const auto nextGdpa = link->pfnNextGetDeviceProcAddr;
    const auto setLoaderData = FindLoaderCallback(*info);
    if (nextGipa == nullptr || nextGdpa == nullptr) return VK_ERROR_INITIALIZATION_FAILED;

    const auto instance = physicalDeviceRoutes.Find(physicalDevice);
    if (instance == VK_NULL_HANDLE || instanceRoutes.Find(instance) == nullptr) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const auto nextCreate = reinterpret_cast<PFN_vkCreateDevice>(
        nextGipa(instance, "vkCreateDevice"));
    if (nextCreate == nullptr) return VK_ERROR_INITIALIZATION_FAILED;

    std::unique_ptr<decltype(deviceRoutes)::Reservation> reservation(deviceRoutes.Reserve());
    if (!reservation) return VK_ERROR_OUT_OF_HOST_MEMORY;

    linkInfo->u.pLayerInfo = link->pNext;
    const auto result = nextCreate(physicalDevice, info, allocator, output);
    if (result != VK_SUCCESS || output == nullptr || *output == VK_NULL_HANDLE) return result;
    if (!deviceRoutes.Insert(reservation.get(), *output, nextGdpa)) {
        const auto nextDestroy = reinterpret_cast<PFN_vkDestroyDevice>(
            nextGdpa(*output, "vkDestroyDevice"));
        if (nextDestroy != nullptr) nextDestroy(*output, allocator);
        *output = VK_NULL_HANDLE;
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    reservation.release();
    (void)deviceRoutes.SetContext(*output, instanceRoutes.Find(instance));
    if (ProcessImageIsAdmitted()) {
        const auto* dispatch = instanceRoutes.Find(instance);
        const OwnedAtlas::Context atlasContext{instance, dispatch->apiVersion, physicalDevice, *output,
            *info, nextGipa, nextGdpa, setLoaderData};
        if (OwnedAtlas::CreateFromModule(atlasContext)==OwnedAtlas::Status::Ready)
            AtlasRoute::Attach(*output,nextGdpa,OwnedAtlas::Find(*output));
    }
    return result;
}

class PhysicalReservationPool final {
public:
    bool Prepare(std::size_t count) noexcept {
        try {
            reservations_.reserve(count);
            for (std::size_t index = 0; index < count; ++index) {
                std::unique_ptr<decltype(physicalDeviceRoutes)::Reservation> reservation(
                    physicalDeviceRoutes.Reserve());
                if (!reservation) return false;
                reservations_.push_back(std::move(reservation));
            }
            return true;
        } catch (...) {
            return false;
        }
    }

    std::size_t Size() const noexcept { return reservations_.size(); }

    bool Insert(std::size_t index, VkPhysicalDevice physicalDevice, VkInstance instance) noexcept {
        if (index >= reservations_.size() || physicalDevice == VK_NULL_HANDLE) return false;
        auto& reservation = reservations_[index];
        if (physicalDeviceRoutes.Insert(reservation.get(), physicalDevice, instance)) {
            reservation.release();
            return true;
        }
        return physicalDeviceRoutes.Find(physicalDevice) == instance;
    }

private:
    std::vector<std::unique_ptr<decltype(physicalDeviceRoutes)::Reservation>> reservations_;
};

VKAPI_ATTR VkResult VKAPI_CALL EnumeratePhysicalDevices(
    VkInstance instance,
    std::uint32_t* count,
    VkPhysicalDevice* physicalDevices) {
    auto* dispatch = instanceRoutes.Find(instance);
    if (dispatch == nullptr || dispatch->gipa == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    const auto nextEnumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
        dispatch->gipa(instance, "vkEnumeratePhysicalDevices"));
    if (nextEnumerate == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    if (count == nullptr || physicalDevices == nullptr) {
        return nextEnumerate(instance, count, physicalDevices);
    }

    const std::size_t capacity = *count;
    PhysicalReservationPool reservations;
    if (!reservations.Prepare(capacity)) return VK_ERROR_OUT_OF_HOST_MEMORY;
    const auto result = nextEnumerate(instance, count, physicalDevices);
    if (result != VK_SUCCESS && result != VK_INCOMPLETE) return result;

    const std::size_t written = (std::min)(static_cast<std::size_t>(*count), capacity);
    for (std::size_t index = 0; index < written; ++index) {
        if (physicalDevices[index] != VK_NULL_HANDLE &&
            !reservations.Insert(index, physicalDevices[index], instance)) {
            return VK_ERROR_INITIALIZATION_FAILED;
        }
    }
    return result;
}

template <typename EnumerateGroups>
VkResult EnumeratePhysicalDeviceGroupsWith(
    VkInstance instance,
    std::uint32_t* count,
    VkPhysicalDeviceGroupProperties* groups,
    EnumerateGroups&& enumerateGroups) {
    if (count == nullptr || groups == nullptr) {
        return enumerateGroups(instance, count, groups);
    }

    const std::size_t capacity = *count;
    constexpr std::size_t devicesPerGroup = VK_MAX_DEVICE_GROUP_SIZE;
    if (capacity > (std::numeric_limits<std::size_t>::max)() / devicesPerGroup) {
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    PhysicalReservationPool reservations;
    if (!reservations.Prepare(capacity * devicesPerGroup)) return VK_ERROR_OUT_OF_HOST_MEMORY;
    const auto result = enumerateGroups(instance, count, groups);
    if (result != VK_SUCCESS && result != VK_INCOMPLETE) return result;

    const std::size_t writtenGroups = (std::min)(static_cast<std::size_t>(*count), capacity);
    std::size_t reservationIndex = 0;
    for (std::size_t groupIndex = 0; groupIndex < writtenGroups; ++groupIndex) {
        const auto groupSize = static_cast<std::size_t>(groups[groupIndex].physicalDeviceCount);
        if (groupSize > devicesPerGroup) return VK_ERROR_INITIALIZATION_FAILED;
        for (std::size_t deviceIndex = 0; deviceIndex < groupSize; ++deviceIndex) {
            if (!reservations.Insert(
                    reservationIndex++,
                    groups[groupIndex].physicalDevices[deviceIndex],
                    instance)) {
                return VK_ERROR_INITIALIZATION_FAILED;
            }
        }
    }
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL EnumeratePhysicalDeviceGroups(
    VkInstance instance,
    std::uint32_t* count,
    VkPhysicalDeviceGroupProperties* groups) {
    auto* dispatch = instanceRoutes.Find(instance);
    if (dispatch == nullptr || dispatch->gipa == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    const auto nextEnumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDeviceGroups>(
        dispatch->gipa(instance, "vkEnumeratePhysicalDeviceGroups"));
    if (nextEnumerate == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    return EnumeratePhysicalDeviceGroupsWith(
        instance,
        count,
        groups,
        nextEnumerate);
}

VKAPI_ATTR VkResult VKAPI_CALL EnumeratePhysicalDeviceGroupsKHR(
    VkInstance instance,
    std::uint32_t* count,
    VkPhysicalDeviceGroupPropertiesKHR* groups) {
    auto* dispatch = instanceRoutes.Find(instance);
    if (dispatch == nullptr || dispatch->gipa == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    const auto nextEnumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDeviceGroupsKHR>(
        dispatch->gipa(instance, "vkEnumeratePhysicalDeviceGroupsKHR"));
    if (nextEnumerate == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    return EnumeratePhysicalDeviceGroupsWith(
        instance,
        count,
        reinterpret_cast<VkPhysicalDeviceGroupProperties*>(groups),
        [&](VkInstance seenInstance, std::uint32_t* seenCount, VkPhysicalDeviceGroupProperties* seenGroups) {
            return nextEnumerate(
                seenInstance,
                seenCount,
                reinterpret_cast<VkPhysicalDeviceGroupPropertiesKHR*>(seenGroups));
        });
}

VKAPI_ATTR void VKAPI_CALL DestroyInstance(
    VkInstance instance,
    const VkAllocationCallbacks* allocator) {
    const auto* dispatch = instanceRoutes.Find(instance);
    if (dispatch == nullptr || dispatch->gipa == nullptr) return;
    const auto nextDestroy = reinterpret_cast<PFN_vkDestroyInstance>(
        dispatch->gipa(instance, "vkDestroyInstance"));
    if (nextDestroy == nullptr) return;
    nextDestroy(instance, allocator);
    physicalDeviceRoutes.RemoveByValue(instance);
    delete instanceRoutes.Remove(instance);
}

VKAPI_ATTR void VKAPI_CALL DestroyDevice(
    VkDevice device,
    const VkAllocationCallbacks* allocator) {
    const auto nextGdpa = deviceRoutes.Find(device);
    if (nextGdpa == nullptr) return;
    const auto nextDestroy = reinterpret_cast<PFN_vkDestroyDevice>(
        nextGdpa(device, "vkDestroyDevice"));
    if (nextDestroy == nullptr) return;
    AtlasRoute::Detach(device);
    AtlasShaders::RetireDevice(device);
    OwnedAtlas::Destroy(device);
    nextDestroy(device, allocator);
    deviceRoutes.Remove(device);
}

enum class DispatchOrigin { Gipa, Gdpa };
thread_local std::uint32_t callDepth = 0;
int MapProcIndex(const char* name) noexcept {
    if (std::strcmp(name, "vkCreateShaderModule") == 0) return 0;
    if (std::strcmp(name, "vkDestroyShaderModule") == 0) return 1;
    if (std::strcmp(name, "vkCreateGraphicsPipelines") == 0) return 2;
    if (std::strcmp(name, "vkDestroyPipeline") == 0) return 3;
    return -1;
}
template<DispatchOrigin Origin, class Function>
Function NextObserved(VkDevice device, const char* name) noexcept {
    if constexpr (Origin == DispatchOrigin::Gipa) {
        const auto* context = static_cast<const InstanceDispatch*>(deviceRoutes.FindContext(device));
        const auto index = MapProcIndex(name);
        return context && index >= 0 ? reinterpret_cast<Function>(context->observedNext[index].load()) : nullptr;
    } else {
        const auto next = deviceRoutes.Find(device);
        return next ? reinterpret_cast<Function>(next(device, name)) : nullptr;
    }
}
struct DispatchScope {
    bool outer = callDepth++ == 0;

    ~DispatchScope() { --callDepth; }
};

template<DispatchOrigin Origin>
VKAPI_ATTR VkResult VKAPI_CALL ObserveShaderModule(
    VkDevice device, const VkShaderModuleCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkShaderModule* output) {
    const auto nextCreate = NextObserved<Origin, PFN_vkCreateShaderModule>(device, "vkCreateShaderModule");
    if (nextCreate == nullptr) return VK_ERROR_INITIALIZATION_FAILED;
    DispatchScope scope;
    const bool admitted = ProcessImageIsAdmitted();
    VkResult result;
    if constexpr (Origin == DispatchOrigin::Gdpa) {
        result = admitted ? HdMapLod::ForwardShaderModule(device, info, allocator, output,
            Payload::Source, sizeof(Payload::Source), Payload::Candidate, nextCreate) :
            nextCreate(device, info, allocator, output);
    } else {
        // Preserve the old GIPA path: observe, but do not introduce replacement.
        result = nextCreate(device, info, allocator, output);
    }
    if (scope.outer && admitted && result == VK_SUCCESS && output && *output && OwnedAtlas::Find(device)) {
        const bool forwardedCandidate = IsExactTargetShader(info, Payload::Candidate, sizeof(Payload::Candidate)) ||
            (Origin == DispatchOrigin::Gdpa && IsExactTargetShader(info, Payload::Source, sizeof(Payload::Source)));
        AtlasShaders::Created(device, *output, forwardedCandidate);
    }
    return result;
}

template<DispatchOrigin Origin>
VKAPI_ATTR void VKAPI_CALL ObserveDestroyShader(VkDevice device, VkShaderModule shader,
    const VkAllocationCallbacks* allocator) {
    const auto next = NextObserved<Origin, PFN_vkDestroyShaderModule>(device, "vkDestroyShaderModule");
    if (!next) return;
    DispatchScope scope;
    if (scope.outer) AtlasShaders::Created(device, shader, false);
    next(device, shader, allocator);
}
template<DispatchOrigin Origin>
VKAPI_ATTR VkResult VKAPI_CALL ObservePipelines(VkDevice device, VkPipelineCache cache,
    std::uint32_t count, const VkGraphicsPipelineCreateInfo* infos,
    const VkAllocationCallbacks* allocator, VkPipeline* outputs) {
    const auto next = NextObserved<Origin, PFN_vkCreateGraphicsPipelines>(device, "vkCreateGraphicsPipelines");
    if (!next) return VK_ERROR_INITIALIZATION_FAILED;
    DispatchScope scope;
    const auto result = next(device, cache, count, infos, allocator, outputs);
    if (scope.outer) {
        if (infos && outputs && OwnedAtlas::Find(device)) {
            for (std::uint32_t i=0;i<count;++i) if(outputs[i])
                AtlasRoute::Pipeline(device,outputs[i],infos[i].layout,AtlasShaders::Matches(device,infos[i]));
        }
    }
    return result;
}
template<DispatchOrigin Origin>
VKAPI_ATTR void VKAPI_CALL ObserveDestroyPipeline(VkDevice device, VkPipeline pipeline,
    const VkAllocationCallbacks* allocator) {
    const auto next = NextObserved<Origin, PFN_vkDestroyPipeline>(device, "vkDestroyPipeline");
    if (!next) return;
    DispatchScope scope;
    if (scope.outer) {
        AtlasRoute::RetirePipeline(device,pipeline);
    }
    next(device, pipeline, allocator);
}
template<DispatchOrigin Origin>
PFN_vkVoidFunction MapDeviceProc(const char* name) noexcept {
    if (std::strcmp(name, "vkCreateShaderModule") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(ObserveShaderModule<Origin>);
    if (std::strcmp(name, "vkDestroyShaderModule") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(ObserveDestroyShader<Origin>);
    if (std::strcmp(name, "vkCreateGraphicsPipelines") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(ObservePipelines<Origin>);
    if (std::strcmp(name, "vkDestroyPipeline") == 0)
        return reinterpret_cast<PFN_vkVoidFunction>(ObserveDestroyPipeline<Origin>);
    return nullptr;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateShaderModule(
    VkDevice device,
    const VkShaderModuleCreateInfo* info,
    const VkAllocationCallbacks* allocator,
    VkShaderModule* output) {
    return ObserveShaderModule<DispatchOrigin::Gdpa>(device, info, allocator, output);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(
    VkInstance instance,
    const char* name) {
    if (name == nullptr) return nullptr;
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(GetInstanceProcAddr);
    }
    if (std::strcmp(name, "vkCreateInstance") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(CreateInstance);
    }
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(GetDeviceProcAddr);
    }
    if (std::strcmp(name, "vk_layerGetPhysicalDeviceProcAddr") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(GetPhysicalDeviceProcAddr);
    }
    if (instance == VK_NULL_HANDLE) return nullptr;

    const auto* dispatch = instanceRoutes.Find(instance);
    if (dispatch == nullptr || dispatch->gipa == nullptr) return nullptr;
    const auto next = dispatch->gipa(instance, name);
    if (next == nullptr) return nullptr;
    if (const auto index = MapProcIndex(name); index >= 0) dispatch->observedNext[index].store(next);
    if (const auto trace = MapDeviceProc<DispatchOrigin::Gipa>(name)) return trace;
    if (const auto routed = AtlasRoute::Proc(name, next)) return routed;
    if (std::strcmp(name, "vkCreateDevice") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(CreateDevice);
    }
    if (std::strcmp(name, "vkDestroyDevice") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(DestroyDevice);
    }
    if (std::strcmp(name, "vkDestroyInstance") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(DestroyInstance);
    }
    if (std::strcmp(name, "vkEnumeratePhysicalDevices") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(EnumeratePhysicalDevices);
    }
    if (std::strcmp(name, "vkEnumeratePhysicalDeviceGroups") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(EnumeratePhysicalDeviceGroups);
    }
    if (std::strcmp(name, "vkEnumeratePhysicalDeviceGroupsKHR") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(EnumeratePhysicalDeviceGroupsKHR);
    }
    return next;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(
    VkDevice device,
    const char* name) {
    if (name == nullptr) return nullptr;
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(GetDeviceProcAddr);
    }
    const auto nextGdpa = deviceRoutes.Find(device);
    if (nextGdpa == nullptr) return nullptr;
    const auto next = nextGdpa(device, name);
    if (next == nullptr) return nullptr;
    if (const auto trace = MapDeviceProc<DispatchOrigin::Gdpa>(name)) return trace;
    if (const auto routed = AtlasRoute::Proc(name, next)) return routed;
    if (std::strcmp(name, "vkCreateShaderModule") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(CreateShaderModule);
    }
    if (std::strcmp(name, "vkDestroyDevice") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(DestroyDevice);
    }
    return next;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetPhysicalDeviceProcAddr(
    VkInstance instance,
    const char* name) {
    if (name == nullptr) return nullptr;
    const auto* dispatch = instanceRoutes.Find(instance);
    if (dispatch == nullptr) return nullptr;
    if (std::strcmp(name, "vkCreateDevice") == 0) {
        return dispatch->gipa == nullptr || dispatch->gipa(instance, name) == nullptr
            ? nullptr
            : reinterpret_cast<PFN_vkVoidFunction>(CreateDevice);
    }
    if (dispatch->physicalGpa != nullptr) return dispatch->physicalGpa(instance, name);
    return dispatch->gipa == nullptr ? nullptr : dispatch->gipa(instance, name);
}

VKAPI_ATTR VkResult VKAPI_CALL NegotiateLoaderLayerInterfaceVersion(
    VkNegotiateLayerInterface* info) {
    if (info == nullptr ||
        info->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT ||
        info->loaderLayerInterfaceVersion < 2) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    info->loaderLayerInterfaceVersion =
        (info->loaderLayerInterfaceVersion < CURRENT_LOADER_LAYER_INTERFACE_VERSION)
            ? info->loaderLayerInterfaceVersion
            : CURRENT_LOADER_LAYER_INTERFACE_VERSION;
    info->pfnGetInstanceProcAddr = GetInstanceProcAddr;
    info->pfnGetDeviceProcAddr = GetDeviceProcAddr;
    info->pfnGetPhysicalDeviceProcAddr = GetPhysicalDeviceProcAddr;
    return VK_SUCCESS;
}
}  // namespace HdMapLod::Layer

extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(
    VkNegotiateLayerInterface* info) {
    return HdMapLod::Layer::NegotiateLoaderLayerInterfaceVersion(info);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(
    VkInstance instance,
    const char* name) {
    return HdMapLod::Layer::GetInstanceProcAddr(instance, name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(
    VkDevice device,
    const char* name) {
    return HdMapLod::Layer::GetDeviceProcAddr(device, name);
}
}
