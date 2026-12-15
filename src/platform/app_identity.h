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
// 多应用宿主进程：同一可执行文件承载多个彼此独立的应用，
// 这类进程不能按路径合并，只能用 AUMID 区分。
bool IsSharedHostExecutable(const std::wstring& exe_path);
// 身份证据比较：同一应用可能一侧以 AUMID 表示、另一侧只有可执行文件路径。
// 判定顺序：
// 1. 两侧可执行文件一致且不是多应用宿主 —— 桌面应用同一份程序即同一应用，
//    快捷方式携带的 AUMID 与进程自设 AUMID 经常不一致，不能因此拆成两条；
// 2. 两侧都有 AUMID —— 以 AUMID 为准（宿主进程内的应用只能这样区分）；
// 3. 其余证据不完整的情况一律不合并，宁可多一条也不把两个应用并成一个。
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
