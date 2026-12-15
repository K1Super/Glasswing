#include "platform/screenshot_index.h"

#include "platform/store_format.h"

#include <windows.h>

#include <vector>

namespace gw {
namespace {

std::wstring Lower(std::wstring_view value) {
    std::wstring result(value);
    if (!result.empty()) {
        CharLowerBuffW(result.data(), static_cast<DWORD>(result.size()));
    }
    return result;
}

std::vector<std::wstring> SplitFields(const std::wstring& line) {
    std::vector<std::wstring> fields;
    size_t start = 0;
    for (;;) {
        const size_t tab = line.find(L'\t', start);
        if (tab == std::wstring::npos) {
            fields.push_back(line.substr(start));
            break;
        }
        fields.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
    return fields;
}

bool ParseUnsigned(const std::wstring& text, std::uint64_t* value) {
    if (text.empty() || value == nullptr) {
        return false;
    }
    try {
        size_t consumed = 0;
        const std::uint64_t parsed = std::stoull(text, &consumed);
        if (consumed != text.size()) {
            return false;
        }
        *value = parsed;
        return true;
    } catch (...) {
        return false;
    }
}

// 索引文件名只允许库内相对名称：拒绝任何目录成分，杜绝越界引用。
bool IsSafeFileName(const std::wstring& name) {
    if (name.empty() || name.size() > 128) {
        return false;
    }
    if (name.find(L'\\') != std::wstring::npos || name.find(L'/') != std::wstring::npos) {
        return false;
    }
    return name != L"." && name != L"..";
}

}  // namespace

std::wstring ScreenshotSourceToText(ScreenshotSource source) {
    return source == ScreenshotSource::Folder ? L"folder" : L"clipboard";
}

ScreenshotSource ScreenshotTextToSource(const std::wstring& value) {
    return value == L"folder" ? ScreenshotSource::Folder : ScreenshotSource::Clipboard;
}

std::vector<std::wstring> SerializeScreenshotIndex(
    const std::vector<ScreenshotMeta>& entries) {
    std::vector<std::wstring> lines;
    lines.reserve(entries.size() + 1);
    lines.emplace_back(kScreenshotIndexHeader);
    for (const auto& entry : entries) {
        std::wstring line = L"shot\t";
        line += std::to_wstring(entry.id);
        line += L'\t';
        line += std::to_wstring(entry.captured_ms);
        line += L'\t';
        line += std::to_wstring(entry.pixel_hash);
        line += L'\t';
        line += std::to_wstring(entry.width);
        line += L'\t';
        line += std::to_wstring(entry.height);
        line += L'\t';
        line += ScreenshotSourceToText(entry.source);
        line += L'\t';
        line += store::EscapeField(entry.file_name);
        lines.push_back(std::move(line));
    }
    return lines;
}

bool ParseScreenshotIndexLine(const std::wstring& line, ScreenshotMeta* out) {
    if (out == nullptr) {
        return false;
    }
    const std::vector<std::wstring> fields = SplitFields(line);
    if (fields.size() != 8 || fields[0] != L"shot") {
        return false;
    }
    ScreenshotMeta entry;
    std::uint64_t width = 0;
    std::uint64_t height = 0;
    if (!ParseUnsigned(fields[1], &entry.id) || entry.id == 0 ||
        !ParseUnsigned(fields[2], &entry.captured_ms) ||
        !ParseUnsigned(fields[3], &entry.pixel_hash) || entry.pixel_hash == 0 ||
        !ParseUnsigned(fields[4], &width) || !ParseUnsigned(fields[5], &height) ||
        width == 0 || height == 0 || width > 32768 || height > 32768) {
        return false;
    }
    entry.width = static_cast<int>(width);
    entry.height = static_cast<int>(height);
    entry.source = ScreenshotTextToSource(fields[6]);
    entry.file_name = store::UnescapeField(fields[7]);
    if (!IsSafeFileName(entry.file_name)) {
        return false;
    }
    *out = std::move(entry);
    return true;
}

bool ParseHashFromFileName(std::wstring_view file_name, std::uint64_t* hash) {
    if (hash == nullptr) {
        return false;
    }
    constexpr std::size_t kPrefix = 5;  // shot_
    constexpr std::size_t kHex = 16;
    constexpr std::size_t kSuffix = 4;  // .png
    if (file_name.size() != kPrefix + kHex + kSuffix) {
        return false;
    }
    if (file_name.substr(0, kPrefix) != L"shot_" ||
        file_name.substr(kPrefix + kHex) != L".png") {
        return false;
    }
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < kHex; ++i) {
        const wchar_t ch = file_name[kPrefix + i];
        int digit = 0;
        if (ch >= L'0' && ch <= L'9') {
            digit = ch - L'0';
        } else if (ch >= L'a' && ch <= L'f') {
            digit = ch - L'a' + 10;
        } else {
            return false;
        }
        value = (value << 4) | static_cast<std::uint64_t>(digit);
    }
    if (value == 0) {
        return false;
    }
    *hash = value;
    return true;
}

bool IsScreenshotProducerName(std::wstring_view exe_name) {
    const std::wstring name = Lower(exe_name);
    return name == L"snippingtool.exe" || name == L"screensketch.exe" ||
           name == L"snipandsketch.exe" || name == L"ms-screenclip.exe" ||
           name == L"screenclippinghost.exe";
}

bool IsScreenshotClipboardSource(std::wstring_view exe_name,
                                 std::wstring_view owner_class,
                                 bool monitor_size_match) {
    if (IsScreenshotProducerName(exe_name)) {
        return true;
    }
    const std::wstring name = Lower(exe_name);
    if (Lower(owner_class) == L"clipbrdwndclass" &&
        (name.empty() || name == L"svchost.exe" || name == L"explorer.exe")) {
        // 系统截屏由剪贴板服务窗口写入：进程名是 svchost/explorer，
        // 只有窗口类能把它与普通应用复制图片区分开
        return true;
    }
    // explorer 只有在整屏尺寸时才视为系统截图，避免把资源管理器里的图片复制误收
    return name == L"explorer.exe" && monitor_size_match;
}

bool IsScreenshotImageFile(std::wstring_view file_name) {
    const size_t dot = file_name.find_last_of(L'.');
    if (dot == std::wstring_view::npos || dot + 1 >= file_name.size()) {
        return false;
    }
    const std::wstring extension = Lower(file_name.substr(dot + 1));
    return extension == L"png" || extension == L"jpg" || extension == L"jpeg" ||
           extension == L"bmp";
}

}  // namespace gw
