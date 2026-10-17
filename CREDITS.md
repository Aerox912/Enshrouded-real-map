# Credits and provenance

This is a private research package, not a player-facing mod.

## Research examples

These four example files are copied byte-for-byte from the accepted task sources. Their SHA-256 hashes identify the exact source snapshots:

| File | SHA-256 |
| --- | --- |
| examples/native_map_probe.rs | 45179bbbc7ed40bcf9506bebdec8066bfd10994680ea4aa5e5de2aad3450a687 |
| examples/native_map_ui_probe.rs | fbc6354c0155860b9ac1c1558eccd7e938cd6a35bb0bfc4de7ca75ede6bf6983 |
| examples/native_map_texture_probe.rs | 5cade80de99c7ee3e6b5906aa9df98dda9f4ad073d15c65655fa0fc79f792fba |
| examples/map_zoom_preview.rs | 557f65095e7894656657600f0f01a4e91c0dcd550959826f8df83b8fd472b976 |

The source tree supplied no per-file license metadata for these examples. This package does not assign them a new license. They are included only in this private candidate; resolve their licensing before any public release or broader redistribution.

## Parser dependency

The package fetches the kfc parser crate from the Aerox912 fork at revision c4bcdb4ca46fff7c256c6beacd6b94799e092095:

- Fork: [Aerox912/kfc-parser](https://github.com/Aerox912/kfc-parser)
- Original project and author: Brabb3l, [Brabb3l/kfc-parser](https://github.com/Brabb3l/kfc-parser)
- The upstream workspace manifest declares GPL-3.0-or-later and provides LICENSE. A copy of that license text is in LICENSES/kfc-parser-GPL-3.0.txt.

The parser source is fetched by Cargo; it is not vendored in this repository. The license notice applies to the parser dependency and does not assign a license to the research example files.

## Behavior reference

deleclipse's [Nexus Mods page 164](https://www.nexusmods.com/enshrouded/mods/164) is credited as a behavior reference. No code, game archive, image, or other asset from that page is included or reused.
