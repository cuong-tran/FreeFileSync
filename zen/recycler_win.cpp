// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

//Windows implementation of recycler.h: the shell's IFileOperation (Linux: recycler.cpp, macOS: recycler_mac.mm)
#include "recycler.h"
#include <exception>
#include <functional>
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
#include <shlobj.h>   //SHGetKnownFolderPath

using namespace zen;

/*  What the shell can't recycle, it deletes for good, and with FOF_NOCONFIRMATION it doesn't ask. To prevent that:
        1. PreDeleteItem(), before the shell does anything:
            a) without TSF_DELETE_RECYCLE_IF_POSSIBLE there is no recycle bin => RecycleBinUnavailable
            b) checkFitsIntoRecycleBin(): the item is not larger than the recycle bin's limit. Doesn't depend on what the shell does with
               items that are, but the limit is not always known, see getRecycleBinLimit()
            c) items inside of a folder: the shell can't recycle the folder as a whole => cancel
        2. FOF_WANTNUKEWARNING: the shell asks before it deletes for good. There is no flag for "no": DialogDecliner cancels
        3. afterwards: success only if the shell tells the item's new place in the recycle bin. What happened to an item that was not
           recycled is looked up, not concluded: ErrorDeletedPermanently if it is gone. Every loss also goes to logExtraError(), see
           reportLoss()

    If the limit is not known, only 2. and 3. are left: 2. is documented, but tested on Windows Server 2025 only.
    Before anything else, getShellItem(): the path must mean the same item for the shell as for zen                                       */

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


std::optional<uint64_t> readRegistryNumber(const std::wstring& keyPath, const wchar_t* valueName) //HKEY_CURRENT_USER
{
    DWORD value = 0;
    DWORD valueSize = sizeof(value);
    if (::RegGetValueW(HKEY_CURRENT_USER, keyPath.c_str(), valueName, RRF_RT_REG_DWORD, nullptr, &value, &valueSize) != ERROR_SUCCESS)
        return std::nullopt;
    return value;
}


//resolves junctions, folders where a volume is mounted, drive letters made by "subst" and those of network shares
std::optional<std::wstring> getFinalPath(const std::wstring& pathApi, DWORD volumeNameFlag)
{
    const HANDLE hItem = ::CreateFileW(pathApi.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hItem == INVALID_HANDLE_VALUE)
        return std::nullopt;
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hItem));

    std::wstring output(32768, L'\0');
    const DWORD charCount = ::GetFinalPathNameByHandleW(hItem, output.data(), static_cast<DWORD>(output.size()), FILE_NAME_NORMALIZED | volumeNameFlag);
    if (charCount == 0 || charCount >= output.size())
        return std::nullopt;
    output.resize(charCount);
    return output;
}


/*  the recycle bin's size limit [bytes], as set in the properties of the recycle bin on the desktop: per user, and per volume or redirected
    folder. The shell recycles items up to exactly this size, counting like getItemSize(): sparse files with their full size, hard links
    each time, no alternate data streams (measured on Windows Server 2025; the registry values exist since Windows Vista)

    no value: the limit is NOT known, e.g.
        - a user folder (Documents...) that is redirected to a network share: has a recycle bin, but no settings before its first use
        - a removable drive without settings
        - a local volume without volume GUID
    The policy "Maximum allowed Recycle Bin size" (RecycleBinSize) is ignored by the shell (Windows Server 2025), and here, too              */
std::optional<uint64_t> getRecycleBinLimit(const std::wstring& itemPathApi)
{
    const std::wstring settingsKey = LR"(Software\Microsoft\Windows\CurrentVersion\Explorer\BitBucket\)";
    const uint64_t megaByte = 1024 * 1024;

    if (const std::optional<std::wstring> volumePath = getFinalPath(itemPathApi, VOLUME_NAME_GUID)) // \\?\Volume{GUID}\folder\file
    {
        const std::wstring volumeGuid = beforeFirst<std::wstring>(afterFirst<std::wstring>(*volumePath, L'{', IfNotFoundReturn::none), L'}', IfNotFoundReturn::none);
        if (volumeGuid.empty())
            return std::nullopt;

        if (const std::optional<uint64_t> maxCapacity = readRegistryNumber(settingsKey + LR"(Volume\{)" + volumeGuid + L'}', L"MaxCapacity"))
            return *maxCapacity * megaByte;

        //the shell saves the settings when the user recycles something on this volume for the first time: 10% of the first 40 GB, 5% of the rest
        const std::wstring volumeRoot = LR"(\\?\Volume{)" + volumeGuid + LR"(}\)";
        ULARGE_INTEGER volumeSize = {};
        if (::GetDriveTypeW(volumeRoot.c_str()) != DRIVE_FIXED ||
            !::GetDiskFreeSpaceExW(volumeRoot.c_str(), nullptr, &volumeSize, nullptr))
            return std::nullopt;

        const uint64_t firstPart = std::min<uint64_t>(volumeSize.QuadPart, 40 * 1024 * megaByte);
        return (firstPart / 10 + (volumeSize.QuadPart - firstPart) / 20) / megaByte * megaByte;
    }

    //network share: no recycle bin, except for redirected user folders
    const std::optional<std::wstring> itemPath = getFinalPath(itemPathApi, VOLUME_NAME_DOS);
    if (!itemPath)
        return std::nullopt;

    HKEY hKey = nullptr;
    if (::RegOpenKeyExW(HKEY_CURRENT_USER, (settingsKey + L"KnownFolder").c_str(), 0, KEY_ENUMERATE_SUB_KEYS, &hKey) != ERROR_SUCCESS)
        return std::nullopt;
    ZEN_ON_SCOPE_EXIT(::RegCloseKey(hKey));

    //redirected folders can be nested, e.g. Pictures inside of Documents: the settings of the innermost one apply (the shell does the same:
    //measured on Windows Server 2025). If that one has no settings yet, it is not in this list, and the outer limit is used
    size_t longestPrefix = 0;
    std::optional<uint64_t> sizeLimit;

    for (DWORD i = 0;; ++i)
    {
        wchar_t folderGuid[256] = {}; //"{4BD8D571-6D19-48D3-BE97-422220080E43}"; 255: maximum length of key names
        DWORD charCount = static_cast<DWORD>(std::size(folderGuid));
        if (::RegEnumKeyExW(hKey, i, folderGuid, &charCount, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            return sizeLimit; //ERROR_NO_MORE_ITEMS

        GUID folderId = {};
        if (FAILED(::CLSIDFromString(folderGuid, &folderId)))
            continue;

        PWSTR folderPath = nullptr;
        ZEN_ON_SCOPE_EXIT(::CoTaskMemFree(folderPath)); //"regardless of whether [it] succeeds"
        if (FAILED(::SHGetKnownFolderPath(folderId, KF_FLAG_DONT_VERIFY, nullptr, &folderPath)) || !folderPath)
            continue;

        const std::optional<std::wstring> folderPathFinal = getFinalPath(toWinApiPath(utfTo<Zstring>(std::wstring(folderPath))), VOLUME_NAME_DOS);
        if (!folderPathFinal)
            continue;

        const std::wstring folderPrefix = endsWith(*folderPathFinal, L'\\') ? *folderPathFinal : *folderPathFinal + L'\\';
        if (folderPrefix.size() > longestPrefix && itemPath->size() > folderPrefix.size() &&
            ::CompareStringOrdinal(itemPath->c_str(), static_cast<int>(folderPrefix.size()), folderPrefix.c_str(), static_cast<int>(folderPrefix.size()), TRUE /*bIgnoreCase*/) == CSTR_EQUAL)
        {
            longestPrefix = folderPrefix.size();
            sizeLimit = readRegistryNumber(settingsKey + LR"(KnownFolder\)" + folderGuid, L"MaxCapacity");
            if (sizeLimit)
                *sizeLimit *= megaByte;
        }
    }
}


//stops counting as soon as "sizeLimit" is exceeded
bool isLargerThan(const Zstring& itemPath, uint64_t sizeLimit) //throw FileError; including subfolders
{
    switch (getItemType(itemPath)) //throw FileError
    {
        case ItemType::file:
            return getFileSize(itemPath) > sizeLimit; //throw FileError
        case ItemType::symlink:
            return false;
        case ItemType::folder:
            break;
    }

    struct LimitExceeded {};
    uint64_t itemSize = 0;
    auto traverse = [&](this const auto& self, const Zstring& folderPath) -> void //throw FileError, LimitExceeded
    {
        traverseFolder(folderPath,
                       [&](const FileInfo& fi)
        {
            itemSize += fi.fileSize;
            if (itemSize > sizeLimit)
                throw LimitExceeded();
        },
        [&](const FolderInfo& fi) { self(fi.fullPath); }, //throw FileError, LimitExceeded
        [&](const SymlinkInfo&) {}); //throw FileError, LimitExceeded
    };
    try
    {
        traverse(itemPath); //throw FileError, LimitExceeded
        return false;
    }
    catch (const LimitExceeded&) { return true; }
}


void checkFitsIntoRecycleBin(const Zstring& itemPath) //throw FileError, SysError
{
    if (const std::optional<uint64_t> sizeLimit = getRecycleBinLimit(toWinApiPath(itemPath)))
        if (isLargerThan(itemPath, *sizeLimit)) //throw FileError
            throw SysError(L"The item is too large for the recycle bin (maximum: " + formatFilesizeShort(*sizeLimit) + L").");
    //else: limit not known => see comment at the top of this file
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
    explicit RecycleSink(const std::function<void()>& checkItem /*throw X*/) : checkItem_(checkItem) {} //called before the item is touched

    std::exception_ptr checkError;         //from checkItem: the shell was told to cancel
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
        try
        {
            checkItem_(); //throw X
            return S_OK;
        }
        catch (...) //no exceptions through the shell's code
        {
            checkError = std::current_exception();
            return E_ABORT;
        }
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
    const std::function<void()> checkItem_;
    int preDeleteCount_  = 0;
    int postDeleteCount_ = 0;
};


/*  The user must get to know that data is lost, or may be. An exception is not enough: if FreeFileSync tries again (automatically or by the
    user), it logs the first attempt as information, and the second one finds nothing left to do, or recycles what is left. And errors of
    a sync that is cancelled at this moment can get lost. The "extra log" is always merged into the sync log, as errors                 */
template <class E>
[[noreturn]] void reportLoss(const E& error) //throw E
{
    logExtraError(error.toString());
    throw error;
}


Zstring recycleItem(const Zstring& itemPath, const impl::RecycleTestOptions& testOptions) //throw FileError, RecycleBinUnavailable, ErrorDeletedPermanently
{
    //requires COM (single-threaded apartment)
    const std::wstring errorMsg = replaceCpy(_("Unable to move %x to the recycle bin."), L"%x", fmtPath(itemPath));
    try
    {
        const std::wstring itemPathApi = toWinApiPath(itemPath);
        if (::GetFileAttributesW(itemPathApi.c_str()) == INVALID_FILE_ATTRIBUTES) //e.g. missing
            THROW_LAST_SYS_ERROR("GetFileAttributes");

        ComPtr<IShellItem> shellItem;
        getShellItem(itemPath, shellItem); //throw SysError

        //recognize the item later on; not possible on network drives that make up IDs each time an item is opened
        std::optional<BY_HANDLE_FILE_INFORMATION> itemInfo = getItemInfo(itemPathApi);
        if (const std::optional<BY_HANDLE_FILE_INFORMATION> itemInfo2 = getItemInfo(itemPathApi);
            itemInfo && (!itemInfo2 || !isSameItem(*itemInfo, *itemInfo2)))
            itemInfo = std::nullopt;

        //must live longer than "fileOp", which refers to it
        RecycleSink sink([&] { if (testOptions.checkSize) checkFitsIntoRecycleBin(itemPath); /*throw FileError, SysError*/ });

        ComPtr<IFileOperation> fileOp;
        if (const HRESULT hr = ::CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(fileOp.getAddr()));
            FAILED(hr))
            throw SysError(formatShellError("CoCreateInstance(FileOperation)", hr));

        if (const HRESULT hr = fileOp->SetOperationFlags(FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE |
                                                         FOF_NO_UI | //no progress, confirmation or error dialogs...
                                                         (testOptions.allowDestruction ? 0 : FOF_WANTNUKEWARNING) | //...except for this one, see DialogDecliner
                                                         FOF_NO_CONNECTED_ELEMENTS | //"page.html" doesn't take the folder "page_files" along
                                                         FOFX_EARLYFAILURE);
            FAILED(hr))
            throw SysError(formatShellError("IFileOperation::SetOperationFlags", hr));

        if (const HRESULT hr = fileOp->DeleteItem(shellItem.get(), &sink);
            FAILED(hr))
            throw SysError(formatShellError("IFileOperation::DeleteItem", hr));

        const DialogDecliner dialogDecliner; //throw SysError

        const HRESULT hrPerform = fileOp->PerformOperations();

        if (testOptions.onAfterShell)
            testOptions.onAfterShell();

        if (sink.trashPath)
            return utfTo<Zstring>(*sink.trashPath);

        //first of all: is the item still there? Even if the shell was told to cancel
        std::wstring lookupError; //only bound if the shell was told to cancel
        const bool itemStillThere = [&]
        {
            try
            {
                if (::GetFileAttributesW(itemPathApi.c_str()) == INVALID_FILE_ATTRIBUTES) //doesn't need access to the parent folder
                    if (!getItemTypeIfExists(itemPath)) //throw FileError; "not found" may also mean that the whole drive is gone: checks parent folders, too
                        return false;
                //or is it a new item with the same name, made by another program? (FAT may give it the file ID of the old one: not recognized)
                const std::optional<BY_HANDLE_FILE_INFORMATION> itemInfoNow = getItemInfo(itemPathApi);
                return !itemInfo || !itemInfoNow || isSameItem(*itemInfo, *itemInfoNow);
            }
            catch (const FileError& e) //e.g. network connection lost, drive removed, or a deletion that is still pending
            {
                if (sink.recycleBinMissing || sink.checkError) //the shell was told to cancel: more important is why
                {
                    lookupError = L"It is not known if the item still exists.\n" + replaceCpy(e.toString(), L"\n\n", L"\n");
                    return true;
                }
                reportLoss(FileError(errorMsg, L"It is not known if the item still exists or was deleted permanently.\n" + replaceCpy(e.toString(), L"\n\n", L"\n"))); //throw FileError
            }
        }();
        if (!itemStillThere)
            reportLoss(ErrorDeletedPermanently(errorMsg, L"The item is gone, but it is not in the recycle bin: it was deleted permanently, or removed by another program.")); //throw ErrorDeletedPermanently

        if (sink.partsDeleted || testOptions.pretendPartsDeleted)
            reportLoss(FileError(errorMsg, L"Parts of the folder were deleted permanently.")); //throw FileError

        if (sink.recycleBinMissing)
            throw RecycleBinUnavailable(replaceCpy(_("The recycle bin is not available for %x."), L"%x", fmtPath(itemPath)) +
                                        (lookupError.empty() ? L"" : L"\n\n" + lookupError));
        if (sink.checkError)
            try { std::rethrow_exception(sink.checkError); }
            catch (const SysError&  e) { throw SysError (e.toString() + (lookupError.empty() ? L"" : L'\n'  + lookupError)); }
            catch (const FileError& e) { throw FileError(e.toString() + (lookupError.empty() ? L"" : L"\n\n" + lookupError)); }

        //*not* RecycleBinUnavailable: FreeFileSync deletes permanently then
        if (sink.deletionCancelled || DialogDecliner::dialogDeclined())
            throw SysError(L"The recycle bin cannot take the item, e.g. because it is too large or in use. It was not deleted.");

        //e.g. an item in use; PerformOperations() may return S_OK for these
        if (FAILED(sink.deleteResult))
            throw SysError(formatShellError("IFileOperation::PerformOperations, PostDeleteItem", sink.deleteResult));
        if (FAILED(hrPerform))
            throw SysError(formatShellError("IFileOperation::PerformOperations", hrPerform));

        throw SysError(formatSystemError("IFileOperation::PerformOperations", L"", L"Operation was aborted."));
    }
    catch (const SysError& e) { throw FileError(errorMsg, e.toString()); }
}


Zstring recycleOnOwnThread(const Zstring& itemPath, const impl::RecycleTestOptions& testOptions) //throw FileError, RecycleBinUnavailable, ErrorDeletedPermanently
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

            trashPath = recycleItem(itemPath, testOptions); //throw FileError, RecycleBinUnavailable, ErrorDeletedPermanently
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


Zstring zen::impl::moveToRecycleBinGetTrashPath(const Zstring& itemPath) //throw FileError, RecycleBinUnavailable, ErrorDeletedPermanently
{
    return recycleOnOwnThread(itemPath, {}); //throw FileError, RecycleBinUnavailable, ErrorDeletedPermanently
}


Zstring zen::impl::moveToRecycleBinTest(const Zstring& itemPath, const RecycleTestOptions& testOptions) //throw FileError, RecycleBinUnavailable, ErrorDeletedPermanently
{
    return recycleOnOwnThread(itemPath, testOptions); //throw FileError, RecycleBinUnavailable, ErrorDeletedPermanently
}


void zen::moveToRecycleBin(const Zstring& itemPath) //throw FileError, RecycleBinUnavailable
{
    (void)impl::moveToRecycleBinGetTrashPath(itemPath); //throw FileError, RecycleBinUnavailable
}
#endif
