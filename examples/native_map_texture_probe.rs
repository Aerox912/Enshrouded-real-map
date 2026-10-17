use kfc::{
    container::KFCReader,
    guid::{Guid, ResourceId},
    reflection::{LookupKey, TypeRegistry},
    resource::value::{ConversionOptions, Value as ResourceValue},
};
use serde_json::{Value, json};
use std::{
    collections::BTreeMap,
    error::Error,
    fs::{self, File, OpenOptions},
    io::Write,
    path::Path,
};

const TARGET_GUID: &str = "01bcbd07-bdbf-41c0-9999-5d58fb1a3aa1";
const TEXTURE_TYPE: &str = "keen::UiTextureResource";
const TEXTURE_TYPE_HASH: u32 = 0xF9E86997;
const SUPPORTED_VERSION: &str = "1269579|^/game38/branches/release_1.0|2026-10-16T12:58:37.402390Z";
const REQUESTED_PARTS: [u32; 9] = [0, 1, 2, 3, 4, 5, 6, 7, 8];
const MAX_IDS: usize = 512;
const MAX_TOTAL_DECODED: usize = 64;
const MAX_REPORT_BYTES: usize = 65_536;
const SCRATCH_PARENT: &str = r"E:\Scratch";
const SCRATCH_ROOT: &str = r"E:\Scratch\esm-native-map-20261017";

fn main() -> Result<(), Box<dyn Error>> {
    let args: Vec<String> = std::env::args().collect();
    if args.len() != 5 {
        return Err(
            "usage: native_map_texture_probe GAME_DIR STEM TYPES_JSON NEW_REPORT_JSON".into(),
        );
    }

    let output_path = Path::new(&args[4]);
    ensure_private_output_path(output_path)?;
    let registry: TypeRegistry = serde_json::from_reader(File::open(&args[3])?)?;
    let report = collect_texture_metadata(Path::new(&args[1]), &args[2], &registry)?;
    write_new_report(output_path, &report)?;
    println!(
        "Wrote texture metadata report with status {}",
        report["status"].as_str().unwrap_or("invalid_report")
    );
    Ok(())
}

fn select_ids<'a>(
    candidates: impl IntoIterator<Item = &'a ResourceId>,
    target: Guid,
) -> Result<Vec<ResourceId>, Box<dyn Error>> {
    let mut ids = candidates
        .into_iter()
        .filter(|id| id.guid() == target && id.type_hash() == TEXTURE_TYPE_HASH)
        .take(MAX_IDS + 1)
        .copied()
        .collect::<Vec<_>>();
    if ids.len() > MAX_IDS {
        return Err(format!(
            "scoped texture ID limit exceeded: {} > {MAX_IDS}",
            ids.len()
        )
        .into());
    }
    ids.sort_by_key(ResourceId::part_index);
    if ids
        .windows(2)
        .any(|pair| pair[0].part_index() == pair[1].part_index())
    {
        return Err(format!("duplicate or ambiguous texture part for GUID {target}").into());
    }
    Ok(ids)
}

fn ensure_supported_contract(
    directory_version: &str,
    reflection_version: &str,
    type_hash: u32,
) -> Result<(), Box<dyn Error>> {
    if directory_version != SUPPORTED_VERSION || reflection_version != SUPPORTED_VERSION {
        return Err(format!(
            "unsupported directory/reflection version: {directory_version} / {reflection_version}"
        )
        .into());
    }
    if type_hash != TEXTURE_TYPE_HASH {
        return Err(format!(
            "UiTextureResource type hash changed: {type_hash:#010x} != {TEXTURE_TYPE_HASH:#010x}"
        )
        .into());
    }
    Ok(())
}

fn texture_metadata(value: &Value) -> Result<Value, Box<dyn Error>> {
    let data = value
        .get("data")
        .and_then(Value::as_object)
        .ok_or("texture data is missing or is not an object")?;
    let content_hash = data
        .get("hash")
        .and_then(Value::as_object)
        .ok_or("texture data hash is missing or is not an object")?;
    for field in ["size", "hash0", "hash1", "hash2"] {
        require_u32(
            content_hash
                .get(field)
                .ok_or("ContentHash field is missing")?,
            field,
        )?;
    }

    let dimensions = value.get("size").ok_or("texture size is missing")?;
    let dimension_values = match dimensions {
        Value::Array(values) if values.len() == 2 => values.iter().collect::<Vec<_>>(),
        Value::Object(values) if values.len() == 2 => values.values().collect::<Vec<_>>(),
        _ => return Err("texture size is not a uint2".into()),
    };
    for dimension in dimension_values {
        require_u32(dimension, "texture dimension")?;
    }

    if value.get("debugName").and_then(Value::as_str).is_none() {
        return Err("texture debugName is missing or is not a string".into());
    }
    for field in ["type", "format"] {
        let value = value
            .get(field)
            .ok_or_else(|| format!("texture {field} is missing"))?;
        if value.as_str().is_none() && !is_u32(value) {
            return Err(format!("texture {field} is not a name or u32 enum value").into());
        }
    }
    require_u32(
        value
            .get("levelCount")
            .ok_or("texture levelCount is missing")?,
        "levelCount",
    )?;
    if value.get("isTiled").and_then(Value::as_bool).is_none() {
        return Err("texture isTiled is missing or is not a boolean".into());
    }

    let mut metadata = serde_json::Map::new();
    for field in [
        "data",
        "debugName",
        "size",
        "type",
        "format",
        "levelCount",
        "isTiled",
    ] {
        metadata.insert(
            field.to_owned(),
            value
                .get(field)
                .cloned()
                .ok_or_else(|| format!("texture {field} is missing"))?,
        );
    }
    Ok(Value::Object(metadata))
}

fn is_u32(value: &Value) -> bool {
    value
        .as_u64()
        .is_some_and(|number| number <= u32::MAX as u64)
}

fn require_u32(value: &Value, field: &str) -> Result<u32, Box<dyn Error>> {
    value
        .as_u64()
        .filter(|number| *number <= u32::MAX as u64)
        .map(|number| number as u32)
        .ok_or_else(|| format!("{field} is not a u32").into())
}

fn texture_report(
    directory_version: &str,
    reflection_version: &str,
    ids: &[ResourceId],
    decoded: &[(ResourceId, Value)],
) -> Result<Value, Box<dyn Error>> {
    let mut ids = ids.to_vec();
    ids.sort_by_key(ResourceId::part_index);
    let target = Guid::parse(TARGET_GUID).ok_or("invalid accepted texture GUID")?;
    if ids
        .iter()
        .any(|id| id.guid() != target || id.type_hash() != TEXTURE_TYPE_HASH)
        || ids
            .windows(2)
            .any(|pair| pair[0].part_index() == pair[1].part_index())
    {
        return Err("texture report received invalid or ambiguous indexed IDs".into());
    }

    let requested_ids = ids
        .iter()
        .copied()
        .filter(|id| REQUESTED_PARTS.contains(&id.part_index()))
        .collect::<Vec<_>>();
    let mut decoded_by_id = BTreeMap::new();
    for (id, metadata) in decoded {
        if !requested_ids.contains(id) || decoded_by_id.insert(*id, metadata).is_some() {
            return Err("decoded texture IDs do not match the selected requested parts".into());
        }
    }
    if decoded_by_id.len() != requested_ids.len() {
        return Err("not every indexed requested texture part was decoded".into());
    }

    let resources = requested_ids
        .iter()
        .map(|id| {
            let mut record = decoded_by_id
                .get(id)
                .and_then(|metadata| metadata.as_object())
                .cloned()
                .ok_or("decoded texture metadata is not an object")?;
            record.insert("guid".into(), Value::String(id.guid().to_string()));
            record.insert("type_hash".into(), json!(id.type_hash()));
            record.insert("part_index".into(), json!(id.part_index()));
            Ok(Value::Object(record))
        })
        .collect::<Result<Vec<_>, Box<dyn Error>>>()?;
    let part_indices = ids.iter().map(ResourceId::part_index).collect::<Vec<_>>();
    let missing_requested_parts = REQUESTED_PARTS
        .iter()
        .copied()
        .filter(|part| !requested_ids.iter().any(|id| id.part_index() == *part))
        .collect::<Vec<_>>();
    let status = if requested_ids.is_empty() {
        "not_found"
    } else if requested_ids.len() == REQUESTED_PARTS.len() {
        "metadata_resolved"
    } else {
        "partial"
    };

    Ok(json!({
        "schema_version": 1,
        "directory_version": directory_version,
        "reflection_version": reflection_version,
        "target_guid": TARGET_GUID,
        "target_type": TEXTURE_TYPE,
        "status": status,
        "actual_indexed_part_count": ids.len(),
        "part_indices": part_indices,
        "requested_parts": REQUESTED_PARTS,
        "missing_requested_parts": missing_requested_parts,
        "resources": resources
    }))
}

fn write_new_report(path: &Path, report: &Value) -> Result<(), Box<dyn Error>> {
    let serialized = serde_json::to_vec_pretty(report)?;
    if serialized.len() > MAX_REPORT_BYTES {
        return Err(format!("serialized texture report exceeds {MAX_REPORT_BYTES} bytes").into());
    }
    let mut output = OpenOptions::new().write(true).create_new(true).open(path)?;
    output.write_all(&serialized)?;
    Ok(())
}

fn ensure_private_output_path(path: &Path) -> Result<(), Box<dyn Error>> {
    if !path.is_absolute() || path.file_name().is_none() {
        return Err("texture report output must be an absolute file path".into());
    }
    let scratch_parent = Path::new(SCRATCH_PARENT);
    let scratch_root = Path::new(SCRATCH_ROOT);
    if is_reparse_point(scratch_parent)? {
        return Err("private scratch path cannot be a reparse point".into());
    }
    let resolved_scratch_parent = fs::canonicalize(scratch_parent)?;
    match fs::symlink_metadata(scratch_root) {
        Ok(_) => {}
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {
            fs::create_dir(scratch_root)?;
        }
        Err(error) => return Err(error.into()),
    }
    if is_reparse_point(scratch_root)? {
        return Err("private scratch path cannot be a reparse point".into());
    }
    let resolved_scratch_root = fs::canonicalize(scratch_root)?;
    if resolved_scratch_root.parent() != Some(resolved_scratch_parent.as_path()) {
        return Err("resolved private scratch root has an unexpected parent".into());
    }
    let output_parent = fs::canonicalize(path.parent().ok_or("texture output has no parent")?)?;
    if !output_parent.starts_with(&resolved_scratch_root) {
        return Err("texture report output must resolve beneath the private scratch root".into());
    }
    match fs::symlink_metadata(path) {
        Ok(_) => return Err("texture report output already exists".into()),
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => {}
        Err(error) => return Err(error.into()),
    }
    Ok(())
}

fn is_reparse_point(path: &Path) -> Result<bool, Box<dyn Error>> {
    let metadata = fs::symlink_metadata(path)?;
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        Ok(metadata.file_attributes() & 0x400 != 0)
    }
    #[cfg(not(windows))]
    {
        Ok(metadata.file_type().is_symlink())
    }
}

fn collect_texture_metadata(
    game_dir: &Path,
    stem: &str,
    registry: &TypeRegistry,
) -> Result<Value, Box<dyn Error>> {
    let reader = KFCReader::new(game_dir, stem)?;
    let directory_version = reader.file().game_version().to_owned();
    let texture_type = registry
        .get_by_name(LookupKey::Qualified(TEXTURE_TYPE))
        .ok_or("missing qualified UiTextureResource type in reflection registry")?;
    ensure_supported_contract(
        &directory_version,
        &registry.version,
        texture_type.qualified_hash,
    )?;
    let target = Guid::parse(TARGET_GUID).ok_or("invalid accepted texture GUID")?;
    let ids = select_ids(
        reader.file().resources_by_type(texture_type.qualified_hash),
        target,
    )?;
    let requested_ids = ids
        .iter()
        .copied()
        .filter(|id| REQUESTED_PARTS.contains(&id.part_index()))
        .collect::<Vec<_>>();
    if requested_ids.len() > MAX_TOTAL_DECODED {
        return Err(format!(
            "total texture decode limit exceeded: {} > {MAX_TOTAL_DECODED}",
            requested_ids.len()
        )
        .into());
    }

    let mut reader = reader.into_cursor()?;
    let mut decoded = Vec::with_capacity(requested_ids.len());
    for id in requested_ids {
        let bytes = reader
            .read_resource(&id)?
            .ok_or_else(|| format!("indexed texture metadata resource could not be read: {id}"))?;
        let value = ResourceValue::from_bytes_with_options(
            registry,
            texture_type,
            &bytes,
            ConversionOptions::HUMAN_READABLE,
        )?;
        let metadata = texture_metadata(&serde_json::to_value(value)?)?;
        decoded.push((id, metadata));
    }

    texture_report(&directory_version, &registry.version, &ids, &decoded)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        path::PathBuf,
        sync::atomic::{AtomicUsize, Ordering},
    };

    static NEXT_DIR: AtomicUsize = AtomicUsize::new(0);

    struct TestDir(PathBuf);

    impl TestDir {
        fn new() -> Self {
            let root = Path::new(r"E:\Build\esm-native-map-20261017\texture-probe\tests");
            fs::create_dir_all(root).unwrap();
            let path = root.join(format!(
                "texture-probe-{}-{}",
                std::process::id(),
                NEXT_DIR.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir(&path).unwrap();
            Self(path)
        }

        fn path(&self) -> &Path {
            &self.0
        }
    }

    impl Drop for TestDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    fn id(guid: &str, type_hash: u32, part_index: u32) -> ResourceId {
        ResourceId::parse(guid, type_hash, part_index).unwrap()
    }

    fn texture_fixture() -> Value {
        json!({
            "data": {
                "category": 3,
                "bundleId": 17,
                "sortKey": 29,
                "hash": {
                    "size": 64,
                    "hash0": 0x11223344u32,
                    "hash1": 0x55667788u32,
                    "hash2": 0x99AABBCCu32
                }
            },
            "debugName": "synthetic-map-tile",
            "size": {"width": 2048, "height": 1024},
            "type": 0xFFFF_FFFFu32,
            "format": 0xFFFF_FFFEu32,
            "levelCount": 4,
            "isTiled": true,
            "pixelBytes": "must not appear"
        })
    }

    #[test]
    fn selection_intersects_exact_guid_and_type_and_retains_actual_parts() {
        let target = Guid::parse(TARGET_GUID).unwrap();
        let candidates = [
            id(TARGET_GUID, TEXTURE_TYPE_HASH, 8),
            id(TARGET_GUID, TEXTURE_TYPE_HASH, 0),
            id(TARGET_GUID, TEXTURE_TYPE_HASH, 7),
            id(TARGET_GUID, TEXTURE_TYPE_HASH, 6),
            id("a1bcbd07-bdbf-41c0-9999-5d58fb1a3aa1", TEXTURE_TYPE_HASH, 1),
            id(TARGET_GUID, TEXTURE_TYPE_HASH + 1, 2),
        ];

        assert_eq!(
            select_ids(candidates.iter(), target).unwrap(),
            vec![candidates[1], candidates[3], candidates[2], candidates[0]]
        );
    }

    #[test]
    fn selection_rejects_duplicate_parts_and_more_than_512_ids() {
        let target = Guid::parse(TARGET_GUID).unwrap();
        let duplicate = [
            id(TARGET_GUID, TEXTURE_TYPE_HASH, 7),
            id(TARGET_GUID, TEXTURE_TYPE_HASH, 7),
        ];
        assert!(select_ids(duplicate.iter(), target).is_err());

        let too_many = (0..=MAX_IDS as u32)
            .map(|part| id(TARGET_GUID, TEXTURE_TYPE_HASH, part))
            .collect::<Vec<_>>();
        assert!(select_ids(too_many.iter(), target).is_err());
    }

    #[test]
    fn contract_rejects_unsupported_generation_or_texture_hash() {
        assert!(
            ensure_supported_contract(SUPPORTED_VERSION, SUPPORTED_VERSION, TEXTURE_TYPE_HASH)
                .is_ok()
        );
        assert!(
            ensure_supported_contract(
                "different-directory-version",
                SUPPORTED_VERSION,
                TEXTURE_TYPE_HASH
            )
            .is_err()
        );
        assert!(
            ensure_supported_contract(
                SUPPORTED_VERSION,
                "different-reflection-version",
                TEXTURE_TYPE_HASH
            )
            .is_err()
        );
        assert!(
            ensure_supported_contract(SUPPORTED_VERSION, SUPPORTED_VERSION, TEXTURE_TYPE_HASH - 1)
                .is_err()
        );
    }

    #[test]
    fn report_marks_missing_empty_and_complete_requested_parts() {
        let ids = [
            id(TARGET_GUID, TEXTURE_TYPE_HASH, 0),
            id(TARGET_GUID, TEXTURE_TYPE_HASH, 8),
        ];
        let metadata = texture_metadata(&texture_fixture()).unwrap();
        let decoded = [(ids[0], metadata.clone()), (ids[1], metadata.clone())];
        let partial = texture_report(SUPPORTED_VERSION, SUPPORTED_VERSION, &ids, &decoded).unwrap();

        assert_eq!(partial["status"], "partial");
        assert_eq!(partial["actual_indexed_part_count"], 2);
        assert_eq!(partial["part_indices"], json!([0, 8]));
        assert_eq!(
            partial["requested_parts"],
            json!([0, 1, 2, 3, 4, 5, 6, 7, 8])
        );
        assert_eq!(
            partial["missing_requested_parts"],
            json!([1, 2, 3, 4, 5, 6, 7])
        );
        assert_eq!(partial["resources"].as_array().unwrap().len(), 2);

        let empty = texture_report(SUPPORTED_VERSION, SUPPORTED_VERSION, &[], &[]).unwrap();
        assert_eq!(empty["status"], "not_found");
        assert_eq!(
            empty["missing_requested_parts"],
            json!([0, 1, 2, 3, 4, 5, 6, 7, 8])
        );

        let complete_ids = REQUESTED_PARTS
            .iter()
            .map(|part| id(TARGET_GUID, TEXTURE_TYPE_HASH, *part))
            .collect::<Vec<_>>();
        let complete_decoded = complete_ids
            .iter()
            .map(|resource_id| (*resource_id, metadata.clone()))
            .collect::<Vec<_>>();
        let complete = texture_report(
            SUPPORTED_VERSION,
            SUPPORTED_VERSION,
            &complete_ids,
            &complete_decoded,
        )
        .unwrap();
        assert_eq!(complete["status"], "metadata_resolved");
        assert_eq!(complete["missing_requested_parts"], json!([]));
    }

    #[test]
    fn metadata_keeps_only_fields_and_retains_unknown_enum_numbers() {
        let input = texture_fixture();
        let actual = texture_metadata(&input).unwrap();

        assert_eq!(
            actual,
            json!({
                "data": {
                    "category": 3,
                    "bundleId": 17,
                    "sortKey": 29,
                    "hash": {
                        "size": 64,
                        "hash0": 0x11223344u32,
                        "hash1": 0x55667788u32,
                        "hash2": 0x99AABBCCu32
                    }
                },
                "debugName": "synthetic-map-tile",
                "size": {"width": 2048, "height": 1024},
                "type": 0xFFFF_FFFFu32,
                "format": 0xFFFF_FFFEu32,
                "levelCount": 4,
                "isTiled": true
            })
        );
        assert!(texture_metadata(&json!({"debugName":"missing-data"})).is_err());

        let mut invalid_hash = texture_fixture();
        invalid_hash["data"]["hash"]["hash2"] = json!(u64::from(u32::MAX) + 1);
        assert!(texture_metadata(&invalid_hash).is_err());
    }

    #[test]
    fn report_is_bounded_and_create_new_preserves_existing_output() {
        let scratch = TestDir::new();
        let path = scratch.path().join("report.json");
        let report = json!({"schema_version":1,"status":"partial"});
        write_new_report(&path, &report).unwrap();
        assert_eq!(
            serde_json::from_slice::<Value>(&fs::read(&path).unwrap()).unwrap(),
            report
        );

        let existing = scratch.path().join("existing.json");
        fs::write(&existing, b"preserve these bytes").unwrap();
        assert!(write_new_report(&existing, &report).is_err());
        assert_eq!(fs::read(existing).unwrap(), b"preserve these bytes");

        let oversized = scratch.path().join("oversized.json");
        assert!(
            write_new_report(&oversized, &json!({"body":"x".repeat(MAX_REPORT_BYTES)})).is_err()
        );
        assert!(!oversized.exists());
    }
}
