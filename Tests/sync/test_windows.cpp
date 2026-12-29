// Windows: what is special there about a sync: attributes, long paths, junctions, files in use, the recycle bin, file icons

#include <zen/build_info.h>
#ifdef ZEN_WIN
#include <zen/file_access.h>
#include <zen/file_io.h>
#include <zen/process_exec.h>
#include <zen/resolve_path.h>
#include <zen/scope_guard.h>
#include <zen/sys_info.h>
#include <zen/win.h>
#include <FreeFileSync/Source/afs/concrete.h>
#include <FreeFileSync/Source/afs/native.h>
#include <FreeFileSync/Source/base/icon_loader.h>
#include <FreeFileSync/Source/command_template_win.h>
#include <FreeFileSync/Source/config.h>
#include "memory_fs.h"
#include "sync_test.h"

using namespace zen;
using namespace fff;
using namespace zentest;
using namespace synctest;
namespace fs = std::filesystem;


namespace
{
const time_t t0 = timeBase();

DWORD getAttributes(const Zstring& rootPath, const std::string& relPath) //only those that are copied
{
    const DWORD attr = ::GetFileAttributesW(toWinApiPath(itemPath(rootPath, relPath)).c_str());
    return attr == INVALID_FILE_ATTRIBUTES ? attr : attr & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
}

void setAttributes(const Zstring& rootPath, const std::string& relPath, DWORD attr)
{
    CHECK(::SetFileAttributesW(toWinApiPath(itemPath(rootPath, relPath)).c_str(), attr));
}

size_t countMessages(const std::vector<std::string>& messages, const std::string& text)
{
    return std::count_if(messages.begin(), messages.end(), [&](const std::string& msg) { return contains(msg, text); });
}
}


TEST_CASE(syncWinAttributes)
{
    const Zstring left  = appendPath(testDir, "left");
    const Zstring right = appendPath(testDir, "right");
    makeTree(left,
    {
        {"read-only.txt",          {Entry::Type::file, "read-only", t0}},
        {"hidden.txt",             {Entry::Type::file, "hidden", t0}},
        {"changed.txt",            {Entry::Type::file, "new version", t0 + TIME_STEP}},
        {"hidden folder",          {Entry::Type::folder}},
        {"hidden folder/file.txt", {Entry::Type::file, "x", t0}},
    });
    makeTree(right,
    {
        {"changed.txt",            {Entry::Type::file, "old version", t0}},
        {"gone.txt",               {Entry::Type::file, "x", t0}},
        {"gone folder/file.txt",   {Entry::Type::file, "x", t0}},
    });
    setAttributes(left, "read-only.txt", FILE_ATTRIBUTE_READONLY);
    setAttributes(left, "hidden.txt",    FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    setAttributes(left, "hidden folder", FILE_ATTRIBUTE_HIDDEN);
    //read-only items on the target must not be in the way, neither for overwriting nor for deleting
    for (const char* relPath : {"changed.txt", "gone.txt", "gone folder/file.txt", "gone folder"})
        setAttributes(right, relPath, FILE_ATTRIBUTE_READONLY);

    const RunResult res = runSync({.left = left, .right = right});
    CHECK_NO_ERRORS(res);
    CHECK_TREES_EQUAL(readTree(right), readTree(left));
    for (const char* relPath : {"read-only.txt", "hidden.txt", "changed.txt", "hidden folder", "hidden folder/file.txt"})
        CHECK_EQUAL(getAttributes(right, relPath), getAttributes(left, relPath));
    CHECK(compareOnly({.left = left, .right = right}).allEqual);

    //the database of a two-way sync is hidden, and can be written again
    for (int i = 0; i < 2; ++i)
    {
        makeFile(left, "new " + std::to_string(i), "x", t0);
        CHECK_NO_ERRORS(runSync({.left = left, .right = right, .syncVar = SyncVariant::twoWay}));
        for (const Zstring& root : {left, right})
            CHECK_EQUAL(getAttributes(root, ".sync.ffs_db"), static_cast<DWORD>(FILE_ATTRIBUTE_HIDDEN));
    }
    CHECK_TREES_EQUAL(readTree(right), readTree(left));
}


//item paths over 260 characters: create, update, rename and delete
TEST_CASE(syncWinLongPaths)
{
    const Zstring left  = appendPath(testDir, "left");
    const Zstring right = appendPath(testDir, "right");
    const std::string folder = std::string(120, 'a') + '/' + std::string(120, 'b') + '/' + std::string(120, 'c');
    makeFile(left, folder + "/file.txt",    "new",  t0);
    makeFile(left, folder + "/changed.txt", "old",  t0);
    makeFile(left, folder + "/gone.txt",    "gone", t0);
    makeFile(left, folder + "/" + std::string(250, 'x'), "long name", t0);
    makeFolder(right, "");

    CHECK_NO_ERRORS(runSync({.left = left, .right = right}));
    CHECK_TREES_EQUAL(readTree(right), readTree(left));

    makeFile(left, folder + "/changed.txt", "new version", t0 + TIME_STEP);
    fs::remove(toPath(itemPath(left, folder + "/gone.txt")));
    fs::rename(toPath(itemPath(left, folder + "/file.txt")), toPath(itemPath(left, folder + "/File.txt")));
    const RunResult res = runSync({.left = left, .right = right, .deletion = DeletionVariant::versioning, .versioningFolder = appendPath(testDir, "versions")});
    CHECK_NO_ERRORS(res);
    CHECK_TREES_EQUAL(readTree(right), readTree(left));
    CHECK_EQUAL(readFile(itemPath(appendPath(testDir, "versions"), folder + "/gone.txt")),    std::string("gone"));
    CHECK_EQUAL(readFile(itemPath(appendPath(testDir, "versions"), folder + "/changed.txt")), std::string("old"));

    fs::remove_all(toPath(itemPath(left, std::string(120, 'a'))));
    makeFolder(left, "");
    CHECK_NO_ERRORS(runSync({.left = left, .right = right}));
    CHECK(readTree(right).empty());
}


//junctions are handled like symbolic links to folders
TEST_CASE(syncWinJunctions)
{
    if (wineLacks("junctions (mklink /J)"))
        return;

    const Zstring target = appendPath(testDir, "target");
    makeFile(target, "keep.txt", "keep", t0);

    for (const SymLinkHandling handling : {SymLinkHandling::exclude, SymLinkHandling::asLink, SymLinkHandling::follow})
    {
        const Zstring name = numberTo<Zstring>(static_cast<int>(handling));
        const Zstring left  = appendPath(testDir, "left "  + name);
        const Zstring right = appendPath(testDir, "right " + name);
        makeFile(left, "file.txt", "x", t0);
        makeFolder(right, "");
        runShell("mklink /J " + escapeCommandArg(itemPath(left,  "junction")) + ' ' + escapeCommandArg(target));
        runShell("mklink /J " + escapeCommandArg(itemPath(right, "gone junction")) + ' ' + escapeCommandArg(target));

        CHECK_NO_ERRORS(runSync({.left = left, .right = right, .handleSymlinks = handling}));

        auto isLink = [&](const std::string& relPath) { return getItemType(itemPath(right, relPath)) == zen::ItemType::symlink; }; //throw FileError
        switch (handling)
        {
            case SymLinkHandling::exclude:
                CHECK(!pathExists(itemPath(right, "junction")));
                CHECK(pathExists(itemPath(right, "gone junction")));
                break;
            case SymLinkHandling::asLink:
                CHECK(pathExists(itemPath(right, "junction")) && isLink("junction"));
                CHECK(!pathExists(itemPath(right, "gone junction")));
                break;
            case SymLinkHandling::follow:
                CHECK(pathExists(itemPath(right, "junction/keep.txt")) && !isLink("junction"));
                CHECK(!pathExists(itemPath(right, "gone junction")));
                break;
        }
        CHECK_EQUAL(readFile(appendPath(target, "keep.txt")), std::string("keep")); //never deleted through a link
        CHECK(compareOnly({.left = left, .right = right, .handleSymlinks = handling}).allEqual);
        for (const Zstring& link : {itemPath(left, "junction"), itemPath(right, "junction"), itemPath(right, "gone junction")}) //remove_all() overlooks dangling ones
            if (pathExists(link) && getItemType(link) == zen::ItemType::symlink)
                removeSymlinkPlain(link); //throw FileError
    }
}


//files that another program has open without sharing: an error for each, the rest is synchronized
TEST_CASE(syncWinFileInUse)
{
    const Zstring left  = appendPath(testDir, "left");
    const Zstring right = appendPath(testDir, "right");
    makeTree(left,
    {
        {"a source in use.txt", {Entry::Type::file, "new version", t0 + TIME_STEP}},
        {"b target in use.txt", {Entry::Type::file, "new version", t0 + TIME_STEP}},
        {"free.txt",            {Entry::Type::file, "new version", t0 + TIME_STEP}},
    });
    makeTree(right,
    {
        {"a source in use.txt", {Entry::Type::file, "old version", t0}},
        {"b target in use.txt", {Entry::Type::file, "old version", t0}},
        {"free.txt",            {Entry::Type::file, "old version", t0}},
    });
    {
        auto openExclusively = [](const Zstring& filePath) { return ::CreateFileW(toWinApiPath(filePath).c_str(), GENERIC_READ, 0 /*dwShareMode*/, nullptr, OPEN_EXISTING, 0, nullptr); };
        const HANDLE hSource = openExclusively(itemPath(left,  "a source in use.txt"));
        const HANDLE hTarget = openExclusively(itemPath(right, "b target in use.txt"));
        CHECK(hSource != INVALID_HANDLE_VALUE && hTarget != INVALID_HANDLE_VALUE);
        ZEN_ON_SCOPE_EXIT(::CloseHandle(hSource); ::CloseHandle(hTarget));

        const RunResult res = runSync({.left = left, .right = right});
        CHECK_EQUAL(res.errors.size(), static_cast<size_t>(2));
        CHECK_EQUAL(countMessages(res.errors, "a source in use.txt"), static_cast<size_t>(1));
        CHECK_EQUAL(countMessages(res.errors, "b target in use.txt"), static_cast<size_t>(1));
        if (res.errors.size() != 2)
            std::cerr << res.toString();
    }
    const Tree tree = readTree(right); //no temporary files left behind, either
    CHECK_EQUAL(tree.size(), static_cast<size_t>(3));
    CHECK_EQUAL(readFile(itemPath(right, "a source in use.txt")), std::string("old version"));
    CHECK_EQUAL(readFile(itemPath(right, "b target in use.txt")), std::string("old version"));
    CHECK_EQUAL(readFile(itemPath(right, "free.txt")),            std::string("new version"));

    CHECK_NO_ERRORS(runSync({.left = left, .right = right}));
    CHECK_TREES_EQUAL(readTree(right), readTree(left));
}


//a two-way database with file IDs that don't match anymore, as after a sync of the same folders by Linux or macOS (network share): the
//file IDs are only used to find moved files, everything else goes by name, size and time
TEST_CASE(syncWinDatabaseOtherFileIds)
{
    const Zstring left  = appendPath(testDir, "left");
    const Zstring right = appendPath(testDir, "right");
    const SyncCfg cfg{.left = left, .right = right, .syncVar = SyncVariant::twoWay};
    const Tree tree
    {
        {"keep.txt",         {Entry::Type::file, "keep", t0}},
        {"gone left.txt",    {Entry::Type::file, "gone left", t0}},
        {"sub",              {Entry::Type::folder}},
        {"sub/changed.txt",  {Entry::Type::file, "old version", t0}},
    };
    makeTree(left, tree);
    makeFolder(right, "");
    CHECK_NO_ERRORS(runSync(cfg));

    //the same files again, but new ones for the file system
    for (const Zstring& root : {left, right})
        for (const auto& [relPath, e] : tree)
            if (e.type == Entry::Type::file)
            {
                makeFile(root, relPath + ".new", e.content, e.modTime);
                fs::remove(toPath(itemPath(root, relPath)));
                fs::rename(toPath(itemPath(root, relPath + ".new")), toPath(itemPath(root, relPath)));
            }
    CHECK(compareOnly(cfg).allEqual);

    fs::remove(toPath(itemPath(left, "gone left.txt")));
    makeFile(right, "sub/changed.txt", "new version", t0 + TIME_STEP);
    const RunResult res = runSync(cfg);
    CHECK_NO_ERRORS(res);
    CHECK_EQUAL(res.conflicts, 0);
    CHECK_EQUAL(res.opCount(SO_DELETE_RIGHT), 1);
    CHECK_EQUAL(res.opCount(SO_OVERWRITE_LEFT), 1);
    if (res.plan.size() != 2)
        std::cerr << res.toString();
    CHECK_TREES_EQUAL(readTree(left), readTree(right));
}


namespace
{
//a server that lists whatever names it likes. Everything but the listing fails (and is counted)
class HostileFileSystem : public AbstractFileSystem
{
public:
    explicit HostileFileSystem(const std::vector<std::pair<ItemType, Zstring>>& items) : items_(items) {}

    mutable std::vector<std::string> traversed; //folders
    mutable std::vector<std::string> removed;

private:
    [[noreturn]] static void fail() { throw FileError(L"HostileFileSystem: not supported"); }
    static std::string toStr(const AfsPath& path) { return utfTo<std::string>(path.value); }

    void traverseFolderRecursive(const TraverserWorkload& workload, size_t parallelOps) const override
    {
        for (auto [folderPath, cb] : workload)
        {
            traversed.push_back(toStr(folderPath));
            for (const auto& [type, name] : items_)
                switch (type)
                {
                    case ItemType::file:
                        cb->onFile({name, 1, 0, 0, false});
                        break;
                    case ItemType::folder:
                        if (std::shared_ptr<TraverserCallback> cbSub = cb->onFolder({name, false}))
                            traversed.push_back(toStr(folderPath) + '|' + utfTo<std::string>(name));
                        break;
                    case ItemType::symlink:
                        if (cb->onSymlink({name, 0}) == TraverserCallback::HandleLink::follow)
                            cb->onFile({name, 1, 0, 0, true});
                        break;
                }
        }
    }
    std::optional<ItemType> getItemTypeIfExists(const AfsPath&) const override { return ItemType::folder; }
    ItemType getItemType(const AfsPath&) const override { return ItemType::folder; }
    void removeFilePlain   (const AfsPath& path) const override { removed.push_back(toStr(path)); }
    void removeSymlinkPlain(const AfsPath& path) const override { removed.push_back(toStr(path)); }
    void removeFolderPlain (const AfsPath& path) const override { removed.push_back(toStr(path)); }
    void removeFolderIfExistsRecursion(const AfsPath& path, const std::function<void(const std::wstring&)>& onFile,
                                       const std::function<void(const std::wstring&)>& onSymlink, const std::function<void(const std::wstring&)>& onFolder) const override
    {
        AbstractFileSystem::removeFolderIfExistsRecursion(path, onFile, onSymlink, onFolder); //the default implementation, as all file systems do
    }
    std::wstring getDisplayPath(const AfsPath& path) const override { return L"hostile:" + utfTo<std::wstring>(path.value); }

    Zstring getInitPathPhrase(const AfsPath&) const override { return "hostile:"; }
    std::vector<Zstring> getPathPhraseAliases(const AfsPath&) const override { return {}; }
    bool isNullFileSystem() const override { return false; }
    std::weak_ordering compareDeviceSameAfsType(const AbstractFileSystem&) const override { return std::weak_ordering::equivalent; }
    void createFolderPlain(const AfsPath&) const override { fail(); }
    AbstractPath getSymlinkResolvedPath(const AfsPath&) const override { fail(); }
    bool equalSymlinkContentForSameAfsType(const AfsPath&, const AbstractPath&) const override { fail(); }
    std::unique_ptr<InputStream> getInputStream(const AfsPath&) const override { fail(); }
    std::unique_ptr<OutputStreamImpl> getOutputStream(const AfsPath&, std::optional<uint64_t>, std::optional<time_t>) const override { fail(); }
    bool supportsPermissions(const AfsPath&) const override { return false; }
    void moveAndRenameItemForSameAfsType(const AfsPath&, const AbstractPath&) const override { fail(); }
    FileCopyResult copyFileForSameAfsType(const AfsPath&, const StreamAttributes&, const AbstractPath&, bool, const IoCallback&) const override { fail(); }
    void copyNewFolderForSameAfsType(const AfsPath&, const AbstractPath&, bool) const override { fail(); }
    void copySymlinkForSameAfsType(const AfsPath&, const AbstractPath&, bool) const override { fail(); }
    FileIconHolder getFileIcon(const AfsPath&, int) const override { fail(); }
    ImageHolder getThumbnailImage(const AfsPath&, int) const override { fail(); }
    void authenticateAccess(const RequestPasswordFun&) const override {}
    bool hasNativeTransactionalCopy() const override { return false; }
    int64_t getFreeDiskSpace(const AfsPath&) const override { return -1; }
    std::unique_ptr<RecycleSession> createRecyclerSession(const AfsPath&) const override { fail(); }
    void moveToRecycleBin(const AfsPath&) const override { fail(); }

    const std::vector<std::pair<ItemType, Zstring>> items_;
};


struct ItemCollector : public AFS::TraverserCallback
{
    explicit ItemCollector(bool withSubFolders) : withSubFolders_(withSubFolders) {}

    void       onFile   (const AFS::FileInfo&    fi) override { names.push_back(utfTo<std::string>(fi.itemName)); }
    HandleLink onSymlink(const AFS::SymlinkInfo& si) override { return HandleLink::follow; }
    std::shared_ptr<TraverserCallback> onFolder(const AFS::FolderInfo& fi) override
    {
        names.push_back(utfTo<std::string>(fi.itemName));
        return withSubFolders_ ? std::make_shared<ItemCollector>(false) : nullptr;
    }
    HandleError reportDirError (const ErrorInfo&) override { errors.push_back("folder error"); return HandleError::ignore; }
    HandleError reportItemError(const ErrorInfo& errorInfo, const Zstring& itemName) override
    {
        if (errorInfo.retryNumber == 0)
            return HandleError::retry;
        errors.push_back(utfTo<std::string>(errorInfo.msg));
        return HandleError::ignore;
    }
    std::vector<std::string> names;
    std::vector<std::string> errors;

private:
    const bool withSubFolders_;
};
}


//item names that are paths or alternate data streams on Windows must not reach the engine or the file system, whatever file system lists them
TEST_CASE(syncWinUnsafeItemNames)
{
    using ItemType = AFS::ItemType;
    const std::vector<Zstring> unsafeNames{"..", ".", "", "a\\b", "..\\..\\x", "\\x", "x\\", "a/b", "../x", Zstring("a\0b", 3)};
    const std::vector<Zstring> safeNames{"file.txt", "..file", "file..", "...", "a:b", "sub folder", " "}; //"a:b" is refused when it is created: below

    std::vector<std::pair<ItemType, Zstring>> safeItems;
    std::vector<std::pair<ItemType, Zstring>> allItems;
    for (const ItemType type : {ItemType::file, ItemType::folder, ItemType::symlink})
    {
        for (const Zstring& name : safeNames)
        {
            safeItems.emplace_back(type, name);
            allItems .emplace_back(type, name);
        }
        for (const Zstring& name : unsafeNames)
            allItems.emplace_back(type, name);
    }

    const auto hostileFs = makeSharedRef<HostileFileSystem>(allItems);
    const AfsDevice device = hostileFs;
    const AbstractPath hostileFolder(device, AfsPath("base"));

    auto collector = std::make_shared<ItemCollector>(true /*withSubFolders*/);
    AFS::traverseFolderRecursive(device, {{hostileFolder.afsPath, collector}}, 1 /*parallelOps*/);
    CHECK_EQUAL(collector->names .size(), 3 * safeNames.size());
    CHECK_EQUAL(collector->errors.size(), 3 * unsafeNames.size());
    CHECK_EQUAL(hostileFs.ref().traversed.size(), 1 + safeNames.size()); //no unsafe folder is entered
    for (const std::string& name : collector->names)
        CHECK(std::find(safeNames.begin(), safeNames.end(), Zstring(name)) != safeNames.end());
    CHECK(contains(collector->errors[0], "hostile:base"));

    //deleting a folder with such an item: an error before anything is deleted
    CHECK_THROWS(FileError, AFS::traverseFolder(hostileFolder, nullptr, nullptr, nullptr));
    CHECK_THROWS(FileError, AFS::removeFolderIfExistsRecursion(hostileFolder, nullptr, nullptr, nullptr));
    CHECK(hostileFs.ref().removed.empty());

    CHECK_NO_THROW(AFS::traverseFolder(AbstractPath(makeSharedRef<HostileFileSystem>(safeItems), AfsPath("base")), nullptr, nullptr, nullptr));

    writeFile(appendPath(testDir, "file.txt"), "x");
    const AbstractPath folderPath = createItemPathNative(testDir);
    const AbstractPath filePath   = AFS::appendRelPath(folderPath, "file.txt");
    const AbstractPath streamPath = AFS::appendRelPath(folderPath, "file.txt:stream");
    CHECK_THROWS(FileError, AFS::createFolderPlain(streamPath));
    CHECK_THROWS(FileError, AFS::getOutputStream(streamPath, std::nullopt /*streamSize*/, std::nullopt /*modTime*/));
    CHECK_THROWS(FileError, AFS::moveAndRenameItem(filePath, streamPath));
    CHECK_EQUAL(readFile(appendPath(testDir, "file.txt")), std::string("x"));
    CHECK(::GetFileAttributesW(toWinApiPath(appendPath(testDir, "file.txt:stream")).c_str()) == INVALID_FILE_ATTRIBUTES);
}


//a lock file that nobody owns anymore: waits until no life signs are seen for 12 seconds, then goes on
TEST_CASE(syncWinAbandonedLock)
{
    const Zstring left  = appendPath(testDir, "left");
    const Zstring right = appendPath(testDir, "right");
    makeFile(left, "file.txt", "x", t0);
    makeFolder(right, "");
    writeFile(itemPath(right, "sync.ffs_lock"), "abandoned");

    CHECK_NO_ERRORS(runSync({.left = left, .right = right}));
    CHECK(!pathExists(itemPath(right, "sync.ffs_lock")));
    CHECK_TREES_EQUAL(readTree(right), readTree(left));
}


SANDBOX_TEST_CASE(syncWinRecycleBin)
{
    if (wineLacks("the recycle bin (IFileOperation)"))
        return;

    const Zstring left  = appendPath(testDir, "left");
    const Zstring right = appendPath(testDir, "right");
    const std::string goneFile    = uniqueName("gone.txt");
    const std::string goneFolder  = uniqueName("gone folder");
    const std::string changedFile = uniqueName("changed.txt");
    makeFile(left,  changedFile, "new version", t0 + TIME_STEP);
    makeFile(right, changedFile, "old version", t0);
    makeFile(right, goneFile, "deleted file", t0);
    makeFile(right, goneFolder + "/inside.txt", "inside deleted folder", t0);

    CHECK_NO_ERRORS(runSync({.left = left, .right = right, .deletion = DeletionVariant::recycler}));
    CHECK_TREES_EQUAL(readTree(right), readTree(left));

    //"$I<id>" has the original path (UTF-16), "$R<id>" is the item. Look only at those of this test, and delete them
    std::map<std::string, fs::path> recycled; //original name => item
    const fs::path recycleBin = toPath(Zstring(1, testDir[0]) + ":\\$Recycle.Bin");
    for (const fs::directory_entry& userBin : fs::directory_iterator(recycleBin, fs::directory_options::skip_permission_denied))
    {
        std::error_code ec;
        for (auto it = fs::directory_iterator(userBin.path(), ec); !ec && it != fs::directory_iterator(); it.increment(ec))
            if (const std::wstring name = it->path().filename().wstring(); startsWith(name, L"$I"))
            {
                std::ifstream in(it->path(), std::ios::binary);
                const std::string info((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                in.close();
                for (const std::string& itemName : {goneFile, goneFolder, changedFile})
                {
                    const std::wstring itemNameW = utfTo<std::wstring>(itemName);
                    if (contains(info, std::string(reinterpret_cast<const char*>(itemNameW.c_str()), itemNameW.size() * sizeof(wchar_t))))
                    {
                        recycled[itemName] = userBin.path() / (L"$R" + name.substr(2));
                        fs::remove(it->path());
                        break;
                    }
                }
            }
    }
    CHECK_EQUAL(recycled.size(), static_cast<size_t>(3));
    if (recycled.size() == 3)
    {
        CHECK_EQUAL(readFile(toZ(recycled[goneFile])),    std::string("deleted file"));
        CHECK_EQUAL(readFile(toZ(recycled[changedFile])), std::string("old version")); //the overwritten version, too
        CHECK_EQUAL(readFile(toZ(recycled[goneFolder] / "inside.txt")), std::string("inside deleted folder"));
    }
    for (const auto& [itemName, path] : recycled)
        fs::remove_all(path);

    //network share: no recycle bin. A warning, then deleted permanently: the engine's rule on every platform
    const Zstring share = "\\\\localhost\\" + Zstring(1, testDir[0]) + '$' + Zstring(testDir.begin() + 2, testDir.end());
    if (!pathExists(share))
        std::cout << "   no access to " << toPrintable(share) << ": test without network share" << std::endl;
    else
    {
        makeFile(right, goneFile, "deleted file", t0);
        const RunResult res = runSync({.left = appendPath(share, "left"), .right = appendPath(share, "right"), .deletion = DeletionVariant::recycler});
        CHECK_NO_ERRORS(res);
        CHECK(countMessages(res.warnings, "recycle bin") > 0);
        CHECK_TREES_EQUAL(readTree(right), readTree(left));
    }
}


//an item larger than the recycle bin: an error, and the item stays. Changes the user's setting for a moment: only on a throwaway machine
SANDBOX_TEST_CASE(syncWinRecycleBinTooSmall)
{
    if (const char* allowed = std::getenv("ZEN_TEST_VHD"); !allowed || std::string(allowed) != "1")
    {
        std::cout << "   SKIPPED: changes the size of the recycle bin (ZEN_TEST_VHD=1 is not set)" << std::endl;
        return;
    }
    std::wstring volumeName(100, L'\0');
    CHECK(::GetVolumeNameForVolumeMountPointW((utfTo<std::wstring>(Zstring(1, testDir[0])) + L":\\").c_str(), volumeName.data(), static_cast<DWORD>(volumeName.size())));
    const std::wstring key = LR"(Software\Microsoft\Windows\CurrentVersion\Explorer\BitBucket\Volume\{)" +
                             afterFirst<std::wstring>(beforeFirst<std::wstring>(volumeName, L'}', IfNotFoundReturn::none), L'{', IfNotFoundReturn::none) + L'}';
    DWORD sizeBefore = 0;
    DWORD bufSize = sizeof(sizeBefore);
    const bool existedBefore = ::RegGetValueW(HKEY_CURRENT_USER, key.c_str(), L"MaxCapacity", RRF_RT_REG_DWORD, nullptr, &sizeBefore, &bufSize) == ERROR_SUCCESS;
    const DWORD oneMegaByte = 1;
    CHECK(::RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), L"MaxCapacity", REG_DWORD, &oneMegaByte, sizeof(oneMegaByte)) == ERROR_SUCCESS);
    ZEN_ON_SCOPE_EXIT(if (existedBefore) ::RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), L"MaxCapacity", REG_DWORD, &sizeBefore, sizeof(sizeBefore));
                      else ::RegDeleteKeyValueW(HKEY_CURRENT_USER, key.c_str(), L"MaxCapacity"););

    const Zstring left  = appendPath(testDir, "left");
    const Zstring right = appendPath(testDir, "right");
    makeFile(left, "new.txt", "x", t0);
    makeFile(right, "large.bin", std::string(3 * 1024 * 1024, 'x'), t0);

    const RunResult res = runSync({.left = left, .right = right, .deletion = DeletionVariant::recycler, .autoRetryCount = 1});
    CHECK_EQUAL(res.errors.size(), static_cast<size_t>(1));
    CHECK_EQUAL(countMessages(res.errors, "too large for the recycle bin"), static_cast<size_t>(1));
    CHECK(res.warnings.empty()); //no "deleted permanently instead"
    CHECK(res.extraErrors.empty());
    CHECK(pathExists(itemPath(right, "large.bin")));
    CHECK(pathExists(itemPath(right, "new.txt"))); //the rest is done
}


TEST_CASE(syncWinIcons)
{
    if (wineLacks("icons and thumbnails of the shell"))
        return;

    const Zstring filePath = appendPath(testDir, "text.txt");
    writeFile(filePath, "x");
    CHECK_NO_THROW(CHECK(static_cast<bool>(AFS::getFileIcon(createItemPathNative(filePath), 32)))); //throw FileError
    CHECK_THROWS(FileError, AFS::getFileIcon(createItemPathNative(appendPath(testDir, "missing")), 32));

    //with or without a version for 256 pixels: the icon fills its image, it is not a small one in a corner
    for (const Zstring name : {"a.txt", "a.exe", "a.unknown-type", "a.zip", "a.dll"})
        for (const int size : {16, 32, 48, 96, 256})
        {
            FileIconHolder icon = getIconByTemplatePath(name, size); //throw SysError
            CHECK(static_cast<bool>(icon));
            ImageHolder& img = icon.image;
            int right = 0, bottom = 0;
            for (int y = 0; y < img.getHeight(); ++y)
                for (int x = 0; x < img.getWidth(); ++x)
                    if (img.getAlpha()[y * img.getWidth() + x] != 0)
                    {
                        right  = std::max(right,  x + 1);
                        bottom = std::max(bottom, y + 1);
                    }
            const bool filled = right * 10 >= img.getWidth() * 6 && bottom * 10 >= img.getHeight() * 6;
            CHECK(filled);
            if (!filled || size == 96)
                std::cout << "   " << toPrintable(name) << ", " << size << ": image " << img.getWidth() << ", visible " << right << 'x' << bottom << std::endl;
        }
    CHECK_THROWS(FileError, AFS::getThumbnailImage(createItemPathNative(appendPath(testDir, "missing")), 128));
}


//command lines of the user with names of files: what a program gets must be the name, whatever it is, and never a second command
TEST_CASE(syncWinCommandTemplates)
{
    const Zstring exeDir = appendPath(testDir, "a & b");
    makeFolder(exeDir, "");
    const Zstring exePath = appendPath(exeDir, "print args.exe");
    std::filesystem::copy_file(toPath(getProcessPath()), toPath(exePath)); //throw FileError
    const Zstring run = escapeCommandArg(exePath) + " --print-args ";

    auto getArgs = [](const Zstring& cmdLine) //throw SysError
    {
        const auto& [exitCode, output] = consoleExecute(cmdLine, std::nullopt /*timeoutMs*/); //throw SysError
        CHECK_EQUAL(exitCode, 0);
        std::vector<Zstring> args;
        split(output, '\n', [&](ZstringView line)
        {
            line = trimCpy(line);
            if (line.empty())
                return;
            if (!startsWith(line, "ARG "))
                return args.push_back("OTHER OUTPUT: " + Zstring(line)); //another command was run
            Zstring arg;
            for (size_t i = 4; i + 1 < line.size(); i += 2)
                arg += static_cast<char>(std::stoi(std::string(line.data() + i, 2), nullptr, 16));
            args.push_back(arg);
        });
        return args;
    };

    const std::vector<Zstring> names
    {
        "simple.txt", "with blank.txt", "a&echo INJECTED&.txt", "a & echo INJECTED", "%item_name%", "%item_path%", "%PATH%", "100%", "%change_path%",
        "a^b", "a^&echo INJECTED", "(a) | b", "!PATH!", "it's, a; b=c", "--option value", "Ünïcödé 名前", "ends with \\", "C:\\", "a%", "x%&echo INJECTED&%y", "%&echo INJECTED",
    };
    using Macros = std::vector<CommandMacro>;
    ZEN_ON_SCOPE_EXIT(::SetEnvironmentVariableW(L"change_path", nullptr));
    const bool skipPercent = wineLacks("arguments with % through cmd.exe (Wine's cmd.exe keeps ^ before %)");
    for (const Zstring& name : names)
    {
        if (skipPercent && contains(name, '%'))
            continue;
        const Zstring path = "C:\\some folder\\" + name;
        const Macros macros{{"%item_path%", {path}}, {"%item_name%", {name}}, {"%item_names%", {name, "second & last"}}};
        CHECK(::SetEnvironmentVariableW(L"change_path", utfTo<std::wstring>(path).c_str())); //as RealTimeSync does for the programs it starts

        using Args = std::vector<Zstring>;
        const std::vector<std::pair<Zstring /*template*/, Args /*expected*/>> templates
        {
            {"%item_path%",                        {path}},
            {"\"%item_path%\"",                    {path}},
            {"%ITEM_Path%",                        {path}}, //cmd.exe ignores case, too
            {"--file=%item_path%",                 {"--file=" + path}},
            {"C:\\base\\%item_name%",              {"C:\\base\\" + name}}, //a backslash before the quote
            {"\"in quotes\" %item_name% \"x y\"",  {"in quotes", name, "x y"}},
            {"%item_path% \"%item_name%\" end",    {path, name, "end"}},
            {"50% %item_name% 50%",                {"50%", name, "50%"}},
            {"%item_names%",                       {name, "second & last"}},
            {"a^&b %item_name%",                   {"a&b", name}}, //the template's own caret
            {"%item_name%%item_path%",             {name + path}}, //quotes that touch each other
            {"\"pre fix\"%item_name%",             {"pre fix" + name}},
            {"%item_name%\".b ak\"",               {name + ".b ak"}},
            {"\"%item_name%\"\"%item_path%\"",     {name + path}},
            {"\"%item_names%\"",                   {name, "second & last"}},
            {"--first %change_path% last",         {"--first", path, "last"}}, //from the environment, see below
        };
        for (const auto& [templ, expected] : templates)
        {
            const Args received = getArgs(expandCommandTemplate(run + templ, macros)); //throw SysError
            CHECK(received == expected);
            if (received != expected)
            {
                std::cerr << "      template: " << toPrintable(templ) << ", name: " << toPrintable(name) << "\n      received:";
                for (const Zstring& arg : received)
                    std::cerr << " [" << toPrintable(arg) << ']';
                std::cerr << std::endl;
            }
        }
    }

    //the console of MANUAL.md, "Open a console in the folder": /D takes the folder, also a drive root and one with special characters
    if (!wineLacks("start /D with quotation marks (Wine's start.exe)"))
        for (const Zstring& folderPath : {Zstring("C:\\"), exeDir})
        {
            const auto& [exitCode, output] = consoleExecute(expandCommandTemplate("start \"\" /D %parent_path% /b /wait " + escapeCommandArg(exePath) + " --print-cwd", //throw SysError
                                                                                  {{"%parent_path%", {folderPath}}}), 10'000 /*timeoutMs*/); //throw SysError, SysErrorTimeOut
            CHECK_EQUAL(exitCode, 0);
            CHECK_EQUAL(trimCpy(output), folderPath);
        }

    //a batch file that passes its argument on, as %1 and as MANUAL.md shows it: "%~1"
    const Zstring batchPath = appendPath(exeDir, "pass on.cmd");
    makeFile(exeDir, "pass on.cmd", "@\"%~dp0print args.exe\" --print-args %1 \"%~1\"\r\n", t0);
    for (const Zstring& name : names)
        if (!skipPercent || !contains(name, '%'))
        {
            const std::vector<Zstring> received = getArgs(expandCommandTemplate(escapeCommandArg(batchPath) + " %item_name%", {{"%item_name%", {name}}})); //throw SysError
            const std::vector<Zstring> expected{name, name};
            CHECK(received == expected);
            if (received != expected)
            {
                std::cerr << "      batch file, name: " << toPrintable(name) << "\n      received:";
                for (const Zstring& arg : received)
                    std::cerr << " [" << toPrintable(arg) << ']';
                std::cerr << std::endl;
            }
        }

    //cmd.exe starts a second cmd.exe for each side of a pipe: the name must survive that, too
    for (const Zstring& name : names)
        if (!skipPercent || !contains(name, '%'))
        {
            const Macros macros{{"%item_name%", {name}}};
            for (const Zstring templ : {"echo %item_name%| " + escapeCommandArg(exePath) + " --copy-input", "(echo %item_name%)| " + escapeCommandArg(exePath) + " --copy-input"})
            {
                const auto& [exitCode, output] = consoleExecute(expandCommandTemplate(templ, macros), std::nullopt /*timeoutMs*/); //throw SysError
                Zstring line = trimCpy(output);
                CHECK(!contains(line, '\n')); //a second line: the output of another command
                if (std::all_of(name.begin(), name.end(), [](const char c) { return static_cast<unsigned char>(c) < 128 && c != '%'; })) //else: code page; quotes around %
                {
                    trim(line, TrimSide::both, [](const char c) { return c == '"'; });
                    Zstring nameCmp = name;
                    trim(nameCmp, TrimSide::right, [](const char c) { return c == '\\'; });
                    trim(line,    TrimSide::right, [](const char c) { return c == '\\'; });
                    CHECK_EQUAL(line, nameCmp);
                }
            }
        }

    //refused: the name could become part of a command, or cmd.exe would insert it itself
    const Macros macros{{"%item_path%", {"C:\\a&calc&.txt"}}, {"%change_path%", {"C:\\a&calc&.txt"}}};
    for (const Zstring templ : {"tool \"--file=%item_path%\"", "tool \"%item_path% x\"", "tool \"x %item_path%\"", "tool ^%item_path%", "tool \\\"%item_path%\\\"",
                                "tool \"a\"\"%item_path% \"", "tool %change_path:~0,3%", "tool %CHANGE_PATH:a=b%"})
        CHECK_THROWS(SysError, expandCommandTemplate(templ, macros));

    //a program that reads its command line as a command once more is refused, wherever it stands
    const std::vector<Zstring> refused
    {
        "cmd /c %item_path%", "cmd /c \"%item_path%\"", "CMD.exe /S /C %item_path%", "cmd/c %item_path%", "cmd /c%item_path%", "%ComSpec% /c %item_path%", "%ComSpec:~0,-4% /c %item_path%",
        "\"%ComSpec%\" /d /k %item_path%", "\"C:\\Windows\\cmd.exe\" /c \"tool x\" %item_path%", "cmd /c\"tool\" %item_path%", "cmd /c ^\"tool\" %item_path%",
        "cmd /c echo ^\" %item_path%", "cmd >log.txt /c %item_path%", "cmd 2>&1 /c %item_path%", "start \"\" cmd /c %item_path%", "c^md /c %item_path%", "c\"m\"d /c %item_path%",
        "call cmd,/c,%item_path%", "echo a & cmd /r %item_path%", "cmd /c %change_path%", "cmd /c type %item_path%", "@cmd /c %item_path%", "@@cmd /c %item_path%", "(cmd /c %item_path%)",
        "cmd /c \"C:\\my tool.exe\" /opt=(x) %item_path%", "if exist x (cmd /c %item_path%)", "if exist x y else cmd /c %item_path%", "tool.exe \"cmd /c type\" %item_path%", "cmd. /c %item_path%",
        "C:/Windows/System32/cmd.exe /c %item_path%", "a&cmd /c %item_path%", "a|cmd /c %item_path%", "a&&@cmd.exe/c %item_path%", "notepad %item_path% & cmd /c echo done",
        "start cmd.exe /k cd /D %item_path%",

        "powershell -Command type %item_path%", "powershell type %item_path%", "powershell.exe -NoProfile -c %item_path%", "pwsh -c %item_path%", "@powershell -c type %item_path%",
        "powershell -Command (Get-Item %item_path%).Length", "powershell -Command Set-Clipboard (Split-Path %item_path%)", "powershell %item_path%",
        "powershell -Command Get-ChildItem -Recurse -File %item_path%", "powershell Get-ChildItem -File %item_path%", "powershell -NoProfile (x) -File a.ps1 %item_path%",
        "powershell -EncodedCommand AAAA -File a.ps1 %item_path%", "powershell -e AAAA -File a.ps1 %item_path%", "powershell -File - %item_path%", "powershell -File %item_path%",
        "powershell -f a.ps1 %item_path%", "powershell -File;x a.ps1 %item_path%", "powershell -File & a.ps1 %item_path%", "powershell -ExecutionPolicy %item_name% -File a.ps1",
        "powershell -WorkingDirectory C:\\ -c x -File a.ps1 %item_path%", "\"C:\\Program Files\\PowerShell\\7\\pwsh.exe\" -c %item_path%",

        "start \"\" \"C:\\my scripts\\a.cmd\" %item_path%", "start \"title\" /wait /D C:\\x \"C:\\my scripts\\a\" x %item_path%", "start \"\" /b \"C:\\my scripts\\a.cmd\" (x) %item_path%",
        "start /b \"C:\\my scripts\\a.cmd\" tool.exe %item_path%", "start tool %item_path%", "@start/b tool.bat %item_path%", "start \"\" /D %parent_path% a.cmd %item_path%",
        "start \"\" %item_path% %item_path%", "start \"\" %item_path% x", "if exist x (start a.cmd %item_path%)",

        "for /f %i in ('\"tool\" %item_path%') do echo %i", "if exist x (for /f %i in ('\"C:\\t\\tool.exe\" %item_path%') do echo %i)", "FOR /F \"tokens=1\" %i in ('type %item_path%') do echo %i",
        "for %i in (%item_path%) do echo %~i| clip",

        "call a.cmd %item_path%", "@call a.cmd %item_path%", "wscript a.vbs %item_path%", "cscript //nologo a.js %item_path%", "mshta %item_path%", "forfiles /p %parent_path%", "bash -c %item_path%",
        "\"C:\\Program Files\\Git\\bin\\bash.exe\" -c ls %item_path%", "C:\\tools\\sh.exe -c ls %item_path%", "wsl ls %item_path%", "ssh host ls %item_path%", "wt -d %parent_path%",
        "runas /user:x tool.exe %item_path%", "schtasks /create /tr x %item_path%",

        "\"C:/Program Files/Git/bin/bash.exe\" -c %item_path%", "\"C:/Program Files/PowerShell/7/pwsh.exe\" -Command Get-Item %item_path%", //paths with slashes
        "C:\\cygwin64\\bin\\mintty.exe /bin/bash -lc %item_path%", "C:\\cygwin64\\bin\\env.exe /usr/bin/bash -c %item_path%", "tool.exe /usr/bin/bash -c %item_path%",
        "\"/Windows/System32/cmd.exe\" /c type %item_path%",
        "powershell/c -File a.ps1 %item_path%", "\"powershell -c\" -File a.ps1 %item_path%", "POWERS~1.EXE -c %item_path%",

        "echo %CMDCMDLINE% %item_path%", "echo %cmdcmdline:~0,1% %item_path%", "%__APPDIR__%cmd.exe /c type %item_path%", "%__APPDIR__%tool.exe %item_path%", //only cmd.exe knows them
        "set x=%item_path%& echo a| (echo %x:~1,20%)", "echo %undefined:a=b% %item_path%", "echo %PATH:~0,3% %item_path%",

        "start \"\" %item_paths%", "start \"\" /max %local_paths%", "start \"%item_paths%\"", "start \"\" /D %parent_paths%", "start %item_names%", //the second item would be an argument of the first
        "start /wait \"x.exe\" a.cmd %item_path%", "start /b \"title\" tool.exe %item_path%", //title or program?

        "pwsh-preview -c %item_path%", "git-bash -c %item_path%", "fish -c %item_path%", "csh -c %item_path%", "tcsh -c %item_path%", "zsh -c %item_path%", "ubuntu run %item_path%",
        "ubuntu2404.exe run %item_path%", "debian run %item_path%", "kali run %item_path%", "opensuse-leap-15.6 run %item_path%", "adb shell %item_path%", "sudo tool %item_path%", "gsudo tool %item_path%",
        "mintty -e %item_path%", "env tool %item_path%", "busybox sh %item_path%", "conhost tool %item_path%", "psexec tool %item_path%", "psexec64.exe tool %item_path%",
        "pwsh-preview.cmd -c %item_path%", "\"C:\\Program Files\\x\\pwsh-preview.cmd\" -c %item_path%", "ssh.bat x %item_path%",
        "C:\\Git\\bash -c %item_path%", "C:/Git/bash -c %item_path%", "echo a & C:\\Git\\bash -c %item_path%", "if exist x C:\\Git\\usr\\bin\\bash -c %item_path%", //without extension
        "if exist x cmd/c\"C:\\x.exe\" %item_path%", "tool.exe \"C:\\Git\\bin\\bash -c ls\" %item_path%", "tool.exe \"C:\\Windows\\cmd.exe /c type\" %item_path%", "robocopy %item_path% env /mir",

        //in any folder, whatever is before it
        "if exist C:\\x C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell -Command Remove-Item %item_path%", ">log.txt C:\\Windows\\System32\\OpenSSH\\ssh host %item_path%",
        "tool.exe \"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell -c type\" %item_path%", "if a==b C:\\tools\\cmd /c %item_path%", "if exist x (echo y) else C:\\tools\\ssh host %item_path%",
        "2>log.txt C:\\Git\\git-bash -c %item_path%", "tool.exe \"C:\\Program Files\\PowerShell\\7\\pwsh\" -c %item_path%", "tool.exe C:\\tools\\zsh -c %item_path%", "C:\\tools\\cmd/c %item_path%",
        "tool.exe C:\\tools\\powershell/c %item_path%", "tool.exe C:/tools/ssh host %item_path%", "robocopy %item_path% \"D:\\my cmd\\ssh\" /mir", "robocopy %item_path% D:\\scripts\\powershell /mir",
        "\"C:/Program Files/PowerShell/7/pwsh\"/c Remove-Item %item_path%", "\"C:/tools/cmd\"/c type %item_path%", "@\"C:/tools/cmd\"/c type %item_path%", "\"C:/tools/cmd/c\" type %item_path%",
        "C:/tools/cmd/s/c type %item_path%", "tool.exe \"C:/tools/cmd/c type\" %item_path%", "\"C:/tools/bash\"/x.y %item_path%", "C:/tools/\"cmd\"/c type %item_path%",
        "tool.exe \"cd x&&powershell -c type\" %item_path%", "tool.exe \"cd x&cmd /c type\" %item_path%", "tool.exe \"(cmd /c type)\" %item_path%", "tool.exe \"type x|ssh host\" %item_path%",
        "tool.exe \"cd x && env tool\" %item_path%", "tool.exe \"cd x&&C:\\t\\env tool\" %item_path%", "tool.exe \"cd x&&C:\\my t\\env tool\" %item_path%", "tool.exe \"(C:\\t\\env tool)\" %item_path%",
        "tool.exe \"cd x&&@powershell -c type\" %item_path%", "tool.exe \"cd x&&'powershell' -c type\" %item_path%", "tool.exe \"cd x && `cmd /c type`\" %item_path%",
        "\"C:/Program Files/PowerShell/7/\"pwsh/command Remove-Item %item_path%", "\"C:/tools/\"cmd/v:on/c type %item_path%", "\"C:/tools/\"cmd/c\"type\" %item_path%", "\"C:/tools/cm\"d/v:on/c type %item_path%",
        "C:/tools/cmd/v:on/c type %item_path%", "C:/tools/cmd/e:on/c type %item_path%", "C:/tools/cmd/t:0a/c type %item_path%", "C:/tools/cmd/ctype %item_path%", "C:/tools/pwsh/command type %item_path%",
        "\"C:/tools/\"cmd/cC:/x.exe %item_path%", "\"C:/Git/\"bash/x.y -c %item_path%", "\"C:/tools/\"env/x.y tool %item_path%", "C:/tools/cmd^/v:on/c type %item_path%",
        //harmless folders, refused as well: MANUAL.md
        "robocopy %item_path% \"D:\\Backup (ssh)\" /mir", "robocopy %item_path% \"D:\\Photos (fish)\"", "robocopy %item_path% \"D:\\iso (ubuntu-24.04)\"", "\"C:\\Program Files (x86)\\Git (ssh)\\tool.exe\" %item_path%",
        "\"C:\\Program Files\\My SSH Client\\client.exe\" %item_path%", "@ C:\\tools\\cmd /c %item_path%",
        //the names of everyday folders, where they could be programs
        "@ C:\\tools\\env tool %item_path%", "@ @ C:\\tools\\env tool %item_path%", "\"\" C:\\tools\\env tool %item_path%", "\"C:/tools/env\"/x tool %item_path%",
        "if exist x C:\\tools\\env tool %item_path%", "if a==b C:\\tools\\fish -c %item_path%", "if exist x (echo y) else C:\\tools\\env tool %item_path%", ">log.txt C:\\tools\\env tool %item_path%",
        "2>log.txt C:\\tools\\env tool %item_path%", "2>&1 C:\\tools\\env tool %item_path%", "echo a&C:\\tools\\debian run %item_path%", "(C:\\tools\\ubuntu run %item_path%)", "@if exist x C:\\tools\\env tool %item_path%",
        "tool.exe C:\\cygwin64\\bin\\env bash %item_path%", "tool.exe C:\\Users\\x\\AppData\\Local\\Microsoft\\WindowsApps\\ubuntu run %item_path%", "tool.exe C:\\tools\\env.exe bash %item_path%",
        "tool.exe D:\\iso\\ubuntu2404.exe run %item_path%", "tool.exe /usr/local/env bash %item_path%", "tool.exe fish -c %item_path%",
        "echo backup for %item_path%", //harmless, but refused as well: MANUAL.md
    };
    Macros macrosRef = macros;
    macrosRef.push_back({"%parent_path%", {"C:\\a&calc&"}});
    for (const char* macroName : {"%item_name%", "%item_paths%", "%local_paths%", "%item_names%", "%parent_paths%"})
        macrosRef.push_back({macroName, {}});
    for (const Zstring& templ : refused)
        for (const Zstring& value : {Zstring("C:\\a&calc&.txt"), Zstring("simple")}) //by the template alone: no surprise with a later file
        {
            for (CommandMacro& macro : macrosRef)
                macro.values = {value};
            bool accepted = true;
            try { expandCommandTemplate(templ, macrosRef); /*throw SysError*/ }
            catch (const SysError&) { accepted = false; }
            CHECK(!accepted);
            if (accepted)
                std::cerr << "      not refused: " << toPrintable(templ) << std::endl;
        }

    //nothing of this kind: accepted, first all Windows examples of MANUAL.md
    auto checkAccepted = [&](const Zstring& templ, const Zstring& expected, const Zstring& value = "C:\\a&b\\cmd")
    {
        const Zstring quoted = "\"" + value + "\"";
        const Macros m{{"%item_path%", {value}}, {"%local_path%", {value}}, {"%local_path2%", {value}}, {"%local_paths%", {value, value}}, {"%parent_path%", {value}},
                       {"%change_path%", {value}}, {"%change_action%", {"create"}}};
        try
        {
            const Zstring received = expandCommandTemplate(templ, m); //throw SysError
            CHECK_EQUAL(received, replaceCpy(expected, "@@", quoted));
        }
        catch (const SysError& e)
        {
            CHECK(!"accepted");
            std::cerr << "      refused: " << toPrintable(templ) << ": " << utfTo<std::string>(e.toString()) << std::endl;
        }
    };
    checkAccepted("\"C:\\Program Files (x86)\\WinMerge\\WinMergeU.exe\" %local_path% %local_path2%", "\"C:\\Program Files (x86)\\WinMerge\\WinMergeU.exe\" @@ @@");
    checkAccepted("explorer.exe /select, %local_path% & exit 0", "explorer.exe /select, @@ & exit 0");
    checkAccepted("start \"\" /D %parent_path%",                 "start \"\" /D @@");
    checkAccepted("echo %item_path%| clip",                      "echo @@| clip");
    checkAccepted("echo %item_path% >> \"C:\\Users\\x\\Desktop\\file_list.txt\"", "echo @@ >> \"C:\\Users\\x\\Desktop\\file_list.txt\"");
    checkAccepted("C:\\my-script.cmd %local_paths%",             "C:\\my-script.cmd @@ @@");
    checkAccepted("powershell -File C:\\my-script.ps1 %item_path%", "powershell -File C:\\my-script.ps1 @@");
    checkAccepted("echo %change_action% %change_path% >> \"C:\\log.txt\"", "echo create @@ >> \"C:\\log.txt\"");
    checkAccepted(extCommandOpenDefault.cmdLine,                 "start \"\" @@");
    checkAccepted(extCommandFileManager.cmdLine,                 "start \"\" explorer.exe /select,@@");

    checkAccepted("cmdline.exe %item_path%",                     "cmdline.exe @@"); //near misses
    checkAccepted("C:\\cmd\\tool.exe %item_path%",               "C:\\cmd\\tool.exe @@");
    checkAccepted("\"C:\\my cmd\\start\\tool.exe\" %item_path%", "\"C:\\my cmd\\start\\tool.exe\" @@");
    checkAccepted("C:\\bash\\sh-tool.exe /cmd /start %item_path%", "C:\\bash\\sh-tool.exe /cmd /start @@");
    checkAccepted("my-cmd.exe --cmd %item_path%",                "my-cmd.exe --cmd @@");
    checkAccepted("tool.exe %item_path%",                        "tool.exe @@", "C:\\x & cmd /c calc\\call start.cmd");
    checkAccepted("start \"\" \"C:\\my tools\\a.exe\" %item_path%",   "start \"\" \"C:\\my tools\\a.exe\" @@");
    checkAccepted("start \"title\" /wait /D \"C:\\my x\" a.exe %item_path%", "start \"title\" /wait /D \"C:\\my x\" a.exe @@");
    checkAccepted("start \"\" /max %item_path%",                 "start \"\" /max @@");
    for (const Zstring name : {"env", "fish", "debian", "ubuntu", "ubuntu-24.04", "kali", "opensuse", "opensuse-leap", "opensuse-tumbleweed", "sles", "suse-linux-enterprise", "fedora", "fedoraremix",
                               "almalinux", "oraclelinux"}) //an everyday folder with the name of such a program
        checkAccepted("robocopy %local_path% D:\\my\\" + name + " /mir", "robocopy @@ D:\\my\\" + name + " /mir");
    checkAccepted("robocopy %local_path% \"D:\\my cmd\\ubuntu backup\" /mir", "robocopy @@ \"D:\\my cmd\\ubuntu backup\" /mir");
    checkAccepted("robocopy %local_path% D:/bash/env /mir",      "robocopy @@ D:/bash/env /mir");
    checkAccepted("2>&1 >log.txt robocopy %local_path% D:\\env", "2>&1 >log.txt robocopy @@ D:\\env");
    checkAccepted("tool.exe C:\\ssh\\x.txt %item_path%",         "tool.exe C:\\ssh\\x.txt @@"); //a folder in the middle
    checkAccepted("robocopy %local_path% D:\\backup\\ssh\\. /mir", "robocopy @@ D:\\backup\\ssh\\. /mir"); //clearly a folder: MANUAL.md
    checkAccepted("robocopy %local_path% \"D:\\my backup\\ssh\\.\" /mir", "robocopy @@ \"D:\\my backup\\ssh\\.\" /mir");
    checkAccepted("robocopy %local_path% D:\\backup\\ssh\\ /mir", "robocopy @@ D:\\backup\\ssh\\ /mir");
    checkAccepted("\"C:\\Program Files (x86)\\R&D (new)\\tool.exe\" %item_path%", "\"C:\\Program Files (x86)\\R&D (new)\\tool.exe\" @@");
    checkAccepted("powershell -File C:/bash/env/my-script.ps1 %item_path%", "powershell -File C:/bash/env/my-script.ps1 @@");
    checkAccepted("powershell -File bash/my-script.ps1 %item_path%", "powershell -File bash/my-script.ps1 @@");
    checkAccepted("powershell -File C:/cmd/my-script.ps1 %item_path%", "powershell -File C:/cmd/my-script.ps1 @@");
    checkAccepted("robocopy %local_path% \"D:\\Photos (new)\\fish\"", "robocopy @@ \"D:\\Photos (new)\\fish\"");
    checkAccepted("C:/cmd/ssh/tool.exe %item_path%",             "C:/cmd/ssh/tool.exe @@");
    checkAccepted("start \"\" /b tool.exe %local_paths%",        "start \"\" /b tool.exe @@ @@");
    checkAccepted("\"C:/Program Files/x/tool.exe\" /bin %item_path%", "\"C:/Program Files/x/tool.exe\" /bin @@");
    checkAccepted("7z.exe a C:\\ubuntu-24.04.iso.7z %item_path%", "7z.exe a C:\\ubuntu-24.04.iso.7z @@");
    checkAccepted("echo 100% C:\\folder %item_path%",            "echo 100% C:\\folder @@");
    checkAccepted("echo backup of %change_path%",                "echo backup of @@");
    checkAccepted("PowerShell.exe -NoProfile -ExecutionPolicy Bypass -file \"C:\\my scripts\\a.ps1\" -Path %item_path%", "PowerShell.exe -NoProfile -ExecutionPolicy Bypass -file \"C:\\my scripts\\a.ps1\" -Path @@");
    CHECK(expandCommandTemplate("cmd /c echo no macro", macros) == "cmd /c echo no macro"); //post-sync command without the name of a file

    //a value that the user has quoted stays quoted
    CHECK(expandCommandTemplate("if \"%change_action%\"==\"delete\" echo x", {{"%change_action%", {"delete"}}}) == "if \"delete\"==\"delete\" echo x");

    CHECK_EQUAL(expandCommandTemplate("robocopy %item_path% %csidl_Resources%\\y", {{"%item_path%", {"a&b"}}}), "robocopy \"a&b\" " + expandMacros("%csidl_Resources%") + "\\y");
    for (const Zstring templ : {"robocopy %item_path% %csidl_Documnets%\\y /mir", "robocopy C:\\x %csidl_Documnets%\\y /mir", "echo %CSIDL_x", "echo \"%csidl_Resources% %csidl_%\""}) //cmd.exe would leave it as it is
        CHECK_THROWS(SysError, expandCommandTemplate(templ, macros));
    CHECK_EQUAL(expandCommandTemplate("echo %item_path%", {{"%item_path%", {"C:\\%csidl_x"}}}), "echo " + escapeCommandArg("C:\\%csidl_x")); //only in the text of the user

    //macros in the value of a variable: cmd.exe must never see %change_path%
    ::SetEnvironmentVariableW(L"FFS_TEST_VAR", L"echo %change_path%");
    ZEN_ON_SCOPE_EXIT(::SetEnvironmentVariableW(L"FFS_TEST_VAR", nullptr));
    CHECK_THROWS(SysError, expandCommandTemplate("%FFS_TEST_VAR%", macros));
    CHECK_THROWS(SysError, expandCommandTemplate("%FFS_TEST_VAR%", {})); //%change_path% is in the environment
    ::SetEnvironmentVariableW(L"FFS_TEST_VAR", L"%ComSpec%");
    CHECK_THROWS(SysError, expandCommandTemplate("%FFS_TEST_VAR% /c %item_path%", macros));

    CHECK_THROWS(SysError, expandCommandTemplate("tool %item_path%", {{"%item_path%", {"a\"&calc&\"b"}}})); //a name on a server: see escapeCommandArg()

    CHECK_EQUAL(expandCommandTemplate("no macro \"here\" ^& %other%", macros), Zstring("no macro \"here\" ^& %other%"));
    CHECK_EQUAL(expandCommandTemplate("", macros), Zstring());
}


//default commands of other versions and platforms: this build's own ones
TEST_CASE(syncWinDefaultCommands)
{
    for (const Zstring cmd : {"explorer /select, \"%name\"", "explorer /select, %name", "explorer /select, \"%local_path%\"", "explorer.exe /select, %local_path% & exit 0", "explorer.exe /select, \"%item_path%\" & exit 0",
                              "start \"\" explorer /select,%local_path%", "xdg-open \"$(dirname \"%local_path%\")\"", "xdg-open \"$(dirname %local_path%)\"", "xdg-open \"%parent_path%\"", "open -R %local_path%"})
        CHECK_EQUAL(mapDefaultCommand(cmd), extCommandFileManager.cmdLine);
    for (const Zstring cmd : {"cmd /c start \"\" \"%name\"", "\"%local_path%\"", "%item_path%", "start \"\" \"%local_path%\"", "start \"\" %item_path%", "START  \"\" \"%Item_Path%\"", "xdg-open \"%local_path%\"", "open %local_path%"})
        CHECK_EQUAL(mapDefaultCommand(cmd), extCommandOpenDefault.cmdLine);
    for (const Zstring cmd : {"", "notepad.exe %local_path%", "start \"\" notepad.exe %local_path%", "%local_path% %local_path2%", "explorer.exe %parent_path%"})
        CHECK_EQUAL(mapDefaultCommand(cmd), cmd);

    CHECK_EQUAL(mapDefaultCommand(extCommandFileManager.cmdLine), extCommandFileManager.cmdLine);
    CHECK_EQUAL(mapDefaultCommand(extCommandOpenDefault.cmdLine), extCommandOpenDefault.cmdLine);
}


//a file from a server that is about to be opened: Windows has to know that it was downloaded
TEST_CASE(syncWinTempFiles)
{
    const auto server = getMemServer("tempfiles");
    server->makeFile({"folder", "setup.exe"}, "a program", t0);

    const FileDescriptor descr{createAbstractPath("mem:tempfiles/folder/setup.exe"), {.modTime = t0, .fileSize = 9}};
    TempFileBuffer tempFiles;
    RunResult res;
    createTempFiles(tempFiles, {descr}, res);
    CHECK_NO_ERRORS(res);

    const Zstring tempPath = tempFiles.getTempPath(descr);
    CHECK(!tempPath.empty());
    CHECK_EQUAL(getFileContent(tempPath, nullptr), std::string("a program")); //throw FileError
    CHECK_EQUAL(getModTime(tempPath), t0);
    if (!wineLacks("alternate data streams"))
        CHECK_EQUAL(getFileContent(tempPath + ":Zone.Identifier", nullptr), std::string("[ZoneTransfer]\r\nZoneId=3\r\n"));
}


//a volume that is not there, an unknown macro: an error, never a folder with that name below the current one
TEST_CASE(syncWinUnresolvedPathPhrases)
{
    const Zstring left = appendPath(testDir, "left");
    makeFile(left, "file.txt", "x", t0);

    const std::filesystem::path oldFolder = std::filesystem::current_path();
    const Zstring currentFolder = appendPath(testDir, "current");
    makeFolder(currentFolder, "");
    std::filesystem::current_path(std::filesystem::path(utfTo<std::wstring>(currentFolder)));
    ZEN_ON_SCOPE_EXIT(std::filesystem::current_path(oldFolder));

    const bool volumesKnown = !wineLacks("a volume GUID for each drive (not always: Tests/zen, windowsSpecialFolders)"); //else: "It is not certain which drive has..."
    for (const Zstring phrase : {"%csidl_unknown%\\backup", "%CSIDL_x%", "[No such volume]\\folder", "[No such volume]:\\folder", "[No such volume]", "[No such volume]/folder"})
    {
        const RunResult res = runSync({.left = left, .right = phrase});
        CHECK(!res.errors.empty() || !res.warnings.empty());
        const std::string reason = !startsWith(phrase, '[') ? "special folder macro is not known" :
                                   volumesKnown ? "no local drive with the volume name \"No such volume\"" : "the volume name \"No such volume\"";
        CHECK(countMessages(res.errors, reason) > 0);
        CHECK(readTree(currentFolder).empty());
        CHECK_THROWS(FileError, AFS::createFolderIfMissingRecursion(createAbstractPath(phrase)));
        CHECK(readTree(currentFolder).empty());
        if (countMessages(res.errors, reason) == 0)
            std::cerr << "      " << toPrintable(phrase) << '\n' << res.toString();
    }
    //an ordinary folder name with such characters is no problem
    makeFolder(testDir, "[brackets] %csidl_x%");
    CHECK_NO_ERRORS(runSync({.left = left, .right = appendPath(testDir, "[brackets] %csidl_x%")}));
}
#endif
