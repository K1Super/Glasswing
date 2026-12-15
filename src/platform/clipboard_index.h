#pragma once

// 剪贴板索引职责：条目数据契约、行式索引编解码与类型标记。
// 纯数据层，不持有窗口、线程或磁盘句柄，便于单元测试与跨版本演进。
#include <cstdint>
#include <string>
#include <vector>

namespace gw {

enum class ClipKind { Text, Image, Files };

// 索引里的一行条目：只描述可持久化的元数据，运行期的缩略图等不作为契约。
struct ClipIndexEntry {
    std::uint64_t id{0};
    ClipKind kind{ClipKind::Text};
    std::uint64_t timestamp_ms{0};
    std::uint64_t content_hash{0};
    std::wstring payload_path;
    std::wstring preview;
    std::vector<std::wstring> files;
};

inline constexpr wchar_t kClipboardIndexHeader[] = L"glasswing.clipboard/1";

std::wstring ClipKindToText(ClipKind kind);
ClipKind ClipKindFromText(const std::wstring& value);
// 多文件路径以换行分隔后整体转义，单字段承载全部路径
std::wstring JoinClipboardFiles(const std::vector<std::wstring>& files);
std::vector<std::wstring> SplitClipboardFiles(const std::wstring& value);

std::vector<std::wstring> SerializeClipboardIndex(const std::vector<ClipIndexEntry>& entries);
// 单行解析：字段数、前缀、数值合法性与 id 非零任一不满足即拒绝。
bool ParseClipboardIndexLine(const std::wstring& line, ClipIndexEntry* out);

}  // namespace gw
