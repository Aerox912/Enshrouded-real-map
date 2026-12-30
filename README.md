# Real Map 0.3.0

[**Download Real Map 0.3.0 for Windows x64 (8K ZIP)**](https://github.com/Aerox912/Enshrouded-real-map/releases/download/v0.3.0/Enshrouded-Real-Map-8K-0.3.0-ShroudForge.zip) · [Latest release](https://github.com/Aerox912/Enshrouded-real-map/releases/latest)

A client-side replacement for the Enshrouded world map. The Vulkan layer uses the full 8192 × 8192 BC7 terrain atlas with 14 mip levels. The terrain shader removes contour lines and uses a −0.5 mip bias. The preview keeps terrain available while the full atlas loads.

## Requirements

- **ShroudForge 1.9.0 for Windows x64** with staged asset writes and the native package lifecycle from [PR #116](https://github.com/bonsaibauer/shroudforge/pull/116).
- **Enshrouded Steam build `27410447`**. The graphics layer checks the exact game executable. Other builds need separate verification.

[**Download the ShroudForge 1.9.0-dev.52821649307 client ZIP**](https://github.com/bonsaibauer/shroudforge/releases/download/v1.9.0-dev.52821649307/client-shroudforge-1.9.0-52821649307.zip). This [official development build](https://github.com/bonsaibauer/shroudforge/releases/tag/v1.9.0-dev.52821649307) includes the required features. Real Map passed offline tests against [ShroudForge 1.9.0 revision `96b9f7fb`](https://github.com/Aerox912/shroudforge/commit/96b9f7fb1f36caf4569419ce75487c62dcc23419). The linked development build has not been tested in-game with this ZIP.

## Install

1. Close Enshrouded. If you need ShroudForge, extract its client ZIP into the game folder so `dinput8.dll` and the `shroudforge` folder sit beside `enshrouded.exe`.
2. Find your active profile’s mods folder. **If you’re upgrading**, move the previous HD Map or Real Map folder outside it first. Keep its `extended.mod.json` for the next step.
   - **Default profile** uses `<game>/mods/` unless you configured a different folder.
   - **Named profiles** use `<game>/shroudforge/client-profiles/<profile-id>/mods/`.
3. Open the **Real Map ZIP** and copy the entire `real-map` folder from inside `mods` into that mods folder. Check that the manifest is at `mods/real-map/mod.json`. When upgrading, copy your previous `extended.mod.json` into the new folder to restore your settings.
4. Enable **Real Map** in ShroudForge, disable competing terrain replacements, apply the profile and restart the game. **Extended zoom out** is off by default and requires a restart when changed.

The ZIP includes the atlas, preview, shader and matching native files. Keep them together. The adapter verifies the graphics layer and its descriptors at startup.

## Build the ZIP

On Windows x64, install Visual Studio 2022 with the C++ desktop tools, CMake 3.25 or newer, Python 3.9 or newer and PowerShell. Use [Vulkan-Headers v1.3.282](https://github.com/KhronosGroup/Vulkan-Headers/tree/v1.3.282) and [ShroudForge revision `96b9f7fb`](https://github.com/Aerox912/shroudforge/commit/96b9f7fb1f36caf4569419ce75487c62dcc23419) with its submodules initialized.

The [tracked assets](shroudforge/assets/) include the 8K atlas, preview and shader. The generator verifies each file against the [pinned profile](shroudforge/profile.json), builds the contour-free shader and binds the adapter to the resulting layer. No game installation is needed for the build. Artwork remains the property of its creator. See [credits](shroudforge/package/CREDITS.md).

From this repository in PowerShell, adjust the paths to your local checkouts.

```powershell
.\build-shroudforge.ps1 -ShroudForge C:\src\shroudforge -VulkanHeaders C:\src\Vulkan-Headers\include
```

The script writes `build/Enshrouded-Real-Map-8K-0.3.0-ShroudForge.zip` and prints its SHA-256. Use `-Python` to select a Python executable or `-OutputDirectory` for another destination. Existing archives are preserved.

## Offline verification

To test before packaging, supply the directory containing ShroudForge’s built native Release targets.

```powershell
.\build-shroudforge.ps1 -ShroudForge C:\src\shroudforge -VulkanHeaders C:\src\Vulkan-Headers\include -ShroudForgeBuild C:\src\shroudforge\build\native-runtime -OutputDirectory build\tested
```

The seven tests cover adapter startup, rejected layer configurations, routing, a simulated atlas upload and both embedded Vulkan shaders. A failed test stops packaging. They do not launch the game.

[Research examples](README-research.md) and the [0.2.1 component](mods/esm-real-map/) remain separate from this build.
