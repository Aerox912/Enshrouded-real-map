-- Real Map: independent restart-only outer zoom preference.
-- Behavior inspired by deleclipse's Map Zoom OUT; implementation is original.
local native_outer = 0.699999988079071 -- exact native float32 0.7
local extended_outer = 0.3499999940395355 -- exact float32 0.35

local function structured(value)
    local kind = type(value)
    return kind == "table" or kind == "userdata"
end

local function require_dense(array, count, label)
    assert(structured(array), "Real Map zoom: missing " .. label)
    local seen = 0
    for key in pairs(array) do
        assert(type(key) == "number" and key % 1 == 0 and key >= 1 and key <= count,
            "Real Map zoom: unsupported " .. label .. " shape")
        seen = seen + 1
    end
    assert(seen == count, "Real Map zoom: unsupported " .. label .. " count")
    for i = 1, count do
        assert(structured(array[i]), "Real Map zoom: invalid " .. label .. " entry")
    end
end

local function validate(data, enabled)
    assert(type(enabled) == "boolean", "Real Map zoom: ExtendedZoom must be boolean")
    assert(structured(data) and structured(data.menu)
        and structured(data.menu.map), "Real Map zoom: missing map configuration")
    local entries = data.menu.map.zoomConfigs
    require_dense(entries, 5, "zoomConfigs")
    for i = 1, 5 do
        assert(type(entries[i].zoomScale) == "number", "Real Map zoom: invalid scale type")
        require_dense(entries[i].isolineConfigs, 3, "isolineConfigs")
    end
    assert(entries[1].zoomScale == 16.0 and entries[2].zoomScale == 8.0
        and entries[3].zoomScale == 4.0, "Real Map zoom: unsupported inner scales")
    local native = entries[4].zoomScale == 2.0 and entries[5].zoomScale == native_outer
    local extended = entries[4].zoomScale == 1.0 and entries[5].zoomScale == extended_outer
    assert(native or extended, "Real Map zoom: unsupported or mixed outer scales")
    return data
end

local function apply(data, enabled)
    validate(data, enabled)
    local entries = data.menu.map.zoomConfigs
    -- Validate the full input before editing either field. Repeated selection is idempotent.
    entries[4].zoomScale = enabled and 1.0 or 2.0
    entries[5].zoomScale = enabled and extended_outer or native_outer
    return data
end

return {validate = validate, apply = apply}
