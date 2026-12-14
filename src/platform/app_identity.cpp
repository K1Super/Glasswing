#include "platform/app_identity.h"

#include "platform/win_util.h"

#include <windows.h>

#include <vector>

namespace gw {

const PROPERTYKEY& AppUserModelIdPropertyKey() {
    static const PROPERTYKEY key = {
        {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
    return key;
}

std::wstring LowerInvariant(std::wstring value) {
    if (!value.empty()) {
        CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
    }
    return value;
}

std::wstring CanonicalPath(const std::wstring& path) {
    if (path.empty()) {
        return {};
    }
    wchar_t buffer[MAX_PATH * 4]{};
    DWORD length = GetFullPathNameW(path.c_str(), static_cast<DWORD>(std::size(buffer)),
                                    buffer, nullptr);
    std::wstring full = (length > 0 && length < std::size(buffer)) ? std::wstring(buffer, length)
                                                                   : path;
    wchar_t long_path[MAX_PATH * 4]{};
    length = GetLongPathNameW(full.c_str(), long_path, static_cast<DWORD>(std::size(long_path)));
    if (length > 0 && length < std::size(long_path)) {
        full.assign(long_path, length);
    }
    return full;
}

std::wstring NormalizeAppKey(const std::wstring& aumid, const std::wstring& exe_path) {
    if (!aumid.empty()) {
        return L"aumid:" + LowerInvariant(aumid);
    }
    const std::wstring canonical = CanonicalPath(exe_path);
    if (canonical.empty()) {
        return {};
    }
    return L"path:" + LowerInvariant(canonical);
}

bool SameAppIdentity(const std::wstring& left_aumid,
                     const std::wstring& left_exe,
                     const std::wstring& right_aumid,
                     const std::wstring& right_exe) {
    if (!left_aumid.empty() && !right_aumid.empty()) {
        return _wcsicmp(left_aumid.c_str(), right_aumid.c_str()) == 0;
    }
    if (!left_exe.empty() && !right_exe.empty()) {
        return _wcsicmp(left_exe.c_str(), right_exe.c_str()) == 0;
    }
    return false;
}

std::wstring FileStem(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) {
        name.erase(dot);
    }
    return name;
}

std::wstring FileDescription(const std::wstring& path) {
    if (path.empty()) {
        return {};
    }
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (size == 0) {
        return {};
    }
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) {
        return {};
    }
    struct Translation {
        WORD language;
        WORD code_page;
    };
    Translation* translations = nullptr;
    UINT translation_size = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation",
                        reinterpret_cast<void**>(&translations), &translation_size) ||
        translations == nullptr || translation_size < sizeof(Translation)) {
        return {};
    }
    for (UINT offset = 0; offset + sizeof(Translation) <= translation_size;
         offset += sizeof(Translation)) {
        wchar_t query[128]{};
        swprintf_s(query,
                   L"\\StringFileInfo\\%04x%04x\\FileDescription",
                   translations[offset / sizeof(Translation)].language,
                   translations[offset / sizeof(Translation)].code_page);
        wchar_t* description = nullptr;
        UINT length = 0;
        if (VerQueryValueW(data.data(), query, reinterpret_cast<void**>(&description), &length) &&
            description != nullptr && length > 1) {
            return std::wstring(description, length - 1);
        }
    }
    return {};
}

}  // namespace gw
