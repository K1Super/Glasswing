#pragma once

// 本进程剪贴板写回标记：监听端据此跳过自身写回，避免“复制历史条目→又被记入历史”的回环。
namespace gw::clipboard {

bool HasOwnCopyMarker();
// 必须在剪贴板打开期间调用；标记写入失败不影响正文。
void MarkOwnCopy();

}  // namespace gw::clipboard
