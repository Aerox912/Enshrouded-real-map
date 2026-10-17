#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{Value, json};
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
                "native-map-ui-{}-{}",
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
                "native-map-ui-outside-{}-{}",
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
    fn rejects_directory_reflection_generation_mismatch() {
        assert!(ensure_matching_version("directory-a", "reflection-b").is_err());
        assert!(ensure_matching_version("generation-a", "generation-a").is_ok());
    }

    #[test]
    fn preserves_zoom_array_order_and_original_indices() {
        let bundle = json!({
            "menu": {"map": {"zoomConfigs": [
                {"zoomScale": 1.25, "label": "wide"},
                {"zoomScale": 0.625, "label": "close"}
            ]}}
        });
        let projection = project_zoom_configs(&bundle).unwrap();

        assert_eq!(projection.status, "zoom_configs_found");
        assert_eq!(
            projection.configs.unwrap(),
            json!([
                {"array_index": 0, "zoom_scale": 1.25},
                {"array_index": 1, "zoom_scale": 0.625}
            ])
            .as_array()
            .unwrap()
            .clone()
        );
    }

    #[test]
    fn report_redacts_unrelated_root_and_bundle_fields() {
        let report = report_with_values(
            "generation-a",
            "generation-a",
            "zoom_configs_found",
            json!({"qualified_type":"keen::Game38ClientResources", "guid":"root-guid", "part_index":0, "type_hash":3483826245u32, "fb_ui_bundle_reference":"bundle-guid", "private_root":"secret-root"}),
            json!({"qualified_type":"keen::FbUiBundle", "guid":"bundle-guid", "part_index":7, "type_hash":91, "private_menu":"secret-bundle"}),
            json!([{"array_index":0,"zoom_scale":1.25}]),
        );

        assert!(!report.to_string().contains("secret-root"));
        assert!(!report.to_string().contains("secret-bundle"));
        let keys = report
            .as_object()
            .unwrap()
            .keys()
            .map(String::as_str)
            .collect::<BTreeSet<_>>();
        assert_eq!(
            keys,
            [
                "schema_version",
                "directory_version",
                "reflection_version",
                "status",
                "root",
                "bundle",
                "zoom_configs"
            ]
            .into_iter()
            .collect()
        );
        assert_eq!(report["root"]["part_index"], 0);
        assert_eq!(report["bundle"]["part_index"], 7);
        assert_eq!(
            report["zoom_configs"],
            json!([{"array_index":0,"zoom_scale":1.25}])
        );
        assert_eq!(
            report["root"]
                .as_object()
                .unwrap()
                .keys()
                .map(String::as_str)
                .collect::<BTreeSet<_>>(),
            [
                "qualified_type",
                "guid",
                "part_index",
                "type_hash",
                "fb_ui_bundle_reference"
            ]
            .into_iter()
            .collect()
        );
        assert_eq!(
            report["bundle"]
                .as_object()
                .unwrap()
                .keys()
                .map(String::as_str)
                .collect::<BTreeSet<_>>(),
            ["qualified_type", "guid", "part_index", "type_hash"]
                .into_iter()
                .collect()
        );
    }

    #[test]
    fn missing_and_empty_zoom_paths_are_unavailable() {
        let missing = project_zoom_configs(&json!({"menu":{"map":{}}})).unwrap();
        let empty = project_zoom_configs(&json!({"menu":{"map":{"zoomConfigs":[]}}})).unwrap();

        assert_eq!(missing.status, "zoom_configs_unavailable");
        assert_eq!(missing.configs, None);
        assert_eq!(empty.status, "zoom_configs_unavailable");
        assert_eq!(empty.configs, Some(Vec::<Value>::new()));
    }

    #[test]
    fn existing_output_is_preserved() {
        let scratch = TestDir::new();
        let path = scratch.path().join("existing.json");
        fs::write(&path, b"keep these bytes").unwrap();

        assert!(write_new_report(&path, &json!({"status":"zoom_configs_found"})).is_err());
        assert_eq!(fs::read(&path).unwrap(), b"keep these bytes");
    }

    #[test]
    fn rejects_normal_report_outside_private_root_without_creating_output() {
        let scratch = TestDir::outside_private_root();
        let path = scratch.path().join("report.json");

        assert!(write_new_report(&path, &json!({"status":"zoom_configs_found"})).is_err());
        assert!(!path.exists());
    }

    #[test]
    fn accepts_new_report_inside_private_root() {
        let scratch = TestDir::new();
        let path = scratch.path().join("report.json");
        let report = json!({"status":"zoom_configs_found"});

        write_new_report(&path, &report).unwrap();
        assert_eq!(
            serde_json::from_slice::<Value>(&fs::read(path).unwrap()).unwrap(),
            report
        );
    }

    #[test]
    fn oversized_report_is_rejected_before_output_creation() {
        let scratch = TestDir::new();
        let path = scratch.path().join("oversized.json");

        assert!(write_new_report(&path, &json!({"payload":"x".repeat(64 * 1024)})).is_err());
        assert!(!path.exists());
    }
}

use kfc::{
    container::KFCReader,
    guid::{Guid, ResourceId},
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

const ROOT_TYPE: &str = "keen::Game38ClientResources";
const ROOT_GUID: &str = "0942dd71-2a74-4511-a853-349c5eed42a0";
const ROOT_TYPE_HASH: u32 = 3_483_826_245;
const ROOT_PART_INDEX: u32 = 0;
const BUNDLE_TYPE: &str = "keen::FbUiBundle";
const MAX_CANDIDATES: usize = 64;
const MAX_REPORT_BYTES: usize = 64 * 1024;
const SCRATCH_PARENT: &str = r"E:\Scratch";
const SCRATCH_ROOT: &str = r"E:\Scratch\esm-native-map-20261017";

struct ZoomProjection {
    status: &'static str,
    configs: Option<Vec<Value>>,
}

fn main() -> Result<(), Box<dyn Error>> {
    let args: Vec<String> = std::env::args().collect();
    if args.len() != 5 {
        return Err("usage: native_map_ui_probe GAME_DIR STEM TYPES_JSON NEW_REPORT_JSON".into());
    }

    let game_dir = Path::new(&args[1]);
    let registry: TypeRegistry = serde_json::from_reader(File::open(&args[3])?)?;
    let report = collect_ui_map_config(game_dir, &args[2], &registry)?;
    write_new_report(Path::new(&args[4]), &report)?;
    println!(
        "Wrote UI map configuration report with status {}",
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

fn public_record(record: &Value, include_reference: bool) -> Value {
    let mut public = serde_json::json!({
        "qualified_type": record.get("qualified_type").cloned().unwrap_or(Value::Null),
        "guid": record.get("guid").cloned().unwrap_or(Value::Null),
        "part_index": record.get("part_index").cloned().unwrap_or(Value::Null),
        "type_hash": record.get("type_hash").cloned().unwrap_or(Value::Null)
    });
    if include_reference {
        public["fb_ui_bundle_reference"] = record
            .get("fb_ui_bundle_reference")
            .cloned()
            .unwrap_or(Value::Null);
    }
    public
}

fn report_with_values(
    directory_version: &str,
    reflection_version: &str,
    status: &str,
    root: Value,
    bundle: Value,
    zoom_configs: Value,
) -> Value {
    let root = if root.is_null() {
        Value::Null
    } else {
        public_record(&root, true)
    };
    let bundle = if bundle.is_null() {
        Value::Null
    } else {
        public_record(&bundle, false)
    };
    serde_json::json!({
        "schema_version": 1,
        "directory_version": directory_version,
        "reflection_version": reflection_version,
        "status": status,
        "root": root,
        "bundle": bundle,
        "zoom_configs": zoom_configs
    })
}

fn resource_record(qualified_type: &str, id: ResourceId) -> Value {
    serde_json::json!({
        "qualified_type": qualified_type,
        "guid": id.guid().to_string(),
        "part_index": id.part_index(),
        "type_hash": id.type_hash()
    })
}

fn root_record(id: ResourceId, reference: Option<Guid>) -> Value {
    let mut record = resource_record(ROOT_TYPE, id);
    record["fb_ui_bundle_reference"] = reference
        .map(|guid| Value::String(guid.to_string()))
        .unwrap_or(Value::Null);
    record
}

fn bundle_reference(root: &Value) -> Result<Option<Guid>, Box<dyn Error>> {
    let Some(value) = root.get("fbUiBundle") else {
        return Ok(None);
    };
    if value.is_null() {
        return Ok(None);
    }
    let Some(text) = value.as_str() else {
        return Err("unsupported fbUiBundle reference representation".into());
    };
    let guid = Guid::parse(text).ok_or("invalid fbUiBundle GUID")?;
    Ok((!guid.is_none()).then_some(guid))
}

fn object_field<'a>(value: &'a Value, field: &str) -> Result<Option<&'a Value>, Box<dyn Error>> {
    match value.get(field) {
        None | Some(Value::Null) => Ok(None),
        Some(child @ Value::Object(_)) => Ok(Some(child)),
        Some(_) => Err(format!("{field} is not an object").into()),
    }
}

fn project_zoom_configs(bundle: &Value) -> Result<ZoomProjection, Box<dyn Error>> {
    let Some(menu) = object_field(bundle, "menu")? else {
        return Ok(ZoomProjection {
            status: "zoom_configs_unavailable",
            configs: None,
        });
    };
    let Some(map) = object_field(menu, "map")? else {
        return Ok(ZoomProjection {
            status: "zoom_configs_unavailable",
            configs: None,
        });
    };
    let Some(configs) = map.get("zoomConfigs") else {
        return Ok(ZoomProjection {
            status: "zoom_configs_unavailable",
            configs: None,
        });
    };
    if configs.is_null() {
        return Ok(ZoomProjection {
            status: "zoom_configs_unavailable",
            configs: None,
        });
    }
    let entries = configs
        .as_array()
        .ok_or("menu.map.zoomConfigs is not an array")?;
    let mut projected = Vec::with_capacity(entries.len());
    for (array_index, entry) in entries.iter().enumerate() {
        let zoom_scale = entry
            .get("zoomScale")
            .filter(|value| value.as_f64().is_some())
            .ok_or("menu.map.zoomConfigs entry has a missing or non-numeric zoomScale")?;
        projected.push(serde_json::json!({
            "array_index": array_index,
            "zoom_scale": zoom_scale.clone()
        }));
    }

    let status = if projected.is_empty() {
        "zoom_configs_unavailable"
    } else {
        "zoom_configs_found"
    };
    Ok(ZoomProjection {
        status,
        configs: Some(projected),
    })
}

fn collect_ui_map_config(
    game_dir: &Path,
    stem: &str,
    registry: &TypeRegistry,
) -> Result<Value, Box<dyn Error>> {
    let reader = KFCReader::new(game_dir, stem)?;
    let directory_version = reader.file().game_version().to_owned();
    ensure_matching_version(&directory_version, &registry.version)?;
    let mut reader = reader.into_cursor()?;

    let root_type = registry
        .get_by_name(LookupKey::Qualified(ROOT_TYPE))
        .ok_or("missing qualified root type in reflection registry")?;
    if root_type.qualified_hash != ROOT_TYPE_HASH {
        return Err(format!(
            "root type hash changed: {} != {ROOT_TYPE_HASH}",
            root_type.qualified_hash
        )
        .into());
    }
    let root_guid = Guid::parse(ROOT_GUID).ok_or("invalid accepted root GUID")?;
    let root_candidates: Vec<ResourceId> = reader
        .file()
        .resources_by_type(root_type.qualified_hash)
        .filter(|id| id.guid() == root_guid)
        .take(MAX_CANDIDATES + 1)
        .copied()
        .collect();
    if root_candidates.len() > MAX_CANDIDATES {
        return Err(format!(
            "scoped root candidate limit exceeded: {} > {MAX_CANDIDATES}",
            root_candidates.len()
        )
        .into());
    }
    let root_id = match root_candidates.as_slice() {
        [] => {
            return Ok(report_with_values(
                &directory_version,
                &registry.version,
                "root_unindexed",
                Value::Null,
                Value::Null,
                Value::Null,
            ));
        }
        [id] if id.part_index() == ROOT_PART_INDEX => *id,
        [_] => {
            return Ok(report_with_values(
                &directory_version,
                &registry.version,
                "root_unindexed",
                Value::Null,
                Value::Null,
                Value::Null,
            ));
        }
        _ => return Err(format!("ambiguous accepted root parts for GUID {ROOT_GUID}").into()),
    };

    let root_bytes = reader
        .read_resource(&root_id)?
        .ok_or("indexed client-resource root could not be read")?;
    let root_value = ResourceValue::from_bytes_with_options(
        registry,
        root_type,
        &root_bytes,
        ConversionOptions::HUMAN_READABLE,
    )?;
    let root_value = serde_json::to_value(root_value)?;
    let reference = bundle_reference(&root_value)?;
    let root_record = root_record(root_id, reference);
    let Some(bundle_guid) = reference else {
        return Ok(report_with_values(
            &directory_version,
            &registry.version,
            "ui_bundle_reference_unavailable",
            root_record,
            Value::Null,
            Value::Null,
        ));
    };

    let bundle_type = registry
        .get_by_name(LookupKey::Qualified(BUNDLE_TYPE))
        .ok_or("missing qualified FbUiBundle type in reflection registry")?;
    let bundle_candidates: Vec<ResourceId> = reader
        .file()
        .resources_by_type(bundle_type.qualified_hash)
        .filter(|id| id.guid() == bundle_guid)
        .take(MAX_CANDIDATES + 1)
        .copied()
        .collect();
    if bundle_candidates.len() > MAX_CANDIDATES {
        return Err(format!(
            "scoped FbUiBundle candidate limit exceeded: {} > {MAX_CANDIDATES}",
            bundle_candidates.len()
        )
        .into());
    }
    let bundle_id = match bundle_candidates.as_slice() {
        [] => {
            return Ok(report_with_values(
                &directory_version,
                &registry.version,
                "ui_bundle_unindexed",
                root_record,
                Value::Null,
                Value::Null,
            ));
        }
        [id] => *id,
        _ => return Err(format!("ambiguous FbUiBundle parts for GUID {bundle_guid}").into()),
    };
    if bundle_id.type_hash() != bundle_type.qualified_hash {
        return Err("indexed FbUiBundle ID has a mismatched type hash".into());
    }

    let bundle_bytes = reader
        .read_resource(&bundle_id)?
        .ok_or("indexed FbUiBundle resource could not be read")?;
    let bundle_value = ResourceValue::from_bytes_with_options(
        registry,
        bundle_type,
        &bundle_bytes,
        ConversionOptions::HUMAN_READABLE,
    )?;
    let bundle_value = serde_json::to_value(bundle_value)?;
    let projection = project_zoom_configs(&bundle_value)?;
    let bundle_record = resource_record(BUNDLE_TYPE, bundle_id);
    let zoom_configs = projection.configs.map(Value::Array).unwrap_or(Value::Null);

    Ok(report_with_values(
        &directory_version,
        &registry.version,
        projection.status,
        root_record,
        bundle_record,
        zoom_configs,
    ))
}

fn write_new_report(path: &Path, report: &Value) -> Result<(), Box<dyn Error>> {
    ensure_private_output_path(path)?;
    let serialized = serde_json::to_vec_pretty(report)?;
    if serialized.len() > MAX_REPORT_BYTES {
        return Err(format!("serialized UI-map report exceeds {MAX_REPORT_BYTES} bytes").into());
    }

    let mut output = OpenOptions::new().write(true).create_new(true).open(path)?;
    output.write_all(&serialized)?;
    Ok(())
}

fn ensure_private_output_path(path: &Path) -> Result<(), Box<dyn Error>> {
    if !path.is_absolute() || path.file_name().is_none() {
        return Err("UI-map report output must be an absolute file path".into());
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
    let output_parent = fs::canonicalize(path.parent().ok_or("UI-map output has no parent")?)?;
    if !output_parent.starts_with(&resolved_scratch_root) {
        return Err("UI-map report output must resolve beneath the private scratch root".into());
    }
    match fs::symlink_metadata(path) {
        Ok(_) => return Err("UI-map report output already exists".into()),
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
