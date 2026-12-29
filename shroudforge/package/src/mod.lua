-- ESM Real Map: startup asset edit, no runtime callbacks.
if runtime.phase == "ingame" then
    return
end

local profile = require("profile")
local zoom = require("zoom")
local extended_zoom = shroudforge.settings.get("ExtendedZoom", false)
assert(type(extended_zoom) == "boolean", "HD Map: ExtendedZoom must be boolean")
local client_resources = assert(game.assets.get_resource(
    "0942dd71-2a74-4511-a853-349c5eed42a0", "keen::Game38ClientResources", 0),
    "HD Map: client resources absent")
local bundle_id = "46e14df6-fb8f-4f66-9463-e23b9e19e48e"
assert(client_resources.data.fbUiBundle == bundle_id, "HD Map: UI bundle link changed")
local bundle = assert(game.assets.get_resource(bundle_id, "keen::FbUiBundle", 0),
    "HD Map: UI bundle absent")
local zoom_data = zoom.validate(bundle.data, extended_zoom)
local texture = assert(game.assets.get_resource(profile.texture_id, "keen::UiTextureResource", 0), "HD Map: texture absent")
local program = assert(game.assets.get_resource(profile.gpc_id, "keen::GpcResource", 0), "HD Map: map shader absent")
local t, g = texture.data, program.data

local function same_hash(actual, expected)
    return actual.size == expected[1] and actual.hash0 == expected[2]
        and actual.hash1 == expected[3] and actual.hash2 == expected[4]
end
assert(t.debugName == "_map_shader_parameters_baseGradient", "HD Map: texture identity changed")
assert(t.size.x == 151 and t.size.y == 1 and t.type == "Texture1D"
    and t.format == "R8G8B8A8_unorm" and t.levelCount == 1 and not t.isTiled,
    "HD Map: texture layout changed")
assert(same_hash(t.data.hash, profile.original_texture), "HD Map: conflicting texture content")
assert(g.debugName == "game38_ui/map_renderer.gpc" and #g.rasterPipelines == 4,
    "HD Map: shader identity changed")
assert(same_hash(g.strippedCode.hash, profile.original_shader), "HD Map: conflicting shader content")
-- The reflected pipeline contract must agree with the patched 2D sampler.
-- Lua arrays are one-based; native pipeline/layout indices are zero-based.
assert(#g.pipelineLayouts == 2 and #g.descriptorSetLayouts == 3,
    "HD Map: pipeline layout count changed")
local terrain_layout = g.pipelineLayouts[1]
assert(terrain_layout.debugName == "MapRendererPipelineLayout"
    and #terrain_layout.descriptorSetLayoutIndices == 2
    and terrain_layout.descriptorSetLayoutIndices[1] == 0
    and terrain_layout.descriptorSetLayoutIndices[2] == 1,
    "HD Map: terrain descriptor set link changed")
local terrain_set = g.descriptorSetLayouts[2]
assert(terrain_set.debugName == "MapRendererPipelineLayout_Set1" and #terrain_set.bindings == 8,
    "HD Map: terrain descriptor layout changed")
local base_binding = terrain_set.bindings[4]
assert(base_binding.debugName == "g_baseGradient" and base_binding.type == "SampledImage"
    and base_binding.dataType == "Texture1D", "HD Map: base image descriptor changed")
for i, expected in ipairs(profile.pipelines) do
    local pipeline = g.rasterPipelines[i]
    assert(pipeline.name == expected.name, "HD Map: pipeline ordering changed")
    assert(pipeline.pipelineLayoutIndex == (i <= 2 and 0 or 1), "HD Map: pipeline layout link changed")
    for _, stage in ipairs({"vsShaderCode", "fsShaderCode"}) do
        local variants = pipeline[stage].variants
        assert(#variants == 1, "HD Map: shader variants changed")
        local value, wanted = variants[1].strippedCode, expected[stage]
        assert(math.type(value.checksum.value) == "integer", "HD Map: non-integer checksum")
        assert(value.range.start == wanted[1] and value.range.count == wanted[2]
            and value.checksum.value == wanted[3], "HD Map: shader range or checksum changed")
    end
end
assert(math.type(profile.fragment_checksum) == "integer", "HD Map: invalid checksum representation")

local shader_bytes = io.read("assets/map-shader.bin")
assert(shader_bytes:remaining() == 48200, "HD Map: invalid shader length")
local shader = game.assets.create_content(shader_bytes)
shader_bytes:close()
assert(same_hash(shader, profile.shader), "HD Map: corrupt shader payload")
local texture_bytes = io.read(profile.texture_path)
assert(texture_bytes:remaining() == profile.texture[1], "HD Map: invalid texture length")
local image = game.assets.create_content(texture_bytes)
texture_bytes:close()
assert(same_hash(image, profile.texture), "HD Map: corrupt texture payload")

-- All input checks precede resource edits. Runner failure aborts the transaction.
zoom.apply(zoom_data, extended_zoom)
t.data.hash = image
t.size.x, t.size.y = profile.texture_dimensions[1], profile.texture_dimensions[2]
t.type, t.format, t.levelCount = "Texture2D", profile.texture_format, profile.texture_levels
base_binding.dataType = "Texture2D"
g.strippedCode.hash = shader
g.rasterPipelines[1].fsShaderCode.variants[1].strippedCode.checksum.value = profile.fragment_checksum
g.rasterPipelines[2].fsShaderCode.variants[1].strippedCode.checksum.value = profile.fragment_checksum
texture.data, program.data = t, g
bundle.data = zoom_data
shroudforge.log.info("HD map BC7 asset and restart-only zoom preference prepared; native upload and rendering must be tested separately.")
