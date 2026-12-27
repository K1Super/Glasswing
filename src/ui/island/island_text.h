#pragma once

// 灵动岛文本治理：媒体标题清洗是纯函数，绘制与测量共用同一结果。
// 空标题、纯空白、控制字符与零宽占位不得进入轮播或标题带，
// 统一回退到词条表提供的回退文案；CJK、拉丁与 emoji 原样保留。
#include <cwctype>
#include <string>
#include <string_view>

namespace gw::island_text {

// Unicode 空白：C locale 的 iswspace 只覆盖 ASCII，必须显式补齐，
// 否则纯 Em Space 等标题会被当成有效内容送入标题带。
inline bool UnicodeSpace(wchar_t ch) {
    return ch == L'\u00A0' || ch == L'\u1680' ||
           (ch >= L'\u2000' && ch <= L'\u200A') || ch == L'\u2028' || ch == L'\u2029' ||
           ch == L'\u202F' || ch == L'\u205F' || ch == L'\u3000';
}

// 零宽与双向格式字符：属于不可见格式控制，直接剔除。
// U+200C/U+200D 是 ZWNJ/ZWJ，参与 emoji 与文字连写，不得剔除。
inline bool StripFormat(wchar_t ch) {
    return ch == L'\u00AD' || ch == L'\u200B' || ch == L'\u200E' || ch == L'\u200F' ||
           (ch >= L'\u202A' && ch <= L'\u202E') || (ch >= L'\u2060' && ch <= L'\u2064') ||
           (ch >= L'\u2066' && ch <= L'\u2069') || ch == L'\uFEFF';
}

// emoji 连写与变体选择符：视觉上不可见但承载语义，必须保留
inline bool PreservedFormat(wchar_t ch) {
    return ch == L'\u200C' || ch == L'\u200D' || ch == L'\uFE0E' || ch == L'\uFE0F';
}

inline bool TitleIgnorable(wchar_t ch) {
    if (std::iswcntrl(static_cast<wint_t>(ch)) != 0 && !PreservedFormat(ch)) {
        return true;
    }
    if (std::iswspace(static_cast<wint_t>(ch)) != 0) {
        return true;
    }
    return UnicodeSpace(ch) || StripFormat(ch);
}

// 去除首尾空白与控制字符，并剔除中间控制/零宽/双向格式字符；结果为空时返回 fallback。
// 不做字形替换、不裁剪 emoji，混排文本按原样交给排版层。
inline std::wstring ResolveMediaTitle(std::wstring_view title, const wchar_t* fallback) {
    std::wstring cleaned;
    cleaned.reserve(title.size());
    for (const wchar_t ch : title) {
        const bool control =
            std::iswcntrl(static_cast<wint_t>(ch)) != 0 && !PreservedFormat(ch);
        if (control || StripFormat(ch)) {
            continue;
        }
        cleaned.push_back(ch);
    }
    std::size_t begin = 0;
    std::size_t end = cleaned.size();
    while (begin < end && TitleIgnorable(cleaned[begin])) {
        ++begin;
    }
    while (end > begin && TitleIgnorable(cleaned[end - 1])) {
        --end;
    }
    if (begin == end) {
        return fallback != nullptr ? std::wstring(fallback) : std::wstring();
    }
    return cleaned.substr(begin, end - begin);
}

}  // namespace gw::island_text
