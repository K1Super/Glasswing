#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace gw::store {

// 轻量行式存储：字段以制表符分隔，特殊字符以 %XX 转义。
// 不依赖 Ini/Registry，便于单元测试与跨版本演进。
std::wstring EscapeField(const std::wstring& value);
std::wstring UnescapeField(const std::wstring& value);

// 读取结果六态：0 字节、超限、格式损坏、读取失败必须与首次运行区分。
// 只有 Corrupt 代表内容损坏、需要备份；Empty/Oversize 保留原文件副本后重建。
enum class ReadStatus { Missing, Empty, Oversize, Corrupt, Unreadable, Ok };

struct ReadResult {
    ReadStatus status{ReadStatus::Missing};
    std::vector<std::wstring> lines;
    bool ok() const { return status == ReadStatus::Ok; }
};

// 原子写入：同目录临时文件 + 落盘 + 替换，任何中途失败都不会破坏旧文件。
// 临时文件名包含进程与写入序号，多写者并发时也不会互相覆盖。
bool WriteLines(const std::wstring& path, const std::vector<std::wstring>& lines);
ReadResult ReadLines(const std::wstring& path);

// 库内相对文件名：非空、无路径分隔符、无 ".."、非盘符或绝对路径。
bool IsSafeFileName(std::wstring_view name);

}  // namespace gw::store
