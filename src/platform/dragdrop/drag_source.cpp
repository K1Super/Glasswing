// OLE 拖放源：把暂存路径包装成系统拖拽会话。
// DoDragDrop 在 STA 的界面线程同步执行并自带消息泵，期间会重入分发本线程消息；
// 因此数据对象只持有路径副本，GetData 绝不触碰窗口、绘制或缓存状态。
#include "platform/dragdrop/drag_source.h"

#include "platform/dragdrop/drop_files.h"
#include "base/log.h"

#include <objbase.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <atomic>
#include <algorithm>
#include <cstring>

namespace gw {
namespace {

using Microsoft::WRL::ComPtr;

HGLOBAL CopyToHGlobal(const void* data, size_t size) {
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size == 0 ? 1 : size);
    if (memory == nullptr) {
        return nullptr;
    }
    void* target = GlobalLock(memory);
    if (target == nullptr) {
        GlobalFree(memory);
        return nullptr;
    }
    if (size != 0) {
        std::memcpy(target, data, size);
    }
    GlobalUnlock(memory);
    return memory;
}

// 为调用方构造一份可独立释放的存储介质副本：
// 引用计数介质（IStream/IStorage）必须对接口本身 AddRef 后再交付——调用方
// ReleaseStgMedium 会直接 Release 该接口，浅拷贝会让 stored_ 持有的原始接口
// 被消费者提前释放，数据对象析构或替换格式时再次释放即访问悬空接口。
// 其余非引用计数介质（HGLOBAL/GDI 等）仍共享同一份底层资源，
// 由数据对象作为 pUnkForRelease 代理，消费方释放时只归还这份代理引用。
HRESULT AddRefStgMedium(const STGMEDIUM& source, STGMEDIUM* target, IDataObject* owner) {
    *target = source;
    if (source.tymed == TYMED_ISTREAM) {
        if (target->pstm != nullptr) {
            target->pstm->AddRef();
        }
        // 副本持有独立的流引用，不再借用数据对象的释放代理
        target->pUnkForRelease = nullptr;
        return S_OK;
    }
    if (source.tymed == TYMED_ISTORAGE) {
        if (target->pstg != nullptr) {
            target->pstg->AddRef();
        }
        target->pUnkForRelease = nullptr;
        return S_OK;
    }
    if (target->pUnkForRelease == nullptr) {
        // 无外部所有者：以数据对象自身作为释放代理
        static_cast<IUnknown*>(owner)->AddRef();
        target->pUnkForRelease = static_cast<IUnknown*>(owner);
    } else {
        target->pUnkForRelease->AddRef();
    }
    return S_OK;
}

DWORD ReadDwordMedium(STGMEDIUM* medium) {
    if (medium->hGlobal == nullptr || GlobalSize(medium->hGlobal) < sizeof(DWORD)) {
        return DROPEFFECT_NONE;
    }
    DWORD value = DROPEFFECT_NONE;
    const void* data = GlobalLock(medium->hGlobal);
    if (data != nullptr) {
        value = *static_cast<const DWORD*>(data);
        GlobalUnlock(medium->hGlobal);
    }
    return value;
}

// 目标可能以 -1 或 0 请求索引：CF_HDROP 只有一份数据，二者等价。
// tymed 必须按位判断：部分目标会同时宣告多个介质类型。
HRESULT ValidateFormat(const FORMATETC* format) {
    if (format->lindex != -1 && format->lindex != 0) {
        return DV_E_LINDEX;
    }
    if (format->dwAspect != DVASPECT_CONTENT) {
        return DV_E_DVASPECT;
    }
    if (format->ptd != nullptr) {
        return DV_E_DVTARGETDEVICE;
    }
    if ((format->tymed & TYMED_HGLOBAL) == 0) {
        return DV_E_TYMED;
    }
    return S_OK;
}

// 最小可存储数据对象：在 CF_HDROP 之外接受壳注入的拖拽图像，
// 并接收移动回执（PerformedDropEffect / PasteSucceeded）用于判定
// 目标是否声明了"未优化移动已完成"。其余格式一律拒绝。
class FileDropDataObject final : public IDataObject {
public:
    explicit FileDropDataObject(std::vector<std::wstring> paths) : paths_(std::move(paths)) {}

    // 官方未优化移动判据：移动回执与粘贴回执必须同时为 MOVE，
    // 此时目标只复制了数据，删除原数据的义务在源端。
    bool MoveAcknowledged() const {
        return performed_seen_ && performed_ == DROPEFFECT_MOVE && paste_seen_ &&
               paste_ == DROPEFFECT_MOVE;
    }

    // 助手释放位图前调用：存储表里的 HBITMAP 引用随之失效，不能留到会话结束之后
    void ClearStoredFormats() {
        for (auto& item : stored_) {
            ReleaseStgMedium(&item.medium);
        }
        stored_.clear();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (object == nullptr) {
            return E_INVALIDARG;
        }
        if (riid == IID_IUnknown || riid == IID_IDataObject) {
            *object = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = --references_;
        if (count == 0) {
            delete this;
        }
        return count;
    }

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* format, STGMEDIUM* medium) override {
        if (format == nullptr || medium == nullptr) {
            return E_INVALIDARG;
        }
        ZeroMemory(medium, sizeof(STGMEDIUM));
        if (format->cfFormat == CF_HDROP) {
            const HRESULT valid = ValidateFormat(format);
            if (valid != S_OK) {
                return valid;
            }
            std::vector<std::uint8_t> bytes;
            if (!BuildDropFilesBuffer(paths_, &bytes)) {
                return DV_E_FORMATETC;
            }
            HGLOBAL memory = CopyToHGlobal(bytes.data(), bytes.size());
            if (memory == nullptr) {
                return E_OUTOFMEMORY;
            }
            medium->tymed = TYMED_HGLOBAL;
            medium->hGlobal = memory;
            medium->pUnkForRelease = nullptr;
            return S_OK;
        }
        // 私有格式（壳拖拽助手的传输数据等）按记录原样回取：
        // 助手依赖 SetData 存入、GetData 取回、EnumFormatEtc 宣告的完整契约
        for (const auto& item : stored_) {
            if (item.format.cfFormat == format->cfFormat) {
                return AddRefStgMedium(item.medium, medium, this);
            }
        }
        return DV_E_FORMATETC;
    }

    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* format) override {
        if (format == nullptr) {
            return E_INVALIDARG;
        }
        if (format->cfFormat == CF_HDROP) {
            return ValidateFormat(format);
        }
        for (const auto& item : stored_) {
            if (item.format.cfFormat == format->cfFormat) {
                return S_OK;
            }
        }
        return DV_E_FORMATETC;
    }

    HRESULT STDMETHODCALLTYPE SetData(FORMATETC* format, STGMEDIUM* medium, BOOL release) override {
        if (format == nullptr || medium == nullptr) {
            return E_INVALIDARG;
        }
        // 剪贴板格式注册是进程级幂等操作：只注册一次，避免每次 SetData 重复查询
        static const CLIPFORMAT performed =
            static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PERFORMEDDROPEFFECT));
        static const CLIPFORMAT pastes =
            static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PASTESUCCEEDED));
        if (format->cfFormat == performed || format->cfFormat == pastes) {
            // 回执只记录取值，介质立即归还；是否代为删除由 Run 统一裁决
            const DWORD value = ReadDwordMedium(medium);
            if (format->cfFormat == performed) {
                performed_ = value;
                performed_seen_ = true;
            } else {
                paste_ = value;
                paste_seen_ = true;
            }
            if (release != FALSE) {
                ReleaseStgMedium(medium);
            }
            return S_OK;
        }
        // 其余格式一律原样接收：壳拖拽助手会把跨进程传输数据（含流式介质）
        // 通过 SetData 存进来，拒绝任何一个都会让拖拽图像无法传递
        STGMEDIUM incoming{};
        if (release != FALSE) {
            incoming = *medium;
            ZeroMemory(medium, sizeof(STGMEDIUM));
        } else {
            // 调用方保留所有权：官方示例同样不支持该分支，按契约拒绝
            return E_NOTIMPL;
        }
        for (auto& item : stored_) {
            if (item.format.cfFormat == format->cfFormat) {
                ReleaseStgMedium(&item.medium);
                item.medium = incoming;
                item.format = *format;
                item.format.ptd = nullptr;
                return S_OK;
            }
        }
        StoredFormat entry{};
        entry.format = *format;
        entry.format.ptd = nullptr;
        entry.medium = incoming;
        stored_.push_back(entry);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC* format, FORMATETC* result) override {
        if (format == nullptr || result == nullptr) {
            return E_INVALIDARG;
        }
        *result = *format;
        result->ptd = nullptr;
        return DATA_S_SAMEFORMATETC;
    }

    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC** result) override {
        if (result == nullptr) {
            return E_INVALIDARG;
        }
        *result = nullptr;
        if (direction != DATADIR_GET) {
            return E_NOTIMPL;
        }
        // 必须把已存储的全部私有格式一并宣告：助手与目标都据此发现拖拽图像
        std::vector<FORMATETC> formats;
        FORMATETC drop{};
        drop.cfFormat = CF_HDROP;
        drop.dwAspect = DVASPECT_CONTENT;
        drop.lindex = -1;
        drop.tymed = TYMED_HGLOBAL;
        formats.push_back(drop);
        for (const auto& item : stored_) {
            formats.push_back(item.format);
        }
        return SHCreateStdEnumFmtEtc(static_cast<UINT>(formats.size()), formats.data(), result);
    }

    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }

    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }

    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override {
        return OLE_E_ADVISENOTSUPPORTED;
    }

private:
    struct StoredFormat {
        FORMATETC format{};
        STGMEDIUM medium{};
    };

    ~FileDropDataObject() { ClearStoredFormats(); }

    std::vector<std::wstring> paths_;
    std::vector<StoredFormat> stored_;
    DWORD performed_{DROPEFFECT_NONE};
    DWORD paste_{DROPEFFECT_NONE};
    bool performed_seen_{false};
    bool paste_seen_{false};
    std::atomic<ULONG> references_{1};
};

class FileDropSource final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (object == nullptr) {
            return E_INVALIDARG;
        }
        if (riid == IID_IUnknown || riid == IID_IDropSource) {
            *object = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = --references_;
        if (count == 0) {
            delete this;
        }
        return count;
    }

    // 取消与落下只认 OLE 传入的键状态：自行采样会与拖拽循环跟踪的状态脱节
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape_pressed, DWORD key_state) override {
        // 外部中断优先于键状态：锁屏或安全桌面出现后键状态不再可靠
        if (cancelled_.load(std::memory_order_relaxed)) {
            return DRAGDROP_S_CANCEL;
        }
        if (escape_pressed != FALSE) {
            return DRAGDROP_S_CANCEL;
        }
        if ((key_state & MK_LBUTTON) == 0) {
            return DRAGDROP_S_DROP;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override {
        // 拖拽全程保持普通箭头光标：不切换复制/移动/禁止等系统拖拽光标
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return S_OK;
    }

    // 只置位取消标记并保留引用计数语义：不在这里触碰 OLE 对象
    void RequestCancel() { cancelled_.store(true, std::memory_order_relaxed); }

private:
    ~FileDropSource() = default;

    std::atomic<bool> cancelled_{false};
    std::atomic<ULONG> references_{1};
};

// 拖拽预览：图标像素是预乘 BGRA，而壳的 InitializeFromBitmap 会再做一次
// RGB 乘法，必须先在绘制前恢复直通 alpha，否则半透明边缘会被二次乘暗。
// DIB 使用正高度（bottom-up），逐行倒序写入；同时按官方要求保留颜色键占位。
// offset 为光标在影像内的锚点：合成影像（含文件名文字）锚定图标中心而非整幅中心。
void InjectDragImage(IDataObject* data, const ImageData& image, POINT offset) {
    ComPtr<IDragSourceHelper> helper;
    if (FAILED(CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&helper)))) {
        Log::Warn("拖拽助手创建失败");
        return;
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = image.width;
    info.bmiHeader.biHeight = image.height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    info.bmiHeader.biSizeImage =
        static_cast<DWORD>(static_cast<size_t>(image.width) * image.height * 4);
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (bitmap == nullptr || pixels == nullptr) {
        if (bitmap != nullptr) {
            DeleteObject(bitmap);
        }
        return;
    }
    const size_t stride = static_cast<size_t>(image.width) * 4;
    for (int row = 0; row < image.height; ++row) {
        const std::uint8_t* source = image.pixels.data() + static_cast<size_t>(row) * stride;
        std::uint8_t* target = static_cast<std::uint8_t*>(pixels) +
                               static_cast<size_t>(image.height - 1 - row) * stride;
        // 预乘 -> 直通：通道值按 alpha 反除，alpha 为 0 时保持全零
        for (int x = 0; x < image.width; ++x) {
            const std::uint8_t* pixel = source + static_cast<size_t>(x) * 4;
            std::uint8_t* out = target + static_cast<size_t>(x) * 4;
            const int alpha = pixel[3];
            if (alpha == 0) {
                out[0] = 0;
                out[1] = 0;
                out[2] = 0;
                out[3] = 0;
                continue;
            }
            out[0] = static_cast<std::uint8_t>(std::min(255, (pixel[0] * 255 + alpha / 2) / alpha));
            out[1] = static_cast<std::uint8_t>(std::min(255, (pixel[1] * 255 + alpha / 2) / alpha));
            out[2] = static_cast<std::uint8_t>(std::min(255, (pixel[2] * 255 + alpha / 2) / alpha));
            out[3] = static_cast<std::uint8_t>(alpha);
        }
    }
    SHDRAGIMAGE drag{};
    drag.sizeDragImage.cx = image.width;
    drag.sizeDragImage.cy = image.height;
    drag.ptOffset.x = offset.x;
    drag.ptOffset.y = offset.y;
    drag.hbmpDragImage = bitmap;
    drag.crColorKey = CLR_NONE;
    if (FAILED(helper->InitializeFromBitmap(&drag, data))) {
        // 失败时位图仍归调用方所有；成功后助手接管所有权，不能再释放
        DeleteObject(bitmap);
        Log::Warn("拖拽图像注入失败");
    }
}

}  // namespace

// 移动收尾的平台操作在匿名命名空间之外导出：工作线程经这两个入口执行
// 存在性查询与外壳删除，界面线程绝不直接调用
PathPresence QueryPathPresence(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return PathPresence::Present;
    }
    switch (GetLastError()) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_INVALID_NAME:
            return PathPresence::Absent;
        default:
            return PathPresence::Unknown;
    }
}

bool RemovePathViaShell(const std::wstring& path) {
    std::vector<wchar_t> from(path.begin(), path.end());
    from.push_back(L'\0');
    from.push_back(L'\0');
    SHFILEOPSTRUCTW operation{};
    operation.wFunc = FO_DELETE;
    operation.pFrom = from.data();
    // FOF_NO_UI 关闭全部交互提示。这是移动收尾而不是用户删除操作，
    // 因此不进回收站，避免移动在回收站留下源文件副本。
    operation.fFlags = FOF_NO_UI;
    operation.fAnyOperationsAborted = FALSE;
    if (SHFileOperationW(&operation) != 0) {
        return false;
    }
    return operation.fAnyOperationsAborted == FALSE;
}

DragOutResult ClassifyDropResult(HRESULT hr, DWORD effect) {
    if (FAILED(hr)) {
        return DragOutResult::Failed;
    }
    if (hr != DRAGDROP_S_DROP && hr != S_OK) {
        // DRAGDROP_S_CANCEL 与其它成功码都在这里收敛为取消
        return DragOutResult::Cancelled;
    }
    // 复制优先：MOVE 与 COPY 同时置位时保守处理，不触碰源数据
    if ((effect & DROPEFFECT_COPY) != 0) {
        return DragOutResult::Copy;
    }
    if ((effect & DROPEFFECT_MOVE) != 0) {
        return DragOutResult::Move;
    }
    return DragOutResult::Cancelled;
}

bool ConfirmSourceMoved(const std::vector<std::wstring>& paths,
                        bool source_delete_required,
                        const SourceMoveOps& ops) {
    for (const auto& path : paths) {
        const PathPresence presence = ops.presence(path);
        if (presence == PathPresence::Unknown) {
            return false;
        }
        if (presence == PathPresence::Absent) {
            continue;
        }
        // 原数据仍在：只有目标明确声明未优化移动完成时才由源代为删除
        if (!source_delete_required) {
            return false;
        }
        if (!ops.remove(path)) {
            return false;
        }
        if (ops.presence(path) != PathPresence::Absent) {
            return false;
        }
    }
    return true;
}

struct DragOutSession::Impl {
    // 原始路径：文件系统操作与暂存条目移除都只用它，
    // 规范化副本仅用于 DROPFILES，避免与存储层的全等比较失配
    std::vector<std::wstring> paths;
    ComPtr<FileDropDataObject> object;
    // 拖放源随会话常驻：外部中断经 Cancel 置位，OLE 下一次查询即收敛为取消
    ComPtr<FileDropSource> source;
};

Microsoft::WRL::ComPtr<IDataObject> CreateFileDropData(const std::vector<std::wstring>& paths) {
    Microsoft::WRL::ComPtr<IDataObject> data;
    data.Attach(new FileDropDataObject(paths));
    return data;
}

DragOutSession::DragOutSession(std::vector<std::wstring> paths)
    : impl_(std::make_unique<Impl>()) {
    impl_->paths = std::move(paths);
    impl_->object.Attach(new FileDropDataObject(impl_->paths));
    impl_->source.Attach(new FileDropSource());
}

DragOutSession::~DragOutSession() = default;

void DragOutSession::Cancel() {
    if (impl_ && impl_->source) {
        impl_->source->RequestCancel();
    }
}

DragOutResult DragOutSession::Run(const ImageRef& drag_image, POINT drag_offset) {
    if (impl_->paths.empty()) {
        return DragOutResult::Failed;
    }
    if (drag_image && drag_image->width > 0 && drag_image->height > 0) {
        InjectDragImage(impl_->object.Get(), *drag_image, drag_offset);
    }
    DWORD effect = DROPEFFECT_COPY | DROPEFFECT_MOVE;
    const HRESULT hr = DoDragDrop(impl_->object.Get(), impl_->source.Get(), effect, &effect);
    // 只分类回执：原数据的确认与删除属于跨进程收尾，
    // 一律延迟到调用方的工作线程执行，界面线程在 Run 返回后立即恢复
    return ClassifyDropResult(hr, effect);
}

bool DragOutSession::MoveAcknowledged() const {
    return impl_->object->MoveAcknowledged();
}

}  // namespace gw
