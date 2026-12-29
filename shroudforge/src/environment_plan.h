#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace HdMapLod::Adapter {

enum class EnvironmentFailure {
    None,
    ElevatedProcess,
    LayerPathOverride,
    DisabledByFilter,
};

struct EnvironmentPlan {
    EnvironmentFailure failure{EnvironmentFailure::None};
    std::wstring addLayerPath;
    std::wstring instanceLayers;

    explicit operator bool() const noexcept {
        return failure == EnvironmentFailure::None;
    }
};

inline wchar_t FoldAscii(wchar_t value) noexcept {
    if (value >= L'A' && value <= L'Z') return value + (L'a' - L'A');
    return value;
}

inline bool EqualOrdinalInsensitive(std::wstring_view left, std::wstring_view right) noexcept {
    if (left.size() != right.size()) return false;
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (FoldAscii(left[index]) != FoldAscii(right[index])) return false;
    }
    return true;
}

inline std::wstring NormalizePathForComparison(std::wstring_view path) {
    std::wstring result(path);
    for (auto& value : result) {
        if (value == L'/') value = L'\\';
    }
    while (result.size() > 3 && result.back() == L'\\') result.pop_back();
    return result;
}

inline bool SamePath(std::wstring_view left, std::wstring_view right) {
    return EqualOrdinalInsensitive(
        NormalizePathForComparison(left), NormalizePathForComparison(right));
}

inline bool GlobMatchesInsensitive(std::wstring_view pattern, std::wstring_view value) noexcept {
    std::size_t patternIndex = 0;
    std::size_t valueIndex = 0;
    std::size_t lastStar = std::wstring_view::npos;
    std::size_t starValueIndex = 0;

    while (valueIndex < value.size()) {
        if (patternIndex < pattern.size() &&
            (pattern[patternIndex] == L'?' ||
             FoldAscii(pattern[patternIndex]) == FoldAscii(value[valueIndex]))) {
            ++patternIndex;
            ++valueIndex;
        } else if (patternIndex < pattern.size() && pattern[patternIndex] == L'*') {
            lastStar = patternIndex++;
            starValueIndex = valueIndex;
        } else if (lastStar != std::wstring_view::npos) {
            patternIndex = lastStar + 1;
            valueIndex = ++starValueIndex;
        } else {
            return false;
        }
    }
    while (patternIndex < pattern.size() && pattern[patternIndex] == L'*') ++patternIndex;
    return patternIndex == pattern.size();
}

inline bool DisableFilterMatches(std::wstring_view filters, std::wstring_view layerName) noexcept {
    std::size_t begin = 0;
    while (begin <= filters.size()) {
        const auto end = filters.find(L',', begin);
        const auto stop = end == std::wstring_view::npos ? filters.size() : end;
        auto pattern = filters.substr(begin, stop - begin);
        while (!pattern.empty() && (pattern.front() == L' ' || pattern.front() == L'\t')) {
            pattern.remove_prefix(1);
        }
        while (!pattern.empty() && (pattern.back() == L' ' || pattern.back() == L'\t')) {
            pattern.remove_suffix(1);
        }
        if (EqualOrdinalInsensitive(pattern, L"~all~") ||
            EqualOrdinalInsensitive(pattern, L"~explicit~") ||
            GlobMatchesInsensitive(pattern, layerName)) {
            return true;
        }
        if (end == std::wstring_view::npos) break;
        begin = end + 1;
    }
    return false;
}

inline std::wstring MergeFirst(std::optional<std::wstring_view> current,
                               std::wstring_view first,
                               wchar_t separator,
                               bool compareAsPath) {
    std::wstring result(first);
    if (!current) return result;

    std::size_t begin = 0;
    while (begin <= current->size()) {
        const auto end = current->find(separator, begin);
        const auto stop = end == std::wstring_view::npos ? current->size() : end;
        const auto item = current->substr(begin, stop - begin);
        const bool duplicate = compareAsPath ? SamePath(item, first)
                                             : EqualOrdinalInsensitive(item, first);
        if (!duplicate) {
            result.push_back(separator);
            result.append(item);
        }
        if (end == std::wstring_view::npos) break;
        begin = end + 1;
    }
    return result;
}

inline bool HasVerbatimOnlyWindowsComponent(std::wstring_view suffix) noexcept {
    if (suffix.find(L'/') != std::wstring_view::npos) return true;

    std::size_t begin = 0;
    while (begin < suffix.size()) {
        const auto end = suffix.find(L'\\', begin);
        const auto stop = end == std::wstring_view::npos ? suffix.size() : end;
        const auto component = suffix.substr(begin, stop - begin);
        if (component.empty() ||
            component == L"." ||
            component == L".." ||
            component.back() == L'.' ||
            component.back() == L' ') {
            return true;
        }
        if (end == std::wstring_view::npos) break;
        begin = end + 1;
    }
    return false;
}

inline std::wstring_view LoaderFacingPathView(std::wstring_view path) noexcept {
    constexpr std::wstring_view extendedDrivePrefix = L"\\\\?\\";
    if (path.size() < 7 ||
        path.substr(0, extendedDrivePrefix.size()) != extendedDrivePrefix) {
        return path;
    }

    const wchar_t drive = path[4];
    const bool driveLetter = (drive >= L'A' && drive <= L'Z') ||
        (drive >= L'a' && drive <= L'z');
    if (!driveLetter || path[5] != L':' || path[6] != L'\\' ||
        HasVerbatimOnlyWindowsComponent(path.substr(7))) {
        return path;
    }
    return path.substr(extendedDrivePrefix.size());
}

inline std::wstring LoaderFacingLayerDirectory(std::wstring_view directory) {
    return std::wstring(LoaderFacingPathView(directory));
}
inline EnvironmentPlan PlanEnvironment(
    bool elevated,
    bool layerPathOverridePresent,
    std::wstring_view disabledLayers,
    std::optional<std::wstring_view> currentAddLayerPath,
    std::optional<std::wstring_view> currentInstanceLayers,
    std::wstring_view layerDirectory,
    std::wstring_view layerName) {
    EnvironmentPlan result{};
    if (elevated) {
        result.failure = EnvironmentFailure::ElevatedProcess;
        return result;
    }
    if (layerPathOverridePresent) {
        result.failure = EnvironmentFailure::LayerPathOverride;
        return result;
    }
    if (DisableFilterMatches(disabledLayers, layerName)) {
        result.failure = EnvironmentFailure::DisabledByFilter;
        return result;
    }
    result.addLayerPath = MergeFirst(currentAddLayerPath, LoaderFacingLayerDirectory(layerDirectory), L';', true);
    result.instanceLayers = MergeFirst(currentInstanceLayers, layerName, L';', false);
    return result;
}

}  // namespace HdMapLod::Adapter
