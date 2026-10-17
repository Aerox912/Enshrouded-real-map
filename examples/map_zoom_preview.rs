use kfc::{
    container::KFCReader,
    guid::{Guid, ResourceId},
    reflection::{LookupKey, PrimitiveType, TypeMetadata, TypeRegistry},
    resource::value::Value as ResourceValue,
};
use serde_json::Value;
use std::{
    collections::HashSet,
    error::Error,
    fs::{self, File, OpenOptions},
    io::{self, Write},
    path::{Path, PathBuf},
};

const ROOT_TYPE: &str = "keen::Game38ClientResources";
const ROOT_GUID: &str = "0942dd71-2a74-4511-a853-349c5eed42a0";
const ROOT_TYPE_HASH: u32 = 3_483_826_245;
const BUNDLE_TYPE: &str = "keen::FbUiBundle";
const BUNDLE_GUID: &str = "46e14df6-fb8f-4f66-9463-e23b9e19e48e";
const BUNDLE_TYPE_HASH: u32 = 4_277_737_656;
const SUPPORTED_GENERATION: &str =
    "1269579|^/game38/branches/release_1.0|2026-10-16T12:58:37.402390Z";
const MAX_PAYLOAD_BYTES: usize = 32 * 1024 * 1024;
const MAX_REPORT_BYTES: usize = 64 * 1024;
const SCRATCH_ROOT: &str = r"E:\Scratch\esm-native-map-20261017";

fn main() -> Result<(), Box<dyn Error>> {
    let args: Vec<String> = std::env::args().collect();
    if args.len() != 6 {
        return Err(
            "usage: map_zoom_preview GAME_DIR STEM TYPES_JSON on|off NEW_OUTPUT_DIR".into(),
        );
    }

    let enabled = match args[4].as_str() {
        "on" => true,
        "off" => false,
        _ => return Err("state must be on or off".into()),
    };
    let registry: TypeRegistry = serde_json::from_reader(File::open(&args[3])?)?;
    prepare_and_write_preview(Path::new(&args[5]), || {
        prepare_preview(Path::new(&args[1]), &args[2], &registry, enabled)
    })
}

fn prepare_and_write_preview<F>(output_dir: &Path, prepare: F) -> Result<(), Box<dyn Error>>
where
    F: FnOnce() -> Result<(Vec<u8>, Value), Box<dyn Error>>,
{
    let (payload, report) = prepare()?;
    write_preview(output_dir, &payload, &report)
}

fn with_zoom(baseline: &ResourceValue, enabled: bool) -> Result<ResourceValue, Box<dyn Error>> {
    let scales = zoom_scales(baseline)?;
    let expected = [16.0_f32, 8.0, 4.0, 2.0, f32::from_bits(0x3F33_3333)];
    if scales.map(f32::to_bits) != expected.map(f32::to_bits) {
        return Err("menu.map.zoomConfigs does not match the accepted float32 profile".into());
    }

    let original_targets = [raw_zoom_scale(baseline, 3)?, raw_zoom_scale(baseline, 4)?];
    let mut transformed = baseline.clone();
    if enabled {
        set_zoom_scale(&mut transformed, 3, f64::from(1.0_f32))?;
        set_zoom_scale(&mut transformed, 4, f64::from(0.35_f32))?;
    }

    let mut restored = transformed.clone();
    set_zoom_scale(&mut restored, 3, original_targets[0])?;
    set_zoom_scale(&mut restored, 4, original_targets[1])?;
    if restored != *baseline {
        return Err("zoom transform changed a field outside the two target scales".into());
    }

    Ok(transformed)
}

fn prepare_preview(
    game_dir: &Path,
    stem: &str,
    registry: &TypeRegistry,
    enabled: bool,
) -> Result<(Vec<u8>, Value), Box<dyn Error>> {
    let reader = KFCReader::new(game_dir, stem)?;
    let directory_version = reader.file().game_version().to_owned();
    ensure_matching_version(&directory_version, &registry.version)?;

    let root_type = accepted_root_type(registry)?;
    let bundle_type = accepted_bundle_type(registry)?;
    validate_root_schema(registry, root_type, bundle_type)?;

    let mut reader = reader.into_cursor()?;
    let root_guid = Guid::parse(ROOT_GUID).ok_or("invalid accepted client-root GUID")?;
    let root_candidates: Vec<ResourceId> = reader
        .file()
        .resources_by_type(ROOT_TYPE_HASH)
        .filter(|id| id.guid() == root_guid)
        .take(2)
        .copied()
        .collect();
    let root_id = unique_resource(
        root_candidates,
        ROOT_TYPE_HASH,
        root_guid,
        "client-resource root",
    )?;
    let root_bytes = reader
        .read_resource(&root_id)?
        .ok_or("indexed client-resource root could not be read")?;
    ensure_payload_size(root_bytes.len())?;
    let root_value = ResourceValue::from_bytes(registry, root_type, &root_bytes)?;
    let bundle_guid = guid_field(&root_value, "fbUiBundle")?;
    let accepted_bundle_guid = Guid::parse(BUNDLE_GUID).ok_or("invalid accepted bundle GUID")?;
    if bundle_guid != accepted_bundle_guid {
        return Err("client-resource root links to a different UI bundle GUID".into());
    }

    let bundle_candidates: Vec<ResourceId> = reader
        .file()
        .resources_by_type(BUNDLE_TYPE_HASH)
        .filter(|id| id.guid() == bundle_guid)
        .take(2)
        .copied()
        .collect();
    let bundle_id = unique_resource(
        bundle_candidates,
        BUNDLE_TYPE_HASH,
        bundle_guid,
        "FbUiBundle",
    )?;
    let source_bytes = reader
        .read_resource(&bundle_id)?
        .ok_or("indexed FbUiBundle resource could not be read")?;
    ensure_payload_size(source_bytes.len())?;
    let baseline = decode_supported_bundle(registry, bundle_type, &source_bytes)?;
    let intended = with_zoom(&baseline, enabled)?;
    let payload = if enabled {
        intended.to_bytes(registry, bundle_type)?
    } else {
        source_bytes.clone()
    };
    ensure_payload_size(payload.len())?;

    let readback = decode_supported_bundle(registry, bundle_type, &payload)?;
    if readback != intended {
        return Err("typed output readback differs from the complete intended Value".into());
    }
    let before_scales = zoom_scales(&baseline)?;
    let after_scales = zoom_scales(&readback)?;
    let changed_field_paths = if enabled {
        vec![
            "menu.map.zoomConfigs[3].zoomScale",
            "menu.map.zoomConfigs[4].zoomScale",
        ]
    } else {
        Vec::new()
    };
    let report = serde_json::json!({
        "schema_version": 1,
        "status": "preview_verified",
        "installable": false,
        "directory_version": directory_version,
        "reflection_version": registry.version,
        "resource_identity": {
            "qualified_type": BUNDLE_TYPE,
            "guid": bundle_id.guid().to_string(),
            "part_index": bundle_id.part_index(),
            "type_hash": bundle_id.type_hash()
        },
        "requested_state": if enabled { "on" } else { "off" },
        "before_scales": before_scales.map(f64::from),
        "after_scales": after_scales.map(f64::from),
        "source_byte_length": source_bytes.len(),
        "output_byte_length": payload.len(),
        "changed_field_paths": changed_field_paths,
        "unrelated_fields_preserved": true
    });
    ensure_report_size(&report)?;

    Ok((payload, report))
}

fn write_preview(output_dir: &Path, payload: &[u8], report: &Value) -> Result<(), Box<dyn Error>> {
    write_preview_with(output_dir, payload, report, write_new_file)
}

fn write_preview_with<F>(
    output_dir: &Path,
    payload: &[u8],
    report: &Value,
    mut write_new: F,
) -> Result<(), Box<dyn Error>>
where
    F: FnMut(&Path, &[u8]) -> io::Result<()>,
{
    ensure_payload_size(payload.len())?;
    let report_bytes = serde_json::to_vec_pretty(report)?;
    ensure_report_byte_size(report_bytes.len())?;

    let scratch_root = resolve_scratch_root()?;
    if !output_dir.is_absolute() {
        return Err("output directory must be an absolute path".into());
    }
    let parent = output_dir
        .parent()
        .ok_or("output directory has no parent")?;
    let resolved_parent = fs::canonicalize(parent)?;
    if resolved_parent != scratch_root {
        return Err(
            "output directory must be a new direct child of the private scratch root".into(),
        );
    }
    if output_dir.file_name().is_none() {
        return Err("output directory name is missing".into());
    }
    match fs::symlink_metadata(output_dir) {
        Ok(_) => return Err("output directory already exists".into()),
        Err(error) if error.kind() == io::ErrorKind::NotFound => {}
        Err(error) => return Err(error.into()),
    }

    fs::create_dir(output_dir)?;
    if is_reparse_point(output_dir)? {
        return Err("output directory is a reparse point".into());
    }
    let resolved_output = fs::canonicalize(output_dir)?;
    if resolved_output.parent() != Some(scratch_root.as_path()) {
        return Err("resolved output directory escaped the private scratch root".into());
    }

    let payload_path = output_dir.join("resource.bin");
    let pending_report_path = output_dir.join("report.pending");
    let final_report_path = output_dir.join("report.json");
    write_new(&payload_path, payload)?;
    write_new(&pending_report_path, &report_bytes)?;
    match fs::symlink_metadata(&final_report_path) {
        Ok(_) => return Err("final report path already exists".into()),
        Err(error) if error.kind() == io::ErrorKind::NotFound => {}
        Err(error) => return Err(error.into()),
    }
    fs::rename(pending_report_path, final_report_path)?;
    Ok(())
}

fn write_new_file(path: &Path, bytes: &[u8]) -> io::Result<()> {
    let mut file = OpenOptions::new().write(true).create_new(true).open(path)?;
    file.write_all(bytes)?;
    file.flush()?;
    file.sync_all()
}

fn ensure_matching_version(directory: &str, reflection: &str) -> Result<(), Box<dyn Error>> {
    if directory != reflection {
        return Err(
            format!("directory/reflection version mismatch: {directory} != {reflection}").into(),
        );
    }
    if directory != SUPPORTED_GENERATION {
        return Err(format!("unsupported resource generation: {directory}").into());
    }
    Ok(())
}

fn accepted_bundle_type<'a>(
    registry: &'a TypeRegistry,
) -> Result<&'a TypeMetadata, Box<dyn Error>> {
    let bundle_type = registry
        .get_by_name(LookupKey::Qualified(BUNDLE_TYPE))
        .ok_or("missing qualified FbUiBundle type in reflection registry")?;
    if bundle_type.qualified_name != BUNDLE_TYPE || bundle_type.qualified_hash != BUNDLE_TYPE_HASH {
        return Err("FbUiBundle reflection type identity changed".into());
    }
    Ok(bundle_type)
}

fn validate_bundle_schema(
    registry: &TypeRegistry,
    bundle_type: &TypeMetadata,
) -> Result<(), Box<dyn Error>> {
    if bundle_type.qualified_name != BUNDLE_TYPE
        || bundle_type.qualified_hash != BUNDLE_TYPE_HASH
        || bundle_type.primitive_type != PrimitiveType::Struct
    {
        return Err("unexpected FbUiBundle reflection identity or shape".into());
    }
    let menu_type = expect_struct_field(registry, bundle_type, "menu", "keen::FbUiMenu")?;
    let map_type = expect_struct_field(registry, menu_type, "map", "keen::FbUiAdventureMap")?;
    let zoom_array = field_type(registry, map_type, "zoomConfigs")?;
    if zoom_array.primitive_type != PrimitiveType::BlobArray {
        return Err(format!(
            "menu.map.zoomConfigs must use BlobArray, got {:?}",
            zoom_array.primitive_type
        )
        .into());
    }
    let element_index = zoom_array
        .inner_type
        .ok_or("BlobArray reflection metadata is missing its element type")?;
    let element_type = registry
        .get(element_index)
        .ok_or("BlobArray reflection metadata refers to a missing element type")?;
    let element_type = resolve_typedef(registry, element_type)?;
    if element_type.qualified_name != "keen::FbUiMapZoomConfig"
        || element_type.primitive_type != PrimitiveType::Struct
    {
        return Err("menu.map.zoomConfigs element type changed".into());
    }
    let scale_type = field_type(registry, element_type, "zoomScale")?;
    if scale_type.primitive_type != PrimitiveType::Float32 {
        return Err("zoomScale is no longer a float32 field".into());
    }
    Ok(())
}

fn decode_supported_bundle(
    registry: &TypeRegistry,
    bundle_type: &TypeMetadata,
    bytes: &[u8],
) -> Result<ResourceValue, Box<dyn Error>> {
    validate_bundle_schema(registry, bundle_type)?;
    Ok(ResourceValue::from_bytes(registry, bundle_type, bytes)?)
}

fn accepted_root_type<'a>(registry: &'a TypeRegistry) -> Result<&'a TypeMetadata, Box<dyn Error>> {
    let root_type = registry
        .get_by_name(LookupKey::Qualified(ROOT_TYPE))
        .ok_or("missing qualified client-resource root type in reflection registry")?;
    if root_type.qualified_name != ROOT_TYPE || root_type.qualified_hash != ROOT_TYPE_HASH {
        return Err("client-resource root reflection type identity changed".into());
    }
    Ok(root_type)
}

fn validate_root_schema(
    registry: &TypeRegistry,
    root_type: &TypeMetadata,
    bundle_type: &TypeMetadata,
) -> Result<(), Box<dyn Error>> {
    if root_type.primitive_type != PrimitiveType::Struct {
        return Err("client-resource root is not a struct".into());
    }
    let reference_type = field_type(registry, root_type, "fbUiBundle")?;
    if reference_type.primitive_type != PrimitiveType::ObjectReference {
        return Err("fbUiBundle is no longer an ObjectReference".into());
    }
    let target_index = reference_type
        .inner_type
        .ok_or("fbUiBundle ObjectReference is missing its target type")?;
    let target_type = registry
        .get(target_index)
        .ok_or("fbUiBundle ObjectReference targets a missing type")?;
    let target_type = resolve_typedef(registry, target_type)?;
    if target_type.qualified_name != BUNDLE_TYPE
        || target_type.qualified_hash != bundle_type.qualified_hash
    {
        return Err("fbUiBundle ObjectReference target type changed".into());
    }
    Ok(())
}

fn expect_struct_field<'a>(
    registry: &'a TypeRegistry,
    owner: &'a TypeMetadata,
    field_name: &str,
    expected_name: &str,
) -> Result<&'a TypeMetadata, Box<dyn Error>> {
    let field_type = field_type(registry, owner, field_name)?;
    if field_type.primitive_type != PrimitiveType::Struct
        || field_type.qualified_name != expected_name
    {
        return Err(format!("{field_name} is not the expected {expected_name} struct").into());
    }
    Ok(field_type)
}

fn field_type<'a>(
    registry: &'a TypeRegistry,
    owner: &TypeMetadata,
    field_name: &str,
) -> Result<&'a TypeMetadata, Box<dyn Error>> {
    let field = owner
        .struct_fields
        .get(field_name)
        .ok_or_else(|| format!("missing reflection field {field_name}"))?;
    let field_type = registry
        .get(field.r#type)
        .ok_or_else(|| format!("reflection field {field_name} refers to a missing type"))?;
    resolve_typedef(registry, field_type)
}

fn resolve_typedef<'a>(
    registry: &'a TypeRegistry,
    mut r#type: &'a TypeMetadata,
) -> Result<&'a TypeMetadata, Box<dyn Error>> {
    let mut visited = HashSet::new();
    loop {
        if !visited.insert(r#type.index) {
            return Err("cyclic typedef in reflection metadata".into());
        }
        if r#type.primitive_type != PrimitiveType::Typedef {
            return Ok(r#type);
        }
        let inner_index = r#type
            .inner_type
            .ok_or("typedef reflection metadata is missing its inner type")?;
        r#type = registry
            .get(inner_index)
            .ok_or("typedef reflection metadata refers to a missing type")?;
    }
}

fn unique_resource(
    candidates: Vec<ResourceId>,
    expected_type_hash: u32,
    expected_guid: Guid,
    description: &str,
) -> Result<ResourceId, Box<dyn Error>> {
    let id = match candidates.as_slice() {
        [] => return Err(format!("{description} is not indexed").into()),
        [id] => *id,
        _ => return Err(format!("ambiguous indexed {description} matches").into()),
    };
    if id.type_hash() != expected_type_hash || id.guid() != expected_guid || id.part_index() != 0 {
        return Err(format!("indexed {description} identity or part changed").into());
    }
    Ok(id)
}

fn guid_field(value: &ResourceValue, field_name: &str) -> Result<Guid, Box<dyn Error>> {
    let guid = value
        .as_struct()
        .and_then(|fields| fields.get(field_name))
        .and_then(ResourceValue::as_guid)
        .ok_or_else(|| format!("{field_name} is not a typed GUID reference"))?;
    Ok(guid.clone())
}

fn zoom_entries(value: &ResourceValue) -> Result<&[ResourceValue], Box<dyn Error>> {
    value
        .as_struct()
        .and_then(|bundle| bundle.get("menu"))
        .and_then(ResourceValue::as_struct)
        .and_then(|menu| menu.get("map"))
        .and_then(ResourceValue::as_struct)
        .and_then(|map| map.get("zoomConfigs"))
        .and_then(ResourceValue::as_array)
        .ok_or_else(|| "menu.map.zoomConfigs is not a typed array".into())
}

fn zoom_entries_mut(value: &mut ResourceValue) -> Result<&mut Vec<ResourceValue>, Box<dyn Error>> {
    value
        .as_struct_mut()
        .and_then(|bundle| bundle.get_mut("menu"))
        .and_then(ResourceValue::as_struct_mut)
        .and_then(|menu| menu.get_mut("map"))
        .and_then(ResourceValue::as_struct_mut)
        .and_then(|map| map.get_mut("zoomConfigs"))
        .and_then(ResourceValue::as_array_mut)
        .ok_or_else(|| "menu.map.zoomConfigs is not a typed array".into())
}

fn raw_zoom_scale(value: &ResourceValue, index: usize) -> Result<f64, Box<dyn Error>> {
    let entry = zoom_entries(value)?
        .get(index)
        .ok_or("zoomConfigs entry is missing")?;
    match entry.as_struct().and_then(|fields| fields.get("zoomScale")) {
        Some(ResourceValue::Float(scale)) => Ok(*scale),
        _ => Err("zoomScale is not a native float".into()),
    }
}

fn set_zoom_scale(
    value: &mut ResourceValue,
    index: usize,
    scale: f64,
) -> Result<(), Box<dyn Error>> {
    let entry = zoom_entries_mut(value)?
        .get_mut(index)
        .ok_or("zoomConfigs entry is missing")?;
    let field = entry
        .as_struct_mut()
        .and_then(|fields| fields.get_mut("zoomScale"))
        .ok_or("zoomScale field is missing")?;
    match field {
        ResourceValue::Float(value) => {
            *value = scale;
            Ok(())
        }
        _ => Err("zoomScale is not a native float".into()),
    }
}

fn zoom_scales(value: &ResourceValue) -> Result<[f32; 5], Box<dyn Error>> {
    let entries = zoom_entries(value)?;
    if entries.len() != 5 {
        return Err(format!("zoomConfigs has {} entries; expected 5", entries.len()).into());
    }
    let mut scales = [0.0_f32; 5];
    for (index, entry) in entries.iter().enumerate() {
        let scale = entry
            .as_struct()
            .and_then(|fields| fields.get("zoomScale"))
            .and_then(|value| match value {
                ResourceValue::Float(scale) => Some(*scale as f32),
                _ => None,
            })
            .ok_or("zoomScale is not a native float")?;
        scales[index] = scale;
    }
    Ok(scales)
}

fn ensure_payload_size(length: usize) -> Result<(), Box<dyn Error>> {
    if length > MAX_PAYLOAD_BYTES {
        return Err(format!("serialized resource exceeds {MAX_PAYLOAD_BYTES} bytes").into());
    }
    Ok(())
}

fn ensure_report_size(report: &Value) -> Result<(), Box<dyn Error>> {
    ensure_report_byte_size(serde_json::to_vec_pretty(report)?.len())
}

fn ensure_report_byte_size(length: usize) -> Result<(), Box<dyn Error>> {
    if length > MAX_REPORT_BYTES {
        return Err(format!("serialized preview report exceeds {MAX_REPORT_BYTES} bytes").into());
    }
    Ok(())
}

fn resolve_scratch_root() -> Result<PathBuf, Box<dyn Error>> {
    let scratch_parent = Path::new(r"E:\Scratch");
    let root = Path::new(SCRATCH_ROOT);
    for path in [scratch_parent, root] {
        match fs::symlink_metadata(path) {
            Ok(_) if is_reparse_point(path)? => {
                return Err(format!(
                    "private scratch path is a reparse point: {}",
                    path.display()
                )
                .into());
            }
            Ok(_) => {}
            Err(error) if error.kind() == io::ErrorKind::NotFound => {}
            Err(error) => return Err(error.into()),
        }
    }
    fs::create_dir_all(root)?;
    if is_reparse_point(root)? {
        return Err("private scratch root is a reparse point".into());
    }
    let resolved_parent = fs::canonicalize(scratch_parent)?;
    let resolved_root = fs::canonicalize(root)?;
    if resolved_root.parent() != Some(resolved_parent.as_path()) {
        return Err("resolved private scratch root has an unexpected parent".into());
    }
    Ok(resolved_root)
}

fn is_reparse_point(path: &Path) -> io::Result<bool> {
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
    use serde_json::{Map as JsonMap, json};
    use std::{
        fs,
        sync::atomic::{AtomicUsize, Ordering},
    };

    static NEXT_DIR: AtomicUsize = AtomicUsize::new(0);

    struct TestOutput(PathBuf);

    impl TestOutput {
        fn new() -> Self {
            fs::create_dir_all(SCRATCH_ROOT).unwrap();
            loop {
                let id = NEXT_DIR.fetch_add(1, Ordering::Relaxed);
                let path = Path::new(SCRATCH_ROOT)
                    .join(format!("map-zoom-test-{}-{id}", std::process::id()));
                if !path.exists() {
                    return Self(path);
                }
            }
        }

        fn path(&self) -> &Path {
            &self.0
        }
    }

    impl Drop for TestOutput {
        fn drop(&mut self) {
            if fs::symlink_metadata(&self.0)
                .map(|metadata| !metadata.file_type().is_symlink())
                .unwrap_or(false)
            {
                let _ = fs::remove_dir_all(&self.0);
            }
        }
    }

    fn baseline() -> ResourceValue {
        serde_json::from_value(json!({
            "menu": {
                "map": {
                    "zoomConfigs": [
                        {"zoomScale": 16.0, "label": "far", "snap": true},
                        {"zoomScale": 8.0, "label": "wide", "snap": false},
                        {"zoomScale": 4.0, "label": "middle", "snap": true},
                        {"zoomScale": 2.0, "label": "near", "snap": false},
                        {"zoomScale": 0.699999988079071, "label": "closest", "snap": true}
                    ],
                    "isolineConfigs": [
                        {"spacing": 4.0, "color": [0.2, 0.4, 0.6], "enabled": true},
                        {"spacing": 8.0, "color": [0.1, 0.3, 0.5], "enabled": false}
                    ],
                    "mapStyle": "topographic",
                    "unrelatedMapData": {"scale": 3, "enabled": false}
                },
                "unrelatedMenuData": ["first", {"second": 7}]
            },
            "unrelatedBundleData": {"revision": 12, "flags": [true, false]}
        }))
        .unwrap()
    }

    fn zoom_configs(value: &ResourceValue) -> &[ResourceValue] {
        value
            .as_struct()
            .and_then(|bundle| bundle.get("menu"))
            .and_then(ResourceValue::as_struct)
            .and_then(|menu| menu.get("map"))
            .and_then(ResourceValue::as_struct)
            .and_then(|map| map.get("zoomConfigs"))
            .and_then(ResourceValue::as_array)
            .unwrap()
    }

    fn zoom_configs_mut(value: &mut ResourceValue) -> &mut Vec<ResourceValue> {
        value
            .as_struct_mut()
            .and_then(|bundle| bundle.get_mut("menu"))
            .and_then(ResourceValue::as_struct_mut)
            .and_then(|menu| menu.get_mut("map"))
            .and_then(ResourceValue::as_struct_mut)
            .and_then(|map| map.get_mut("zoomConfigs"))
            .and_then(ResourceValue::as_array_mut)
            .unwrap()
    }

    fn scale_at(value: &ResourceValue, index: usize) -> f64 {
        match zoom_configs(value)[index]
            .as_struct()
            .and_then(|config| config.get("zoomScale"))
            .unwrap()
        {
            ResourceValue::Float(scale) => *scale,
            other => panic!("zoomScale is not a native float: {other:?}"),
        }
    }

    fn set_scale(value: &mut ResourceValue, index: usize, scale: f64) {
        *zoom_configs_mut(value)[index]
            .as_struct_mut()
            .unwrap()
            .get_mut("zoomScale")
            .unwrap() = ResourceValue::Float(scale);
    }

    fn scales(value: &ResourceValue) -> [f32; 5] {
        let entries = zoom_configs(value);
        assert_eq!(entries.len(), 5);
        let mut result = [0.0; 5];
        for (index, entry) in entries.iter().enumerate() {
            result[index] = match entry
                .as_struct()
                .and_then(|config| config.get("zoomScale"))
                .unwrap()
            {
                ResourceValue::Float(scale) => *scale as f32,
                other => panic!("zoomScale is not a native float: {other:?}"),
            };
        }
        result
    }

    fn restore_only_targets(value: &ResourceValue, original: &ResourceValue) -> ResourceValue {
        let mut restored = value.clone();
        for index in [3, 4] {
            set_scale(&mut restored, index, scale_at(original, index));
        }
        restored
    }

    fn field_metadata(name: &str, type_index: usize) -> Value {
        json!({"name":name, "type":type_index, "dataOffset":0})
    }

    fn type_metadata(
        index: usize,
        qualified_name: &str,
        primitive_type: &str,
        inner_type: Option<usize>,
        fields: &[(&str, usize)],
        qualified_hash: u32,
    ) -> Value {
        let mut struct_fields = JsonMap::new();
        for (name, type_index) in fields {
            struct_fields.insert(name.to_string(), field_metadata(name, *type_index));
        }
        json!({
            "index": index,
            "name": qualified_name.rsplit("::").next().unwrap_or(qualified_name),
            "impactName": qualified_name,
            "qualifiedName": qualified_name,
            "innerType": inner_type,
            "size": 0,
            "alignment": 1,
            "elementAlignment": 1,
            "fieldCount": fields.len(),
            "primitiveType": primitive_type,
            "flags": "HAS_DS",
            "nameHash": index as u32 + 100,
            "impactHash": index as u32 + 200,
            "qualifiedHash": qualified_hash,
            "internalHash": 0,
            "structFields": struct_fields
        })
    }

    fn synthetic_registry(ds_array: bool, bundle_hash: u32) -> TypeRegistry {
        let types = vec![
            type_metadata(0, BUNDLE_TYPE, "STRUCT", None, &[("menu", 1)], bundle_hash),
            type_metadata(1, "keen::FbUiMenu", "STRUCT", None, &[("map", 2)], 1_001),
            type_metadata(
                2,
                "keen::FbUiAdventureMap",
                "STRUCT",
                None,
                &[("zoomConfigs", 3)],
                1_002,
            ),
            type_metadata(
                3,
                "keen::ZoomConfigs",
                if ds_array { "DS_ARRAY" } else { "BLOB_ARRAY" },
                Some(4),
                &[],
                1_003,
            ),
            type_metadata(
                4,
                "keen::FbUiMapZoomConfig",
                "STRUCT",
                None,
                &[("zoomScale", 5)],
                1_004,
            ),
            type_metadata(5, "float32", "FLOAT32", None, &[], 1_005),
        ];
        serde_json::from_value(json!({
            "version": SUPPORTED_GENERATION,
            "types": types
        }))
        .unwrap()
    }

    #[test]
    fn on_changes_only_two_fields() {
        let original = baseline();
        let snapshot = original.clone();
        let transformed = with_zoom(&original, true).unwrap();

        assert_eq!(scales(&transformed), [16.0_f32, 8.0, 4.0, 1.0, 0.35]);
        assert_eq!(restore_only_targets(&transformed, &original), original);
        assert_eq!(scales(&transformed)[4].to_bits(), 0.35_f32.to_bits());
        assert_eq!(original, snapshot);
    }

    #[test]
    fn off_keeps_complete_baseline() {
        let original = baseline();

        assert_eq!(with_zoom(&original, false).unwrap(), original);
    }

    #[test]
    fn rejects_wrong_shape_or_float_profile() {
        let original = baseline();
        assert!(with_zoom(&original, true).is_ok());

        let mut wrong_shape = original.clone();
        zoom_configs_mut(&mut wrong_shape).pop();
        assert!(with_zoom(&wrong_shape, true).is_err());

        let mut wrong_bits = original.clone();
        set_scale(&mut wrong_bits, 3, 2.25);
        assert!(with_zoom(&wrong_bits, true).is_err());

        let mut wrong_type = original;
        *zoom_configs_mut(&mut wrong_type)[4]
            .as_struct_mut()
            .unwrap()
            .get_mut("zoomScale")
            .unwrap() = ResourceValue::String("0.7".to_string());
        assert!(with_zoom(&wrong_type, true).is_err());
    }

    #[test]
    fn rejects_wrong_version_or_type() {
        assert!(ensure_matching_version(SUPPORTED_GENERATION, SUPPORTED_GENERATION).is_ok());
        assert!(ensure_matching_version(SUPPORTED_GENERATION, "other-generation").is_err());
        assert!(ensure_matching_version("other-generation", "other-generation").is_err());

        let valid_registry = synthetic_registry(false, BUNDLE_TYPE_HASH);
        assert!(accepted_bundle_type(&valid_registry).is_ok());
        let wrong_type_registry = synthetic_registry(false, BUNDLE_TYPE_HASH - 1);
        assert!(accepted_bundle_type(&wrong_type_registry).is_err());
    }

    #[test]
    fn rejects_keen_ds_array_before_codec_or_output() {
        let registry = synthetic_registry(true, BUNDLE_TYPE_HASH);
        let output = TestOutput::new();
        let error = prepare_and_write_preview(output.path(), || {
            let bundle_type = accepted_bundle_type(&registry)?;
            let payload = b"synthetic unsupported DsArray bytes".to_vec();
            decode_supported_bundle(&registry, bundle_type, &payload)?;
            Ok((
                payload,
                json!({"schema_version":1,"status":"preview_verified"}),
            ))
        })
        .unwrap_err();

        assert!(error.to_string().contains("BlobArray"));
        assert!(!output.path().exists());
        assert!(!output.path().join("resource.bin").exists());
        assert!(!output.path().join("report.json").exists());
        assert!(!output.path().join("report.pending").exists());
    }

    #[test]
    fn output_is_new_and_bounded() {
        let report = json!({"schema_version":1,"status":"preview_verified"});
        let payload = b"synthetic resource bytes";

        let output = TestOutput::new();
        write_preview(output.path(), payload, &report).unwrap();
        assert_eq!(
            fs::read(output.path().join("resource.bin")).unwrap(),
            payload
        );
        assert_eq!(
            serde_json::from_slice::<Value>(&fs::read(output.path().join("report.json")).unwrap())
                .unwrap(),
            report
        );
        assert!(!output.path().join("report.pending").exists());

        let existing = TestOutput::new();
        fs::create_dir(existing.path()).unwrap();
        let sentinel_path = existing.path().join("resource.bin");
        fs::write(&sentinel_path, b"preserve these bytes").unwrap();
        assert!(write_preview(existing.path(), payload, &report).is_err());
        assert_eq!(fs::read(sentinel_path).unwrap(), b"preserve these bytes");

        let oversized_payload = TestOutput::new();
        assert!(
            write_preview(
                oversized_payload.path(),
                &vec![0; MAX_PAYLOAD_BYTES + 1],
                &report
            )
            .is_err()
        );
        assert!(!oversized_payload.path().exists());

        let oversized_report = TestOutput::new();
        let report = json!({"body":"x".repeat(MAX_REPORT_BYTES + 1)});
        assert!(write_preview(oversized_report.path(), payload, &report).is_err());
        assert!(!oversized_report.path().exists());

        let outside = Path::new(r"E:\Scratch").join(format!(
            "map-zoom-outside-{}-{}",
            std::process::id(),
            NEXT_DIR.fetch_add(1, Ordering::Relaxed)
        ));
        let normal_report = json!({"schema_version": 1, "status": "preview_verified"});
        assert!(write_preview(&outside, payload, &normal_report).is_err());
        assert!(!outside.exists());
    }

    #[test]
    fn payload_write_failure_never_publishes_report() {
        let output = TestOutput::new();
        let payload = b"payload bytes";
        let report = json!({"schema_version":1});
        let error = write_preview_with(output.path(), payload, &report, |path, bytes| {
            if path.file_name().and_then(|name| name.to_str()) == Some("resource.bin") {
                let mut file = OpenOptions::new().write(true).create_new(true).open(path)?;
                file.write_all(&bytes[..1])?;
                return Err(io::Error::new(
                    io::ErrorKind::Other,
                    "injected payload failure",
                ));
            }
            write_new_file(path, bytes)
        });

        assert!(error.is_err());
        assert!(
            output.path().is_dir(),
            "failed write retains its owned directory"
        );
        assert_eq!(fs::read(output.path().join("resource.bin")).unwrap(), b"p");
        assert!(!output.path().join("report.json").exists());
        assert!(!output.path().join("report.pending").exists());
    }

    #[test]
    fn report_write_failure_never_publishes_final_report() {
        let output = TestOutput::new();
        let payload = b"payload bytes";
        let report = json!({"schema_version":1});
        let error = write_preview_with(output.path(), payload, &report, |path, bytes| {
            if path.file_name().and_then(|name| name.to_str()) == Some("report.pending") {
                let mut file = OpenOptions::new().write(true).create_new(true).open(path)?;
                file.write_all(&bytes[..bytes.len().min(4)])?;
                return Err(io::Error::new(
                    io::ErrorKind::Other,
                    "injected report failure",
                ));
            }
            write_new_file(path, bytes)
        });

        assert!(error.is_err());
        assert!(
            output.path().is_dir(),
            "failed write retains its owned directory"
        );
        assert_eq!(
            fs::read(output.path().join("resource.bin")).unwrap(),
            payload
        );
        assert!(output.path().join("report.pending").exists());
        assert!(!output.path().join("report.json").exists());
    }

    #[test]
    fn repeated_preparation_has_no_drift() {
        let original = baseline();
        let first_on = with_zoom(&original, true).unwrap();
        let second_on = with_zoom(&original, true).unwrap();
        let off = with_zoom(&original, false).unwrap();

        assert_eq!(first_on, second_on);
        assert_eq!(off, original);
        assert!(with_zoom(&first_on, true).is_err());
    }
}
