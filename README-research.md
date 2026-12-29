# ESM Real Map Research Tools

This private package preserves four accepted Rust research examples as separate Cargo example targets. It is a proof and tooling package only: it does not implement the playable map replacement, fog settings or toggles, ESM Loader integration, or a game mod. The approved default-On settings design remains unimplemented.

The examples are copied byte-for-byte from the accepted task sources. Their original command line interfaces and filesystem restrictions are retained.

## Requirements and checks

Rust 1.88.0 or newer is required. Cargo fetches the pinned kfc parser dependency and the crates in Cargo.lock.

The package checks recorded for this candidate ran with Rust 1.98.0 and Cargo 1.98.0. Rust 1.88.0 is the declared minimum and was not independently tested.

From the package root:

    cargo test --all-targets --locked
    cargo build --examples --locked

The four examples contain the existing tests. No new test-only source was added for packaging.

## Evidence scope

The accepted research used native input build 25988036. The texture probe pins type generation 1269579|^/game38/branches/release_1.0|2026-10-16T12:58:37.402390Z; the map and UI probes require matching directory and reflection generations. Game-facing reads are read-only. The preview writes only new output files beneath its validated scratch directory.

## Research records

The tools and accepted static findings are tracked in the [ESM M19 roadmap](https://app.notion.com/p/3f86f2829cab813c9759ceb1928aff42), the [accepted r2 evidence](https://app.notion.com/p/3fc6f2829cab81a1b79deea341cb7417), and [NIC-529](https://linear.app/aerox912/issue/NIC-529/m19-integrate-map-tools).

On Windows, tests use these fixed scratch roots and remove their uniquely named temporary subdirectories on normal completion:

- E:\Scratch\esm-native-map-20261017\test-fixtures
- E:\Build\esm-native-map-20261017\final-repair55\test-scratch
- E:\Build\esm-native-map-20261017\texture-probe\tests
- E:\Scratch\esm-native-map-20261017

The tests use synthetic values and files. A failed or forcibly stopped test process can leave its own temporary directory.

## Example commands

Each probe takes a game resource directory, a resource stem, a type-registry JSON file, and a new report destination:

    cargo run --locked --example native_map_probe -- GAME_DIR STEM TYPES_JSON NEW_REPORT_JSON
    cargo run --locked --example native_map_ui_probe -- GAME_DIR STEM TYPES_JSON NEW_REPORT_JSON
    cargo run --locked --example native_map_texture_probe -- GAME_DIR STEM TYPES_JSON NEW_REPORT_JSON

The zoom preview also takes an on/off choice and a new output directory:

    cargo run --locked --example map_zoom_preview -- GAME_DIR STEM TYPES_JSON on|off NEW_OUTPUT_DIR

The report destinations for the first three probes must be new files beneath E:\Scratch\esm-native-map-20261017. The zoom preview destination must be a new direct child directory of that same root; it writes a report and resource.bin there. The examples keep these paths hardcoded and validate their output paths. This README documents that behavior without changing it.

These commands describe the tools; package preparation and verification did not run them against game resources. No game archives, type-registry dumps, reports, PNGs, or generated resource.bin files are included in this repository.

## Credits and limits

See CREDITS.md for source hashes, parser provenance, license information, and the Nexus behavior reference. The research does not establish a native replacement, fog visibility behavior, a settings provider, or runtime compatibility.
