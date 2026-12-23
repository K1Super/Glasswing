#pragma once

#include <string>
#include <vector>

struct IDataObject;

namespace gw {

// 从 OLE 数据对象读取 CF_HDROP 文件列表；失败返回空。
std::vector<std::wstring> PathsFromDataObject(IDataObject* data);

}  // namespace gw
