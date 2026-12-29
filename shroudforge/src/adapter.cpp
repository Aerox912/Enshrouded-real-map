#include <windows.h>
#include <bcrypt.h>
#include "lifecycle.h"
#include "adapter_build_config.h"
#include "environment_plan.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ESMRealMapAdapter {
using namespace HdMapLod::Adapter;

static_assert(noexcept(std::declval<std::wstring&>().swap(std::declval<std::wstring&>())));
static_assert(sizeof(void*) == 8);
constexpr wchar_t AdapterFileName[] = L"esm_real_map_native_adapter.dll";
constexpr wchar_t AdapterManifestName[] = L"esm_real_map_native_adapter.json";
constexpr wchar_t LayerFileName[] = L"hd_map_lod_layer.dll";
constexpr wchar_t LayerManifestName[] = L"VkLayer_ESM_hd_map_lod.json";
constexpr wchar_t ProvenanceFileName[] = L"hd_map_lod_provenance.json";
constexpr wchar_t AddLayerPathVariable[] = L"VK_ADD_LAYER_PATH";
constexpr wchar_t InstanceLayersVariable[] = L"VK_INSTANCE_LAYERS";
constexpr wchar_t LayerPathVariable[] = L"VK_LAYER_PATH";
constexpr wchar_t DisabledLayersVariable[] = L"VK_LOADER_LAYERS_DISABLE";
constexpr char PackageId[] = "esm-real-map";
constexpr char LayerNameUtf8[] = "VK_LAYER_ESM_hd_map_lod";

struct FileIdentity {
    std::uint64_t bytes{};
    std::string sha256;
};

struct PluginState {
    bool staged{};
    std::uint64_t packageGeneration{};
    void* packageContext{};
    std::wstring modulePath;
    std::wstring addLayerPath;
    std::wstring instanceLayers;
};

PluginState state;

std::filesystem::path ModulePath() {
    HMODULE module{};
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&state),
            &module)) {
        return {};
    }
    std::wstring path(32768, L'\0');
    const DWORD written = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (written == 0 || written >= static_cast<DWORD>(path.size())) return {};
    path.resize(written);
    return std::filesystem::path(path);
}

bool ReadFileBytes(const std::filesystem::path& path, std::uint64_t maximum,
                   std::vector<std::uint8_t>& output) {
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION fileInfo{};
    if (!GetFileInformationByHandle(file, &fileInfo) ||
        (fileInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        CloseHandle(file);
        return false;
    }
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file, &fileSize) || fileSize.QuadPart < 0 ||
        static_cast<std::uint64_t>(fileSize.QuadPart) > maximum) {
        CloseHandle(file);
        return false;
    }
    try {
        output.resize(static_cast<std::size_t>(fileSize.QuadPart));
    } catch (...) {
        CloseHandle(file);
        return false;
    }
    std::size_t offset = 0;
    while (offset < output.size()) {
        const auto remaining = output.size() - offset;
        const DWORD request = static_cast<DWORD>((std::min)(
            remaining, static_cast<std::size_t>((std::numeric_limits<DWORD>::max)())));
        DWORD readBytes{};
        if (!ReadFile(file, output.data() + offset, request, &readBytes, nullptr) || readBytes == 0) {
            CloseHandle(file);
            return false;
        }
        offset += readBytes;
    }
    std::uint8_t extra{};
    DWORD extraBytes{};
    const bool atEnd = ReadFile(file, &extra, 1, &extraBytes, nullptr) && extraBytes == 0;
    CloseHandle(file);
    return atEnd;
}

bool HashBytes(const std::uint8_t* data, std::size_t bytes, std::string& result) {
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    DWORD objectBytes{};
    DWORD digestBytes{};
    DWORD propertyBytes{};
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(
            &algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) return false;
    auto cleanupAlgorithm = [&]() noexcept { BCryptCloseAlgorithmProvider(algorithm, 0); };

    NTSTATUS status = BCryptGetProperty(
        algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectBytes),
        sizeof(objectBytes), &propertyBytes, 0);
    if (!BCRYPT_SUCCESS(status) || objectBytes == 0) {
        cleanupAlgorithm();
        return false;
    }
    status = BCryptGetProperty(
        algorithm, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&digestBytes),
        sizeof(digestBytes), &propertyBytes, 0);
    if (!BCRYPT_SUCCESS(status) || digestBytes != 32) {
        cleanupAlgorithm();
        return false;
    }

    std::vector<UCHAR> object;
    try {
        object.resize(objectBytes);
    } catch (...) {
        cleanupAlgorithm();
        return false;
    }
    status = BCryptCreateHash(algorithm, &hash, object.data(), objectBytes, nullptr, 0, 0);
    if (!BCRYPT_SUCCESS(status)) {
        cleanupAlgorithm();
        return false;
    }
    std::size_t offset = 0;
    while (offset < bytes) {
        const ULONG chunk = static_cast<ULONG>((std::min)(
            bytes - offset, static_cast<std::size_t>((std::numeric_limits<ULONG>::max)())));
        status = BCryptHashData(hash, const_cast<PUCHAR>(data + offset), chunk, 0);
        if (!BCRYPT_SUCCESS(status)) break;
        offset += chunk;
    }
    std::array<UCHAR, 32> digest{};
    if (BCRYPT_SUCCESS(status) && offset == bytes) {
        status = BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0);
    }
    BCryptDestroyHash(hash);
    cleanupAlgorithm();
    if (!BCRYPT_SUCCESS(status)) return false;

    static constexpr char hex[] = "0123456789abcdef";
    try {
        result.resize(digest.size() * 2);
    } catch (...) {
        return false;
    }
    for (std::size_t index = 0; index < digest.size(); ++index) {
        result[index * 2] = hex[digest[index] >> 4];
        result[index * 2 + 1] = hex[digest[index] & 0x0f];
    }
    return true;
}

bool IdentifyFile(const std::filesystem::path& path, std::uint64_t maximum,
                  FileIdentity& identity, std::vector<std::uint8_t>* captured = nullptr) {
    std::vector<std::uint8_t> bytes;
    if (!ReadFileBytes(path, maximum, bytes)) return false;
    identity.bytes = bytes.size();
    if (!HashBytes(bytes.data(), bytes.size(), identity.sha256)) return false;
    if (captured != nullptr) *captured = std::move(bytes);
    return true;
}

std::string BuildAdapterManifest(const FileIdentity& adapter) {
    return std::string("{\"schemaVersion\":1,\"packageId\":\"esm-real-map\",\"processTarget\":\"client\",\"adapter\":{\"file\":\"esm_real_map_native_adapter.dll\",\"bytes\":") +
        std::to_string(adapter.bytes) + ",\"sha256\":\"" + adapter.sha256 +
        "\"},\"layer\":{\"name\":\"VK_LAYER_ESM_hd_map_lod\",\"manifest\":{\"file\":\"VkLayer_ESM_hd_map_lod.json\",\"bytes\":" +
        std::to_string(ESM_HD_MAP_LAYER_MANIFEST_BYTES) + ",\"sha256\":\"" + ESM_HD_MAP_LAYER_MANIFEST_SHA256 +
        "\"},\"library\":{\"file\":\"hd_map_lod_layer.dll\",\"bytes\":" +
        std::to_string(ESM_HD_MAP_LAYER_DLL_BYTES) + ",\"sha256\":\"" + ESM_HD_MAP_LAYER_DLL_SHA256 +
        "\"}},\"provenance\":{\"file\":\"hd_map_lod_provenance.json\",\"bytes\":" +
        std::to_string(ESM_HD_MAP_PROVENANCE_BYTES) + ",\"sha256\":\"" + ESM_HD_MAP_PROVENANCE_SHA256 + "\"}}";
}

std::wstring WidenAscii(const char* value) {
    std::wstring result;
    while (*value != '\0') result.push_back(static_cast<unsigned char>(*value++));
    return result;
}

bool ReadProcessEnvironment(const wchar_t* name, std::optional<std::wstring>& value) {
    SetLastError(ERROR_SUCCESS);
    const DWORD required = GetEnvironmentVariableW(name, nullptr, 0);
    if (required == 0) {
        const DWORD error = GetLastError();
        if (error == ERROR_ENVVAR_NOT_FOUND) {
            value.reset();
            return true;
        }
        if (error == ERROR_SUCCESS) {
            value = std::wstring{};
            return true;
        }
        return false;
    }
    std::wstring buffer;
    try {
        buffer.resize(required);
    } catch (...) {
        return false;
    }
    const DWORD written = GetEnvironmentVariableW(name, buffer.data(), required);
    if (written >= required) return false;
    buffer.resize(written);
    value = std::move(buffer);
    return true;
}

bool EnvironmentMatches(const wchar_t* name, const std::wstring& expected) {
    std::optional<std::wstring> actual;
    return ReadProcessEnvironment(name, actual) && actual && *actual == expected;
}

bool RestoreEnvironment(const wchar_t* name, const std::optional<std::wstring>& value) {
    if (!SetEnvironmentVariableW(name, value ? value->c_str() : nullptr)) return false;
    std::optional<std::wstring> actual;
    if (!ReadProcessEnvironment(name, actual)) return false;
    if (actual.has_value() != value.has_value()) return false;
    return !value || *actual == *value;
}

bool ApplyEnvironmentValue(const wchar_t* name, const std::wstring& expected,
                           bool& changed) {
    changed = false;
    std::optional<std::wstring> current;
    if (!ReadProcessEnvironment(name, current)) return false;
    if (current && *current == expected) return true;
    if (!SetEnvironmentVariableW(name, expected.c_str())) return false;
    changed = true;
    return EnvironmentMatches(name, expected);
}

bool ApplyEnvironmentTransaction(const std::optional<std::wstring>& previousPath,
                                 const std::optional<std::wstring>& previousLayers,
                                 const std::wstring& nextPath,
                                 const std::wstring& nextLayers) {
    bool pathChanged = false;
    bool layersChanged = false;
    const bool pathApplied = ApplyEnvironmentValue(AddLayerPathVariable, nextPath, pathChanged);
    const bool layersApplied = pathApplied &&
        ApplyEnvironmentValue(InstanceLayersVariable, nextLayers, layersChanged);
    if (pathApplied && layersApplied) return true;

    bool restored = true;
    if (layersChanged) restored = RestoreEnvironment(InstanceLayersVariable, previousLayers) && restored;
    if (pathChanged) restored = RestoreEnvironment(AddLayerPathVariable, previousPath) && restored;
    if (!restored) SetLastError(ERROR_WRITE_FAULT);
    return false;
}

bool IsUnelevatedProcess() noexcept {
    HANDLE token{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD bytes{};
    const bool queried = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &bytes) != FALSE;
    CloseHandle(token);
    return queried && elevation.TokenIsElevated == 0;
}

bool IsExpectedGameImage() {
    return GetModuleHandleW(L"enshrouded.exe") == GetModuleHandleW(nullptr);
}

bool ReadBoundedText(const std::filesystem::path& path, std::uint64_t maximumBytes,
                     std::string& text) {
    std::vector<std::uint8_t> bytes;
    if (!ReadFileBytes(path, maximumBytes, bytes)) return false;
    try {
        text.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    } catch (...) {
        return false;
    }
    return true;
}

bool ValidateAdjacentPackage(const std::filesystem::path& modulePath,
                             std::filesystem::path& moduleDirectory,
                             FileIdentity& adapterIdentity) {
    moduleDirectory = modulePath.parent_path();
    if (moduleDirectory.empty() || modulePath.filename() != AdapterFileName) return false;
    if (!IdentifyFile(modulePath, 64u * 1024u * 1024u, adapterIdentity)) return false;

    std::string manifestText;
    if (!ReadBoundedText(
            moduleDirectory / AdapterManifestName,
            8192,
            manifestText)) {
        return false;
    }
    if (manifestText != BuildAdapterManifest(adapterIdentity)) return false;

    FileIdentity layerIdentity{};
    if (!IdentifyFile(moduleDirectory / LayerFileName,
                      ESM_HD_MAP_LAYER_DLL_BYTES, layerIdentity) ||
        layerIdentity.bytes != ESM_HD_MAP_LAYER_DLL_BYTES ||
        layerIdentity.sha256 != ESM_HD_MAP_LAYER_DLL_SHA256) {
        return false;
    }
    FileIdentity layerManifestIdentity{};
    if (!IdentifyFile(moduleDirectory / LayerManifestName,
                      ESM_HD_MAP_LAYER_MANIFEST_BYTES, layerManifestIdentity) ||
        layerManifestIdentity.bytes != ESM_HD_MAP_LAYER_MANIFEST_BYTES ||
        layerManifestIdentity.sha256 != ESM_HD_MAP_LAYER_MANIFEST_SHA256) {
        return false;
    }
    FileIdentity provenanceIdentity{};
    if (!IdentifyFile(moduleDirectory / ProvenanceFileName,
                      ESM_HD_MAP_PROVENANCE_BYTES, provenanceIdentity) ||
        provenanceIdentity.bytes != ESM_HD_MAP_PROVENANCE_BYTES ||
        provenanceIdentity.sha256 != ESM_HD_MAP_PROVENANCE_SHA256) {
        return false;
    }
    return true;
}

bool ValidateHost(const SFNativeHostV1* host) noexcept {
    if (host == nullptr || host->struct_size < sizeof(SFNativeHostV1) ||
        host->abi_version != SF_NATIVE_HOST_ABI_V1 || host->reserved != 0 ||
        host->package_id_utf8 == nullptr || host->package_id_length != sizeof(PackageId) - 1 ||
        host->package_generation == 0 || !host->package_context || host->process_target != SF_NATIVE_TARGET_CLIENT) {
        return false;
    }
    return std::memcmp(host->package_id_utf8, PackageId, sizeof(PackageId) - 1) == 0;
}

bool ReadEnvironmentPlan(std::wstring_view layerDirectory,
                         EnvironmentPlan& plan,
                         std::optional<std::wstring>& previousPath,
                         std::optional<std::wstring>& previousLayers) {
    std::optional<std::wstring> layerPathOverride;
    std::optional<std::wstring> disabledLayers;
    if (!ReadProcessEnvironment(AddLayerPathVariable, previousPath) ||
        !ReadProcessEnvironment(InstanceLayersVariable, previousLayers) ||
        !ReadProcessEnvironment(LayerPathVariable, layerPathOverride) ||
        !ReadProcessEnvironment(DisabledLayersVariable, disabledLayers)) {
        return false;
    }
    const auto pathView = previousPath
        ? std::optional<std::wstring_view>(*previousPath)
        : std::nullopt;
    const auto layersView = previousLayers
        ? std::optional<std::wstring_view>(*previousLayers)
        : std::nullopt;
    plan = PlanEnvironment(
        !IsUnelevatedProcess(),
        layerPathOverride.has_value(),
        disabledLayers ? std::wstring_view(*disabledLayers) : std::wstring_view{},
        pathView,
        layersView,
        layerDirectory,
        WidenAscii(LayerNameUtf8));
    return static_cast<bool>(plan);
}

bool SameHostGeneration(const SFNativeHostV1* host) noexcept {
    return state.packageGeneration == host->package_generation &&
        state.packageContext == host->package_context;
}

SFNativeStatusV1 Stage() noexcept {
    try {
        if (state.staged || !IsExpectedGameImage()) return SF_NATIVE_STATUS_UNAVAILABLE;
        const auto modulePath = ModulePath();
        if (modulePath.empty()) return SF_NATIVE_STATUS_FAILED;
        // Allocate the retained path before changing the process environment.
        std::wstring committedModulePath = modulePath.native();
        std::filesystem::path moduleDirectory;
        FileIdentity adapterIdentity{};
        if (!ValidateAdjacentPackage(modulePath, moduleDirectory, adapterIdentity)) {
            return SF_NATIVE_STATUS_FAILED;
        }

        EnvironmentPlan plan{};
        std::optional<std::wstring> previousPath;
        std::optional<std::wstring> previousLayers;
        if (!ReadEnvironmentPlan(moduleDirectory.native(), plan, previousPath, previousLayers)) {
            return SF_NATIVE_STATUS_UNAVAILABLE;
        }

        if (!ApplyEnvironmentTransaction(
                previousPath, previousLayers, plan.addLayerPath, plan.instanceLayers)) {
            return SF_NATIVE_STATUS_FAILED;
        }

        // Commit only with non-throwing swaps and scalar writes after the
        // environment transaction succeeds. Mark staged last so a failed
        // preparation can never leave an accepted partial state.
        state.modulePath.swap(committedModulePath);
        state.addLayerPath.swap(plan.addLayerPath);
        state.instanceLayers.swap(plan.instanceLayers);
        state.staged = true;
        return SF_NATIVE_STATUS_OK;
    } catch (...) {
        return SF_NATIVE_STATUS_FAILED;
    }
}

bool RetainsEntries(std::wstring_view current, std::wstring_view staged) noexcept {
    if (!current.starts_with(staged)) return false;
    current.remove_prefix(staged.size());
    return current.empty() || (current.front() == L';' && current.back() != L';' &&
        current.find(L";;") == std::wstring_view::npos);
}

SFNativeStatusV1 Prepare(void*, const SFNativeHostV1* host) noexcept {
    try {
        if (!ValidateHost(host) || !state.staged || state.packageGeneration != 0) {
            return SF_NATIVE_STATUS_FAILED;
        }
        if (!IsExpectedGameImage()) return SF_NATIVE_STATUS_FAILED;
        std::filesystem::path moduleDirectory;
        FileIdentity adapterIdentity{};
        if (!ValidateAdjacentPackage(
                std::filesystem::path(state.modulePath), moduleDirectory, adapterIdentity)) {
            return SF_NATIVE_STATUS_FAILED;
        }
        // Other mods can append Vulkan layers between registration and activation.
        // Preserve the staged prefix and require our original plan to be idempotent.
        EnvironmentPlan plan{};
        std::optional<std::wstring> path, layers;
        if (!ReadEnvironmentPlan(moduleDirectory.native(), plan, path, layers) ||
            !path || !layers || plan.addLayerPath != *path || plan.instanceLayers != *layers ||
            !RetainsEntries(*path, state.addLayerPath) ||
            !RetainsEntries(*layers, state.instanceLayers)) {
            return SF_NATIVE_STATUS_FAILED;
        }
        return SF_NATIVE_STATUS_OK;
    } catch (...) {
        return SF_NATIVE_STATUS_FAILED;
    }
}

SFNativeStatusV1 SF_NATIVE_CALL Initialize(void* context, const SFNativeHostV1* host) {
    if (context != &state) return SF_NATIVE_STATUS_INVALID_ARGUMENT;
    const auto status = Prepare(context, host);
    if (status != SF_NATIVE_STATUS_OK) return status;
    state.packageGeneration = host->package_generation;
    state.packageContext = host->package_context;
    return SF_NATIVE_STATUS_OK;
}

SFNativeStatusV1 SF_NATIVE_CALL Update(void* context, const SFNativeHostV1* host, uint64_t) {
    return context == &state && ValidateHost(host) && state.staged && SameHostGeneration(host)
        ? SF_NATIVE_STATUS_OK : SF_NATIVE_STATUS_FAILED;
}

SFNativeStatusV1 SF_NATIVE_CALL Stop(void* context, const SFNativeHostV1* host) {
    return context == &state && host != nullptr && SameHostGeneration(host)
        ? SF_NATIVE_STATUS_OK : SF_NATIVE_STATUS_FAILED;
}

SFNativeStatusV1 SF_NATIVE_CALL Shutdown(void* context, const SFNativeHostV1* host) {
    return context == &state && host != nullptr && SameHostGeneration(host)
        ? SF_NATIVE_STATUS_OK : SF_NATIVE_STATUS_FAILED;
}

}

static SFNativeStatusV1 SF_NATIVE_CALL create_hd_map(
    uint32_t requested_abi,
    uint32_t out_size,
    SFNativePluginV1* out_plugin) {
    if (out_plugin == nullptr) return SF_NATIVE_STATUS_INVALID_ARGUMENT;
    if (requested_abi != SF_NATIVE_PLUGIN_ABI_V1) return SF_NATIVE_STATUS_ABI_MISMATCH;
    if (out_size < sizeof(SFNativePluginV1)) return SF_NATIVE_STATUS_BUFFER_TOO_SMALL;

    auto* plugin = out_plugin;
    *plugin = {};
    plugin->struct_size = sizeof(SFNativePluginV1);
    plugin->abi_version = SF_NATIVE_PLUGIN_ABI_V1;
    plugin->plugin_context = &ESMRealMapAdapter::state;
    plugin->initialize = ESMRealMapAdapter::Initialize;
    plugin->update = ESMRealMapAdapter::Update;
    plugin->stop = ESMRealMapAdapter::Stop;
    plugin->shutdown = ESMRealMapAdapter::Shutdown;
    return SF_NATIVE_STATUS_OK;
}

extern "C" SHROUDFORGE_MOD_NATIVE_EXPORT int32_t SHROUDFORGE_MOD_NATIVE_CALL
ShroudforgeModNativeInit(const ShroudforgeModHost* host) {
    return supports_lifecycle(host, ESMRealMapAdapter::PackageId) &&
        host->register_lifecycle(host, create_hd_map) &&
        ESMRealMapAdapter::Stage() == SF_NATIVE_STATUS_OK;
}
