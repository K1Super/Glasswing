#pragma once

#include "base/image.h"

#include <cstdint>
#include <string>
#include <vector>

#include <windows.h>

namespace gw::image {

// 全部解码在 MTA 工作线程执行，输出预乘 Alpha 的 BGRA，可直接上屏。
ImageRef DecodeBytes(const std::vector<std::uint8_t>& bytes, int max_dimension);
ImageRef DecodeFile(const std::wstring& path, int max_dimension);
// 只读取图像头部尺寸，不展开像素：截图入库记录原始分辨率时使用。
bool ReadFileSize(const std::wstring& path, int* width, int* height);
ImageRef DecodeHBitmap(HBITMAP bitmap, int max_dimension);
ImageRef DecodeHIcon(HICON icon, int max_dimension);
// 从剪贴板 DIB 数据解码；支持 24/32 位、上下翻转与 4 字节行对齐。
ImageRef DecodeDib(const void* dib, std::size_t size, int max_dimension);
// 解析 CF_DIB 像素布局：BI_RGB 直读；BI_BITFIELDS 仅接受标准 BGRA 通道掩码。
// 返回 false 表示格式无法直读，调用方应改走 PNG 通道。
bool DibPixelLayout(const void* dib, std::size_t size, std::size_t* pixel_offset,
                    unsigned* bytes_per_pixel, bool* has_alpha);

// 把剪贴板 DIB 数据保存为 PNG，用于历史持久化。
bool SavePngFromDib(const std::wstring& path, const void* dib, std::size_t size);
// 把 PNG 文件转换为 CF_DIB 可用的内存块（32 位、自底向上）。
bool PngFileToDibBytes(const std::wstring& path, std::vector<std::uint8_t>* out);
// 把任意受支持位图转为 PNG 落盘：截图库只保存 PNG，避免扩展名与内容不一致。
bool ConvertFileToPng(const std::wstring& source, const std::wstring& destination);

// 诊断：进程内共享 WIC 工厂的创建次数；测试断言重复解码不重复创建。
unsigned WicFactoryCreationCount();

}  // namespace gw::image
