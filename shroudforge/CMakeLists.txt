cmake_minimum_required(VERSION 3.25)
project(esm_hd_map LANGUAGES CXX)
set(SF "" CACHE PATH "ShroudForge checkout with native lifecycle support")
set(VULKAN_HEADERS "" CACHE PATH "Vulkan-Headers include directory")
set(HD_ASSETS "" CACHE PATH "Authorized HD Map 0.3.0 assets directory")
set(bridge "${SF}/modules/mod-runtime/native_bridge")
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT EXISTS "${bridge}/shroudforge_mod_native.h"
   OR NOT EXISTS "${VULKAN_HEADERS}/vulkan/vk_layer.h" OR NOT EXISTS "${HD_ASSETS}/map.bc7")
    message(FATAL_ERROR "Use MSVC x64 and set SF, VULKAN_HEADERS and HD_ASSETS as described in README.md")
endif()
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
include_directories(src "${CMAKE_CURRENT_BINARY_DIR}" "${VULKAN_HEADERS}" "${bridge}")
set(package "${CMAKE_BINARY_DIR}/mods/esm-real-map")
set(layer "${package}/native/hd-map-lod")
set(manifest VkLayer_ESM_hd_map_lod.json)
set(generator "${CMAKE_CURRENT_SOURCE_DIR}/generate.py")
foreach(file mod.json extended.mod.json native-plugin.ini CREDITS.md README.md src/mod.lua src/profile.lua
             src/zoom.lua LICENSES/ShroudForge-MIT.txt
             LICENSES/Vulkan-Headers-Apache-2.0.txt)
    configure_file("package/${file}" "${package}/${file}" COPYONLY)
endforeach()
configure_file(../LICENSES/kfc-parser-GPL-3.0.txt "${package}/LICENSES/kfc-parser-GPL-3.0.txt" COPYONLY)
configure_file("${manifest}" "${layer}/${manifest}" COPYONLY)
foreach(file map.bc7 map-preview.bc7 map-shader.bin)
    configure_file("${HD_ASSETS}/${file}" "${package}/assets/${file}" COPYONLY)
    list(APPEND assets "${package}/assets/${file}")
endforeach()

add_custom_command(OUTPUT hd_map_lod_payload.h
    COMMAND Python3::Interpreter "${generator}" terrain "${package}/assets" hd_map_lod_payload.h
    DEPENDS generate.py profile.json ${assets} VERBATIM)
add_library(hd_map_lod_layer SHARED src/layer.cpp src/atlas.cpp src/atlas_route.cpp
    src/atlas_binding.cpp src/layer_exports.def hd_map_lod_payload.h)
target_compile_options(hd_map_lod_layer PRIVATE /W4 /WX /permissive- /EHsc)
target_link_options(hd_map_lod_layer PRIVATE "/PDBALTPATH:%_PDB%")
target_link_libraries(hd_map_lod_layer PRIVATE bcrypt)

add_custom_command(OUTPUT adapter_build_config.h "${layer}/hd_map_lod_provenance.json"
    COMMAND Python3::Interpreter "${generator}" bind "${layer}" adapter_build_config.h
    DEPENDS hd_map_lod_layer generate.py profile.json "${layer}/${manifest}" VERBATIM)
add_library(esm_real_map_native_adapter SHARED src/adapter.cpp adapter_build_config.h)
target_link_libraries(esm_real_map_native_adapter PRIVATE bcrypt advapi32)
set_target_properties(esm_real_map_native_adapter hd_map_lod_layer PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${layer}")
add_custom_command(OUTPUT "${layer}/esm_real_map_native_adapter.json"
    COMMAND Python3::Interpreter "${generator}" seal "${layer}"
    DEPENDS esm_real_map_native_adapter generate.py "${layer}/hd_map_lod_provenance.json" VERBATIM)
add_custom_target(hd_map ALL DEPENDS "${layer}/esm_real_map_native_adapter.json")

option(BUILD_TESTING "Build the offline routing, atlas and shader fixtures" OFF)
if(BUILD_TESTING)
    enable_testing()
    set(SF_BUILD "${SF}/build/native-runtime" CACHE PATH "ShroudForge native build directory")
    add_executable(route_fixture tests/route_fixture.cpp src/atlas_binding.cpp src/atlas_route.cpp)
    add_executable(atlas_gpu_test tests/gpu_test.cpp src/atlas.cpp)
    target_compile_definitions(atlas_gpu_test PRIVATE ESM_ATLAS_FIXTURE)
    target_link_libraries(atlas_gpu_test PRIVATE bcrypt)
    add_executable(shader_check tests/shader_check.cpp)
    add_dependencies(shader_check hd_map_lod_layer)
    target_include_directories(shader_check PRIVATE "${SF_BUILD}/_deps/sf_spirv_tools-src/include")
    target_link_libraries(shader_check PRIVATE "${SF_BUILD}/_deps/sf_spirv_tools-build/source/Release/SPIRV-Tools.lib")
    # The adapter verifies its host's module name. This is a standalone test, with no game code.
    add_executable(adapter_check tests/adapter_check.cpp)
    set_target_properties(adapter_check PROPERTIES OUTPUT_NAME "enshrouded"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/test-host")
    add_dependencies(adapter_check hd_map)
    foreach(mode alone removed duplicate override)
        add_test(NAME "adapter_${mode}" COMMAND adapter_check "$<TARGET_FILE:esm_real_map_native_adapter>" ${mode})
    endforeach()
    add_test(NAME routes COMMAND route_fixture)
    add_test(NAME atlas COMMAND atlas_gpu_test "${package}/assets/map.bc7")
    add_test(NAME shaders COMMAND shader_check "$<TARGET_FILE:hd_map_lod_layer>")
endif()
