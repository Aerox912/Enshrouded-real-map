#include "atlas_route.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <array>
#include <type_traits>
#include <algorithm>
#include <functional>
#include <thread>
namespace R=HdMapLod::AtlasRoute;
static void check(bool value,const char* message){ if(!value){std::fprintf(stderr,"FAIL %s\n",message);std::exit(2);} }
template<class H> H h(unsigned long long i){return reinterpret_cast<H>(i);}
template<class F>struct NoOp;
template<class O,class... A>struct NoOp<O(VKAPI_PTR*)(A...)>{
 static O VKAPI_CALL call(A...){if constexpr(!std::is_void_v<O>)return VK_SUCCESS;}
};
template<class F>F hook(const char* name,F f=NoOp<F>::call){
 auto result=R::Proc(name,reinterpret_cast<PFN_vkVoidFunction>(f));
 check(result!=nullptr,name);return reinterpret_cast<F>(result);
}
#define H(n) hook<PFN_##n>(#n)
static unsigned privateSets{}, updates{}, originalDraws{}, releases{}, restores{}, resets{};
static VkImageView expectedAtlas=h<VkImageView>(90);
static VkDescriptorSet originalSet=h<VkDescriptorSet>(31), lastPrivate{};
static VkCommandBuffer cb=h<VkCommandBuffer>(101);
static bool privateBound{}, expectRoute{};
static std::vector<VkDescriptorPool> livePrivatePools;
static unsigned nextPoolId{};
static std::function<void()> duringRetirement;
static void recycleOnOtherThread(){
    std::thread worker(duringRetirement);worker.join();
}
VKAPI_ATTR void VKAPI_CALL freeAndRecycle(VkDevice,VkCommandPool,unsigned,const VkCommandBuffer*){recycleOnOtherThread();}
VKAPI_ATTR void VKAPI_CALL destroyAndRecycle(VkDevice,VkCommandPool,const VkAllocationCallbacks*){recycleOnOtherThread();}
VKAPI_ATTR VkResult VKAPI_CALL freeSetsAndRecycle(VkDevice,VkDescriptorPool,unsigned,const VkDescriptorSet*){recycleOnOtherThread();return VK_SUCCESS;}
VKAPI_ATTR void VKAPI_CALL destroySetsAndRecycle(VkDevice,VkDescriptorPool,const VkAllocationCallbacks*){recycleOnOtherThread();}
VKAPI_ATTR VkResult VKAPI_CALL resetSetsAndRecycle(VkDevice,VkDescriptorPool,VkDescriptorPoolResetFlags){recycleOnOtherThread();return VK_SUCCESS;}
VKAPI_ATTR VkResult VKAPI_CALL createPool(VkDevice,const VkDescriptorPoolCreateInfo* i,const VkAllocationCallbacks*,VkDescriptorPool* o){
 check(i->flags==VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT,"source pool flag");*o=h<VkDescriptorPool>(52000+(++nextPoolId));livePrivatePools.push_back(*o);return VK_SUCCESS;}
VKAPI_ATTR VkResult VKAPI_CALL allocate(VkDevice,const VkDescriptorSetAllocateInfo*,VkDescriptorSet* o){
 *o=lastPrivate=h<VkDescriptorSet>(9000+(++privateSets));return VK_SUCCESS;}
VKAPI_ATTR void VKAPI_CALL update(VkDevice,unsigned n,const VkWriteDescriptorSet* w,unsigned c,const VkCopyDescriptorSet* copy){
 check(n==1 && w->dstBinding==3 && w->dstSet==lastPrivate && w->pImageInfo->imageView==expectedAtlas,"private atlas slot");
 check(c && copy[0].srcSet==originalSet,"copy all other native set contents");++updates;}
VKAPI_ATTR VkResult VKAPI_CALL resetPool(VkDevice,VkDescriptorPool,VkDescriptorPoolResetFlags){++resets;return VK_SUCCESS;}
VKAPI_ATTR void VKAPI_CALL destroyPool(VkDevice,VkDescriptorPool p,const VkAllocationCallbacks*){
 auto it=std::find(livePrivatePools.begin(),livePrivatePools.end(),p);
 check(it!=livePrivatePools.end(),"each private pool released once");livePrivatePools.erase(it);++releases;}
VKAPI_ATTR void VKAPI_CALL privBind(VkCommandBuffer c,VkPipelineBindPoint bp,VkPipelineLayout,unsigned first,unsigned n,const VkDescriptorSet* sets,unsigned k,const unsigned* v){
 check(c==cb && bp==VK_PIPELINE_BIND_POINT_GRAPHICS && first==1 && n==1 && k==1 && v[0]==52,"isolated set1 + original dynamic offset");
 if(*sets==lastPrivate){check(!privateBound,"double bracket");privateBound=true;}
 else {check(privateBound && *sets==originalSet,"restore correct original");++restores;privateBound=false;}
}
VKAPI_ATTR void VKAPI_CALL actualDraw(VkCommandBuffer,unsigned,unsigned,unsigned,unsigned){
 ++originalDraws;check(privateBound==expectRoute,"draw was bracketed exactly when eligible");
}
VKAPI_ATTR VkResult VKAPI_CALL failSubmit(VkQueue,unsigned,const VkSubmitInfo*,VkFence){return VK_ERROR_OUT_OF_DEVICE_MEMORY;}
VKAPI_ATTR VkResult VKAPI_CALL failReset(VkCommandBuffer,VkCommandBufferResetFlags){return VK_ERROR_DEVICE_LOST;}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL gdpa(VkDevice,const char* n){
#define P(v,f) if(!strcmp(n,#v))return reinterpret_cast<PFN_vkVoidFunction>(f)
 P(vkCreateDescriptorPool,createPool);P(vkAllocateDescriptorSets,allocate);P(vkUpdateDescriptorSets,update);
 P(vkResetDescriptorPool,resetPool);P(vkDestroyDescriptorPool,destroyPool);P(vkCmdBindDescriptorSets,privBind);
#undef P
 return {};
}
int main(){
 auto d=h<VkDevice>(1), other=h<VkDevice>(2);
 R::Attach(d,gdpa,expectedAtlas);R::Attach(other,gdpa,h<VkImageView>(91));
 VkDescriptorSetLayout l0=h<VkDescriptorSetLayout>(10),l1=h<VkDescriptorSetLayout>(11),l2=h<VkDescriptorSetLayout>(12);
 VkDescriptorSetLayoutBinding g{0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
 VkDescriptorSetLayoutCreateInfo lc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
 lc.bindingCount=1;lc.pBindings=&g;
 H(vkCreateDescriptorSetLayout)(d,&lc,nullptr,&l0);H(vkCreateDescriptorSetLayout)(d,&lc,nullptr,&l2);
 std::array<VkDescriptorSetLayoutBinding,2> binds{g,{3,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}};
 lc.bindingCount=2;lc.pBindings=binds.data(); H(vkCreateDescriptorSetLayout)(d,&lc,nullptr,&l1);
 VkPipelineLayout pl=h<VkPipelineLayout>(13),otherPL=h<VkPipelineLayout>(14);VkDescriptorSetLayout ls[]{l0,l1,l2};
 VkPipelineLayoutCreateInfo pc{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pc.setLayoutCount=3;pc.pSetLayouts=ls;
 H(vkCreatePipelineLayout)(d,&pc,nullptr,&pl);H(vkCreatePipelineLayout)(d,&pc,nullptr,&otherPL);
 VkPipeline pipe=h<VkPipeline>(19),unrelated=h<VkPipeline>(20);
 R::Pipeline(d,pipe,pl,true);R::Pipeline(d,unrelated,pl,false);
 VkImage im=h<VkImage>(40); VkImageCreateInfo i{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
 i.imageType=VK_IMAGE_TYPE_2D;i.format=VK_FORMAT_BC7_UNORM_BLOCK;i.extent={1025,1024,1};i.mipLevels=11;i.arrayLayers=1;
 i.samples=VK_SAMPLE_COUNT_1_BIT;i.tiling=VK_IMAGE_TILING_OPTIMAL;i.usage=VK_IMAGE_USAGE_SAMPLED_BIT;
 H(vkCreateImage)(d,&i,nullptr,&im);
 VkImageView view=h<VkImageView>(41);VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
 vi.image=im;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=i.format;vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,11,0,1};
 H(vkCreateImageView)(d,&vi,nullptr,&view);
 VkDescriptorPool pool=h<VkDescriptorPool>(42);VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
 pi.flags=VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;H(vkCreateDescriptorPool)(d,&pi,nullptr,&pool);
 VkDescriptorSet sets[]{h<VkDescriptorSet>(30),originalSet,h<VkDescriptorSet>(32)}, src=h<VkDescriptorSet>(33);
 VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};ai.descriptorPool=pool;ai.descriptorSetCount=3;ai.pSetLayouts=ls;
 H(vkAllocateDescriptorSets)(d,&ai,sets);ai.descriptorSetCount=1;ai.pSetLayouts=&l1;H(vkAllocateDescriptorSets)(d,&ai,&src);
 VkDescriptorImageInfo image{};image.imageView=view;image.imageLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
 VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w.dstSet=src;w.dstBinding=3;w.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
 w.descriptorCount=1;w.pImageInfo=&image;
 VkCopyDescriptorSet cp{VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET};cp.srcSet=src;cp.dstSet=originalSet;cp.srcBinding=cp.dstBinding=3;cp.descriptorCount=1;
 H(vkUpdateDescriptorSets)(d,1,&w,1,&cp);
 VkCommandPool cmdPool=h<VkCommandPool>(100);VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};ci.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
 H(vkCreateCommandPool)(d,&ci,nullptr,&cmdPool);
 VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};ca.commandPool=cmdPool;ca.commandBufferCount=1;ca.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
 H(vkAllocateCommandBuffers)(d,&ca,&cb);
 VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};H(vkBeginCommandBuffer)(cb,&bi);
 auto bind=[&](){unsigned dyn[]{51,52,53};H(vkCmdBindPipeline)(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,pipe);
    H(vkCmdBindDescriptorSets)(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,pl,0,3,sets,3,dyn);};
 auto draw=[&](bool routed,unsigned count=6){auto before=originalDraws;expectRoute=routed;hook<PFN_vkCmdDraw>("vkCmdDraw",actualDraw)(cb,count,1,0,0);check(!privateBound && originalDraws==before+1,"one original call and state restored");};
 bind();draw(false);
 H(vkBindImageMemory)(d,im,h<VkDeviceMemory>(55),0);
 draw(true);draw(false,0);
 H(vkDestroyImageView)(other,view,nullptr); draw(true);
 H(vkCmdBindPipeline)(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,unrelated);draw(false);
 bind();unsigned dyn=53;H(vkCmdBindDescriptorSets)(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,otherPL,2,1,sets+2,1,&dyn);draw(false);
 bind();H(vkCmdBindDescriptorSets)(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,pl,2,1,sets+2,1,&dyn);draw(true);
 H(vkUpdateDescriptorSetWithTemplate)(d,originalSet,h<VkDescriptorUpdateTemplate>(11),nullptr);draw(false);
 H(vkUpdateDescriptorSets)(d,0,nullptr,1,&cp);draw(true);
 H(vkDestroyImageView)(d,view,nullptr);H(vkCreateImageView)(d,&vi,nullptr,&view);draw(false);
 H(vkUpdateDescriptorSets)(d,1,&w,1,&cp);draw(true);
 H(vkCmdExecuteCommands)(cb,0,nullptr);draw(false);bind();draw(true);
 H(vkEndCommandBuffer)(cb);VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};si.commandBufferCount=1;si.pCommandBuffers=&cb;
 hook<PFN_vkQueueSubmit>("vkQueueSubmit",failSubmit)(h<VkQueue>(88),1,&si,VK_NULL_HANDLE);
 check(R::Read(d).submitted==0,"failed submit excluded");H(vkQueueSubmit)(h<VkQueue>(88),1,&si,VK_NULL_HANDLE);
 auto stats=R::Read(d);check(stats.routed==6 && stats.submitted==6 && stats.lastSubmittedUtc && stats.deviceGeneration,"submitted private identity");
 hook<PFN_vkResetCommandBuffer>("vkResetCommandBuffer",failReset)(cb,0);
 check(resets==0 && R::Read(other).submitted==0,"failed reset & device separation");
 H(vkResetCommandPool)(d,cmdPool,0);check(resets==1,"pool reset");
 H(vkQueueSubmit)(h<VkQueue>(88),1,&si,VK_NULL_HANDLE);check(R::Read(d).submitted==6,"stale command forgotten");
 check(updates==6 && restores==6,"baseline clone and restore count");
 H(vkBeginCommandBuffer)(cb,&bi);bind();draw(true);
 const auto oldCmdPool=cmdPool;const auto replacementCmdPool=h<VkCommandPool>(110);
 auto freshCommand=[&](VkCommandPool target){H(vkCreateCommandPool)(d,&ci,nullptr,&target);
     ca.commandPool=target;H(vkAllocateCommandBuffers)(d,&ca,&cb);H(vkBeginCommandBuffer)(cb,&bi);bind();draw(true);};
 duringRetirement=[&]{freshCommand(replacementCmdPool);};
 hook<PFN_vkFreeCommandBuffers>("vkFreeCommandBuffers",freeAndRecycle)(d,oldCmdPool,1,&cb);
 check(releases==1 && livePrivatePools.size()==1,"free retired old arena, kept recycled CB");draw(true);
 H(vkDestroyCommandPool)(d,oldCmdPool,nullptr);draw(true);
 duringRetirement=[&]{freshCommand(replacementCmdPool);};
 hook<PFN_vkDestroyCommandPool>("vkDestroyCommandPool",destroyAndRecycle)(d,replacementCmdPool,nullptr);
 check(releases==2 && livePrivatePools.size()==1,"pool destroy detached just old CB generation");draw(true);
 const auto replacementSetPool=h<VkDescriptorPool>(111);
 auto freshSet=[&](VkDescriptorPool target){ai.descriptorPool=target;ai.descriptorSetCount=1;ai.pSetLayouts=&l1;
    H(vkAllocateDescriptorSets)(d,&ai,&originalSet);w.dstSet=originalSet;H(vkUpdateDescriptorSets)(d,1,&w,0,nullptr);
    bind();draw(true);};
 duringRetirement=[&]{auto p2=replacementSetPool;H(vkCreateDescriptorPool)(d,&pi,nullptr,&p2);freshSet(p2);};
 hook<PFN_vkFreeDescriptorSets>("vkFreeDescriptorSets",freeSetsAndRecycle)(d,pool,1,&originalSet);draw(true);
 duringRetirement=[&]{freshSet(pool);};
 hook<PFN_vkResetDescriptorPool>("vkResetDescriptorPool",resetSetsAndRecycle)(d,replacementSetPool,0);draw(true);
 duringRetirement=[&]{H(vkCreateDescriptorPool)(d,&pi,nullptr,&pool);freshSet(pool);};
 hook<PFN_vkDestroyDescriptorPool>("vkDestroyDescriptorPool",destroySetsAndRecycle)(d,pool,nullptr);draw(true);
 H(vkDestroyDescriptorPool)(d,pool,nullptr);draw(false);
 H(vkDestroyCommandPool)(d,replacementCmdPool,nullptr);
 check(releases==3 && livePrivatePools.empty(),"replacement command arena released exactly once");
 check(updates==restores,"all bracketed draws restored original descriptor");
 R::Detach(d);R::Detach(other);
 std::puts("PASS primary route, private full atlas reference, original restoration, copy/update invalidation, device and generation isolation, successful submission, reset/free, synchronized downstream handle recycling across threads");
}
