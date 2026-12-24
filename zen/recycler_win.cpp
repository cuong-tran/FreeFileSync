// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

//Windows implementation of recycler.h: the shell's IFileOperation (Linux: recycler.cpp, macOS: recycler_mac.mm)
#include "recycler.h"
#include <exception>
#include <thread>
#include <system_error>
#include "file_access.h"
#include "file_traverser.h"
#include "format_unit.h"
#include "scope_guard.h"

#if defined ZEN_WIN
#include "win.h"
#include <objbase.h>  //CoInitializeEx
#include <shobjidl.h> //IFileOperation
#include <shellapi.h> //FOF_*
#include <sherrors.h> //COPYENGINE_E_*
#include <commctrl.h> //TDM_CLICK_BUTTON

using namespace zen;

/*  What the shell can't recycle, it deletes for good, and with FOF_NOCONFIRMATION it doesn't ask. To prevent that:
        1. checkRecyclable(): items that don't fit into the recycle bin never get to the shell. The one check that doesn't depend on what
           the shell does
        2. getShellItem(): the path must mean the same item for the shell as for zen
        3. PreDeleteItem(): without TSF_DELETE_RECYCLE_IF_POSSIBLE the volume has no recycle bin => cancel. The same if the shell goes on
           with the items inside of a folder: it can't recycle the folder as a whole
        4. FOF_WANTNUKEWARNING: the shell asks before it deletes for good. There is no flag for "no": DialogDecliner cancels
        5. afterwards: success only if the shell tells the item's new place in the recycle bin. Whether an item that was not recycled still
           exists is looked up, not concluded                                                                                              */

namespace
{
template <class T>
class ComPtr
{
public:
    ComPtr() {}
    ~ComPtr() { if (ptr_) ptr_->Release(); }

    T** getAddr() { return &ptr_; }
    T*  get() const { return ptr_; }
    T*  operator->() const { return ptr_; }

private:
    ComPtr           (const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    T* ptr_ = nullptr;
};


std::wstring formatShellError(const std::string& functionName, HRESULT hr)
{
    switch (hr) //the shell's copy engine has error codes of its own that FormatMessage() doesn't know
    {
        case COPYENGINE_E_SHARING_VIOLATION_SRC:
        case COPYENGINE_E_SHARING_VIOLATION_DEST:
            return formatSystemError(functionName, static_cast<ErrorCode>(ERROR_SHARING_VIOLATION));
        case COPYENGINE_E_ACCESS_DENIED_SRC:
        case COPYENGINE_E_ACCESS_DENIED_DEST:
            return formatSystemError(functionName, static_cast<ErrorCode>(ERROR_ACCESS_DENIED));
        case COPYENGINE_E_PATH_NOT_FOUND_SRC:
            return formatSystemError(functionName, static_cast<ErrorCode>(ERROR_PATH_NOT_FOUND));
        default:
            return formatHResult(functionName, hr);
    }
}


std::optional<std::wstring> getFileSystemPath(IShellItem& item)
{
    LPWSTR buf = nullptr;
    if (FAILED(item.GetDisplayName(SIGDN_FILESYSPATH, &buf)) || !buf)
        return std::nullopt;
    ZEN_ON_SCOPE_EXIT(::CoTaskMemFree(buf));
    return std::wstring(buf);
}


std::optional<BY_HANDLE_FILE_INFORMATION> getItemInfo(const std::wstring& pathApi) //symlinks and junctions are not followed
{
    const HANDLE hItem = ::CreateFileW(pathApi.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hItem == INVALID_HANDLE_VALUE)
        return std::nullopt;
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hItem));

    BY_HANDLE_FILE_INFORMATION info = {};
    if (!::GetFileInformationByHandle(hItem, &info))
        return std::nullopt;
    return info;
}


bool isSameItem(const BY_HANDLE_FILE_INFORMATION& lhs, const BY_HANDLE_FILE_INFORMATION& rhs)
{
    return lhs.dwVolumeSerialNumber == rhs.dwVolumeSerialNumber &&
           lhs.nFileIndexHigh       == rhs.nFileIndexHigh &&
           lhs.nFileIndexLow        == rhs.nFileIndexLow;
}


bool itemExists(const std::wstring& pathApi) //throw SysError
{
    if (::GetFileAttributesW(pathApi.c_str()) != INVALID_FILE_ATTRIBUTES)
        return true;
    if (const DWORD ec = ::GetLastError();
        ec != ERROR_FILE_NOT_FOUND && ec != ERROR_PATH_NOT_FOUND)
        throw SysError(formatSystemError("GetFileAttributes", ec));
    return false;
}


void getShellItem(const Zstring& itemPath, ComPtr<IShellItem>& shellItem) //throw SysError
{
    //the shell takes no "\\?\" prefix
    const std::wstring itemPathShell = replaceCpy(utfTo<std::wstring>(itemPath), L'/', L'\\');

    if (itemPathShell.size() >= MAX_PATH)
        throw SysError(L"The recycle bin does not support paths of " + numberTo<std::wstring>(MAX_PATH) + L" or more characters.");

    if (const HRESULT hr = ::SHCreateItemFromParsingName(itemPathShell.c_str(), nullptr, IID_PPV_ARGS(shellItem.getAddr()));
        FAILED(hr))
        throw SysError(formatShellError("SHCreateItemFromParsingName", hr));

    /*  without the prefix, Win32 changes some names: "file." and "file " mean "file" => the shell would delete another item!
        => make sure that both paths lead to the same one                                                                       */
    const bool sameItem = [&]
    {
        const std::optional<std::wstring> shellPath = getFileSystemPath(*shellItem.get());
        if (!shellPath)
            return false;

        const std::wstring itemPathApi = toWinApiPath(itemPath);
        const std::optional<BY_HANDLE_FILE_INFORMATION> infoItem  = getItemInfo(itemPathApi);
        const std::optional<BY_HANDLE_FILE_INFORMATION> infoItem2 = getItemInfo(itemPathApi);
        if (!infoItem || !infoItem2)
            return false;

        if (!isSameItem(*infoItem, *infoItem2)) //some network drives make up IDs each time an item is opened => compare names
            return ::CompareStringOrdinal(shellPath->c_str(), -1, itemPathShell.c_str(), -1, TRUE /*bIgnoreCase*/) == CSTR_EQUAL;

        const std::optional<BY_HANDLE_FILE_INFORMATION> infoShell = getItemInfo(toWinApiPath(utfTo<Zstring>(*shellPath)));
        return infoShell && isSameItem(*infoItem, *infoShell) &&
               getItemName(utfTo<Zstring>(*shellPath)).size() == getItemName(utfTo<Zstring>(itemPathShell)).size(); //hard links: same file, but other name
    }();
    if (!sameItem)
        throw SysError(L"The recycle bin does not support this file name.");
}


std::optional<uint64_t> readRegistryNumber(HKEY root, const std::wstring& keyPath, const wchar_t* valueName)
{
    DWORD value = 0;
    DWORD valueSize = sizeof(value);
    if (::RegGetValueW(root, keyPath.c_str(), valueName, RRF_RT_REG_DWORD, nullptr, &value, &valueSize) != ERROR_SUCCESS)
        return std::nullopt;
    return value;
}


struct RecycleBinSettings
{
    bool turnedOff = false;
    uint64_t capacity = 0; //[bytes]; the shell deletes larger items for good
};

//the settings in the properties of the recycle bin on the desktop: per user and volume, unchanged since Windows Vista
std::optional<RecycleBinSettings> getRecycleBinSettings(const std::wstring& itemPathApi) //throw SysError; no value: not a local volume
{
    //resolves drive letters made by "subst", folders where a volume is mounted, and junctions in the path
    const HANDLE hItem = ::CreateFileW(itemPathApi.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hItem == INVALID_HANDLE_VALUE)
        THROW_LAST_SYS_ERROR("CreateFile");
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hItem));

    std::wstring volumePath(32768, L'\0');
    const DWORD charCount = ::GetFinalPathNameByHandleW(hItem, volumePath.data(), static_cast<DWORD>(volumePath.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_GUID);
    if (charCount == 0 || charCount >= volumePath.size())
        return std::nullopt; //e.g. network drive
    volumePath.resize(charCount); //\\?\Volume{GUID}\folder\file

    const std::wstring volumeGuid = beforeFirst<std::wstring>(afterFirst<std::wstring>(volumePath, L'{', IfNotFoundReturn::none), L'}', IfNotFoundReturn::none);
    if (volumeGuid.empty())
        return std::nullopt;

    const std::wstring explorerKey = LR"(Software\Microsoft\Windows\CurrentVersion\Explorer\)";
    const std::wstring policyKey   = LR"(Software\Microsoft\Windows\CurrentVersion\Policies\Explorer\)";
    const std::wstring volumeKey   = explorerKey + LR"(BitBucket\Volume\{)" + volumeGuid + L'}';
    const uint64_t megaByte = 1024 * 1024;

    RecycleBinSettings output;
    output.turnedOff = readRegistryNumber(HKEY_CURRENT_USER, volumeKey, L"NukeOnDelete").value_or(0) != 0;

    ULARGE_INTEGER volumeSize = {};
    if (!::GetDiskFreeSpaceExW((LR"(\\?\Volume{)" + volumeGuid + LR"(}\)").c_str(), nullptr, &volumeSize, nullptr))
        THROW_LAST_SYS_ERROR("GetDiskFreeSpaceEx");

    if (const std::optional<uint64_t> maxCapacity = readRegistryNumber(HKEY_CURRENT_USER, volumeKey, L"MaxCapacity"))
        output.capacity = *maxCapacity * megaByte;
    else //the shell saves it when the user recycles something on this volume for the first time: 10% of the first 40 GB, 5% of the rest
    {
        const uint64_t firstPart = std::min<uint64_t>(volumeSize.QuadPart, 40 * 1024 * megaByte);
        output.capacity = (firstPart / 10 + (volumeSize.QuadPart - firstPart) / 20) / megaByte * megaByte;
    }

    for (const HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) //group policy "Maximum allowed Recycle Bin size" [percent]
        if (const std::optional<uint64_t> percent = readRegistryNumber(root, policyKey, L"RecycleBinSize"))
            output.capacity = std::min(output.capacity, volumeSize.QuadPart / 100 * *percent);

    return output;
}


uint64_t getItemSize(const Zstring& itemPath) //throw FileError; including subfolders
{
    switch (getItemType(itemPath)) //throw FileError
    {
        case ItemType::file:
            return getFileSize(itemPath); //throw FileError
        case ItemType::symlink:
            return 0;
        case ItemType::folder:
            break;
    }
    uint64_t itemSize = 0;
    auto traverse = [&](this const auto& self, const Zstring& folderPath) -> void //throw FileError
    {
        traverseFolder(folderPath, //throw FileError
        [&](const FileInfo&   fi) { itemSize += fi.fileSize; },
        [&](const FolderInfo& fi) { self(fi.fullPath); }, //throw FileError
        [&](const SymlinkInfo&) {});
    };
    traverse(itemPath); //throw FileError
    return itemSize;
}


void checkRecyclable(const Zstring& itemPath) //throw SysError, FileError, RecycleBinUnavailable
{
    const std::optional<RecycleBinSettings> settings = getRecycleBinSettings(toWinApiPath(itemPath)); //throw SysError
    if (!settings)
        return; //not a local volume: see PreDeleteItem()

    if (settings->turnedOff)
        throw RecycleBinUnavailable(replaceCpy(_("The recycle bin is not available for %x."), L"%x", fmtPath(itemPath)));

    const uint64_t itemSize = getItemSize(itemPath); //throw FileError

    if (itemSize >= settings->capacity) //the shell's limit, measured on Windows Server 2025: itemSize > capacity
        throw SysError(L"The item is too large for the recycle bin: " + formatFilesizeShort(itemSize) + L" (maximum: " + formatFilesizeShort(settings->capacity) + L").");
}


//cancels the dialogs of the shell on the current thread, like a user who closes them
class DialogDecliner
{
public:
    DialogDecliner() //throw SysError
    {
        dialogDeclined_ = false;
        hook_ = ::SetWindowsHookExW(WH_CBT, onWindowEvent, nullptr, ::GetCurrentThreadId());
        if (!hook_)
            THROW_LAST_SYS_ERROR("SetWindowsHookEx");
    }
    ~DialogDecliner() { ::UnhookWindowsHookEx(hook_); }

    static bool dialogDeclined() { return dialogDeclined_; }

private:
    DialogDecliner           (const DialogDecliner&) = delete;
    DialogDecliner& operator=(const DialogDecliner&) = delete;

    static LRESULT CALLBACK onWindowEvent(int code, WPARAM wParam, LPARAM lParam)
    {
        if (code == HCBT_CREATEWND)
        {
            const HWND hWnd = reinterpret_cast<HWND>(wParam);
            const LONG style = reinterpret_cast<const CBT_CREATEWNDW*>(lParam)->lpcs->style;
            wchar_t className[64] = {};
            ::GetClassNameW(hWnd, className, static_cast<int>(std::size(className)));
            if (std::wstring_view(className) == L"#32770" && !(style & WS_CHILD)) //class of all dialogs, including task dialogs
            {
                /*  Let it open, and leave messages for it that it finds when it is ready: preventing the window instead (return value 1)
                    works, too (Windows Server 2025), but it is documented nowhere what the shell takes a missing answer for          */
                dialogDeclined_ = true;
                ::PostMessageW(hWnd, WM_CLOSE, 0, 0);
                ::PostMessageW(hWnd, TDM_CLICK_BUTTON, IDNO, 0); //in case there is no "cancel"; gone already otherwise
            }
        }
        return ::CallNextHookEx(nullptr, code, wParam, lParam);
    }

    static inline thread_local bool dialogDeclined_ = false;
    HHOOK hook_ = nullptr;
};


class RecycleSink final : public IFileOperationProgressSink //lives on the stack: no reference counting
{
public:
    bool recycleBinMissing = false;
    bool deletionCancelled = false;
    bool partsDeleted = false;             //items inside of a folder
    HRESULT deleteResult = S_OK;           //first error
    std::optional<std::wstring> trashPath; //the item's new path

    //IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (::IsEqualIID(riid, __uuidof(IUnknown)) || ::IsEqualIID(riid, __uuidof(IFileOperationProgressSink)))
        {
            *ppv = static_cast<IFileOperationProgressSink*>(this);
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef () override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    //IFileOperationProgressSink
    //called for the item itself first; for a folder's content only if the shell can't move the folder as a whole
    HRESULT STDMETHODCALLTYPE PreDeleteItem(DWORD dwFlags, IShellItem* /*item*/) override
    {
        if (++preDeleteCount_ > 1)
        {
            deletionCancelled = true;
            return E_ABORT;
        }
        if (!(dwFlags & TSF_DELETE_RECYCLE_IF_POSSIBLE))
        {
            recycleBinMissing = true;
            return E_ABORT;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE PostDeleteItem(DWORD /*dwFlags*/, IShellItem* /*item*/, HRESULT hrDelete, IShellItem* newlyCreated) override
    {
        const bool firstItem = ++postDeleteCount_ == 1;
        if (FAILED(hrDelete))
        {
            if (SUCCEEDED(deleteResult))
                deleteResult = hrDelete;
        }
        else if (firstItem) //success without new item: deleted for good, or a folder whose content comes next
        {
            if (newlyCreated)
                trashPath = getFileSystemPath(*newlyCreated).value_or(std::wstring());
        }
        else
            partsDeleted = true;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE StartOperations() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE FinishOperations(HRESULT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreRenameItem (DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreMoveItem   (DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostMoveItem  (DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreCopyItem   (DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostCopyItem  (DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreNewItem    (DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostNewItem   (DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE UpdateProgress(UINT, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResetTimer () override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PauseTimer () override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResumeTimer() override { return S_OK; }

private:
    int preDeleteCount_  = 0;
    int postDeleteCount_ = 0;
};


Zstring recycleItem(const Zstring& itemPath, bool checkSize) //throw FileError, RecycleBinUnavailable; requires COM (single-threaded apartment)
{
    try
    {
        //fail for missing items with the usual error message, and before anything else
        const std::wstring itemPathApi = toWinApiPath(itemPath);
        if (::GetFileAttributesW(itemPathApi.c_str()) == INVALID_FILE_ATTRIBUTES)
            THROW_LAST_SYS_ERROR("GetFileAttributes");

        if (checkSize)
            checkRecyclable(itemPath); //throw SysError, FileError, RecycleBinUnavailable

        ComPtr<IShellItem> shellItem;
        getShellItem(itemPath, shellItem); //throw SysError

        RecycleSink sink; //must live longer than "fileOp", which refers to it

        ComPtr<IFileOperation> fileOp;
        if (const HRESULT hr = ::CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(fileOp.getAddr()));
            FAILED(hr))
            throw SysError(formatShellError("CoCreateInstance(FileOperation)", hr));

        if (const HRESULT hr = fileOp->SetOperationFlags(FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE |
                                                         FOF_NO_UI | //no progress, confirmation or error dialogs...
                                                         FOF_WANTNUKEWARNING | //...except for this one, see DialogDecliner
                                                         FOF_NO_CONNECTED_ELEMENTS | //"page.html" doesn't take the folder "page_files" along
                                                         FOFX_EARLYFAILURE);
            FAILED(hr))
            throw SysError(formatShellError("IFileOperation::SetOperationFlags", hr));

        if (const HRESULT hr = fileOp->DeleteItem(shellItem.get(), &sink);
            FAILED(hr))
            throw SysError(formatShellError("IFileOperation::DeleteItem", hr));

        const DialogDecliner dialogDecliner; //throw SysError

        const HRESULT hrPerform = fileOp->PerformOperations();

        if (sink.trashPath)
            return utfTo<Zstring>(*sink.trashPath);

        if (!itemExists(itemPathApi)) //throw SysError
            throw SysError(formatSystemError("IFileOperation::PerformOperations", L"", L"The item was deleted permanently instead of moving it to the recycle bin."));

        if (sink.recycleBinMissing)
            throw RecycleBinUnavailable(replaceCpy(_("The recycle bin is not available for %x."), L"%x", fmtPath(itemPath)));

        if (sink.partsDeleted)
            throw SysError(formatSystemError("IFileOperation::PerformOperations", L"", L"Only parts of the folder were deleted."));

        //e.g. an item in use; PerformOperations() may return S_OK for these
        if (FAILED(sink.deleteResult) && !sink.deletionCancelled && !DialogDecliner::dialogDeclined())
            throw SysError(formatShellError("IFileOperation::PerformOperations, PostDeleteItem", sink.deleteResult));

        //*not* RecycleBinUnavailable: FreeFileSync deletes permanently then
        if (sink.deletionCancelled || DialogDecliner::dialogDeclined())
            throw SysError(L"The recycle bin cannot take the item, e.g. because it is too large or in use. It was not deleted.");

        if (FAILED(hrPerform))
            throw SysError(formatShellError("IFileOperation::PerformOperations", hrPerform));

        throw SysError(formatSystemError("IFileOperation::PerformOperations", L"", L"Operation was aborted."));
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Unable to move %x to the recycle bin."), L"%x", fmtPath(itemPath)), e.toString()); }
}


Zstring recycleOnOwnThread(const Zstring& itemPath, bool checkSize) //throw FileError, RecycleBinUnavailable
{
    /*  A thread of its own for each call:
        - IFileOperation needs a single-threaded COM apartment (STA). The calling thread may have none or be in the multithreaded one,
          and must not be changed
        - the shell dispatches window messages while it works: on the main thread FreeFileSync's own events would be handled in between
        - DialogDecliner must not catch FreeFileSync's own dialogs
        Costs 2 to 5 ms; the shell itself needs about 20 ms per item (Windows Server 2025)                                          */
    Zstring trashPath;
    std::exception_ptr exception;
    auto recycle = [&]
    {
        try
        {
            if (const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
                FAILED(hr))
                throw FileError(replaceCpy(_("Unable to move %x to the recycle bin."), L"%x", fmtPath(itemPath)), formatHResult("CoInitializeEx", hr));
            ZEN_ON_SCOPE_EXIT(::CoUninitialize());

            trashPath = recycleItem(itemPath, checkSize); //throw FileError, RecycleBinUnavailable
        }
        catch (...) { exception = std::current_exception(); }
    };
    try
    {
        std::thread(recycle).join(); //throw std::system_error
    }
    catch (const std::system_error& e) //e.g. not enough resources for a new thread
    {
        throw FileError(replaceCpy(_("Unable to move %x to the recycle bin."), L"%x", fmtPath(itemPath)), formatSystemError("std::thread", L"", utfTo<std::wstring>(e.what())));
    }

    if (exception)
        std::rethrow_exception(exception); //throw FileError, RecycleBinUnavailable
    return trashPath;
}
}


Zstring zen::impl::moveToRecycleBinGetTrashPath(const Zstring& itemPath) //throw FileError, RecycleBinUnavailable
{
    return recycleOnOwnThread(itemPath, true /*checkSize*/); //throw FileError, RecycleBinUnavailable
}


Zstring zen::impl::moveToRecycleBinNoSizeCheck(const Zstring& itemPath) //throw FileError, RecycleBinUnavailable
{
    return recycleOnOwnThread(itemPath, false /*checkSize*/); //throw FileError, RecycleBinUnavailable
}


void zen::moveToRecycleBin(const Zstring& itemPath) //throw FileError, RecycleBinUnavailable
{
    (void)impl::moveToRecycleBinGetTrashPath(itemPath); //throw FileError, RecycleBinUnavailable
}
#endif
