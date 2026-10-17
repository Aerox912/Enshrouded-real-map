use kfc::{
    container::KFCReader,
    guid::ResourceId,
    reflection::{LookupKey, TypeRegistry},
    resource::value::{ConversionOptions, Value as ResourceValue},
};
use serde_json::Value;
use std::{
    error::Error,
    fs::{self, File, OpenOptions},
    io::Write,
    path::Path,
};

const ROOT_TYPES: [&str; 4] = [
    "keen::Game38RootObjects",
    "keen::Game38ClientResources",
    "keen::ds::Game38ClientResources",
    "keen::FbUiMap",
];
const MAP_TYPE: &str = "keen::FbUiMap";
const MAX_CANDIDATES: usize = 64;
const MAX_REPORT_BYTES: usize = 64 * 1024;
const SCRATCH_PARENT: &str = r"E:\Scratch";
const SCRATCH_ROOT: &str = r"E:\Scratch\esm-native-map-20261017";

fn main() -> Result<(), Box<dyn Error>> {
    let args: Vec<String> = std::env::args().collect();
    if args.len() != 5 {
        return Err("usage: native_map_probe GAME_DIR STEM TYPES_JSON NEW_REPORT_JSON".into());
    }

    let game_dir = Path::new(&args[1]);
    let registry: TypeRegistry = serde_json::from_reader(File::open(&args[3])?)?;
    let report = collect_map_roots(game_dir, &args[2], &registry)?;
    write_new_report(Path::new(&args[4]), &report)?;
    println!(
        "Wrote {} map-root records with status {}",
        report["records"].as_array().map_or(0, Vec::len),
        report["status"].as_str().unwrap_or("invalid_report")
    );
    Ok(())
}

fn ensure_matching_version(directory: &str, reflection: &str) -> Result<(), Box<dyn Error>> {
    if directory != reflection {
        return Err(
            format!("directory/reflection version mismatch: {directory} != {reflection}").into(),
        );
    }
    Ok(())
}

fn map_record(qualified_type: &str, id: ResourceId, decoded: &Value) -> Value {
    let map_data = match qualified_type {
        "keen::Game38RootObjects"
        | "keen::Game38ClientResources"
        | "keen::ds::Game38ClientResources" => {
            decoded.get("uiMapResource").cloned().unwrap_or(Value::Null)
        }
        MAP_TYPE => decoded.clone(),
        _ => Value::Null,
    };

    serde_json::json!({
        "qualified_type": qualified_type,
        "guid": id.guid().to_string(),
        "part_index": id.part_index(),
        "type_hash": id.type_hash(),
        "map_data": map_data,
    })
}

fn root_status(records: &[Value]) -> &'static str {
    if records.is_empty() {
        "no_indexed_map_roots"
    } else if records
        .iter()
        .all(|record| record.get("map_data").map_or(true, Value::is_null))
    {
        "root_fields_unavailable"
    } else {
        "map_references_found"
    }
}

fn report_with_records(
    directory_version: &str,
    reflection_version: &str,
    records: Vec<Value>,
) -> Value {
    serde_json::json!({
        "schema_version": 1,
        "directory_version": directory_version,
        "reflection_version": reflection_version,
        "status": root_status(&records),
        "records": records,
    })
}

fn collect_map_roots(
    game_dir: &Path,
    stem: &str,
    registry: &TypeRegistry,
) -> Result<Value, Box<dyn Error>> {
    let reader = KFCReader::new(game_dir, stem)?;
    let directory_version = reader.file().game_version().to_owned();
    ensure_matching_version(&directory_version, &registry.version)?;
    let mut reader = reader.into_cursor()?;

    let mut candidates = Vec::new();
    for qualified_type in ROOT_TYPES {
        let Some(type_info) = registry.get_by_name(LookupKey::Qualified(qualified_type)) else {
            continue;
        };
        let ids = reader
            .file()
            .resources_by_type(type_info.qualified_hash)
            .copied()
            .collect::<Vec<_>>();
        let candidate_count = candidates
            .len()
            .checked_add(ids.len())
            .ok_or("map-root candidate count overflow")?;
        if candidate_count > MAX_CANDIDATES {
            return Err(format!(
                "map-root candidate limit exceeded: {candidate_count} > {MAX_CANDIDATES}"
            )
            .into());
        }
        candidates.extend(ids.into_iter().map(|id| (qualified_type, id)));
    }
    candidates.sort_by(|left, right| left.0.cmp(right.0).then_with(|| left.1.cmp(&right.1)));

    let mut records = Vec::with_capacity(candidates.len());
    for (qualified_type, id) in candidates {
        let type_info = registry
            .get_by_name(LookupKey::Qualified(qualified_type))
            .ok_or("indexed root type disappeared from reflection registry")?;
        let bytes = reader.read_resource(&id)?.ok_or_else(|| {
            std::io::Error::new(
                std::io::ErrorKind::NotFound,
                format!("indexed map-root resource {id} could not be read"),
            )
        })?;
        let decoded = ResourceValue::from_bytes_with_options(
            registry,
            type_info,
            &bytes,
            ConversionOptions::HUMAN_READABLE,
        )?;
        let decoded = serde_json::to_value(decoded)?;
        records.push(map_record(qualified_type, id, &decoded));
    }

    Ok(report_with_records(
        &directory_version,
        &registry.version,
        records,
    ))
}

fn write_new_report(path: &Path, report: &Value) -> Result<(), Box<dyn Error>> {
    ensure_private_output_path(path)?;
    let serialized = serde_json::to_vec_pretty(report)?;
    if serialized.len() > MAX_REPORT_BYTES {
        return Err(format!("serialized map-root report exceeds {MAX_REPORT_BYTES} bytes").into());
    }

    let mut output = OpenOptions::new().write(true).create_new(true).open(path)?;
    output.write_all(&serialized)?;
    Ok(())
}

fn ensure_private_output_path(path: &Path) -> Result<(), Box<dyn Error>> {
    if !path.is_absolute() || path.file_name().is_none() {
        return Err("map report output must be an absolute file path".into());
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
    let output_parent = fs::canonicalize(path.parent().ok_or("map output has no parent")?)?;
    if !output_parent.starts_with(&resolved_scratch_root) {
        return Err("map report output must resolve beneath the private scratch root".into());
    }
    match fs::symlink_metadata(path) {
        Ok(_) => return Err("map report output already exists".into()),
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

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        collections::BTreeSet,
        fs,
        path::{Path, PathBuf},
        sync::atomic::{AtomicUsize, Ordering},
    };

    static NEXT_DIR: AtomicUsize = AtomicUsize::new(0);

    struct TestDir(PathBuf);

    impl TestDir {
        fn new() -> Self {
            let root = Path::new(r"E:\Scratch\esm-native-map-20261017\test-fixtures");
            fs::create_dir_all(root).unwrap();
            let path = root.join(format!(
                "native-map-{}-{}",
                std::process::id(),
                NEXT_DIR.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir(&path).unwrap();
            Self(path)
        }

        fn outside_private_root() -> Self {
            let root = Path::new(r"E:\Build\esm-native-map-20261017\final-repair55\test-scratch");
            fs::create_dir_all(root).unwrap();
            let path = root.join(format!(
                "native-map-outside-{}-{}",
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

    #[test]
    fn rejects_reflection_mismatch() {
        assert!(ensure_matching_version("generation-a", "generation-b").is_err());
        assert!(ensure_matching_version("generation-a", "generation-a").is_ok());
    }

    #[test]
    fn retains_nonzero_part() {
        let id = ResourceId::parse("00000000-0000-0000-0000-000000000001", 42, 3).unwrap();
        let decoded = serde_json::json!({
            "uiMapResource": {"reference": "fixture"},
            "unrelated_inventory": [1, 2]
        });
        let record = map_record("keen::Game38RootObjects", id, &decoded);

        assert_eq!(record["guid"], "00000000-0000-0000-0000-000000000001");
        assert_eq!(record["part_index"], 3);
        assert_eq!(record["type_hash"], 42);
        assert!(record.to_string().find("unrelated_inventory").is_none());
        let keys = record
            .as_object()
            .unwrap()
            .keys()
            .map(String::as_str)
            .collect::<BTreeSet<_>>();
        assert_eq!(
            keys,
            [
                "qualified_type",
                "guid",
                "part_index",
                "type_hash",
                "map_data"
            ]
            .into_iter()
            .collect()
        );
    }

    #[test]
    fn omits_non_map_root_fields() {
        let id = ResourceId::parse("00000000-0000-0000-0000-000000000001", 42, 3).unwrap();
        let decoded = serde_json::json!({
            "uiMapResource": {"reference": "fixture"},
            "unrelated_inventory": [1, 2]
        });
        let record = map_record("keen::Game38RootObjects", id, &decoded);

        assert_eq!(record["map_data"], decoded["uiMapResource"]);
        assert!(record.to_string().find("unrelated_inventory").is_none());

        let missing = map_record("keen::Game38ClientResources", id, &serde_json::json!({}));
        assert!(missing["map_data"].is_null());
        assert_eq!(root_status(&[missing]), "root_fields_unavailable");
    }

    #[test]
    fn no_roots_is_explicit() {
        let report = report_with_records("generation-a", "generation-a", Vec::new());

        assert_eq!(report["status"], "no_indexed_map_roots");
        assert_eq!(report["records"], serde_json::json!([]));
        assert_eq!(report["schema_version"], 1);
    }

    #[test]
    fn rejects_normal_report_outside_private_root_without_creating_output() {
        let scratch = TestDir::outside_private_root();
        let path = scratch.path().join("report.json");
        let report = serde_json::json!({"status": "no_indexed_map_roots", "records": []});

        assert!(write_new_report(&path, &report).is_err());
        assert!(!path.exists());
    }

    #[test]
    fn accepts_new_report_inside_private_root() {
        let scratch = TestDir::new();
        let path = scratch.path().join("report.json");
        let report = serde_json::json!({"status": "no_indexed_map_roots", "records": []});

        write_new_report(&path, &report).unwrap();
        assert_eq!(
            serde_json::from_slice::<Value>(&fs::read(path).unwrap()).unwrap(),
            report
        );
    }

    #[test]
    fn bounds_report_before_creating_output() {
        let scratch = TestDir::new();
        let path = scratch.path().join("oversized.json");
        let report = serde_json::json!({"payload": "x".repeat(64 * 1024)});

        assert!(write_new_report(&path, &report).is_err());
        assert!(!path.exists());
    }

    #[test]
    fn existing_output_is_unchanged() {
        let scratch = TestDir::new();
        let path = scratch.path().join("existing.json");
        fs::write(&path, b"preserve these bytes").unwrap();
        let report = serde_json::json!({"status": "no_indexed_map_roots", "records": []});

        assert!(write_new_report(&path, &report).is_err());
        assert_eq!(fs::read(&path).unwrap(), b"preserve these bytes");
    }
}
