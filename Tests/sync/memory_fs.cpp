// Implementation of memory_fs.h

#include "memory_fs.h"
#include <zen/string_tools.h>

using namespace zen;
using namespace fff;
using namespace synctest;
using AFS = AbstractFileSystem;


namespace synctest
{
class MemFileSystem : public AbstractFileSystem
{
public:
    MemFileSystem(const std::string& serverName) : serverName_(serverName), server_(getMemServer(serverName)) {}

private:
    using LockGuard = std::lock_guard<std::mutex>;

    [[noreturn]] void fail(const std::wstring& what, const AfsPath& path) const { throw FileError(L"[mem] " + what + L": " + fmtPath(getDisplayPath(path))); }

    //like a server: ".." is the parent folder
    MemItem* find(const AfsPath& path) const
    {
        std::vector<MemItem*> stack{&server_->root_};
        for (const Zstring& name : splitCpy(path.value, FILE_NAME_SEPARATOR, SplitOnEmpty::skip))
            if (name == Zstr(".."))
            {
                if (stack.size() > 1)
                    stack.pop_back();
            }
            else if (name != Zstr("."))
            {
                auto it = stack.back()->children.find(utfTo<std::string>(name));
                if (it == stack.back()->children.end())
                    return nullptr;
                stack.push_back(&it->second);
            }
        return stack.back();
    }

    std::pair<MemItem&, std::string> getParent(const AfsPath& path) const //throw FileError
    {
        const std::optional<AfsPath> parentPath = AFS::getParentPath(path);
        MemItem* parent = parentPath ? find(*parentPath) : nullptr;
        if (!parent || !parent->isFolder)
            fail(L"parent folder missing", path);
        return {*parent, utfTo<std::string>(AFS::getItemName(path))};
    }

    MemItem& addItem(const AfsPath& path, MemItem&& item) const //throw FileError
    {
        const auto [parent, name] = getParent(path); //throw FileError
        const auto [it, inserted] = parent.children.try_emplace(name, std::move(item));
        if (!inserted)
            fail(L"already existing", path);
        return it->second;
    }

    void removeItem(const AfsPath& path, bool isFolder, bool isSymlink = false) const //throw FileError
    {
        LockGuard dummy(server_->lock_);
        MemItem* const item = find(path);
        if (!item || item->isFolder != isFolder || item->isSymlink != isSymlink)
            fail(L"cannot delete: not existing", path);
        if (!item->children.empty())
            fail(L"cannot delete: folder not empty", path);
        for (MemItem* folder : {find(*AFS::getParentPath(path))}) //the item may be somewhere else: ".."
            if (folder)
                std::erase_if(folder->children, [&](const auto& child) { return &child.second == item; });
        if (find(path) == item)
            fail(L"cannot delete", path);
    }

    //----------------------------------------------------------------------------------------------------------------
    void traverseFolderRecursive(const TraverserWorkload& workload, size_t parallelOps) const override //throw X
    {
        std::vector<std::pair<AfsPath, std::shared_ptr<TraverserCallback>>> todo = workload;
        while (!todo.empty())
        {
            const auto [folderPath, cb] = std::move(todo.back());
            todo.pop_back();

            std::map<std::string, MemItem> items;
            {
                LockGuard dummy(server_->lock_);
                if (const MemItem* folder = find(folderPath); folder && folder->isFolder)
                    items = folder->children;
                else
                {
                    cb->reportDirError({L"[mem] cannot read folder " + getDisplayPath(folderPath), std::chrono::steady_clock::now(), 0});
                    continue;
                }
            }
            for (const auto& [name, item] : items)
                if (item.isSymlink)
                    cb->onSymlink({utfTo<Zstring>(name), item.modTime}); //throw X
                else if (!item.isFolder)
                    cb->onFile({utfTo<Zstring>(name), item.content.size(), item.modTime, item.fileId, false}); //throw X
                else if (std::shared_ptr<TraverserCallback> cbSub = cb->onFolder({utfTo<Zstring>(name), false})) //throw X
                    todo.emplace_back(AfsPath(appendPath(folderPath.value, utfTo<Zstring>(name))), cbSub);
        }
    }

    struct InputStreamMem : public InputStream
    {
        explicit InputStreamMem(const MemItem& item) : item_(item) {}
        size_t getBlockSize() override { return 4096; }
        size_t tryRead(void* buffer, size_t bytesToRead, const IoCallback& notifyUnbufferedIO) override
        {
            const size_t bytesRead = item_.content.copy(static_cast<char*>(buffer), bytesToRead, pos_);
            pos_ += bytesRead;
            if (notifyUnbufferedIO) notifyUnbufferedIO(bytesRead); //throw X
            return bytesRead;
        }
        std::optional<StreamAttributes> tryGetAttributesFast() override { return StreamAttributes{item_.modTime, item_.content.size(), item_.fileId}; }

        const MemItem item_;
        size_t pos_ = 0;
    };

    struct OutputStreamMem : public OutputStreamImpl
    {
        OutputStreamMem(const std::shared_ptr<const MemFileSystem>& fs, const AfsPath& path, std::optional<time_t> modTime) : fs_(fs), path_(path) { item_.modTime = modTime.value_or(std::time(nullptr)); }
        size_t getBlockSize() override { return 4096; }
        size_t tryWrite(const void* buffer, size_t bytesToWrite, const IoCallback& notifyUnbufferedIO) override
        {
            item_.content.append(static_cast<const char*>(buffer), bytesToWrite);
            if (notifyUnbufferedIO) notifyUnbufferedIO(bytesToWrite); //throw X
            return bytesToWrite;
        }
        FinalizeResult finalize(const IoCallback& notifyUnbufferedIO) override //throw FileError
        {
            LockGuard dummy(fs_->server_->lock_);
            FinalizeResult result;
            result.filePrint = item_.fileId = ++fs_->server_->lastFileId_;
            fs_->addItem(path_, std::move(item_)); //throw FileError
            return result;
        }
        const std::shared_ptr<const MemFileSystem> fs_;
        const AfsPath path_;
        MemItem item_;
    };

    std::unique_ptr<InputStream> getInputStream(const AfsPath& path) const override //throw FileError
    {
        LockGuard dummy(server_->lock_);
        const MemItem* item = find(path);
        if (!item || item->isFolder)
            fail(L"cannot open file", path);
        return std::make_unique<InputStreamMem>(*item);
    }

    std::unique_ptr<OutputStreamImpl> getOutputStream(const AfsPath& path, std::optional<uint64_t> streamSize, std::optional<time_t> modTime) const override
    {
        return std::make_unique<OutputStreamMem>(std::make_shared<MemFileSystem>(serverName_), path, modTime);
    }

    //----------------------------------------------------------------------------------------------------------------
    std::optional<ItemType> getItemTypeIfExists(const AfsPath& path) const override
    {
        LockGuard dummy(server_->lock_);
        const MemItem* item = find(path);
        return item ? std::optional(item->isSymlink ? ItemType::symlink : item->isFolder ? ItemType::folder : ItemType::file) : std::nullopt;
    }
    ItemType getItemType(const AfsPath& path) const override //throw FileError
    {
        const std::optional<ItemType> type = getItemTypeIfExists(path);
        if (!type)
            fail(L"not existing", path);
        return *type;
    }
    void createFolderPlain(const AfsPath& path) const override //throw FileError
    {
        LockGuard dummy(server_->lock_);
        MemItem folder;
        folder.isFolder = true;
        addItem(path, std::move(folder)); //throw FileError
    }
    void removeFilePlain   (const AfsPath& path) const override { removeItem(path, false); } //throw FileError
    void removeSymlinkPlain(const AfsPath& path) const override { removeItem(path, false, true /*isSymlink*/); } //throw FileError
    void removeFolderPlain (const AfsPath& path) const override { removeItem(path, true); } //throw FileError
    void removeFolderIfExistsRecursion(const AfsPath& path,
                                       const std::function<void(const std::wstring&)>& onFile,
                                       const std::function<void(const std::wstring&)>& onSymlink,
                                       const std::function<void(const std::wstring&)>& onBeforeFolder) const override
    {
        AFS::removeFolderIfExistsRecursion(path, onFile, onSymlink, onBeforeFolder); //the default implementation, as FTP and SFTP do
    }
    void moveAndRenameItemForSameAfsType(const AfsPath& pathFrom, const AbstractPath& pathTo) const override //throw FileError
    {
        if (compareDeviceSameAfsType(pathTo.afsDevice.ref()) != std::weak_ordering::equivalent)
            throw ErrorMoveUnsupported(L"[mem] cannot move", L"different servers");
        LockGuard dummy(server_->lock_);
        MemItem* const item = find(pathFrom);
        if (!item)
            fail(L"cannot move: not existing", pathFrom);
        MemItem copy = *item;
        if (find(pathTo.afsPath) == nullptr)
        {
            addItem(pathTo.afsPath, std::move(copy)); //throw FileError
            const auto [parent, name] = getParent(pathFrom); //throw FileError
            parent.children.erase(name);
        }
        else
            fail(L"cannot move: target already existing", pathFrom);
    }
    FileCopyResult copyFileForSameAfsType(const AfsPath& pathFrom, const StreamAttributes& attr, const AbstractPath& pathTo, bool, const IoCallback& notifyUnbufferedIO) const override
    {
        return copyFileAsStream(pathFrom, attr, pathTo, notifyUnbufferedIO); //throw FileError, X; as FTP and SFTP do
    }
    void copyNewFolderForSameAfsType(const AfsPath&, const AbstractPath& pathTo, bool) const override { AFS::createFolderPlain(pathTo); } //throw FileError
    void copySymlinkForSameAfsType(const AfsPath& path, const AbstractPath&, bool) const override { fail(L"symlink operation not supported", path); }

    //----------------------------------------------------------------------------------------------------------------
    std::wstring getDisplayPath(const AfsPath& path) const override { return utfTo<std::wstring>(getInitPathPhrase(path)); }
    Zstring getInitPathPhrase(const AfsPath& path) const override { return Zstr("mem:") + utfTo<Zstring>(serverName_) + FILE_NAME_SEPARATOR + path.value; }
    std::vector<Zstring> getPathPhraseAliases(const AfsPath& path) const override { return {getInitPathPhrase(path)}; }
    bool isNullFileSystem() const override { return false; }
    std::weak_ordering compareDeviceSameAfsType(const AbstractFileSystem& rhs) const override { return serverName_ <=> static_cast<const MemFileSystem&>(rhs).serverName_; }
    AbstractPath getSymlinkResolvedPath(const AfsPath& path) const override { fail(L"symlink operation not supported", path); }
    bool equalSymlinkContentForSameAfsType(const AfsPath& path, const AbstractPath&) const override { fail(L"symlink operation not supported", path); }
    bool supportsPermissions(const AfsPath&) const override { return false; }
    FileIconHolder getFileIcon   (const AfsPath&, int) const override { return {}; }
    ImageHolder getThumbnailImage(const AfsPath&, int) const override { return {}; }
    void authenticateAccess(const RequestPasswordFun&) const override {}
    bool hasNativeTransactionalCopy() const override { return false; }
    int64_t getFreeDiskSpace(const AfsPath&) const override { return -1; }
    std::unique_ptr<RecycleSession> createRecyclerSession(const AfsPath&) const override { throw RecycleBinUnavailable(L"[mem] no recycle bin"); }
    void moveToRecycleBin(const AfsPath&) const override { throw RecycleBinUnavailable(L"[mem] no recycle bin"); }

    const std::string serverName_;
    const std::shared_ptr<MemServer> server_;
};
}


std::shared_ptr<MemServer> synctest::getMemServer(const std::string& name)
{
    static std::mutex lock;
    static std::map<std::string, std::shared_ptr<MemServer>> servers;
    std::lock_guard dummy(lock);
    std::shared_ptr<MemServer>& server = servers[name];
    if (!server)
        server = std::make_shared<MemServer>();
    return server;
}


bool synctest::acceptsItemPathPhraseMem(const Zstring& itemPathPhrase) { return startsWith(itemPathPhrase, Zstr("mem:")); }


AbstractPath synctest::createItemPathMem(const Zstring& itemPathPhrase)
{
    const AfsPath fullPath = sanitizeDeviceRelativePath(afterFirst(itemPathPhrase, Zstr(':'), IfNotFoundReturn::none));
    return AbstractPath(makeSharedRef<MemFileSystem>(utfTo<std::string>(beforeFirst(fullPath.value, FILE_NAME_SEPARATOR, IfNotFoundReturn::all))),
                        AfsPath(afterFirst(fullPath.value, FILE_NAME_SEPARATOR, IfNotFoundReturn::none)));
}

//------------------------------------------------------------------------------------------

MemItem& MemServer::getOrCreateFolder(const std::vector<std::string>& path, size_t count)
{
    MemItem* folder = &root_;
    for (size_t i = 0; i < count; ++i)
    {
        folder = &folder->children[path[i]];
        folder->isFolder = true;
    }
    return *folder;
}


void MemServer::makeFile(const std::vector<std::string>& path, const std::string& content, time_t modTime)
{
    std::lock_guard dummy(lock_);
    MemItem& file = getOrCreateFolder(path, path.size() - 1).children[path.back()];
    file.content = content;
    file.modTime = modTime;
    file.fileId  = ++lastFileId_;
}


void MemServer::makeSymlink(const std::vector<std::string>& path, const std::string& target, time_t modTime)
{
    std::lock_guard dummy(lock_);
    MemItem& link = getOrCreateFolder(path, path.size() - 1).children[path.back()];
    link.isSymlink = true;
    link.content   = target;
    link.modTime   = modTime;
}


void MemServer::makeFolder(const std::vector<std::string>& path)
{
    std::lock_guard dummy(lock_);
    getOrCreateFolder(path, path.size());
}


void MemServer::remove(const std::vector<std::string>& path)
{
    std::lock_guard dummy(lock_);
    getOrCreateFolder(path, path.size() - 1).children.erase(path.back());
}


void MemServer::rename(const std::vector<std::string>& path, const std::string& newName)
{
    std::lock_guard dummy(lock_);
    auto& children = getOrCreateFolder(path, path.size() - 1).children;
    auto node = children.extract(path.back());
    node.key() = newName;
    children.insert(std::move(node));
}


std::map<std::string, std::string> MemServer::list() const
{
    std::lock_guard dummy(lock_);
    std::map<std::string, std::string> output;
    std::function<void(const MemItem&, const std::string&)> recurse;
    recurse = [&](const MemItem& folder, const std::string& prefix)
    {
        for (const auto& [name, item] : folder.children)
            if (name != ".sync.ffs_db")
            {
                output[prefix + name] = item.isFolder ? "<folder>" : item.isSymlink ? "-> " + item.content : item.content;
                recurse(item, prefix + name + '|');
            }
    };
    recurse(root_, "");
    return output;
}
