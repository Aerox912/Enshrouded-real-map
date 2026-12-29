#include <spirv-tools/libspirv.hpp>
#include "lod_patch.h"
#include "hd_map_lod_payload.h"
#include <cstdio>
#include <vector>
#include <cstring>
#include <fstream>
#include <algorithm>
#define CHECK(x) do { if(!(x)){std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(int argc, char** argv){ CHECK(argc == 2);
    using namespace HdMapLod;
    using namespace Payload;
    std::ifstream in(argv[1],std::ios::binary);
    std::vector<uint8_t> lib((std::istreambuf_iterator<char>(in)),{});
    spvtools::SpirvTools validator(SPV_ENV_VULKAN_1_3);
    validator.SetMessageConsumer([](auto,auto,auto pos,const char* s){std::fprintf(stderr,"%zu %s\n",pos.index,s);});
    for (auto bytes : {Source,Candidate}) {
        CHECK(std::search(lib.begin(),lib.end(),bytes,bytes+sizeof(Source))!=lib.end());
        CHECK(validator.Validate(reinterpret_cast<const uint32_t*>(bytes),sizeof(Source)/4));
    }
    uint32_t original[sizeof(Source)/4],result[sizeof(Candidate)/4];
    memcpy(original,Source,sizeof(Source)); memcpy(result,Candidate,sizeof(Candidate));
    CHECK(original[1779]==253&&result[1779]==297&&result[1109]==0xbf000000);
    for(size_t i=0;i<std::size(result);i++){
        if(i>=3993 && i<=3995){CHECK(original[i]==64&&result[i]==253&&result[921]==0);}
        else if(i!=1779)CHECK(original[i]==result[i]);
    }
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.pCode=original;info.codeSize=sizeof(original);
    const uint32_t* forwarded=nullptr;
    auto pass=[&](auto,const auto* q,auto,auto){forwarded=q->pCode;return VK_SUCCESS;};
    auto route=[&](){return ForwardShaderModule(nullptr,&info,nullptr,nullptr,Source,sizeof(Source),Candidate,pass);};
    CHECK(route()==VK_SUCCESS&&forwarded==reinterpret_cast<const uint32_t*>(Candidate));
    original[1]^=1;CHECK(route()==VK_SUCCESS&&forwarded==original);
    puts("PASS both embedded Vulkan shaders validate. Exact terrain match only, contour mix 0, mip bias -0.5, all other source words identical.");
}
