# Shroudweave HD Map

Private experimental client startup mod. Uses the 2048px mip of Nick's supplied 8192px image for native map terrain, retaining native height and fog composition. Version 0.2.1 corrects the terrain texture descriptor to match the existing 2D image and shader. This is a candidate correction for the map appearing only after changing zoom; first-open rendering remains unverified.

Extended zoom out changes the two outer configured scales from 2.0/0.7 to 1.0/0.35. The supported game copies only the first four of its five configured levels. Reaching the fifth level also requires the separate, exact-generation native startup cap correction in the reviewed Loader/bootstrap candidate. This Lua package alone cannot enable that level. Whole-map fit, controls and rendering require a player test at the actual viewport size.

The package is disabled by default. Extended zoom out defaults On within an enabled package; Off retains native scales. Disabling the package restores native map and zoom while retaining the preference. Settings use the existing ShroudForge registry and require a game restart. No fog toggle or server component is added.

This is not a drop-in replacement for 0.2.0 or earlier versions. Its changed shader resource and package identity require an explicit reviewed migration from the exact installed ownership state. Tester and Deployment must accept the complete package, runtime, bootstrap and migration transaction before installation. Preserve the existing resource signature and all fog layouts. The assets-only runtime does not establish in-game settings-panel availability. No multiplayer qualification is claimed.

Supported data profile: 1273043, release_1.0, 20 October 2026. Requires ShroudForge API 1.0.0 and the matching reviewed startup runtime. The source folder omits private generated payloads: assets/map.rgba (22,369,620 bytes, 12 RGBA8 mips) and assets/map-shader.bin (48,200 bytes). Their verified content is unchanged from 0.1.1. Preserve CREDITS.md and all tooling notices. Artwork and derived shader redistribution are not authorized. The backdrop-delay and FPS investigations remain separate from these candidate corrections.
