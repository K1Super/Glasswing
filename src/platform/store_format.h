#pragma once

#include <string>
#include <vector>

namespace gw::store {

// 轻量行式存储：字段以制表符分隔，特殊字符以 %XX 转义。
// 不依赖 Ini/Registry，便于单元测试与跨版本演进。
std::wstring EscapeField(const std::wstring& value);
std::wstring UnescapeField(const std::wstring& value);

// 原子写入：同目录临时文件 + 落盘 + 替换，任何中途失败都不会破坏旧文件。
bool WriteLines(const std::wstring& path, const std::vector<std::wstring>& lines);
std::vector<std::wstring> ReadLines(const std::wstring& path);

}  // namespace gw::store
