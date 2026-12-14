#pragma once

#include <propsys.h>

#include <string>

namespace gw {

// PKEY_AppUserModel_ID 的进程内常量，避免依赖 propkey.h 的 GUID 声明宏。
const PROPERTYKEY& AppUserModelIdPropertyKey();

// 应用身份：AUMID 优先，其次规范化后的可执行文件路径。
// 键用于运行目录内分组；固定项与运行项配对还必须辅以 SameAppIdentity，
// 因为同一应用一侧可能只有路径、另一侧带 AUMID。
std::wstring NormalizeAppKey(const std::wstring& aumid, const std::wstring& exe_path);
// 身份证据比较：同一应用可能一侧以 AUMID 表示、另一侧只有可执行文件路径，
// 因此无法仅凭键配对。两侧都有 AUMID 时以 AUMID 为准（同一宿主进程可承载
// 多个打包应用，不能按宿主 exe 合并）；否则回落到可执行文件路径。
// 调用方传入的路径必须已规范化，避免每次比对都做文件系统查询。
bool SameAppIdentity(const std::wstring& left_aumid,
                     const std::wstring& left_exe,
                     const std::wstring& right_aumid,
                     const std::wstring& right_exe);
std::wstring CanonicalPath(const std::wstring& path);
std::wstring LowerInvariant(std::wstring value);
std::wstring FileStem(const std::wstring& path);
std::wstring FileDescription(const std::wstring& path);

}  // namespace gw
