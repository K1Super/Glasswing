#pragma once

#include <string>
#include <vector>

namespace gw::store {

// 轻量行式存储：字段以制表符分隔，特殊字符以 %XX 转义。
// 不依赖 Ini/Registry，便于单元测试与跨版本演进。
std::wstring EscapeField(const std::wstring& value);
std::wstring UnescapeField(const std::wstring& value);

// 读取结果必须区分三种失败：文件不存在是首次运行，读取失败是环境问题，
// 只有格式错误才代表内容损坏、需要备份并重建。
enum class ReadStatus { Ok, Missing, Unreadable, Malformed };

struct ReadResult {
    ReadStatus status{ReadStatus::Missing};
    std::vector<std::wstring> lines;
    bool ok() const { return status == ReadStatus::Ok; }
};

// 原子写入：同目录临时文件 + 落盘 + 替换，任何中途失败都不会破坏旧文件。
// 临时文件名包含进程与写入序号，多写者并发时也不会互相覆盖。
bool WriteLines(const std::wstring& path, const std::vector<std::wstring>& lines);
ReadResult ReadLines(const std::wstring& path);

}  // namespace gw::store
