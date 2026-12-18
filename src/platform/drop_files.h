#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gw {

// 构造 CF_HDROP 载荷：DROPFILES 头 + UTF-16 双 NUL 结尾路径区。
// 剪贴板复制与拖出共用同一实现，保证两条路径的字节布局完全一致。
// 目录路径的尾随分隔符会被部分目标误解析，除根与扩展前缀之外统一裁剪。
bool BuildDropFilesBuffer(const std::vector<std::wstring>& files,
                          std::vector<std::uint8_t>* out);

}  // namespace gw
