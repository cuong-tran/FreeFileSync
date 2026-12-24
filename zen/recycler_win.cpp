// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

//Windows implementation of recycler.h: the shell's IFileOperation (Linux: recycler.cpp, macOS: recycler_mac.mm)
#include "recycler.h"
#include <exception>
#include <thread>
#include "file_access.h"
#include "scope_guard.h"

#if defined ZEN_WIN
#include "win.h"
#include <objbase.h>  //CoInitializeEx
#include <shobjidl.h> //IFileOperation
#include <shellapi.h> //FOF_*
#include <sherrors.h> //COPYENGINE_E_*

using namespace zen;

/*  What the shell can't recycle, it deletes for good, and with FOF_NOCONFIRMATION it doesn't ask. To prevent that:
        1. the path must mean the same item for the shell as for zen (see getShellItem())
        2. PreDeleteItem(): without TSF_DELETE_RECYCLE_IF_POSSIBLE the volume has no recycle bin => cancel
        3. FOF_WANTNUKEWARNING: the shell does ask before it deletes for good, e.g. if the item is larger than the recycle bin (which
           PreDeleteItem() doesn't tell). There is no flag for "no": DialogBlocker declines
        4. PostDeleteItem(): tells the item's new place in the recycle bin; if there is none, it was deleted => report at least      */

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


void getShellItem(const Zstring& itemPath, ComPtr<IShellItem>& shellItem) //throw SysError
{
    //fail for missing items with the usual error message, and before anything else
    const std::wstring itemPathApi = toWinApiPath(itemPath);
    if (::GetFileAttributesW(itemPathApi.c_str()) == INVALID_FILE_ATTRIBUTES)
        THROW_LAST_SYS_ERROR("GetFileAttributes");

    //the shell takes no "\\?\" prefix
    const std::wstring itemPathShell = replaceCpy(utfTo<std::wstring>(itemPath), L'/', L'\\');

    if (itemPathShell.size() >= MAX_PATH)
        throw SysError(L"The recycle bin does not support paths of " + numberTo<std::wstring>(MAX_PATH) + L" or more characters.");

    if (const HRESULT hr = ::SHCreateItemFromParsingName(itemPathShell.c_str(), nullptr, IID_PPV_ARGS(shellItem.getAddr()));
        FAILED(hr))
        throw SysError(formatShellError("SHCreateItemFromParsingName", hr));

    /*  without the prefix, Win32 changes some names: "file." and "file " mean "file" => the shell would delete another item!
        => make sure that both paths lead to the same one                                                                       */
    const std::optional<std::wstring> shellPath = getFileSystemPath(*shellItem.get());
    const std::optional<BY_HANDLE_FILE_INFORMATION> infoItem  = getItemInfo(itemPathApi);
    const std::optional<BY_HANDLE_FILE_INFORMATION> infoShell = shellPath ? getItemInfo(toWinApiPath(utfTo<Zstring>(*shellPath))) : std::nullopt;
    if (!infoItem || !infoShell ||
        infoItem->dwVolumeSerialNumber != infoShell->dwVolumeSerialNumber ||
        infoItem->nFileIndexHigh       != infoShell->nFileIndexHigh ||
        infoItem->nFileIndexLow        != infoShell->nFileIndexLow ||
        getItemName(utfTo<Zstring>(*shellPath)).size() != getItemName(utfTo<Zstring>(itemPathShell)).size()) //hard links: same file, but other name
        throw SysError(L"The recycle bin does not support this file name.");
}


//declines the dialogs of the shell on the current thread: they are closed (= cancel) before they show up
class DialogBlocker
{
public:
    DialogBlocker() //throw SysError
    {
        dialogBlocked_ = false;
        hook_ = ::SetWindowsHookExW(WH_CBT, onWindowEvent, nullptr, ::GetCurrentThreadId());
        if (!hook_)
            THROW_LAST_SYS_ERROR("SetWindowsHookEx");
    }
    ~DialogBlocker() { ::UnhookWindowsHookEx(hook_); }

    static bool dialogBlocked() { return dialogBlocked_; }

private:
    DialogBlocker           (const DialogBlocker&) = delete;
    DialogBlocker& operator=(const DialogBlocker&) = delete;

    static LRESULT CALLBACK onWindowEvent(int code, WPARAM wParam, LPARAM lParam)
    {
        if (code == HCBT_CREATEWND) //before the window's first message
        {
            wchar_t className[64] = {};
            ::GetClassNameW(reinterpret_cast<HWND>(wParam), className, static_cast<int>(std::size(className)));
            if (std::wstring_view(className) == L"#32770") //class of all dialogs, including task dialogs; not of COM's hidden windows
            {
                dialogBlocked_ = true;
                return 1; //"the system destroys the window [...] and CreateWindow() returns NULL"
            }
        }
        return ::CallNextHookEx(nullptr, code, wParam, lParam);
    }

    static inline thread_local bool dialogBlocked_ = false;
    HHOOK hook_ = nullptr;
};


class RecycleSink final : public IFileOperationProgressSink //lives on the stack: no reference counting
{
public:
    bool recycleBinMissing = false;    //the item was not touched
    bool deletionCancelled = false;    //
    HRESULT deleteResult = S_OK;       //first error
    bool itemDeleted = false;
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
    HRESULT STDMETHODCALLTYPE PreDeleteItem(DWORD dwFlags, IShellItem* /*item*/) override
    {
        if (dwFlags & TSF_DELETE_RECYCLE_IF_POSSIBLE)
        {
            firstItem_ = false;
            return S_OK;
        }
        //for the item itself: no recycle bin; for the items in a folder: the folder can't be recycled, e.g. because it is too large
        (firstItem_ ? recycleBinMissing : deletionCancelled) = true;
        return E_ABORT;
    }

    HRESULT STDMETHODCALLTYPE PostDeleteItem(DWORD /*dwFlags*/, IShellItem* /*item*/, HRESULT hrDelete, IShellItem* newlyCreated) override
    {
        if (FAILED(hrDelete))
        {
            if (SUCCEEDED(deleteResult))
                deleteResult = hrDelete;
        }
        else
        {
            itemDeleted = true;
            if (newlyCreated)
                trashPath = getFileSystemPath(*newlyCreated).value_or(std::wstring());
        }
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
    bool firstItem_ = true;
};


Zstring recycleItem(const Zstring& itemPath) //throw FileError, RecycleBinUnavailable; requires COM (single-threaded apartment)
{
    const std::wstring errorMsg = replaceCpy(_("Unable to move %x to the recycle bin."), L"%x", fmtPath(itemPath));
    try
    {
        ComPtr<IShellItem> shellItem;
        getShellItem(itemPath, shellItem); //throw SysError

        RecycleSink sink; //must live longer than "fileOp", which refers to it

        ComPtr<IFileOperation> fileOp;
        if (const HRESULT hr = ::CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(fileOp.getAddr()));
            FAILED(hr))
            throw SysError(formatShellError("CoCreateInstance(FileOperation)", hr));

        if (const HRESULT hr = fileOp->SetOperationFlags(FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE |
                                                         FOF_NO_UI | //no progress, confirmation or error dialogs...
                                                         FOF_WANTNUKEWARNING | //...except for this one, see DialogBlocker
                                                         FOF_NO_CONNECTED_ELEMENTS | //"page.html" doesn't take the folder "page_files" along
                                                         FOFX_EARLYFAILURE);
            FAILED(hr))
            throw SysError(formatShellError("IFileOperation::SetOperationFlags", hr));

        if (const HRESULT hr = fileOp->DeleteItem(shellItem.get(), &sink);
            FAILED(hr))
            throw SysError(formatShellError("IFileOperation::DeleteItem", hr));

        const DialogBlocker dialogBlocker; //throw SysError

        const HRESULT hrPerform = fileOp->PerformOperations();

        if (sink.recycleBinMissing)
            throw RecycleBinUnavailable(replaceCpy(_("The recycle bin is not available for %x."), L"%x", fmtPath(itemPath)));

        //*not* RecycleBinUnavailable: FreeFileSync deletes permanently then
        if (sink.deletionCancelled || DialogBlocker::dialogBlocked())
            throw SysError(L"The item is too large for the recycle bin, or cannot be recycled for another reason. It was not deleted.");

        if (FAILED(sink.deleteResult)) //PerformOperations() may return S_OK for these
            throw SysError(formatShellError("IFileOperation::PerformOperations, PostDeleteItem", sink.deleteResult));
        if (FAILED(hrPerform))
            throw SysError(formatShellError("IFileOperation::PerformOperations", hrPerform));

        BOOL anyAborted = FALSE;
        if (const HRESULT hr = fileOp->GetAnyOperationsAborted(&anyAborted);
            FAILED(hr))
            throw SysError(formatShellError("IFileOperation::GetAnyOperationsAborted", hr));
        if (anyAborted || !sink.itemDeleted)
            throw SysError(formatSystemError("IFileOperation::PerformOperations", L"", L"Operation was aborted."));

        if (!sink.trashPath)
            throw SysError(formatSystemError("IFileOperation::PerformOperations", L"", L"The item was deleted permanently instead of moving it to the recycle bin."));

        return utfTo<Zstring>(*sink.trashPath);
    }
    catch (const SysError& e) { throw FileError(errorMsg, e.toString()); }
}
}


Zstring zen::impl::moveToRecycleBinGetTrashPath(const Zstring& itemPath) //throw FileError, RecycleBinUnavailable
{
    /*  A thread of its own for each call:
        - IFileOperation needs a single-threaded COM apartment (STA). The calling thread may have none or be in the multithreaded one,
          and must not be changed
        - the shell dispatches window messages while it works: on the main thread FreeFileSync's own events would be handled in between
        - DialogBlocker must not catch FreeFileSync's own dialogs
        Costs 2 to 5 ms; the shell itself needs about 20 ms per item (Windows Server 2025)                                          */
    Zstring trashPath;
    std::exception_ptr exception;
    std::thread([&]
    {
        try
        {
            if (const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
                FAILED(hr))
                throw FileError(replaceCpy(_("Unable to move %x to the recycle bin."), L"%x", fmtPath(itemPath)), formatHResult("CoInitializeEx", hr));
            ZEN_ON_SCOPE_EXIT(::CoUninitialize());

            trashPath = recycleItem(itemPath); //throw FileError, RecycleBinUnavailable
        }
        catch (...) { exception = std::current_exception(); }
    }).join();

    if (exception)
        std::rethrow_exception(exception); //throw FileError, RecycleBinUnavailable
    return trashPath;
}


void zen::moveToRecycleBin(const Zstring& itemPath) //throw FileError, RecycleBinUnavailable
{
    (void)impl::moveToRecycleBinGetTrashPath(itemPath); //throw FileError, RecycleBinUnavailable
}
#endif
