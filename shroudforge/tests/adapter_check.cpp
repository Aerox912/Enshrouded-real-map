// Standalone test executable. No game code or Vulkan instance.
#include <windows.h>
#include "shroudforge_mod_native.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <filesystem>
#define CHECK(x) do { if(!(x)){std::fprintf(stderr,"FAIL line %d: %s (%lu)\n",__LINE__,#x,GetLastError());std::exit(1);}}while(0)
static ShroudforgeNativeLifecycleFactory factory;
static uint32_t reg(const ShroudforgeModHost*,const char*,ShroudforgeNativeFunction f, void* ctx){return f&&ctx;}
static uint32_t bindFactory(const ShroudforgeModHost*,ShroudforgeNativeLifecycleFactory f){CHECK(f&&!factory);factory=f;return 1;}
static void logger(void*,SFNativeLogLevelV1,const uint8_t*,uint32_t){}
struct Module {
    HMODULE lib{};
    SFNativeHostV1 h{};
    SFNativePluginV1 p{};
    void stage(const wchar_t* path, const char* owner) {
        auto file=std::filesystem::canonical(path);
        lib=LoadLibraryExW(file.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);CHECK(lib);
        auto init=reinterpret_cast<ShroudforgeModNativeInitFunction>(GetProcAddress(lib,SHROUDFORGE_MOD_NATIVE_INIT_EXPORT));CHECK(init);
        ShroudforgeModHost m{};m.size=sizeof(m);m.mod_id=owner;m.abi_version=SHROUDFORGE_MOD_NATIVE_ABI_VERSION;
        m.register_function=reg;m.register_lifecycle=bindFactory;factory=nullptr;
        CHECK(init(&m)==1&&factory);CHECK(!factory(1,sizeof(p),&p));
        h.struct_size=sizeof(h);h.abi_version=SF_NATIVE_HOST_ABI_V1;h.package_context=this;
        h.package_id_utf8=reinterpret_cast<const uint8_t*>(owner);h.package_id_length=uint32_t(strlen(owner));h.package_generation=13;h.log=logger;
        h.process_target=SF_NATIVE_TARGET_CLIENT;
    }
    void end(){CHECK(!p.stop(p.plugin_context,&h)&&!p.shutdown(p.plugin_context,&h));}
};
std::wstring read(const wchar_t* name) {wchar_t text[32768]{};auto n=GetEnvironmentVariableW(name,text,32768);CHECK(n<32768);return text;}
int wmain(int argc, wchar_t** argv) {
    CHECK(argc == 3);
    const std::wstring mode = argv[2];
    constexpr auto layers = L"VK_INSTANCE_LAYERS";
    // Only the child fixture's environment changes.
    SetEnvironmentVariableW(L"VK_LAYER_PATH", nullptr);
    SetEnvironmentVariableW(L"VK_LOADER_LAYERS_DISABLE", nullptr);
    SetEnvironmentVariableW(L"VK_ADD_LAYER_PATH", nullptr);
    CHECK(SetEnvironmentVariableW(layers, L"VK_LAYER_unrelated"));
    Module hd;
    hd.stage(argv[1], "esm-real-map");
    CHECK(read(layers) == L"VK_LAYER_ESM_hd_map_lod;VK_LAYER_unrelated");
    if (mode == L"removed")
        CHECK(SetEnvironmentVariableW(layers, L"VK_LAYER_unrelated"));
    else if (mode == L"duplicate")
        CHECK(SetEnvironmentVariableW(layers, (read(layers) + L";vk_layer_esm_hd_map_lod").c_str()));
    else if (mode == L"override")
        CHECK(SetEnvironmentVariableW(L"VK_LAYER_PATH", L"other"));
    else
        CHECK(mode == L"alone");
    const auto status = hd.p.initialize(hd.p.plugin_context, &hd.h);
    CHECK((status == SF_NATIVE_STATUS_OK) == (mode == L"alone"));
    if (status == SF_NATIVE_STATUS_OK) {
        CHECK(!hd.p.update(hd.p.plugin_context, &hd.h, 1));
        ++hd.h.package_generation;
        CHECK(hd.p.update(hd.p.plugin_context, &hd.h, 2) != 0);
        --hd.h.package_generation;
        hd.end();
    }
    return 0;
}
