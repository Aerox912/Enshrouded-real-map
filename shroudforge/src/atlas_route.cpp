#include "atlas_route.h"
#include "atlas_binding.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef DrawState
#ifndef VK_EXT_device_generated_commands
struct VkGeneratedCommandsInfoEXT;
using PFN_vkCmdExecuteGeneratedCommandsEXT = void (VKAPI_PTR*)(VkCommandBuffer,VkBool32,const VkGeneratedCommandsInfoEXT*);
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>
#include <memory>
#include <vector>
#include <type_traits>
#include <unordered_map>

namespace HdMapLod::AtlasRoute {
namespace {
namespace AB = AtlasBinding;
using U64 = std::uint64_t;
constexpr unsigned MaxSets = 16, MaxOffsets = 128;
template<class T> struct Ref { T h{}; U64 gen{}; };
template<class M,class K> auto get(M& map,K key) noexcept -> typename M::mapped_type* {
    const auto i=map.find(key); return i==map.end()?nullptr:&i->second;
}
struct Image { U64 gen{}; bool bound{}; };
struct View { U64 gen{}; Ref<VkImage> image; };
struct SetLayout { U64 gen{}; AB::Layout shape{}; unsigned dyn{}; bool cloneable{}, dynKnown{}; };
struct PipeLayout {
    U64 gen{}; unsigned n{};
    std::array<Ref<VkDescriptorSetLayout>,MaxSets> sets{};
    std::array<unsigned,MaxSets> dyn{};
};
struct Set { U64 gen{}; VkDescriptorPool pool{}; Ref<VkDescriptorSetLayout> layout; Ref<VkImageView> view; VkImageLayout imageLayout{}; };
struct PipelineInfo { U64 gen{}; Ref<VkPipelineLayout> layout; };
struct Bound {
    Ref<VkPipelineLayout> layout;
    Ref<VkDescriptorSet> set;
    unsigned n{};
    std::array<unsigned,MaxOffsets> offsets{};
};
thread_local unsigned internal{};
struct Inside { Inside(){++internal;} ~Inside(){--internal;} };
struct Command {
    VkCommandPool pool{}; bool primary{}, recording{}, executable{};
    Ref<VkPipeline> pipeline; Bound bound;
    AB::Arena arena; U64 draws{};
    VkDevice owner{}; AB::Dispatch api{};
    bool retired{}; std::shared_ptr<Command> nextRetired;
    ~Command() { if(retired && arena.pool){Inside direct;arena.Release(owner,api);} }
};
struct Device {
    U64 seq{};
    VkDevice handle{}; VkImageView atlas{}; AB::Dispatch api{};
    bool qualified{}; Counters stats{};
    std::unordered_map<VkImage,Image> images;
    std::unordered_map<VkImageView,View> views;
    std::unordered_map<VkDescriptorSetLayout,SetLayout> layouts;
    std::unordered_map<VkPipelineLayout,PipeLayout> pipeLayouts;
    std::unordered_map<VkDescriptorSet,Set> sets;
    std::unordered_map<VkDescriptorPool,VkDescriptorPoolCreateFlags> ordinaryPools;
    std::unordered_map<VkPipeline,PipelineInfo> pipes;
    std::unordered_map<VkCommandBuffer,std::shared_ptr<Command>> commands;
    std::unordered_map<VkCommandPool,bool> cmdPools;
};
std::recursive_mutex gate;
std::array<Device,4> devices;
U64 serial{};
std::atomic_bool lostRoutes{};
std::atomic_uint attached{};
Device* device(VkDevice h) noexcept {
    for(auto& d:devices) if(h && d.handle==h)return &d;
    return nullptr;
}
template<class F> void change(VkDevice h,F&& f) noexcept {
    std::lock_guard lock(gate);
    if(auto* d=device(h))try{f(*d);}catch(...){d->qualified=false;}
}
template<class F> void command(VkCommandBuffer cb,F&& f) noexcept {
    std::lock_guard lock(gate);
    for(auto& d:devices) if(auto* c=get(d.commands,cb)){f(d,**c);return;}
}
template<class Map,class K> auto alive(Map& map,Ref<K> r) noexcept -> typename Map::mapped_type* {
    auto* entry=get(map,r.h);return entry && entry->gen==r.gen?entry:nullptr;
}
template<class M,class K,class V> void put(Device& d,M& map,K key,V val,size_t cap) {
    if(map.size()>=cap && !map.contains(key)) {d.qualified=false;return;}
    map.insert_or_assign(key,std::move(val));
}
using CommandRef = std::shared_ptr<Command>;
CommandRef retain(VkCommandBuffer cb) noexcept {
    std::lock_guard lock(gate);
    for(auto& d:devices)if(auto* c=get(d.commands,cb))return *c;
    return {};
}
void clearRecording(Command& c) noexcept {
    c.recording=c.executable=false;c.bound={};c.pipeline={};c.draws=0;
}
void resetRecording(const CommandRef& c,bool begin=false) noexcept {
    if(!c)return;
    {std::lock_guard lock(gate);if(c->retired)return;clearRecording(*c);c->recording=begin&&c->primary;}
    Inside direct;c->arena.Reset(c->owner,c->api);
}
// Detach ownership before forwarding native free/destroy, so a downstream
// allocation reusing the same number creates a separate recorder and private pool.
void retireCommand(CommandRef& head,CommandRef& current) noexcept {
    current->retired=true;current->nextRetired=std::move(head);head=std::move(current);
}
void releaseRetired(CommandRef head) noexcept {
    while(head){auto next=std::move(head->nextRetired);head=std::move(next);}
}
// All supported call metadata is consumed synchronously while the caller owns it.
struct Operations {
    template<class... A> static void after(A...) noexcept {}
};
struct ImageCreate:Operations {
 static void after(VkResult r,VkDevice dev,const VkImageCreateInfo* i,const VkAllocationCallbacks*,VkImage* out){
    if(r==VK_SUCCESS && i && out)change(dev,[&](Device& d){ d.images.erase(*out);
        if(AB::IsProxy(*i))put(d,d.images,*out,Image{++d.seq,false},128);});
 }
};
struct ImageDestroy:Operations { static void before(VkDevice dev,VkImage h,const VkAllocationCallbacks*){change(dev,[&](Device& d){d.images.erase(h);});} };
struct ImageBind:Operations { static void after(VkResult r,VkDevice dev,VkImage im,VkDeviceMemory mem,VkDeviceSize){
    if(r==VK_SUCCESS && mem)change(dev,[&](Device& d){if(auto* v=get(d.images,im))v->bound=true;});
} };
struct ImageBind2:Operations { static void after(VkResult r,VkDevice dev,unsigned n,const VkBindImageMemoryInfo* list){
    if(r==VK_SUCCESS && list)change(dev,[&](Device& d){for(unsigned j=0;j<n;++j)
        if(auto* v=get(d.images,list[j].image))v->bound=list[j].memory && !list[j].pNext;});
} };
struct ViewCreate:Operations { static void after(VkResult r,VkDevice dev,const VkImageViewCreateInfo* i,const VkAllocationCallbacks*,VkImageView* out){
    if(r==VK_SUCCESS && i && out)change(dev,[&](Device& d){d.views.erase(*out);
        auto* im=get(d.images,i->image); if(im && AB::IsProxyView(*i))
            put(d,d.views,*out,View{++d.seq,{i->image,im->gen}},512);});
} };
struct ViewDestroy:Operations { static void before(VkDevice dev,VkImageView h,const VkAllocationCallbacks*){change(dev,[&](Device& d){d.views.erase(h);});} };
struct LayoutCreate:Operations { static void after(VkResult r,VkDevice dev,const VkDescriptorSetLayoutCreateInfo* i,const VkAllocationCallbacks*,VkDescriptorSetLayout* out){
    if(r!=VK_SUCCESS||!i||!out)return;
    change(dev,[&](Device& d){
        SetLayout l{};l.gen=++d.seq;l.cloneable=AB::Layout::Read(*i,l.shape);
        // Dynamic offset counts are fixed by the layout. Variable-count bindings
        // cannot be dynamic. Unknown extension chains are rejected.
        l.dynKnown=i->bindingCount==0 || i->pBindings;
        for(auto* p=static_cast<const VkBaseInStructure*>(i->pNext);p;p=p->pNext)
            if(p->sType!=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO)l.dynKnown=false;
        for(unsigned j=0;l.dynKnown && j<i->bindingCount;++j){
            const auto& b=i->pBindings[j];
            if(b.descriptorType==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC || b.descriptorType==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC){
                if(b.descriptorCount>MaxOffsets-l.dyn){l.dynKnown=false;break;}l.dyn+=b.descriptorCount;
            }
        }
        put(d,d.layouts,*out,l,8192);
    });
} };
struct LayoutDestroy:Operations {static void before(VkDevice dev,VkDescriptorSetLayout h,const VkAllocationCallbacks*){change(dev,[&](Device& d){d.layouts.erase(h);});}};
struct PipeLayoutCreate:Operations {static void after(VkResult r,VkDevice dev,const VkPipelineLayoutCreateInfo* i,const VkAllocationCallbacks*,VkPipelineLayout* out){
    if(r!=VK_SUCCESS||!out||!i)return;
    change(dev,[&](Device& d){
        d.pipeLayouts.erase(*out); if(i->pNext||i->flags||i->setLayoutCount>MaxSets||i->setLayoutCount<2||!i->pSetLayouts)return;
        PipeLayout pl{};pl.gen=++d.seq;pl.n=i->setLayoutCount;
        for(unsigned j=0;j<pl.n;++j){
            auto* l=get(d.layouts,i->pSetLayouts[j]);if(!l || !l->dynKnown)return;
            pl.sets[j]={i->pSetLayouts[j],l->gen};pl.dyn[j]=l->dyn;
        }
        put(d,d.pipeLayouts,*out,pl,8192);
    });
}};
struct PipeLayoutDestroy:Operations {static void before(VkDevice dev,VkPipelineLayout h,const VkAllocationCallbacks*){change(dev,[&](Device& d){d.pipeLayouts.erase(h);});}};
struct SetAllocate:Operations {static void after(VkResult r,VkDevice dev,const VkDescriptorSetAllocateInfo* i,VkDescriptorSet* out){
    if(r!=VK_SUCCESS||!i||!out)return;
    change(dev,[&](Device& d){for(unsigned j=0;j<i->descriptorSetCount;++j){
        d.sets.erase(out[j]);if(i->pNext||!i->pSetLayouts)continue;
        auto lay=i->pSetLayouts[j];auto* l=get(d.layouts,lay);if(l && l->cloneable)
            put(d,d.sets,out[j],Set{++d.seq,i->descriptorPool,{lay,l->gen}},65536);
    }});
}};
// Pool resets/frees may fail. Dropping private eligibility on failure is
// conservative and prevents a recycled number being mistaken for the old set.
struct SetFree:Operations {static void before(VkDevice dev,VkDescriptorPool pool,unsigned n,const VkDescriptorSet* list){
    if(list)change(dev,[&](Device& d){for(unsigned i=0;i<n;++i){
        auto* set=get(d.sets,list[i]);if(set && set->pool==pool)d.sets.erase(list[i]);
    }});
}};
void forgetSets(Device& d,VkDescriptorPool pool) noexcept {
    std::erase_if(d.sets,[&](const auto& p){return p.second.pool==pool;});
}
struct SetPoolReset:Operations {static void before(VkDevice dev,VkDescriptorPool p,VkDescriptorPoolResetFlags){
    change(dev,[&](Device& d){forgetSets(d,p);});
}};
struct SetPoolDestroy:Operations {static void before(VkDevice dev,VkDescriptorPool p,const VkAllocationCallbacks*){
    change(dev,[&](Device& d){forgetSets(d,p);d.ordinaryPools.erase(p);});
}};
int mapOffset(Device& d,const Set& s,unsigned binding,unsigned array,unsigned count) noexcept {
    auto* l=alive(d.layouts,s.layout);if(!l||!count||binding>3)return -1;
    unsigned offset=0;
    for(unsigned j=0;j<l->shape.count;++j) {
        auto& slot=l->shape.slots[j];if(slot.binding<binding)continue;
        if(slot.binding==3)return (slot.binding==binding && array) || offset>=count?-1:static_cast<int>(offset);
        if(slot.binding==binding && array>=slot.count)return -1;
        offset+=slot.count-(slot.binding==binding?array:0);
    }
    return -1;
}
struct Update:Operations {static void after(int,VkDevice dev,unsigned nw,const VkWriteDescriptorSet* w,unsigned nc,const VkCopyDescriptorSet* cp){
    change(dev,[&](Device& d){
        for(unsigned j=0;j<nw;++j){const auto& a=w[j];auto* dst=get(d.sets,a.dstSet);if(!dst)continue;
            int k=mapOffset(d,*dst,a.dstBinding,a.dstArrayElement,a.descriptorCount);if(k<0)continue;
            dst->view={};dst->imageLayout={};
            if(a.descriptorType!=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE||a.pNext||!a.pImageInfo)continue;
            const auto& spec=a.pImageInfo[k];auto* view=get(d.views,spec.imageView);
            if(view && (spec.imageLayout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || spec.imageLayout==VK_IMAGE_LAYOUT_GENERAL)){
                dst->view={spec.imageView,view->gen};dst->imageLayout=spec.imageLayout;
            }
        }
        for(unsigned j=0;j<nc;++j){const auto& a=cp[j];auto* dst=get(d.sets,a.dstSet);if(!dst)continue;
            int k=mapOffset(d,*dst,a.dstBinding,a.dstArrayElement,a.descriptorCount);if(k<0)continue;
            auto* src=get(d.sets,a.srcSet);Ref<VkImageView> v{};VkImageLayout il{};
            if(src&&!a.pNext && k==mapOffset(d,*src,a.srcBinding,a.srcArrayElement,a.descriptorCount)){v=src->view;il=src->imageLayout;}
            dst->view=v;dst->imageLayout=il;
        }
    });
}};
struct TemplateUpdate:Operations {static void after(int,VkDevice dev,VkDescriptorSet s,VkDescriptorUpdateTemplate,const void*){
    change(dev,[&](Device& d){if(auto* set=get(d.sets,s))set->view={};});
}};
struct CreateCommandPool:Operations {static void after(VkResult r,VkDevice h,const VkCommandPoolCreateInfo* i,const VkAllocationCallbacks*,VkCommandPool* out){
    if(r==VK_SUCCESS && i && out)change(h,[&](Device& d){d.cmdPools.erase(*out);
        if(!i->pNext && !(i->flags & ~(VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT|VK_COMMAND_POOL_CREATE_TRANSIENT_BIT)))put(d,d.cmdPools,*out,true,1024);
    });
}};
struct AllocateCommands:Operations {static void after(VkResult r,VkDevice dev,const VkCommandBufferAllocateInfo* i,VkCommandBuffer* out){
    if(r==VK_SUCCESS && i && out)change(dev,[&](Device& d){for(unsigned j=0;j<i->commandBufferCount;++j){
        if(d.commands.contains(out[j]) || d.commands.size()>=8192){d.qualified=false;continue;}
        auto c=std::make_shared<Command>();c->owner=dev;c->api=d.api;c->pool=i->commandPool;
        c->primary=!i->pNext && d.cmdPools.contains(i->commandPool) && i->level==VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        d.commands.emplace(out[j],std::move(c));
    }});
}};
struct FreeCommands {
 template<class F> static void run(F f,VkDevice dev,VkCommandPool pool,unsigned n,const VkCommandBuffer* cb){
    CommandRef retired;
    change(dev,[&](Device& d){for(unsigned j=0;j<n;++j){auto it=d.commands.find(cb[j]);
        if(it!=d.commands.end() && it->second->pool==pool){retireCommand(retired,it->second);d.commands.erase(it);}
    }});
    f(dev,pool,n,cb);releaseRetired(std::move(retired));
 }
};
struct ResetCommandPool {
 template<class F> static VkResult run(F f,VkDevice dev,VkCommandPool p,VkCommandPoolResetFlags flags){
    std::vector<CommandRef> original;
    change(dev,[&](Device& d){for(auto& [_,c]:d.commands)if(c->pool==p)original.push_back(c);});
    auto result=f(dev,p,flags);
    if(result==VK_SUCCESS)for(auto& c:original)resetRecording(c);
    return result;
 }
};
struct DestroyCommandPool {
 template<class F> static void run(F f,VkDevice dev,VkCommandPool p,const VkAllocationCallbacks* alloc){
    CommandRef retired;
    change(dev,[&](Device& d){d.cmdPools.erase(p);for(auto it=d.commands.begin();it!=d.commands.end();){
        if(it->second->pool==p){retireCommand(retired,it->second);it=d.commands.erase(it);}else ++it;
    }});
    f(dev,p,alloc);releaseRetired(std::move(retired));
 }
};
struct Begin {
 template<class F> static VkResult run(F f,VkCommandBuffer cb,const VkCommandBufferBeginInfo* info){
    auto c=retain(cb);auto r=f(cb,info);
    if(r==VK_SUCCESS)resetRecording(c,info && !info->pNext);
    else if(c){std::lock_guard lock(gate);c->recording=c->executable=false;}
    return r;
 }
};
struct End {
 template<class F> static VkResult run(F f,VkCommandBuffer cb){
    auto c=retain(cb);auto r=f(cb);
    if(c){std::lock_guard lock(gate);c->executable=!c->retired && c->recording && r==VK_SUCCESS;c->recording=false;}
    return r;
 }
};
struct ResetCommand {
 template<class F> static VkResult run(F f,VkCommandBuffer cb,VkCommandBufferResetFlags flags){
    auto c=retain(cb);auto r=f(cb,flags);if(r==VK_SUCCESS)resetRecording(c);return r;
 }
};
struct BindPipeline:Operations {static void after(int,VkCommandBuffer cb,VkPipelineBindPoint bp,VkPipeline h){
    if(bp==VK_PIPELINE_BIND_POINT_GRAPHICS)command(cb,[&](Device& d,Command& c){auto* p=get(d.pipes,h);c.pipeline=p?Ref<VkPipeline>{h,p->gen}:Ref<VkPipeline>{};});
}};
struct BindSets:Operations {static void after(int,VkCommandBuffer cb,VkPipelineBindPoint bp,VkPipelineLayout h,unsigned first,unsigned n,const VkDescriptorSet* sets,unsigned offsets,const unsigned* values){
    if(bp!=VK_PIPELINE_BIND_POINT_GRAPHICS||!n)return;
    command(cb,[&](Device& d,Command& c){
        auto* p=get(d.pipeLayouts,h);
        if(!p||p->gen!=c.bound.layout.gen||h!=c.bound.layout.h)c.bound={};
        if(first>1 || n<=1-first)return;
        c.bound={};if(!p||!sets||first>p->n||n>p->n-first || (offsets&&!values))return;
        const auto j=1-first;auto* s=get(d.sets,sets[j]);if(!s || p->sets[1].gen!=s->layout.gen||p->sets[1].h!=s->layout.h)return;
        unsigned pos=0,total=0;
        for(unsigned slot=0;slot<n;++slot){auto amount=p->dyn[first+slot];
            if(amount>MaxOffsets-total)return;if(slot<j)pos+=amount;total+=amount;}
        if(offsets!=total)return;
        c.bound.set={sets[j],s->gen};c.bound.layout={h,p->gen};c.bound.n=p->dyn[1];
        if(c.bound.n)std::copy_n(values+pos,c.bound.n,c.bound.offsets.begin());
    });
}};
struct InvalidateGraphics:Operations {template<class... T>static void after(int,VkCommandBuffer cb,T...){
    command(cb,[](Device&,Command& c){c.pipeline={};c.bound={};});
}};


// VkDevice/command buffer owners are externally synchronized by Vulkan. We
// snapshot tracked state under the gate; no mutex is held during the draw.
struct RouteDraw {
 template<class F,class... A> static void run(F f,VkCommandBuffer cb,unsigned count,unsigned instances,A... args){
    if(!count||!instances){f(cb,count,instances,args...);return;}
    VkDevice owner{};U64 deviceGeneration{};CommandRef cmd;AB::TerrainDraw state{};AB::Layout copied{};
    std::array<unsigned,MaxOffsets> offsets{};
    command(cb,[&](Device& d,Command& c){
        if(!d.qualified||lostRoutes||!c.recording)return;
        auto* pipe=alive(d.pipes,c.pipeline);if(!pipe)return;++d.stats.targetDraws;
        auto* pl=alive(d.pipeLayouts,pipe->layout);auto* s=alive(d.sets,c.bound.set);
        if(!pl||!s||pipe->layout.h!=c.bound.layout.h||pipe->layout.gen!=c.bound.layout.gen){++d.stats.missingSet;return;}
        auto* layout=alive(d.layouts,s->layout);
        if(!layout||!layout->cloneable||!d.atlas||layout->dyn!=c.bound.n){++d.stats.missingLayout;return;}
        auto* view=alive(d.views,s->view);auto* im=view?alive(d.images,view->image):nullptr;
        if(!im||!im->bound){++d.stats.missingProxy;return;}
        auto* flags=get(d.ordinaryPools,s->pool);if(!flags){++d.stats.missingLayout;return;}
        copied=layout->shape;offsets=c.bound.offsets;
        state={pipe->layout.h,c.bound.set.h,s->layout.h,&copied,c.bound.n,offsets.data(),d.atlas,*flags};
        owner=d.handle;deviceGeneration=d.stats.deviceGeneration;cmd=d.commands.at(cb);
    });
    if(!owner){f(cb,count,instances,args...);return;}
    bool routed;
    {Inside direct; routed=AB::AroundDraw(owner,cb,cmd->api,cmd->arena,state,[&]{f(cb,count,instances,args...);});}
    command(cb,[&](Device& d,Command& c){
        if(cmd.get()!=&c || d.stats.deviceGeneration!=deviceGeneration)return;
        if(routed){++c.draws;++d.stats.routed;}else{++d.stats.cloneFailures;++d.stats.rejected;}
    });
 }
};
inline U64 utc() noexcept {
    FILETIME f;GetSystemTimePreciseAsFileTime(&f);
    return (static_cast<U64>(f.dwHighDateTime)<<32)|f.dwLowDateTime;
}
struct Submission {
    Device* d{};U64 id{},draws{};
    void include(VkCommandBuffer cb){command(cb,[&](Device& owner,Command& c){
        if(!c.primary||!c.executable||!c.draws)return;
        if(!d){d=&owner;id=owner.stats.deviceGeneration;}if(d==&owner)draws+=c.draws;
    });}
    void finish(VkResult r){if(r!=VK_SUCCESS||!d||!draws)return;std::lock_guard lock(gate);
        if(d->handle && d->stats.deviceGeneration==id){d->stats.submitted+=draws;d->stats.lastSubmittedUtc=utc();}}
};
struct Submit {
 template<class F>static VkResult run(F f,VkQueue q,unsigned n,const VkSubmitInfo* info,VkFence fence){
    Submission s;
    for(unsigned i=0;i<n;++i)for(unsigned j=0;j<info[i].commandBufferCount;++j)s.include(info[i].pCommandBuffers[j]);
    auto result=f(q,n,info,fence);s.finish(result);return result;
 }
};
struct Submit2 {
 template<class F>static VkResult run(F f,VkQueue q,unsigned n,const VkSubmitInfo2* info,VkFence fence){
    Submission s;
    for(unsigned i=0;i<n;++i)for(unsigned j=0;j<info[i].commandBufferInfoCount;++j)s.include(info[i].pCommandBufferInfos[j].commandBuffer);
    auto result=f(q,n,info,fence);s.finish(result);return result;
 }
};
template<class Fn,class Op,unsigned Id> struct Hook;
template<class R,class... A,class Op,unsigned Id> struct Hook<R(VKAPI_PTR*)(A...),Op,Id>{
    using Fn=R(VKAPI_PTR*)(A...);
    static inline std::array<std::atomic<Fn>,8> targets{};
    static inline thread_local unsigned nesting{};
    template<size_t I> static R VKAPI_CALL call(A... a){
        Fn f=targets[I].load();
        if(internal||nesting||!attached.load(std::memory_order_relaxed))return f(a...);
        struct Scope {Scope(){++nesting;}~Scope(){--nesting;}} scope;
        if constexpr(requires{Op::before(a...);})Op::before(a...);
        if constexpr(requires{Op::run(f,a...);})return Op::run(f,a...);
        else if constexpr(std::is_void_v<R>){f(a...);Op::after(0,a...);}
        else{auto r=f(a...);Op::after(r,a...);return r;}
    }
    static PFN_vkVoidFunction wrap(PFN_vkVoidFunction raw){
        constexpr std::array<Fn,8> wrappers{call<0>,call<1>,call<2>,call<3>,call<4>,call<5>,call<6>,call<7>};
        auto fn=reinterpret_cast<Fn>(raw);
        for(auto w:wrappers)if(w==fn)return raw;
        for(unsigned j=0;j<targets.size();++j){Fn prev{};
            if(targets[j].compare_exchange_strong(prev,fn)||prev==fn)return reinterpret_cast<PFN_vkVoidFunction>(wrappers[j]);}
        lostRoutes=true;return raw;
    }
};
struct PoolCreate:Operations {static void after(VkResult r,VkDevice dev,const VkDescriptorPoolCreateInfo* i,const VkAllocationCallbacks*,VkDescriptorPool* out){
    if(r==VK_SUCCESS&&i&&out)change(dev,[&](Device& d){d.ordinaryPools.erase(*out);
        if(!i->pNext && !(i->flags & ~(VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT|VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT)))put(d,d.ordinaryPools,*out,i->flags,16384);});
}};
} // namespace

void Attach(VkDevice h,PFN_vkGetDeviceProcAddr gdpa,VkImageView atlas) noexcept {
    if(!h||!gdpa||!atlas)return;
    AB::Dispatch api{};
#define GET(field,name) api.field=reinterpret_cast<PFN_##name>(gdpa(h,#name))
    GET(createPool,vkCreateDescriptorPool);GET(allocate,vkAllocateDescriptorSets);GET(update,vkUpdateDescriptorSets);
    GET(resetPool,vkResetDescriptorPool);GET(destroyPool,vkDestroyDescriptorPool);GET(bind,vkCmdBindDescriptorSets);
#undef GET
    if(!api.createPool||!api.allocate||!api.update||!api.resetPool||!api.destroyPool||!api.bind)return;
    std::lock_guard lock(gate);
    if(device(h))return;
    for(auto& d:devices)if(!d.handle){d.handle=h;d.atlas=atlas;d.api=api;d.qualified=true;d.stats.deviceGeneration=++serial;++attached;return;}
}
void Detach(VkDevice h) noexcept {
    CommandRef retired;
    {std::lock_guard lock(gate);auto* d=device(h);if(!d)return;
        for(auto& [_,c]:d->commands)retireCommand(retired,c);
        *d=Device{};--attached;
    }
    releaseRetired(std::move(retired));
}
void Pipeline(VkDevice dev,VkPipeline h,VkPipelineLayout lay,bool target) noexcept {
    if(!h)return;change(dev,[&](Device& d){d.pipes.erase(h);auto* p=get(d.pipeLayouts,lay);
        if(target && p)put(d,d.pipes,h,PipelineInfo{++d.seq,{lay,p->gen}},8192);});
}
void RetirePipeline(VkDevice dev,VkPipeline h) noexcept {change(dev,[&](Device& d){d.pipes.erase(h);});}
Counters Read(VkDevice dev) noexcept {std::lock_guard lock(gate);auto* d=device(dev);return d?d->stats:Counters{};}
PFN_vkVoidFunction Proc(const char* name,PFN_vkVoidFunction downstream) noexcept {
    if(!name||!downstream)return nullptr;
#define ALIAS(n,t,op) if(std::strcmp(name,#n)==0)return Hook<PFN_##t,op,__COUNTER__>::wrap(downstream)
#define OBS(n,op) ALIAS(n,n,op)
    OBS(vkCreateImage,ImageCreate);OBS(vkDestroyImage,ImageDestroy);
    OBS(vkBindImageMemory,ImageBind);OBS(vkBindImageMemory2,ImageBind2);OBS(vkBindImageMemory2KHR,ImageBind2);
    OBS(vkCreateImageView,ViewCreate);OBS(vkDestroyImageView,ViewDestroy);
    OBS(vkCreateDescriptorSetLayout,LayoutCreate);OBS(vkDestroyDescriptorSetLayout,LayoutDestroy);
    OBS(vkCreatePipelineLayout,PipeLayoutCreate);OBS(vkDestroyPipelineLayout,PipeLayoutDestroy);
    OBS(vkCreateDescriptorPool,PoolCreate);OBS(vkResetDescriptorPool,SetPoolReset);OBS(vkDestroyDescriptorPool,SetPoolDestroy);
    OBS(vkAllocateDescriptorSets,SetAllocate);OBS(vkFreeDescriptorSets,SetFree);OBS(vkUpdateDescriptorSets,Update);
    OBS(vkUpdateDescriptorSetWithTemplate,TemplateUpdate);OBS(vkUpdateDescriptorSetWithTemplateKHR,TemplateUpdate);
    OBS(vkAllocateCommandBuffers,AllocateCommands);OBS(vkFreeCommandBuffers,FreeCommands);
    OBS(vkCreateCommandPool,CreateCommandPool);OBS(vkResetCommandPool,ResetCommandPool);OBS(vkDestroyCommandPool,DestroyCommandPool);
    OBS(vkBeginCommandBuffer,Begin);OBS(vkEndCommandBuffer,End);OBS(vkResetCommandBuffer,ResetCommand);
    OBS(vkCmdBindPipeline,BindPipeline);OBS(vkCmdBindDescriptorSets,BindSets);
    OBS(vkCmdDraw,RouteDraw);OBS(vkCmdDrawIndexed,RouteDraw);
    OBS(vkCmdExecuteCommands,InvalidateGraphics);OBS(vkCmdBindShadersEXT,InvalidateGraphics);
    OBS(vkCmdBindDescriptorSets2KHR,InvalidateGraphics);ALIAS(vkCmdBindDescriptorSets2,vkCmdBindDescriptorSets2KHR,InvalidateGraphics);
    OBS(vkCmdPushDescriptorSetKHR,InvalidateGraphics);ALIAS(vkCmdPushDescriptorSet,vkCmdPushDescriptorSetKHR,InvalidateGraphics);
    OBS(vkCmdPushDescriptorSetWithTemplateKHR,InvalidateGraphics);ALIAS(vkCmdPushDescriptorSetWithTemplate,vkCmdPushDescriptorSetWithTemplateKHR,InvalidateGraphics);
    OBS(vkCmdPushDescriptorSet2KHR,InvalidateGraphics);ALIAS(vkCmdPushDescriptorSet2,vkCmdPushDescriptorSet2KHR,InvalidateGraphics);
    OBS(vkCmdPushDescriptorSetWithTemplate2KHR,InvalidateGraphics);ALIAS(vkCmdPushDescriptorSetWithTemplate2,vkCmdPushDescriptorSetWithTemplate2KHR,InvalidateGraphics);
    OBS(vkCmdSetDescriptorBufferOffsetsEXT,InvalidateGraphics);OBS(vkCmdBindDescriptorBuffersEXT,InvalidateGraphics);
    OBS(vkCmdSetDescriptorBufferOffsets2EXT,InvalidateGraphics);OBS(vkCmdBindDescriptorBufferEmbeddedSamplers2EXT,InvalidateGraphics);
    OBS(vkCmdBindDescriptorBufferEmbeddedSamplersEXT,InvalidateGraphics);
    OBS(vkCmdExecuteGeneratedCommandsEXT,InvalidateGraphics);
    OBS(vkCmdExecuteGeneratedCommandsNV,InvalidateGraphics);OBS(vkCmdBindPipelineShaderGroupNV,InvalidateGraphics);
    OBS(vkQueueSubmit,Submit);OBS(vkQueueSubmit2,Submit2);OBS(vkQueueSubmit2KHR,Submit2);
#undef OBS
#undef ALIAS
    return nullptr;
}
} // namespace HdMapLod::AtlasRoute
