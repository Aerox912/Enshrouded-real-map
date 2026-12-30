# Real Map 0.3.0

A client-side replacement for the Enshrouded world map. The Vulkan layer uses the full 8192 × 8192 BC7 terrain atlas with 14 mip levels. The terrain shader removes contour lines and uses a −0.5 mip bias. The preview keeps terrain available while the full atlas loads.

## Requirements

Use the Windows x64 ShroudForge 1.9.0 integration with staged asset writes and the native package lifecycle. The layer checks the exact Enshrouded executable for Steam build 27410447. A different game build needs separate verification.

## Setup

With the game closed, extract the ZIP into the active ShroudForge client profile so it contains `mods/real-map/mod.json`. Enable Real Map, apply the profile and restart. **Extended zoom out** is off by default and requires a restart.

When upgrading, replace the contents of the old map folder with the new files, keeping your existing `extended.mod.json`. Use only one map folder. The internal mod ID stays the same so existing settings still apply.

Keep the adapter, layer, manifest and generated descriptor from the same build. The adapter verifies the package before activation. See [credits](CREDITS.md) for attribution.
