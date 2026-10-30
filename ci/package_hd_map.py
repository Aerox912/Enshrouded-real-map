"""Build the exact source-bound HD Map component; never install or patch assets."""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import zipfile


def digest(data):
    return hashlib.sha256(data).hexdigest()


def payload(root):
    manifest_path = root / "mods/esm-real-map/SOURCE-MANIFEST.json"
    manifest = json.loads(manifest_path.read_bytes())
    if manifest["version"] != "0.2.1" or not manifest.get("assetPermission"):
        raise ValueError("Missing exact component identity or permission record")
    rows = manifest["includedSourceFiles"]
    result = {}
    for row in rows:
        name = row["path"]
        path = PurePosixPath(name)
        if (path.is_absolute() or ".." in path.parts or "\\" in name or ":" in name
                or not name.startswith("mods/esm-real-map/") or name in result):
            raise ValueError("Invalid or duplicate package path")
        source = root / name
        if source.is_symlink() or not source.is_file():
            raise ValueError("Missing regular payload file: " + name)
        data = source.read_bytes()
        if len(data) != row["bytes"] or digest(data) != row["sha256"]:
            raise ValueError("Payload binding mismatch: " + name)
        result[name] = data
    actual = {p.relative_to(root).as_posix() for p in (root / "mods/esm-real-map").rglob("*")
              if p.is_file() and p != manifest_path}
    if len(result) != 9 or actual != set(result):
        raise ValueError("Payload must contain exactly the nine bound component files")
    result["provenance/HD-MAP-SOURCE-MANIFEST.json"] = manifest_path.read_bytes()
    result["provenance/HD-MAP-RELEASE-PROVENANCE.md"] = (root / "HD-MAP-RELEASE-PROVENANCE.md").read_bytes()
    return result


def package(root, output):
    members = payload(root)  # Validate everything before creating output.
    output.mkdir(parents=True, exist_ok=False)
    archive = output / "shroudweave-hd-map-0.2.1.zip"
    with zipfile.ZipFile(archive, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as target:
        for name, data in sorted(members.items()):
            entry = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
            entry.compress_type = zipfile.ZIP_DEFLATED
            entry.create_system = 3
            entry.external_attr = 0o100644 << 16
            target.writestr(entry, data, compresslevel=9)
    with zipfile.ZipFile(archive) as check:
        if check.namelist() != sorted(members):
            raise ValueError("ZIP membership differs")
        for name, data in members.items():
            if check.read(name) != data:
                raise ValueError("ZIP readback differs: " + name)
    record = {
        "schemaVersion": 1, "component": "Shroudweave HD Map", "version": "0.2.1",
        "sourceRepository": os.environ.get("GITHUB_REPOSITORY"),
        "sourceCommit": os.environ.get("GITHUB_SHA"),
        "workflowRun": os.environ.get("GITHUB_RUN_ID"),
        "executionContext": "github-actions" if os.environ.get("GITHUB_ACTIONS") == "true" else "local",
        "archive": archive.name, "bytes": archive.stat().st_size, "sha256": digest(archive.read_bytes()),
        "files": [{"path": name, "bytes": len(data), "sha256": digest(data)} for name, data in sorted(members.items())],
        "runtimeAndManagerLifecycleAcceptanceRequired": True,
        "standaloneInstallSupported": False, "liveChanges": False, "gameplayAccepted": False,
    }
    (output / "BUILD-RECORD.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    return record


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    print(json.dumps(package(Path(__file__).resolve().parents[1], args.output.resolve()), indent=2))
