#include "platform/dragdrop/drop_paths.h"

#include <objidl.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>

namespace gw {

std::vector<std::wstring> PathsFromDataObject(IDataObject* data) {
    std::vector<std::wstring> paths;
    if (data == nullptr) {
        return paths;
    }
    FORMATETC format{};
    format.cfFormat = CF_HDROP;
    format.dwAspect = DVASPECT_CONTENT;
    format.lindex = -1;
    format.tymed = TYMED_HGLOBAL;
    STGMEDIUM medium{};
    if (FAILED(data->GetData(&format, &medium))) {
        return paths;
    }
    // 拖放源来自其它进程，必须校验实际返回的介质类型与大小后才能按 HDROP 解析
    if (medium.tymed != TYMED_HGLOBAL || medium.hGlobal == nullptr ||
        GlobalSize(medium.hGlobal) < sizeof(DROPFILES)) {
        ReleaseStgMedium(&medium);
        return paths;
    }
    HDROP drop = static_cast<HDROP>(medium.hGlobal);
    if (drop != nullptr) {
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        paths.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            const UINT length = DragQueryFileW(drop, i, nullptr, 0);
            if (length == 0) {
                continue;
            }
            std::wstring path(length + 1, L'\0');
            const UINT copied = DragQueryFileW(drop, i, path.data(), length + 1);
            path.resize(copied);
            if (!path.empty()) {
                paths.push_back(std::move(path));
            }
        }
    }
    ReleaseStgMedium(&medium);
    return paths;
}

}  // namespace gw
