#pragma once
#include <windows.h>
#include <vulkan/vulkan.h>
#include <cstring>

namespace HdMapLod::AtlasShaders {
// Only the exact forwarded terrain fragment can add an entry here. This
// registry is independent of the finite F2 reporting window.
struct Entry { VkDevice device{}; VkShaderModule module{}; };
inline Entry entries[64]{};
inline SRWLOCK gate=SRWLOCK_INIT;
inline void Created(VkDevice d,VkShaderModule m,bool exact) noexcept {
    if(!d || !m)return;
    AcquireSRWLockExclusive(&gate);
    Entry* available=nullptr;
    for(auto& e:entries){
        if(e.device==d && e.module==m){ if(!exact)e={}; ReleaseSRWLockExclusive(&gate);return; }
        if(!available && !e.module)available=&e;
    }
    if(exact && available)*available={d,m};
    ReleaseSRWLockExclusive(&gate);
}
inline void RetireDevice(VkDevice d) noexcept {
    AcquireSRWLockExclusive(&gate);
    for(auto& e:entries)if(e.device==d)e={};
    ReleaseSRWLockExclusive(&gate);
}
inline bool Matches(VkDevice d,const VkGraphicsPipelineCreateInfo& info) noexcept {
    if(!info.pStages || !info.stageCount || info.stageCount>16 ||
       (info.flags & VK_PIPELINE_CREATE_LIBRARY_BIT_KHR))return false;
    VkShaderModule fragment{};
    for(unsigned i=0;i<info.stageCount;i++){
        const auto& stage=info.pStages[i];
        if(stage.stage!=VK_SHADER_STAGE_FRAGMENT_BIT)continue;
        if(fragment || stage.pNext || stage.flags || stage.pSpecializationInfo || !stage.module ||
           !stage.pName || std::strcmp(stage.pName,"fs_main")!=0)return false;
        fragment=stage.module;
    }
    if(!fragment)return false;
    bool found=false;
    AcquireSRWLockShared(&gate);
    for(const auto& e:entries)if(e.device==d && e.module==fragment){found=true;break;}
    ReleaseSRWLockShared(&gate);
    return found;
}
}
