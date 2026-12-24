#pragma once

#include <cwctype>
#include <string>

namespace remote::update::target {

enum class RuntimeRootSource { None, CurrentProcess, HostService, DefaultInstall };

struct RuntimeRootSelection {
    std::wstring path;
    RuntimeRootSource source = RuntimeRootSource::None;
};

inline wchar_t normalizedSeparator(const wchar_t value) {
    return value == L'/' ? L'\\' : value;
}

inline bool equalWindowsPath(const std::wstring &left, const std::wstring &right) {
    if (left.size() != right.size())
        return false;
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (std::towlower(normalizedSeparator(left[index])) !=
            std::towlower(normalizedSeparator(right[index]))) {
            return false;
        }
    }
    return true;
}

inline bool pathInside(const std::wstring &path, const std::wstring &parent) {
    if (path.size() <= parent.size())
        return false;
    for (std::size_t index = 0; index < parent.size(); ++index) {
        if (std::towlower(normalizedSeparator(path[index])) !=
            std::towlower(normalizedSeparator(parent[index]))) {
            return false;
        }
    }
    return normalizedSeparator(path[parent.size()]) == L'\\';
}

inline std::wstring executableFromServiceCommand(const std::wstring &command) {
    if (command.empty())
        return {};
    if (command.front() == L'"') {
        const std::size_t end = command.find(L'"', 1);
        return end == std::wstring::npos ? std::wstring{} : command.substr(1, end - 1);
    }
    return command.substr(0, command.find_first_of(L" \t"));
}

inline RuntimeRootSelection chooseRuntimeRoot(const std::wstring &current, const bool currentReady,
                                              const std::wstring &service, const bool serviceReady,
                                              const std::wstring &fallback,
                                              const bool fallbackReady,
                                              const std::wstring &programFiles) {
    if (currentReady && pathInside(current, programFiles))
        return {current, RuntimeRootSource::CurrentProcess};
    if (serviceReady && pathInside(service, programFiles))
        return {service, RuntimeRootSource::HostService};
    if (fallbackReady && pathInside(fallback, programFiles))
        return {fallback, RuntimeRootSource::DefaultInstall};
    return {};
}

} // namespace remote::update::target
