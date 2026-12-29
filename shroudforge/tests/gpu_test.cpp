#define VK_NO_PROTOTYPES
#include <windows.h>
#include "atlas.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>
namespace A=HdMapLod::OwnedAtlas;
void check(bool v,const char* reason) {if(!v){fprintf(stderr,"FAIL: %s\n",reason);std::exit(2);}}
constexpr VkDeviceSize bytes=89478512;
enum class Fault { None, WaitTimeout, SecondSubmit };
static Fault fault;
static unsigned submitCount{},idleFallbacks{};
static PFN_vkGetDeviceProcAddr downstream{};
static PFN_vkQueueSubmit submitNext{};
static PFN_vkDeviceWaitIdle waitNext{};
static PFN_vkWaitForFences fencesNext{};
static VKAPI_ATTR VkResult VKAPI_CALL submitFault(VkQueue q,unsigned n,const VkSubmitInfo* info,VkFence f) {
    if (++submitCount==2 && fault==Fault::SecondSubmit) return VK_ERROR_OUT_OF_HOST_MEMORY;
    return submitNext(q,n,info,f);
}
static VKAPI_ATTR VkResult VKAPI_CALL waitFault(VkDevice d) {
    if (++idleFallbacks==1) return VK_ERROR_OUT_OF_HOST_MEMORY;
    return waitNext(d);
}
static VKAPI_ATTR VkResult VKAPI_CALL timeoutFault(VkDevice d,unsigned count,const VkFence* fs,VkBool32 all,uint64_t timeout) {
    if(fault==Fault::WaitTimeout && timeout==5000000000ULL)return VK_TIMEOUT;
    return fencesNext(d,count,fs,all,timeout);
}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL faultGdpa(VkDevice d,const char* name){
    auto fn=downstream(d,name);
    if(strcmp(name,"vkQueueSubmit")==0){submitNext=reinterpret_cast<PFN_vkQueueSubmit>(fn);return reinterpret_cast<PFN_vkVoidFunction>(submitFault);}
    if(strcmp(name,"vkDeviceWaitIdle")==0){waitNext=reinterpret_cast<PFN_vkDeviceWaitIdle>(fn);return reinterpret_cast<PFN_vkVoidFunction>(waitFault);}
    if(strcmp(name,"vkWaitForFences")==0){fencesNext=reinterpret_cast<PFN_vkWaitForFences>(fn);return reinterpret_cast<PFN_vkVoidFunction>(timeoutFault);}
    return fn;
}
int wmain(int argc,wchar_t**argv) {
    check(argc==2,"atlas path argument");
    auto module=LoadLibraryExW(L"vulkan-1.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    check(module!=nullptr,"system Vulkan");
    auto gipa=reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(module,"vkGetInstanceProcAddr"));
    check(gipa!=nullptr,"resolve Vulkan");
    VkInstance instance{};
#define GI(name) auto name=reinterpret_cast<PFN_vk##name>(gipa(instance,"vk" #name));check(name!=nullptr,#name)
    GI(CreateInstance);
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};app.apiVersion=VK_API_VERSION_1_1;
    VkInstanceCreateInfo inst{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};inst.pApplicationInfo=&app;
    check(CreateInstance(&inst,nullptr,&instance)==VK_SUCCESS,"create instance");
    GI(EnumeratePhysicalDevices);GI(GetPhysicalDeviceProperties);GI(GetPhysicalDeviceQueueFamilyProperties);
    GI(GetPhysicalDeviceFeatures);GI(GetPhysicalDeviceMemoryProperties);GI(CreateDevice);GI(GetDeviceProcAddr);GI(DestroyInstance);
    unsigned n{}; EnumeratePhysicalDevices(instance,&n,nullptr);std::vector<VkPhysicalDevice> list(n);
    check(EnumeratePhysicalDevices(instance,&n,list.data())==VK_SUCCESS,"enumerate");
    VkPhysicalDevice physical{};VkPhysicalDeviceProperties props{};
    for(auto pd:list){GetPhysicalDeviceProperties(pd,&props);if(props.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU){physical=pd;break;}}
    check(physical!=VK_NULL_HANDLE,"discrete GPU");printf("GPU %s\n",props.deviceName);
    VkPhysicalDeviceFeatures features{};GetPhysicalDeviceFeatures(physical,&features);check(features.textureCompressionBC!=0,"BC support");
    unsigned qn{};GetPhysicalDeviceQueueFamilyProperties(physical,&qn,nullptr);std::vector<VkQueueFamilyProperties> families(qn);
    GetPhysicalDeviceQueueFamilyProperties(physical,&qn,families.data());
    std::vector<VkDeviceQueueCreateInfo> qs;
    unsigned graphicsQueues{}; float priorities[2]={1,1};
    for(unsigned i=0;i<qn;i++) {
        if(!(families[i].queueFlags&VK_QUEUE_GRAPHICS_BIT))continue;
        VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};qi.queueFamilyIndex=i;
        qi.queueCount=(std::min)(families[i].queueCount,2u);qi.pQueuePriorities=priorities;
        qs.push_back(qi);graphicsQueues+=qi.queueCount;
    }
    check(!qs.empty(),"graphics queues");
    VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};VkPhysicalDeviceFeatures requested{};requested.textureCompressionBC=VK_TRUE;
    ci.pEnabledFeatures=&requested;ci.queueCreateInfoCount=static_cast<unsigned>(qs.size());ci.pQueueCreateInfos=qs.data();
    VkDevice dev{};check(CreateDevice(physical,&ci,nullptr,&dev)==VK_SUCCESS,"create device");
    A::Context ctx{instance,VK_API_VERSION_1_1,physical,dev,ci,gipa,GetDeviceProcAddr,nullptr};
    check(A::Find(dev)==VK_NULL_HANDLE,"not available before upload");
    auto invalid=ctx;invalid.apiVersion=VK_API_VERSION_1_0;
    check(A::Create(invalid,argv[1])==A::Status::UnsupportedDevice && !A::Find(dev),"unsupported device fallback");
    check(A::Create(ctx,L"ESM-atlas-deliberately-absent") == A::Status::AssetUnavailable && !A::Find(dev),"missing file fallback");
    auto faultContext=ctx;downstream=ctx.gdpa;faultContext.gdpa=faultGdpa;
    for (auto mode : {Fault::WaitTimeout,Fault::SecondSubmit}) {
        if (mode==Fault::SecondSubmit && graphicsQueues<2) continue;
        submitCount=0;idleFallbacks=0;fault=mode;
        check(A::Create(faultContext,argv[1])==A::Status::UploadPending && !A::Find(dev),"in-flight allocation stays unpublished");
        A::Destroy(dev);
        check(idleFallbacks==1 && !A::Find(dev),"reclaim only after accepted work completes");
        printf("PASS injected %s, device-wide wait failure, individual fences released resources\n",
               mode==Fault::WaitTimeout?"upload wait timeout":"second queue submit failure");
    }
    const auto result=A::Create(ctx,argv[1]);
    if(result!=A::Status::Ready)printf("Atlas status %u\n",static_cast<unsigned>(result));
    check(result==A::Status::Ready,"atlas create");
    const auto view=A::Find(dev);auto image=A::ImageForReadback(dev);
    check(view!=VK_NULL_HANDLE && image!=VK_NULL_HANDLE,"published same-device handles");

#define GD(name) auto name=reinterpret_cast<PFN_vk##name>(GetDeviceProcAddr(dev,"vk" #name));check(name!=nullptr,#name)
    GD(GetDeviceQueue);GD(CreateBuffer);GD(GetBufferMemoryRequirements);GD(AllocateMemory);GD(BindBufferMemory);
    GD(CreateCommandPool);GD(AllocateCommandBuffers);GD(BeginCommandBuffer);GD(CmdPipelineBarrier);GD(CmdCopyImageToBuffer);
    GD(EndCommandBuffer);GD(QueueSubmit);GD(QueueWaitIdle);GD(MapMemory);GD(InvalidateMappedMemoryRanges);GD(UnmapMemory);
    GD(DestroyBuffer);GD(FreeMemory);GD(DestroyCommandPool);GD(DestroyDevice);GD(CreateImage);GD(DestroyImage);
    GD(CreateImageView);GD(DestroyImageView);GD(GetImageMemoryRequirements);GD(BindImageMemory);
    VkPhysicalDeviceMemoryProperties mem{};GetPhysicalDeviceMemoryProperties(physical,&mem);
    auto allocate=[&](VkMemoryRequirements r,VkMemoryPropertyFlags flags){
        VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};a.allocationSize=r.size;
        bool found=false;
        for(unsigned i=0;i<mem.memoryTypeCount;i++){
            if((r.memoryTypeBits&(1u<<i)) && (mem.memoryTypes[i].propertyFlags&flags)==flags){
                a.memoryTypeIndex=i;found=true;break;
            }
        }
        check(found,"allocation type");VkDeviceMemory m{};
        check(AllocateMemory(dev,&a,nullptr,&m)==VK_SUCCESS,"allocate test resource");return m;
    };
    for(unsigned cycle=0;cycle<4;cycle++){
        VkImageCreateInfo pr{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};pr.imageType=VK_IMAGE_TYPE_2D;
        pr.format=VK_FORMAT_BC7_UNORM_BLOCK;pr.extent={1025,1024,1};pr.mipLevels=11;pr.arrayLayers=1;
        pr.samples=VK_SAMPLE_COUNT_1_BIT;pr.usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        VkImage proxy{};check(CreateImage(dev,&pr,nullptr,&proxy)==VK_SUCCESS,"proxy recreate");
        VkMemoryRequirements m{};GetImageMemoryRequirements(dev,proxy,&m);
        VkDeviceMemory pm=allocate(m,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);check(BindImageMemory(dev,proxy,pm,0)==VK_SUCCESS,"bind proxy");
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};vi.image=proxy;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=pr.format;
        vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,11,0,1};VkImageView pv{};
        check(CreateImageView(dev,&vi,nullptr,&pv)==VK_SUCCESS,"proxy view");
        check(A::Find(dev)==view,"map opened");
        DestroyImageView(dev,pv,nullptr);DestroyImage(dev,proxy,nullptr);FreeMemory(dev,pm,nullptr);
        check(A::Find(dev)==view && A::ImageForReadback(dev)==image,"map closed");
    }
    // Read from the last created graphics queue, distinct from the upload queue
    // when hardware permits. No device-wide wait between upload and readback.
    const auto q=qs.back();VkQueue queue{};GetDeviceQueue(dev,q.queueFamilyIndex,q.queueCount-1,&queue);
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=bytes;bi.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buffer{};check(CreateBuffer(dev,&bi,nullptr,&buffer)==VK_SUCCESS,"readback buffer");
    VkMemoryRequirements req{};GetBufferMemoryRequirements(dev,buffer,&req);auto m=allocate(req,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    check(BindBufferMemory(dev,buffer,m,0)==VK_SUCCESS,"readback bind");
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pi.queueFamilyIndex=q.queueFamilyIndex;
    VkCommandPool pool{};check(CreateCommandPool(dev,&pi,nullptr,&pool)==VK_SUCCESS,"readback pool");
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};ai.commandPool=pool;ai.commandBufferCount=1;
    VkCommandBuffer cmd{};check(AllocateCommandBuffers(dev,&ai,&cmd)==VK_SUCCESS,"readback command buffer");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};check(BeginCommandBuffer(cmd,&begin)==VK_SUCCESS,"readback begin");
    VkImageMemoryBarrier ib{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};ib.oldLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    ib.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;ib.srcAccessMask=VK_ACCESS_SHADER_READ_BIT;ib.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    ib.image=image;ib.srcQueueFamilyIndex=ib.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;ib.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,14,0,1};
    CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&ib);
    VkBufferImageCopy regions[14]{};VkDeviceSize pos=0;
    for(unsigned i=0;i<14;i++){
        const unsigned side=8192>>i;auto& r=regions[i];r.bufferOffset=pos;r.imageExtent={side,side,1};
        r.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,i,0,1};unsigned blocks=(side+3)/4;pos+=16ULL*blocks*blocks;
    }
    check(pos==bytes,"all mip byte ranges");
    CmdCopyImageToBuffer(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,buffer,14,regions);
    std::swap(ib.oldLayout,ib.newLayout);ib.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;ib.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    VkBufferMemoryBarrier bb{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};bb.buffer=buffer;bb.size=bytes;
    bb.srcQueueFamilyIndex=bb.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;bb.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;bb.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,1,&bb,1,&ib);
    check(EndCommandBuffer(cmd)==VK_SUCCESS,"readback close");
    VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO};sub.commandBufferCount=1;sub.pCommandBuffers=&cmd;
    check(QueueSubmit(queue,1,&sub,VK_NULL_HANDLE)==VK_SUCCESS && QueueWaitIdle(queue)==VK_SUCCESS,"readback complete");
    void* mapped{};check(MapMemory(dev,m,0,VK_WHOLE_SIZE,0,&mapped)==VK_SUCCESS,"map readback");
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};range.memory=m;range.size=VK_WHOLE_SIZE;
    check(InvalidateMappedMemoryRanges(dev,1,&range)==VK_SUCCESS,"invalidate readback");
    std::vector<char> chunk(65536);std::ifstream input(argv[1],std::ios::binary);
    auto* got=static_cast<char*>(mapped);VkDeviceSize offset{};
    for(unsigned i=0;i<14;i++){
        const auto end=(i+1==14)?bytes:regions[i+1].bufferOffset;
        for(;offset<end;){
            const auto size=static_cast<size_t>((std::min<VkDeviceSize>)(chunk.size(),end-offset));
            check(input.read(chunk.data(),size).good() && std::equal(chunk.begin(),chunk.begin()+size,got+offset),"GPU mip bytes");
            offset+=size;
        }
    }
    UnmapMemory(dev,m);DestroyCommandPool(dev,pool,nullptr);DestroyBuffer(dev,buffer,nullptr);FreeMemory(dev,m,nullptr);
    A::Destroy(dev);check(!A::Find(dev),"retirement");
    DestroyDevice(dev,nullptr);DestroyInstance(instance,nullptr);FreeLibrary(module);
    printf("PASS graphicsFamilies=%u graphicsQueues=%u proxyRecreations=4 mips=14 matchedBytes=%llu\n",
           static_cast<unsigned>(qs.size()),graphicsQueues,static_cast<unsigned long long>(offset));
}
