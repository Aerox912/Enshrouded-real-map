#define VK_NO_PROTOTYPES
#include <windows.h>
#include <bcrypt.h>
#include "atlas.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <new>

namespace HdMapLod::OwnedAtlas {
namespace {
constexpr VkDeviceSize Bytes=89478512;
constexpr unsigned Side=8192, Levels=14, MaxQueues=32;
constexpr VkFormat Format=VK_FORMAT_BC7_UNORM_BLOCK;
constexpr auto Usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
constexpr unsigned char Digest[32]={
  0xfd,0xf0,0xa3,0x74,0x5a,0x6b,0xe2,0x28,0x7f,0x81,0xb8,0xb0,0xc5,0x0e,0xf0,0xea,
  0x4e,0x5b,0x3d,0xba,0xae,0xa9,0x24,0x05,0x63,0xa3,0x81,0x2c,0x22,0xb7,0x47,0x48};
constexpr VkImageSubresourceRange FullRange={VK_IMAGE_ASPECT_COLOR_BIT,0,Levels,0,1};
#define DEVICE_OPS(X) X(GetDeviceQueue) X(CreateImage) X(GetImageMemoryRequirements2) X(AllocateMemory) X(BindImageMemory) X(CreateImageView) X(CreateBuffer) X(GetBufferMemoryRequirements2) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) X(FlushMappedMemoryRanges) X(CreateCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(CmdPipelineBarrier) X(CmdCopyBufferToImage) X(EndCommandBuffer) X(CreateSemaphore) X(CreateFence) X(QueueSubmit) X(WaitForFences) X(GetFenceStatus) X(DeviceWaitIdle) X(DestroyImageView) X(DestroyImage) X(FreeMemory) X(DestroyBuffer) X(DestroyCommandPool) X(DestroyFence) X(DestroySemaphore)
struct Dispatch {
#define FIELD(name) PFN_vk##name name{};
    DEVICE_OPS(FIELD)
#undef FIELD
    bool Load(const Context& c) noexcept {
#define RESOLVE(name) name=reinterpret_cast<PFN_vk##name>(c.gdpa(c.device,"vk" #name)); if(!name)return false;
        DEVICE_OPS(RESOLVE)
#undef RESOLVE
        return true;
    }
};
struct State {
    State* next{};
    VkDevice device{};
    Dispatch vk{};
    VkImage image{}; VkImageView view{}; VkDeviceMemory pixels{};
    VkBuffer buffer{}; VkDeviceMemory staging{};
    VkCommandPool pool{}; VkFence fences[MaxQueues]{}; VkSemaphore signals[MaxQueues]{};
    unsigned acceptedSubmits{};
    bool ready{};
    void Quiesce() noexcept {
        if (!acceptedSubmits) return;
        const auto idle=vk.DeviceWaitIdle(device);
        if (idle==VK_SUCCESS || idle==VK_ERROR_DEVICE_LOST) return;
        // The driver can fail a device-wide wait under memory pressure. Each
        // accepted submit owns a fence allocated before queue work started.
        for (unsigned i=0; i<acceptedSubmits; ++i) {
            for (;;) {
                const auto observed=vk.GetFenceStatus(device,fences[i]);
                if (observed==VK_ERROR_DEVICE_LOST) return;
                if (observed==VK_SUCCESS) break;
                const auto waited=vk.WaitForFences(device,1,&fences[i],VK_TRUE,100000000ULL);
                if (waited==VK_ERROR_DEVICE_LOST) return;
                if (waited==VK_SUCCESS) break;
                if (waited!=VK_TIMEOUT) Sleep(10);
            }
        }
    }
    void FreeUpload() noexcept {
        for(auto& f:fences) if(f) { vk.DestroyFence(device,f,nullptr); f={}; }
        for(auto& s:signals) if(s) { vk.DestroySemaphore(device,s,nullptr); s={}; }
        if(pool){vk.DestroyCommandPool(device,pool,nullptr);pool={};}
        if(buffer){vk.DestroyBuffer(device,buffer,nullptr);buffer={};}
        if(staging){vk.FreeMemory(device,staging,nullptr);staging={};}
    }
    void Free() noexcept {
        FreeUpload();
        if(view)vk.DestroyImageView(device,view,nullptr);
        if(image)vk.DestroyImage(device,image,nullptr);
        if(pixels)vk.FreeMemory(device,pixels,nullptr);
    }
};
SRWLOCK registry = SRWLOCK_INIT;
State* devices{};
enum class AssetResult { Ok, Missing, Corrupt };
AssetResult LoadAsset(const wchar_t* path, unsigned char* dst) noexcept {
    HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if(f==INVALID_HANDLE_VALUE)return AssetResult::Missing;
    LARGE_INTEGER n{}; DWORD count{};
    bool ok=GetFileSizeEx(f,&n) && n.QuadPart==static_cast<LONGLONG>(Bytes)
        && ReadFile(f,dst,static_cast<DWORD>(Bytes),&count,nullptr) && count==Bytes;
    CloseHandle(f);
    if(!ok)return AssetResult::Corrupt;
    BCRYPT_ALG_HANDLE alg{};
    if(!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)))return AssetResult::Corrupt;
    UCHAR hash[32]{};
    ok=BCRYPT_SUCCESS(BCryptHash(alg,nullptr,0,dst,static_cast<ULONG>(Bytes),hash,sizeof(hash)))
        && std::equal(std::begin(hash),std::end(hash),std::begin(Digest));
    BCryptCloseAlgorithmProvider(alg,0);
    return ok?AssetResult::Ok:AssetResult::Corrupt;
}
struct Queues {
    unsigned count{},familyCount{};
    std::array<VkQueue,MaxQueues> handles{};
    std::array<unsigned,MaxQueues> families{};
};
template<class F> F Get(const Context& c,const char* name) {
    return reinterpret_cast<F>(c.gipa(c.instance,name));
}
bool CheckDevice(const Context& c) noexcept {
    if(c.apiVersion<VK_API_VERSION_1_1 || !c.info.pQueueCreateInfos || !c.info.queueCreateInfoCount)return false;
    bool bc=c.info.pEnabledFeatures && c.info.pEnabledFeatures->textureCompressionBC;
    for(auto* a=static_cast<const VkBaseInStructure*>(c.info.pNext);a;a=a->pNext) {
        if(a->sType==VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
            bc=reinterpret_cast<const VkPhysicalDeviceFeatures2*>(a)->features.textureCompressionBC!=0;
        if(a->sType==VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO &&
           reinterpret_cast<const VkDeviceGroupDeviceCreateInfo*>(a)->physicalDeviceCount>1)return false;
    }
    const auto getProps=Get<PFN_vkGetPhysicalDeviceProperties>(c,"vkGetPhysicalDeviceProperties");
    const auto getFormat=Get<PFN_vkGetPhysicalDeviceImageFormatProperties>(c,"vkGetPhysicalDeviceImageFormatProperties");
    VkPhysicalDeviceProperties props{};
    if(!bc || !getProps || !getFormat)return false;
    getProps(c.physical,&props);
    VkImageFormatProperties image{};
    return props.apiVersion>=VK_API_VERSION_1_1 && getFormat(c.physical,Format,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,Usage,0,&image)==VK_SUCCESS &&
        image.maxExtent.width>=Side && image.maxExtent.height>=Side && image.maxMipLevels>=Levels && image.maxResourceSize>=Bytes &&
        (image.sampleCounts & VK_SAMPLE_COUNT_1_BIT)!=0;
}
bool SelectQueues(const Context& c,State& s,Queues& qs) noexcept {
    const auto get=Get<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(c,"vkGetPhysicalDeviceQueueFamilyProperties");
    if(!get)return false;
    unsigned n{}; get(c.physical,&n,nullptr);
    std::array<VkQueueFamilyProperties,MaxQueues> props{};
    if(!n||n>props.size())return false;
    get(c.physical,&n,props.data());
    for(unsigned i=0;i<c.info.queueCreateInfoCount;++i){
        const auto& q=c.info.pQueueCreateInfos[i];
        if(q.queueFamilyIndex>=n)return false;
        if(!(props[q.queueFamilyIndex].queueFlags&VK_QUEUE_GRAPHICS_BIT))continue;
        // Protected graphics queues cannot consume an ordinary atlas.
        if(q.flags || q.queueCount>MaxQueues-qs.count || q.queueCount==0)return false;
        qs.families[qs.familyCount++]=q.queueFamilyIndex;
        for(unsigned j=0;j<q.queueCount;++j){
            auto& h=qs.handles[qs.count++];
            s.vk.GetDeviceQueue(c.device,q.queueFamilyIndex,j,&h);
            if(!h || (c.setLoaderData && c.setLoaderData(c.device,h)!=VK_SUCCESS))return false;
        }
    }
    return qs.count>0;
}
unsigned ChooseMemory(const VkPhysicalDeviceMemoryProperties& mem,unsigned mask,VkMemoryPropertyFlags required,VkMemoryPropertyFlags prefer) noexcept {
    unsigned best=VK_MAX_MEMORY_TYPES;
    for(unsigned i=0;i<mem.memoryTypeCount;i++) {
        const auto flags=mem.memoryTypes[i].propertyFlags;
        if(!(mask&(1u<<i)) || (flags&required)!=required ||
            (flags&(VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT|VK_MEMORY_PROPERTY_PROTECTED_BIT|VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD)))continue;
        if((flags&prefer)==prefer)return i;
        if(best==VK_MAX_MEMORY_TYPES)best=i;
    }
    return best;
}
bool Allocate(State& s,const VkPhysicalDeviceMemoryProperties& mem,VkImage image,VkBuffer buffer,VkDeviceMemory& allocation) noexcept {
    VkMemoryRequirements2 req{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    if(image){
        VkImageMemoryRequirementsInfo2 qi{VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2};qi.image=image;
        s.vk.GetImageMemoryRequirements2(s.device,&qi,&req);
    } else {
        VkBufferMemoryRequirementsInfo2 qb{VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2};qb.buffer=buffer;
        s.vk.GetBufferMemoryRequirements2(s.device,&qb,&req);
    }
    const unsigned type=ChooseMemory(mem,req.memoryRequirements.memoryTypeBits,image?0:VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
        image?VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT:VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if(type==VK_MAX_MEMORY_TYPES)return false;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image=image;dedicated.buffer=buffer;
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.pNext=&dedicated;alloc.allocationSize=req.memoryRequirements.size;alloc.memoryTypeIndex=type;
    return s.vk.AllocateMemory(s.device,&alloc,nullptr,&allocation)==VK_SUCCESS;
}
Status Initialize(const Context& c, State& s, const wchar_t* path) noexcept {
    if(!c.instance || !c.device || !c.physical || !c.gipa || !c.gdpa || !path || !CheckDevice(c))return Status::UnsupportedDevice;
    if(!s.vk.Load(c)) return Status::MissingDispatch;
    Queues qs{};
    if(!SelectQueues(c,s,qs))return Status::UnsupportedQueues;
    const auto getMemory=Get<PFN_vkGetPhysicalDeviceMemoryProperties>(c,"vkGetPhysicalDeviceMemoryProperties");
    if(!getMemory)return Status::MissingDispatch;
    VkPhysicalDeviceMemoryProperties mem{};getMemory(c.physical,&mem);
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType=VK_IMAGE_TYPE_2D;ii.format=Format;ii.extent={Side,Side,1};ii.mipLevels=Levels;ii.arrayLayers=1;
    ii.samples=VK_SAMPLE_COUNT_1_BIT;ii.tiling=VK_IMAGE_TILING_OPTIMAL;ii.usage=Usage;
    if(qs.familyCount>1){
        ii.sharingMode=VK_SHARING_MODE_CONCURRENT;ii.queueFamilyIndexCount=qs.familyCount;ii.pQueueFamilyIndices=qs.families.data();
    }
    if(s.vk.CreateImage(s.device,&ii,nullptr,&s.image)!=VK_SUCCESS ||
        !Allocate(s,mem,s.image,VK_NULL_HANDLE,s.pixels) ||
        s.vk.BindImageMemory(s.device,s.image,s.pixels,0)!=VK_SUCCESS) return Status::AllocationFailed;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image=s.image;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=Format;vi.subresourceRange=FullRange;
    if(s.vk.CreateImageView(s.device,&vi,nullptr,&s.view)!=VK_SUCCESS)return Status::AllocationFailed;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=Bytes;bi.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if(s.vk.CreateBuffer(s.device,&bi,nullptr,&s.buffer)!=VK_SUCCESS ||
        !Allocate(s,mem,VK_NULL_HANDLE,s.buffer,s.staging) ||
        s.vk.BindBufferMemory(s.device,s.buffer,s.staging,0)!=VK_SUCCESS)return Status::AllocationFailed;
    void* mapped{};
    if(s.vk.MapMemory(s.device,s.staging,0,VK_WHOLE_SIZE,0,&mapped)!=VK_SUCCESS)return Status::AllocationFailed;
    const auto asset=LoadAsset(path,static_cast<unsigned char*>(mapped));
    VkMappedMemoryRange flush{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};flush.memory=s.staging;flush.size=VK_WHOLE_SIZE;
    const auto flushed=asset==AssetResult::Ok ? s.vk.FlushMappedMemoryRanges(s.device,1,&flush):VK_SUCCESS;
    s.vk.UnmapMemory(s.device,s.staging);
    if(asset!=AssetResult::Ok)return asset==AssetResult::Missing?Status::AssetUnavailable:Status::AssetMismatch;
    if(flushed!=VK_SUCCESS)return Status::UploadFailed;

    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.queueFamilyIndex=qs.families[0];pi.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    if(s.vk.CreateCommandPool(s.device,&pi,nullptr,&s.pool)!=VK_SUCCESS)return Status::UploadFailed;
    VkCommandBufferAllocateInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ci.commandPool=s.pool;ci.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ci.commandBufferCount=1;
    VkCommandBuffer cmd{};
    if(s.vk.AllocateCommandBuffers(s.device,&ci,&cmd)!=VK_SUCCESS ||
        (c.setLoaderData && c.setLoaderData(s.device,cmd)!=VK_SUCCESS))return Status::UploadFailed;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if(s.vk.BeginCommandBuffer(cmd,&begin)!=VK_SUCCESS)return Status::UploadFailed;
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image=s.image;barrier.subresourceRange=FullRange;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    s.vk.CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    std::array<VkBufferImageCopy,Levels> regions{};
    VkDeviceSize offset=0;
    for(unsigned level=0;level<Levels;level++){
        auto& region=regions[level];const unsigned side=Side>>level;
        region.bufferOffset=offset;region.imageExtent={side,side,1};
        region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,level,0,1};
        const VkDeviceSize blocks=(side+3)/4;
        offset+=blocks*blocks*16;
    }
    if(offset!=Bytes)return Status::UploadFailed;
    s.vk.CmdCopyBufferToImage(cmd,s.buffer,s.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,Levels,regions.data());
    barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    s.vk.CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    if(s.vk.EndCommandBuffer(cmd)!=VK_SUCCESS)return Status::UploadFailed;

    // Publish one previously unconsumed binary semaphore per other graphics queue.
    // All synchronization objects exist before the first successful submit.
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for(unsigned i=0;i<qs.count;i++){
        if(s.vk.CreateFence(s.device,&fi,nullptr,&s.fences[i])!=VK_SUCCESS ||
            (i && s.vk.CreateSemaphore(s.device,&si,nullptr,&s.signals[i-1])!=VK_SUCCESS))return Status::UploadFailed;
    }
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount=1;submit.pCommandBuffers=&cmd;submit.signalSemaphoreCount=qs.count-1;submit.pSignalSemaphores=s.signals;
    if(s.vk.QueueSubmit(qs.handles[0],1,&submit,s.fences[0])!=VK_SUCCESS)return Status::UploadFailed;
    s.acceptedSubmits=1;
    const VkPipelineStageFlags waitStage=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    for(unsigned i=1;i<qs.count;i++){
        VkSubmitInfo receive{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        receive.waitSemaphoreCount=1;receive.pWaitSemaphores=&s.signals[i-1];receive.pWaitDstStageMask=&waitStage;
        if(s.vk.QueueSubmit(qs.handles[i],1,&receive,s.fences[i])!=VK_SUCCESS)return Status::UploadPending;
        ++s.acceptedSubmits;
    }
    if(s.vk.WaitForFences(s.device,qs.count,s.fences,VK_TRUE,5000000000ULL)!=VK_SUCCESS)return Status::UploadPending;
    s.acceptedSubmits=0;s.FreeUpload();
    return Status::Ready;
}
State* Lookup(VkDevice device) noexcept {
    for(auto* s=devices;s;s=s->next)if(s->device==device)return s;
    return nullptr;
}
} // namespace

Status Create(const Context& c,const wchar_t* asset) noexcept {
    auto s=std::unique_ptr<State>{new(std::nothrow) State{}};
    if(!s)return Status::OutOfMemory;
    s->device=c.device;
    const auto status=Initialize(c,*s,asset);
    if(status!=Status::Ready && !s->acceptedSubmits) {
        s->Free();return status;
    }
    // In case of a timeout or partial submission the app sees its normal
    // descriptor. In-flight resources stay owned until synchronized teardown.
    s->ready=status==Status::Ready;
    AcquireSRWLockExclusive(&registry);
    s->next=devices;devices=s.release();
    ReleaseSRWLockExclusive(&registry);
    return status;
}
Status CreateFromModule(const Context& c) noexcept {
    try {
        HMODULE layer{}; wchar_t location[32768]{};
        if(!c.setLoaderData ||
            !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(Digest),&layer))return Status::MissingDispatch;
        const auto count=GetModuleFileNameW(layer,location,static_cast<DWORD>(std::size(location)));
        if(!count || count>=std::size(location))return Status::AssetUnavailable;
        const std::filesystem::path dir=std::filesystem::path(location).parent_path();
        if(dir.filename()!=L"hd-map-lod" || dir.parent_path().filename()!=L"native")return Status::AssetUnavailable;
        const auto file=dir.parent_path().parent_path()/L"assets"/L"map.bc7";
        return Create(c,file.c_str());
    } catch(...) {return Status::AssetUnavailable;}
}
VkImageView Find(VkDevice device) noexcept {
    AcquireSRWLockShared(&registry);
    auto* item=Lookup(device);
    auto view=item && item->ready?item->view:VK_NULL_HANDLE;
    ReleaseSRWLockShared(&registry);
    return view;
}
VkDevice SoleReadyDevice() noexcept {
    VkDevice found{};
    AcquireSRWLockShared(&registry);
    for (auto* s=devices; s; s=s->next) {
        if (!s->ready) continue;
        if (found) { found={}; break; }
        found=s->device;
    }
    ReleaseSRWLockShared(&registry);
    return found;
}
#ifdef ESM_ATLAS_FIXTURE
VkImage ImageForReadback(VkDevice device) noexcept {
    AcquireSRWLockShared(&registry);
    auto* item=Lookup(device);
    auto image=item && item->ready?item->image:VK_NULL_HANDLE;
    ReleaseSRWLockShared(&registry);
    return image;
}
#endif
void Destroy(VkDevice device) noexcept {
    AcquireSRWLockExclusive(&registry);
    State** link=&devices;while(*link && (*link)->device!=device)link=&(*link)->next;
    auto* s=*link;
    if(s)*link=s->next;
    ReleaseSRWLockExclusive(&registry);
    if(!s)return;
    s->Quiesce();
    s->Free();
    delete s;
}
} // namespace HdMapLod::OwnedAtlas
