// A file system in memory that behaves like a Unix server reached over SFTP: case-sensitive names that may contain anything but '/' (also
// '\\' and ':'), ".." in a path leads to the parent folder, symlinks (listed and deleted, but not followed), no recycle bin, file IDs that survive renaming. Path phrase
// "mem:<server>/<folder>", which test_concrete.cpp adds to fff::createAbstractPath(): the engine uses it like any other file system.
#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <FreeFileSync/Source/afs/abstract.h>


namespace synctest
{
struct MemItem
{
    bool        isFolder = false;
    bool        isSymlink = false;
    std::string content;     //files only; symlink: target
    time_t      modTime = 0; //
    uint64_t    fileId = 0;
    std::map<std::string /*name, exact*/, MemItem> children; //folders only
};

class MemServer
{
public:
    MemServer() { root_.isFolder = true; }

    //names of the parent folders and of the item: as they are, with any character; missing parent folders are created
    void makeFile  (const std::vector<std::string>& path, const std::string& content, time_t modTime);
    void makeFolder(const std::vector<std::string>& path);
    void makeSymlink(const std::vector<std::string>& path, const std::string& target, time_t modTime);
    void remove    (const std::vector<std::string>& path);
    void rename    (const std::vector<std::string>& path, const std::string& newName);

    //'|'-separated names => file content, "<folder>" for folders; without the database
    std::map<std::string, std::string> list() const;

private:
    friend class MemFileSystem;
    MemItem& getOrCreateFolder(const std::vector<std::string>& path, size_t count);

    mutable std::mutex lock_;
    MemItem root_;
    uint64_t lastFileId_ = 1000;
};

std::shared_ptr<MemServer> getMemServer(const std::string& name); //created on first use, lives until the end of the program

bool acceptsItemPathPhraseMem(const Zstring& itemPathPhrase);
fff::AbstractPath createItemPathMem(const Zstring& itemPathPhrase);
}
