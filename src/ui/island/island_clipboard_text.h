#pragma once

// 剪贴板列表主文本：与语言无关的部分在采集时保存（文本内容、文件名、图像尺寸），
// 类型前缀与数量后缀在绘制时按当前语言组合。旧索引中的图片预览可能带有采集时
// 语言的类型前缀，这里只提取其中的尺寸，不会重复前缀。
#include "base/i18n/strings.h"
#include "platform/clipboard/clipboard_history.h"
#include "ui/island/island_draw_util.h"

#include <cstddef>
#include <limits>
#include <string>
#include <string_view>

namespace gw::island_draw {

// 从「任意前缀 + W × H」中提取图像尺寸；纯函数，失败时返回 false。
inline bool ParseClipboardImageSize(const std::wstring& text, int* width, int* height) {
    if (width == nullptr || height == nullptr) {
        return false;
    }
    std::wstring trimmed = text;
    while (!trimmed.empty() && trimmed.back() == L' ') {
        trimmed.pop_back();
    }
    const std::wstring_view separator = L" × ";
    const size_t at = trimmed.find(separator);
    if (at == std::wstring::npos) {
        return false;
    }
    size_t left_end = at;
    while (left_end > 0 && trimmed[left_end - 1] == L' ') {
        --left_end;
    }
    size_t left_start = left_end;
    while (left_start > 0 && trimmed[left_start - 1] >= L'0' && trimmed[left_start - 1] <= L'9') {
        --left_start;
    }
    size_t right_start = at + separator.size();
    while (right_start < trimmed.size() && trimmed[right_start] == L' ') {
        ++right_start;
    }
    size_t right_end = right_start;
    while (right_end < trimmed.size() && trimmed[right_end] >= L'0' && trimmed[right_end] <= L'9') {
        ++right_end;
    }
    if (left_start == left_end || right_start == right_end || right_end != trimmed.size()) {
        return false;
    }
    const auto parse_number = [](const std::wstring& source, size_t begin, size_t end, int* out) {
        long long value = 0;
        for (size_t index = begin; index < end; ++index) {
            value = value * 10 + static_cast<long long>(source[index] - L'0');
            if (value > std::numeric_limits<int>::max()) {
                return false;
            }
        }
        if (value <= 0) {
            return false;
        }
        *out = static_cast<int>(value);
        return true;
    };
    return parse_number(trimmed, left_start, left_end, width) &&
           parse_number(trimmed, right_start, right_end, height);
}

// 列表与速览共用的主文本：文本条目使用内容预览；图片按当前语言组合类型与尺寸；
// 文件按当前语言组合名称与数量（文件列表是持久化的语言无关数据）。
inline std::wstring ClipboardRowPrimaryText(const ClipEntry& entry) {
    switch (entry.kind) {
        case ClipKind::Image: {
            int width = 0;
            int height = 0;
            if (ParseClipboardImageSize(entry.preview, &width, &height)) {
                return std::wstring(i18n::Text(i18n::StringId::ClipKindImage)) + L" " +
                       std::to_wstring(width) + L" × " + std::to_wstring(height);
            }
            return entry.preview.empty()
                       ? std::wstring(i18n::Text(i18n::StringId::ClipKindImage))
                       : entry.preview;
        }
        case ClipKind::Files: {
            if (entry.files.empty()) {
                return entry.preview.empty()
                           ? std::wstring(i18n::Text(i18n::StringId::ClipKindFiles))
                           : entry.preview;
            }
            const std::wstring name = FileDisplayName(entry.files.front());
            if (entry.files.size() > 1) {
                return i18n::FormatTextCount(i18n::StringId::ClipPreviewFilesFormat, name,
                                             entry.files.size());
            }
            return name;
        }
        case ClipKind::Text:
            break;
    }
    return entry.preview;
}

}  // namespace gw::island_draw
