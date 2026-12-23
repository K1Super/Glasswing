#include "platform/clipboard/clipboard_index.h"

#include "platform/storage/store_format.h"

#include <string>

namespace gw {
namespace {

constexpr size_t kFieldCount = 8;

std::vector<std::wstring> SplitFields(const std::wstring& line) {
    std::vector<std::wstring> parts;
    size_t start = 0;
    for (;;) {
        const size_t tab = line.find(L'\t', start);
        if (tab == std::wstring::npos) {
            parts.push_back(line.substr(start));
            break;
        }
        parts.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
    return parts;
}

}  // namespace

std::wstring ClipKindToText(ClipKind kind) {
    switch (kind) {
        case ClipKind::Text:
            return L"text";
        case ClipKind::Image:
            return L"image";
        case ClipKind::Files:
            return L"files";
    }
    return L"text";
}

ClipKind ClipKindFromText(const std::wstring& value) {
    if (value == L"image") {
        return ClipKind::Image;
    }
    if (value == L"files") {
        return ClipKind::Files;
    }
    return ClipKind::Text;
}

std::wstring JoinClipboardFiles(const std::vector<std::wstring>& files) {
    std::wstring joined;
    for (size_t i = 0; i < files.size(); ++i) {
        if (i > 0) {
            joined.push_back(L'\n');
        }
        joined += files[i];
    }
    return joined;
}

std::vector<std::wstring> SplitClipboardFiles(const std::wstring& value) {
    std::vector<std::wstring> files;
    size_t start = 0;
    for (;;) {
        const size_t newline = value.find(L'\n', start);
        if (newline == std::wstring::npos) {
            if (start < value.size()) {
                files.push_back(value.substr(start));
            }
            break;
        }
        files.push_back(value.substr(start, newline - start));
        start = newline + 1;
    }
    return files;
}

std::vector<std::wstring> SerializeClipboardIndex(const std::vector<ClipIndexEntry>& entries) {
    std::vector<std::wstring> lines;
    lines.reserve(entries.size() + 1);
    lines.emplace_back(kClipboardIndexHeader);
    for (const auto& entry : entries) {
        std::wstring line = L"entry\t";
        line += std::to_wstring(entry.id);
        line += L'\t';
        line += ClipKindToText(entry.kind);
        line += L'\t';
        line += std::to_wstring(entry.timestamp_ms);
        line += L'\t';
        line += std::to_wstring(entry.content_hash);
        line += L'\t';
        line += store::EscapeField(entry.payload_path);
        line += L'\t';
        line += store::EscapeField(entry.preview);
        line += L'\t';
        line += store::EscapeField(JoinClipboardFiles(entry.files));
        lines.push_back(std::move(line));
    }
    return lines;
}

bool ParseClipboardIndexLine(const std::wstring& line, ClipIndexEntry* out) {
    if (out == nullptr) {
        return false;
    }
    const std::vector<std::wstring> fields = SplitFields(line);
    if (fields.size() != kFieldCount || fields[0] != L"entry") {
        return false;
    }
    ClipIndexEntry parsed;
    try {
        parsed.id = std::stoull(fields[1]);
        parsed.kind = ClipKindFromText(store::UnescapeField(fields[2]));
        parsed.timestamp_ms = std::stoull(fields[3]);
        parsed.content_hash = std::stoull(fields[4]);
    } catch (...) {
        return false;
    }
    if (parsed.id == 0) {
        return false;
    }
    parsed.payload_path = store::UnescapeField(fields[5]);
    parsed.preview = store::UnescapeField(fields[6]);
    parsed.files = SplitClipboardFiles(store::UnescapeField(fields[7]));
    *out = std::move(parsed);
    return true;
}

}  // namespace gw
