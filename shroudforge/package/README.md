# ESM HD Map 0.3.0

A client-side replacement for the Enshrouded world map. The Vulkan layer uses the full 8192 × 8192 BC7 terrain atlas with 14 mip levels. The terrain shader removes contour lines and uses a −0.5 mip bias. The preview keeps terrain available while the full atlas loads.

## Requirements

Use the Windows x64 ShroudForge 1.9.0 integration with staged asset writes and the native package lifecycle. The layer checks the exact Enshrouded executable for Steam build 27410447. A different game build needs separate verification. The 8K atlas, preview and shader are required inputs. The source checkout alone is incomplete as a playable package.

## Setup

With the game closed, install the complete `esm-real-map` folder into the active ShroudForge client profile’s `mods` directory. Keep your existing `extended.mod.json` when upgrading. Enable HD Map, apply the profile and restart. **Extended zoom out** is off by default and requires a restart. Enable only one full-screen terrain replacement.

Keep the adapter, layer, manifest and generated descriptor from the same build. The adapter verifies the package before activation. See [credits](CREDITS.md) for attribution.
