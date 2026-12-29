# ESM HD Map 0.3.0

A client-side replacement for the Enshrouded world map. The Vulkan layer uses the full 8192 × 8192 BC7 terrain atlas with 14 mip levels. The terrain shader removes contour lines and uses a −0.5 mip bias. The preview keeps terrain available while the full atlas loads.

## Requirements

Use the Windows x64 ShroudForge 1.9.0 integration with staged asset writes and the native package lifecycle. The layer checks the exact Enshrouded executable for Steam build 27410447. A different game build needs separate verification. The 8K atlas, preview and shader are required inputs. The source checkout alone is incomplete as a playable package.

## Setup

With the game closed, install the complete `esm-real-map` folder into the active ShroudForge client profile’s `mods` directory. Keep your existing `extended.mod.json` when upgrading. Enable HD Map, apply the profile and restart. **Extended zoom out** is off by default and requires a restart. Enable only one full-screen terrain replacement.

Keep the adapter, layer, manifest and generated descriptor from the same build. The adapter verifies the package before activation. See [credits](shroudforge/package/CREDITS.md) for attribution.

## Build from source

Use Visual Studio 2022 with the C++ x64 tools and CMake 3.25 or newer. Point `SF` to a [ShroudForge checkout at 45110729](https://github.com/bonsaibauer/shroudforge/commit/451107295a01c0a0a7965a62dbc92c8778844729) with submodules initialized. This is the SDK revision used for the offline build.

The new build validates each input against [the pinned profile](shroudforge/profile.json), derives the terrain patch locally, builds the graphics layer and binds the adapter to that layer’s hashes. It does not redistribute the 8K atlas in Git.

Use Vulkan-Headers v1.3.282 and Python 3.9 or later. Set `HD_ASSETS` to an authorized 0.3.0 assets directory containing `map.bc7`, `map-preview.bc7` and `map-shader.bin`. The old 0.2.1 assets are incompatible.

From the repository root in PowerShell, using your own local paths

```powershell
cmake -S shroudforge -B build/sf -G "Visual Studio 17 2022" -A x64 -DSF=C:/src/shroudforge -DVULKAN_HEADERS=C:/src/Vulkan-Headers/include -DHD_ASSETS=C:/inputs/hd-map/assets
cmake --build build/sf --config Release
```

The installable folder is `build/sf/mods/esm-real-map`. Use the full folder.

## Verification

For the offline tests, build ShroudForge’s native Release targets first. Set `SF_BUILD` to its native build directory if it differs from `<SF>/build/native-runtime`.

```powershell
cmake -S shroudforge -B build/sf -DBUILD_TESTING=ON
cmake --build build/sf --config Release
ctest --test-dir build/sf -C Release --output-on-failure
```

The tests cover adapter startup and rejected layer configurations, routing, a simulated atlas upload and both embedded Vulkan shaders. They do not launch the game.

[Research examples](README-research.md) and the [0.2.1 component](mods/esm-real-map/) remain separate from this build. See [ShroudForge source](shroudforge/) and [research credits](CREDITS.md).
