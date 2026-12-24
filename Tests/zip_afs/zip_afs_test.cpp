// Standalone test for the read-only ZIP AbstractFileSystem (FreeFileSync/Source/afs/zip.cpp)
//
// usage: zip_afs_test <archive.zip> <reference folder>          => archive content must equal reference folder
//        zip_afs_test --expect-read-error <archive.zip> <item>  => reading <item> must fail (e.g. CRC mismatch)
//        zip_afs_test --expect-item-count <archive.zip> <count> => archive must list exactly <count> items
//        zip_afs_test --expect-item <archive.zip> <rel path>    => archive must list <rel path> (UTF-8), e.g. to check name decoding

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <zen/build_info.h>
#if !defined ZEN_WIN
    #include <sys/stat.h>
#endif
#include <FreeFileSync/Source/afs/zip.h>

using namespace zen;
using namespace fff;
using AFS = AbstractFileSystem;
namespace fs = std::filesystem;

namespace
{
int failures = 0;

void check(bool condition, const std::string& msg)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << msg << '\n';
        ++failures;
    }
}

struct ItemDetails
{
    bool isFolder = false;
    uint64_t fileSize = 0;
    time_t modTime = 0;
};

class CollectingCallback : public AFS::TraverserCallback
{
public:
    CollectingCallback(std::map<std::string, ItemDetails>& items, const std::string& parentRelPath) : items_(items), parentRelPath_(parentRelPath) {}

    void onFile(const AFS::FileInfo& fi) override { items_[relPath(fi.itemName)] = {false, fi.fileSize, fi.modTime}; }

    HandleLink onSymlink(const AFS::SymlinkInfo& si) override { return HandleLink::skip; }

    std::shared_ptr<TraverserCallback> onFolder(const AFS::FolderInfo& fi) override
    {
        items_[relPath(fi.itemName)] = {true};
        return std::make_shared<CollectingCallback>(items_, relPath(fi.itemName));
    }

    HandleError reportDirError(const ErrorInfo& errorInfo) override
    {
        std::cerr << "dir error: " << utfTo<std::string>(errorInfo.msg) << '\n';
        ++failures;
        return HandleError::ignore;
    }

    HandleError reportItemError(const ErrorInfo& errorInfo, const Zstring& itemName) override
    {
        std::cerr << "item error: " << utfTo<std::string>(errorInfo.msg) << '\n';
        ++failures;
        return HandleError::ignore;
    }

private:
    std::string relPath(const Zstring& itemName) const { return parentRelPath_.empty() ? utfTo<std::string>(itemName) : parentRelPath_ + '/' + utfTo<std::string>(itemName); }

    std::map<std::string, ItemDetails>& items_;
    const std::string parentRelPath_;
};


std::map<std::string, ItemDetails> traverse(const AbstractPath& folderPath)
{
    std::map<std::string, ItemDetails> items;
    AFS::traverseFolderRecursive(folderPath.afsDevice, {{folderPath.afsPath, std::make_shared<CollectingCallback>(items, "")}}, 1);
    return items;
}


std::string readAll(const AbstractPath& filePath) //throw FileError
{
    std::unique_ptr<AFS::InputStream> in = AFS::getInputStream(filePath); //throw FileError
    std::string content;
    std::vector<char> buf(in->getBlockSize());
    for (;;)
    {
        const size_t bytesRead = in->tryRead(buf.data(), buf.size(), nullptr); //throw FileError
        if (bytesRead == 0)
            return content;
        content.append(buf.data(), bytesRead);
    }
}


Zstring toNativeRelPath(const std::string& relPath) //'/'-separated
{
    return replaceCpy(utfTo<Zstring>(relPath), Zstr('/'), FILE_NAME_SEPARATOR);
}


std::string readNativeFile(const fs::path& filePath)
{
    std::ifstream file(filePath, std::ios::binary);
    std::ostringstream ss;
    ss << file.rdbuf();
    return ss.str();
}


void compareWithReference(const Zstring& archivePath, const fs::path& refRoot)
{
    const AbstractPath rootPath = createItemPathZip(Zstr("zip:") + archivePath);

    check(AFS::getItemTypeIfExists(rootPath) == AFS::ItemType::folder, "archive root must be a folder");
    check(!AFS::getItemTypeIfExists(AFS::appendRelPath(rootPath, toNativeRelPath("does/not/exist"))), "missing item must not exist");
    //missing archive: "does not exist" (not an error) for the root and for inner paths
    check(!AFS::getItemTypeIfExists(createItemPathZip(Zstr("zip:") + archivePath + Zstr(".missing.zip"))), "missing archive root must not exist");
    check(!AFS::getItemTypeIfExists(createItemPathZip(Zstr("zip:") + archivePath + Zstr(".missing.zip|sub dir"))), "inner path of missing archive must not exist");

    const std::map<std::string, ItemDetails> items = traverse(rootPath);

    //expected items
    std::map<std::string, ItemDetails> refItems;
    for (const fs::directory_entry& de : fs::recursive_directory_iterator(refRoot))
    {
        const std::u8string relPathU8 = fs::relative(de.path(), refRoot).generic_u8string();
        const std::string relPath(relPathU8.begin(), relPathU8.end());
        if (de.is_directory())
            refItems[relPath] = {true};
        else
        {
#if defined ZEN_WIN
            refItems[relPath] = {false, de.file_size(), std::chrono::system_clock::to_time_t(std::chrono::time_point_cast<std::chrono::system_clock::duration>(std::chrono::file_clock::to_sys(de.last_write_time())))};
#else
            struct stat fileInfo = {};
            ::stat(de.path().c_str(), &fileInfo);
            refItems[relPath] = {false, static_cast<uint64_t>(fileInfo.st_size), fileInfo.st_mtime};
#endif
        }
    }

    for (const auto& [relPath, ref] : refItems)
    {
        auto it = items.find(relPath);
        if (it == items.end())
        {
            check(false, "missing in archive listing: " + relPath);
            continue;
        }
        const ItemDetails& item = it->second;
        check(item.isFolder == ref.isFolder, "item type mismatch: " + relPath);

        if (!ref.isFolder)
        {
            const AbstractPath filePath = AFS::appendRelPath(rootPath, toNativeRelPath(relPath));
            check(AFS::getItemType(filePath) == AFS::ItemType::file, "getItemType() != file: " + relPath);
            check(item.fileSize == ref.fileSize, "file size mismatch: " + relPath);
            //FFS default tolerance is 2 seconds (DOS time stamp precision)
            check(std::abs(item.modTime - ref.modTime) <= 2, "modification time mismatch: " + relPath +
                  " (" + std::to_string(item.modTime) + " vs " + std::to_string(ref.modTime) + ')');
            try
            {
                check(readAll(filePath) == readNativeFile(refRoot / fs::path(std::u8string(relPath.begin(), relPath.end()))), "content mismatch: " + relPath);
            }
            catch (const FileError& e) { check(false, "read error: " + utfTo<std::string>(e.toString())); }
        }
    }
    for (const auto& [relPath, item] : items)
        check(refItems.contains(relPath), "unexpected item in archive: " + relPath);

    //sub folder syntax: zip:<archive>|<inner folder>
    for (const auto& [relPath, ref] : refItems)
        if (ref.isFolder)
        {
            const AbstractPath subPath = createItemPathZip(Zstr("zip:") + archivePath + Zstr('|') + toNativeRelPath(relPath));
            check(AFS::getInitPathPhrase(subPath) == Zstr("zip:") + archivePath + Zstr('|') + toNativeRelPath(relPath), "path phrase round trip: " + relPath);
            size_t expectedCount = 0;
            for (const auto& [relPath2, ref2] : refItems)
                if (relPath2.starts_with(relPath + '/'))
                    ++expectedCount;
            check(traverse(subPath).size() == expectedCount, "sub folder traversal: " + relPath);
            break;
        }

    //archive must be read-only
    try
    {
        AFS::createFolderPlain(AFS::appendRelPath(rootPath, Zstr("new folder")));
        check(false, "createFolderPlain() must fail");
    }
    catch (const FileError&) {}

    try
    {
        AFS::removeFilePlain(AFS::appendRelPath(rootPath, Zstr("any file")));
        check(false, "removeFilePlain() must fail");
    }
    catch (const FileError&) {}

    std::cout << items.size() << " items checked in " << utfTo<std::string>(archivePath) << '\n';
}
}


int runTest(const std::vector<std::string>& argv) //UTF-8
{
    const size_t argc = argv.size();
    zipInit();

    if (argc == 4 && argv[1] == "--expect-read-error")
    {
        const AbstractPath filePath = AFS::appendRelPath(createItemPathZip(Zstr("zip:") + utfTo<Zstring>(argv[2])), toNativeRelPath(argv[3]));
        try
        {
            readAll(filePath);
            check(false, "reading corrupted item must fail: " + argv[3]);
        }
        catch (const FileError& e) { std::cout << "expected error: " << utfTo<std::string>(e.toString()) << '\n'; }
    }
    else if (argc == 4 && argv[1] == "--expect-item-count")
    {
        const size_t itemCount = traverse(createItemPathZip(Zstr("zip:") + utfTo<Zstring>(argv[2]))).size();
        check(itemCount == std::stoul(argv[3]), "item count mismatch: " + std::to_string(itemCount) + " vs " + argv[3]);
        std::cout << itemCount << " items listed in " << argv[2] << '\n';
    }
    else if (argc == 4 && argv[1] == "--expect-item")
    {
        const auto items = traverse(createItemPathZip(Zstr("zip:") + utfTo<Zstring>(argv[2])));
        std::string listing;
        for (const auto& [relPath, item] : items)
            listing += "\n    " + relPath;
        check(items.contains(argv[3]), "missing in archive listing: " + argv[3] + "\n  listed:" + listing);
        std::cout << "listed: " << argv[3] << '\n';
    }
    else if (argc == 3)
        compareWithReference(utfTo<Zstring>(argv[1]), fs::path(std::u8string(argv[2].begin(), argv[2].end())));
    else
    {
        std::cerr << "usage: zip_afs_test <archive.zip> <reference folder>\n"
                  "       zip_afs_test --expect-read-error <archive.zip> <item>\n"
                  "       zip_afs_test --expect-item-count <archive.zip> <count>\n"
                  "       zip_afs_test --expect-item <archive.zip> <rel path>\n";
        return EXIT_FAILURE;
    }

    zipTeardown();

    if (failures > 0)
    {
        std::cerr << failures << " check(s) failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "OK\n";
    return EXIT_SUCCESS;
}


#if defined ZEN_WIN //linked with -municode: main() would get the arguments in the ANSI code page
int wmain(int argc, wchar_t* argv[])
{
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i)
        args.push_back(utfTo<std::string>(std::wstring_view(argv[i])));
    return runTest(args);
}
#else
int main(int argc, char* argv[]) { return runTest({argv, argv + argc}); }
#endif
