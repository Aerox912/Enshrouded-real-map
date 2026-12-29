"""Generate the terrain patch and bind the adapter to this exact layer build."""

import hashlib
import json
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parent
PROFILE = json.loads((ROOT / "profile.json").read_bytes())
MANIFEST = "VkLayer_ESM_hd_map_lod.json"
LAYER = "hd_map_lod_layer.dll"
PROVENANCE = "hd_map_lod_provenance.json"


def digest(data):
    return {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}


def terrain(assets, header):
    for name, expected in PROFILE["assets"].items():
        if digest((assets / name).read_bytes()) != expected:
            raise ValueError(f"Unexpected HD Map input: {name}")

    shader = (assets / "map-shader.bin").read_bytes()
    source = shader[1456:20068]
    pins = PROFILE["terrainShader"]
    if source != shader[21524:40136] or digest(source)["sha256"] != pins["source"]:
        raise ValueError("Both terrain pipelines must match the pinned shader")

    words = list(struct.unpack("<4653I", source))
    # Select the existing -0.5 mip bias for terrain texture binding 3.
    words[1779] = 297
    # Feed zero contour weight to FMix, preserving the fog pass.
    words[3993:3996] = [253] * 3
    candidate = struct.pack("<4653I", *words)
    if digest(candidate)["sha256"] != pins["candidate"]:
        raise ValueError("Unexpected terrain patch")

    lines = ["#pragma once", "#include <cstdint>", "namespace HdMapLod::Payload {"]
    for name, data in (("Source", source), ("Candidate", candidate)):
        lines.append(f"alignas(std::uint32_t) inline constexpr std::uint8_t {name}[18612] = {{")
        for i in range(0, len(data), 16):
            lines.append("    " + ", ".join(f"0x{v:02x}" for v in data[i:i+16]) + ",")
        lines.extend(["};", f"static_assert(sizeof({name}) == 18612);"])
    lines.append("}  // namespace HdMapLod::Payload")
    header.write_text("\n".join(lines) + "\n", encoding="ascii")


def bind(folder, config):
    manifest = digest((folder / MANIFEST).read_bytes())
    layer = digest((folder / LAYER).read_bytes())
    info = dict(PROFILE, layer=layer, manifest=manifest)
    proof = (json.dumps(info, indent=2) + "\n").encode()
    (folder / PROVENANCE).write_bytes(proof)
    lines = ["#pragma once", "#include <cstdint>"]
    for key, pin in (("LAYER_MANIFEST", manifest), ("LAYER_DLL", layer), ("PROVENANCE", digest(proof))):
        lines.append(f'#define ESM_HD_MAP_{key}_BYTES {pin["bytes"]}ull')
        lines.append(f'#define ESM_HD_MAP_{key}_SHA256 "{pin["sha256"]}"')
    config.write_text("\n".join(lines) + "\n", encoding="ascii")


def seal(folder):
    def record(name):
        return {"file": name, **digest((folder / name).read_bytes())}

    # The native adapter verifies the canonical compact JSON, including field order.
    metadata = {
        "schemaVersion": 1,
        "packageId": PROFILE["package"],
        "processTarget": "client",
        "adapter": record("esm_real_map_native_adapter.dll"),
        "layer": {
            "name": "VK_LAYER_ESM_hd_map_lod",
            "manifest": record(MANIFEST),
            "library": record(LAYER),
        },
        "provenance": record(PROVENANCE),
    }
    (folder / "esm_real_map_native_adapter.json").write_bytes(
        json.dumps(metadata, separators=(",", ":")).encode()
    )


if __name__ == "__main__":
    {"terrain": terrain, "bind": bind, "seal": seal}[sys.argv[1]](*map(Path, sys.argv[2:]))
