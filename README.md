# Real Map 0.3.0

A client-side replacement for the Enshrouded world map. The Vulkan layer uses the full 8192 × 8192 BC7 terrain atlas with 14 mip levels. The terrain shader removes contour lines and uses a −0.5 mip bias. The preview keeps terrain available while the full atlas loads.

## Requirements

Use the Windows x64 ShroudForge 1.9.0 integration with staged asset writes and the native package lifecycle. The layer checks the exact Enshrouded executable for Steam build 27410447. A different game build needs separate verification.

## Setup

With the game closed, extract the ZIP into the active ShroudForge client profile so it contains `mods/real-map/mod.json`. Enable Real Map, apply the profile and restart. **Extended zoom out** is off by default and requires a restart.

When upgrading, replace the contents of the old map folder with the new files, keeping your existing `extended.mod.json`. Use only one map folder. The internal mod ID stays the same so existing settings still apply.

Keep the adapter, layer, manifest and generated descriptor from the same build. The adapter verifies the package before activation. See [credits](shroudforge/package/CREDITS.md) for attribution.

## Build the ZIP

On Windows x64, install Visual Studio 2022 with the C++ desktop tools, CMake 3.25 or newer, Python 3.9 or newer and PowerShell. Use [Vulkan-Headers v1.3.282](https://github.com/KhronosGroup/Vulkan-Headers/tree/v1.3.282) and a [ShroudForge checkout at the tested revision](https://github.com/Aerox912/shroudforge/commit/96b9f7fb1f36caf4569419ce75487c62dcc23419) with its submodules initialized.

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
