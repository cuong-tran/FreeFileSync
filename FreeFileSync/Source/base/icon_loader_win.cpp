// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

//Windows implementation of icon_loader.h (Linux: icon_loader.cpp, macOS: icon_loader_mac.cpp): the shell's icons and thumbnails. As on macOS
//they are rendered on worker threads: FileIconHolder has the finished image (wx+/image_holder.h)

#include "icon_loader.h"
#include <algorithm>
#include <cstring> //memcpy
#include <zen/file_access.h>
#include <zen/scope_guard.h>
#include <zen/sys_error.h>
#include <zen/thread.h> //runningOnMainThread
#include <zen/win.h>
#include <objbase.h>  //CoInitializeEx
#include <commctrl.h>
#include <commoncontrols.h> //IImageList
#include <shellapi.h> //SHGetFileInfo, SHGetImageList
#include <shobjidl.h> //IShellItemImageFactory

using namespace zen;
using namespace fff;


namespace
{
class ComInitializer //for the duration of a call; a thread that has COM initialized already keeps its apartment
{
public:
    ComInitializer() : hr_(::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)) {}
    ~ComInitializer() { if (SUCCEEDED(hr_)) ::CoUninitialize(); } //not for RPC_E_CHANGED_MODE

private:
    ComInitializer           (const ComInitializer&) = delete;
    ComInitializer& operator=(const ComInitializer&) = delete;

    const HRESULT hr_;
};


ImageHolder toImageHolder(HBITMAP hBitmap, bool premultipliedAlpha) //throw SysError
{
    BITMAP bmpInfo = {};
    if (::GetObjectW(hBitmap, sizeof(bmpInfo), &bmpInfo) == 0)
        throw SysError(formatSystemError("GetObject", L"", L"Not a bitmap."));

    const int width  = bmpInfo.bmWidth;
    const int height = std::abs(bmpInfo.bmHeight);
    if (width <= 0 || height <= 0)
        throw SysError(formatSystemError("GetObject", L"", L"Empty bitmap."));

    BITMAPINFO dibInfo = {};
    dibInfo.bmiHeader.biSize        = sizeof(dibInfo.bmiHeader);
    dibInfo.bmiHeader.biWidth       = width;
    dibInfo.bmiHeader.biHeight      = -height; //top-down
    dibInfo.bmiHeader.biPlanes      = 1;
    dibInfo.bmiHeader.biBitCount    = 32;
    dibInfo.bmiHeader.biCompression = BI_RGB;

    std::vector<unsigned char> bgra(static_cast<size_t>(width) * height * 4);

    const HDC hdc = ::GetDC(nullptr);
    if (!hdc)
        throw SysError(formatSystemError("GetDC", L"", L"No device context."));
    ZEN_ON_SCOPE_EXIT(::ReleaseDC(nullptr, hdc));

    if (::GetDIBits(hdc, hBitmap, 0, height, bgra.data(), &dibInfo, DIB_RGB_COLORS) != height)
        throw SysError(formatSystemError("GetDIBits", L"", L"Cannot read bitmap."));

    //24-bit bitmaps and old icons have no alpha channel: all 0
    bool haveAlpha = false;
    for (size_t i = 3; i < bgra.size(); i += 4)
        if (bgra[i] != 0)
        {
            haveAlpha = true;
            break;
        }

    ImageHolder output(width, height, true /*withAlpha*/);
    unsigned char* rgb   = output.getRgb();
    unsigned char* alpha = output.getAlpha();
    for (size_t i = 0; i < bgra.size(); i += 4)
    {
        const unsigned char a = haveAlpha ? bgra[i + 3] : 255;
        auto getColor = [&](unsigned char c) -> unsigned char //wxImage: alpha is not premultiplied
        {
            return !premultipliedAlpha || !haveAlpha || a == 0 || a == 255 ? c : static_cast<unsigned char>(std::min(255, (c * 255 + a / 2) / a));
        };
        *rgb++   = getColor(bgra[i + 2]);
        *rgb++   = getColor(bgra[i + 1]);
        *rgb++   = getColor(bgra[i + 0]);
        *alpha++ = a;
    }
    return output;
}


ImageHolder toImageHolder(HICON hIcon) //throw SysError; takes ownership
{
    ZEN_ON_SCOPE_EXIT(::DestroyIcon(hIcon));

    ICONINFO iconInfo = {};
    if (!::GetIconInfo(hIcon, &iconInfo))
        THROW_LAST_SYS_ERROR("GetIconInfo");
    ZEN_ON_SCOPE_EXIT(if (iconInfo.hbmColor) ::DeleteObject(iconInfo.hbmColor);
                      if (iconInfo.hbmMask ) ::DeleteObject(iconInfo.hbmMask));
    if (!iconInfo.hbmColor)
        throw SysError(_("Unsupported item type.") + L" [monochrome icon]");

    return toImageHolder(iconInfo.hbmColor, false /*premultipliedAlpha*/); //throw SysError
}


bool fitsIntoCorner(ImageHolder& img, int cornerSize) //nothing visible outside of the upper left corner
{
    for (int y = 0; y < img.getHeight(); ++y)
        for (int x = y < cornerSize ? cornerSize : 0; x < img.getWidth(); ++x)
            if (img.getAlpha()[static_cast<size_t>(y) * img.getWidth() + x] != 0)
                return false;
    return true;
}


//an icon of the system image list in the size that is at least maxSize (extractWxImage() scales it down)
FileIconHolder getSystemIcon(int iconIndex, int maxSize) //throw SysError
{
    int smallerListSize = 0;
    for (const int listType : {SHIL_SMALL, SHIL_LARGE, SHIL_EXTRALARGE, SHIL_JUMBO}) //16, 32, 48 pixels at 100% scaling; 256
    {
        IImageList* imageList = nullptr; //owned by the system
        if (const HRESULT hr = ::SHGetImageList(listType, IID_PPV_ARGS(&imageList));
            FAILED(hr))
            throw SysError(formatHResult("SHGetImageList", hr));
        ZEN_ON_SCOPE_EXIT(imageList->Release());

        int width = 0, height = 0;
        if (const HRESULT hr = imageList->GetIconSize(&width, &height);
            FAILED(hr))
            throw SysError(formatHResult("IImageList::GetIconSize", hr));

        if (std::min(width, height) < maxSize && listType != SHIL_JUMBO)
        {
            smallerListSize = std::max(width, height);
            continue;
        }
        auto getImage = [&](IImageList& il) //throw SysError
        {
            HICON hIcon = nullptr;
            if (const HRESULT hr = il.GetIcon(iconIndex, ILD_TRANSPARENT, &hIcon);
                FAILED(hr) || !hIcon)
                throw SysError(formatHResult("IImageList::GetIcon", hr));
            return toImageHolder(hIcon); //throw SysError
        };
        ImageHolder img = getImage(*imageList); //throw SysError

        //an icon without a version for 256 pixels: the list has the next smaller one in the upper left corner
        if (listType == SHIL_JUMBO && fitsIntoCorner(img, smallerListSize))
        {
            IImageList* imageListXl = nullptr;
            if (const HRESULT hr = ::SHGetImageList(SHIL_EXTRALARGE, IID_PPV_ARGS(&imageListXl));
                FAILED(hr))
                throw SysError(formatHResult("SHGetImageList", hr));
            ZEN_ON_SCOPE_EXIT(imageListXl->Release());
            img = getImage(*imageListXl); //throw SysError
        }
        return FileIconHolder(std::move(img), maxSize);
    }
    throw std::logic_error(std::string(__FILE__) + '[' + numberTo<std::string>(__LINE__) + "] Contract violation!");
}


//by name and type only, no access to a file
FileIconHolder getGenericIcon(const wchar_t* itemName, DWORD attributes, int maxSize) //throw SysError
{
    const ComInitializer comInit;
    SHFILEINFOW fileInfo = {};
    if (::SHGetFileInfoW(itemName, attributes, &fileInfo, sizeof(fileInfo), SHGFI_SYSICONINDEX | SHGFI_USEFILEATTRIBUTES) == 0)
        throw SysError(formatSystemError("SHGetFileInfo", L"", L"Icon could not be retrieved."));
    return getSystemIcon(fileInfo.iIcon, maxSize); //throw SysError
}


FileIconHolder getStockIcon(SHSTOCKICONID iconId, int maxSize) //throw SysError
{
    const ComInitializer comInit;
    SHSTOCKICONINFO iconInfo = {.cbSize = sizeof(iconInfo)};
    if (const HRESULT hr = ::SHGetStockIconInfo(iconId, SHGSI_SYSICONINDEX, &iconInfo);
        FAILED(hr))
        throw SysError(formatHResult("SHGetStockIconInfo", hr));
    return getSystemIcon(iconInfo.iSysImageIndex, maxSize); //throw SysError
}


ImageHolder getShellImage(const Zstring& filePath, int maxSize, SIIGBF flags) //throw SysError
{
    const ComInitializer comInit;

    IShellItemImageFactory* imageFactory = nullptr;
    if (const HRESULT hr = ::SHCreateItemFromParsingName(replaceCpy(utfTo<std::wstring>(filePath), L'/', L'\\').c_str(), nullptr, IID_PPV_ARGS(&imageFactory)); //takes no "\\?\"
        FAILED(hr))
        throw SysError(formatHResult("SHCreateItemFromParsingName", hr));
    ZEN_ON_SCOPE_EXIT(imageFactory->Release());

    HBITMAP hBitmap = nullptr;
    if (const HRESULT hr = imageFactory->GetImage({maxSize, maxSize}, flags, &hBitmap);
        FAILED(hr))
        throw SysError(formatHResult("IShellItemImageFactory::GetImage", hr));
    ZEN_ON_SCOPE_EXIT(::DeleteObject(hBitmap));

    return toImageHolder(hBitmap, true /*premultipliedAlpha*/); //throw SysError
}
}


FileIconHolder fff::getIconByTemplatePath(const Zstring& templatePath, int maxSize) //throw SysError
{
    return getGenericIcon((L"file." + utfTo<std::wstring>(getFileExtension(templatePath))).c_str(), FILE_ATTRIBUTE_NORMAL, maxSize); //throw SysError
}


FileIconHolder fff::genericFileIcon   (int maxSize) { return getGenericIcon(L"file",   FILE_ATTRIBUTE_NORMAL,    maxSize); } //throw SysError
FileIconHolder fff::genericDirIcon    (int maxSize) { return getGenericIcon(L"folder", FILE_ATTRIBUTE_DIRECTORY, maxSize); } //throw SysError
FileIconHolder fff::getTrashIcon      (int maxSize) { return getStockIcon(SIID_RECYCLERFULL, maxSize); } //throw SysError
FileIconHolder fff::getFileManagerIcon(int maxSize) { return getStockIcon(SIID_FOLDEROPEN,   maxSize); } //throw SysError


FileIconHolder fff::getFileIcon(const Zstring& filePath, int maxSize) //throw SysError
{
    if (::GetFileAttributesW(toWinApiPath(filePath).c_str()) == INVALID_FILE_ATTRIBUTES)
        THROW_LAST_SYS_ERROR("GetFileAttributes");

    return FileIconHolder(getShellImage(filePath, maxSize, SIIGBF_ICONONLY), maxSize); //throw SysError
}


ImageHolder fff::getThumbnailImage(const Zstring& filePath, int maxSize) //throw SysError
{
    if (::GetFileAttributesW(toWinApiPath(filePath).c_str()) == INVALID_FILE_ATTRIBUTES)
        THROW_LAST_SYS_ERROR("GetFileAttributes");

    return getShellImage(filePath, maxSize, SIIGBF_THUMBNAILONLY); //throw SysError
}


wxImage fff::extractWxImage(ImageHolder&& ih)
{
    assert(runningOnMainThread());
    if (!ih.getRgb())
        return wxNullImage;

    wxImage img(ih.getWidth(), ih.getHeight(), ih.releaseRgb(), false /*static_data*/); //pass ownership
    if (ih.getAlpha())
        img.SetAlpha(ih.releaseAlpha(), false /*static_data*/);
    else
    {
        img.SetAlpha();
        std::memset(img.GetAlpha(), wxIMAGE_ALPHA_OPAQUE, static_cast<size_t>(img.GetWidth()) * img.GetHeight());
    }
    return img;
}


wxImage fff::extractWxImage(zen::FileIconHolder&& fih)
{
    assert(runningOnMainThread());
    wxImage img = extractWxImage(std::move(fih.image)); //already rendered on the worker thread
    if (img.IsOk() && fih.maxSize > 0)
        if (const int size = std::max(img.GetWidth(), img.GetHeight());
            size > fih.maxSize)
            img.Rescale(std::max(1, img.GetWidth () * fih.maxSize / size),
                        std::max(1, img.GetHeight() * fih.maxSize / size), wxIMAGE_QUALITY_HIGH);
    fih = {};
    return img;
}
