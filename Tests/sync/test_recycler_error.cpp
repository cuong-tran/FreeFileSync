// Data that is deleted permanently instead of being moved to the recycle bin (zen/recycler_win.cpp) has to end as an error in the log.
// The engine alone doesn't guarantee that: an item that doesn't exist anymore is "nothing left to do", and an error that is tried again is
// logged as information only.
//
// Only Windows' shell can do that, and only if it doesn't keep its promises. So the engine's calls of zen::moveToRecycleBin() are redirected
// to a function of this file by the linker (--wrap, see run.sh), and everything above it is the real code. Linux only: Apple's linker
// has no such option; the code is the same.

#include <mutex>
#include <zen/extra_log.h>
#include <zen/recycler.h>
#include <zen/scope_guard.h>
#include <FreeFileSync/Source/afs/native.h>
#include "sync_test.h"

#ifdef SYNC_TEST_WRAP_RECYCLER //mangled name of zen::moveToRecycleBin()
using namespace zen;
using namespace fff;
using namespace zentest;
using namespace synctest;


namespace
{
enum class ShellBehavior
{
    normal,
    destroyItem,     //=> ErrorDeletedPermanently
    destroyUnknown,  //the same, but the item can't be looked up afterwards => FileError
    destroyParts,    //first item inside of a folder only => FileError
};
std::mutex lockBehavior; //the engine calls from worker threads
ShellBehavior shellBehavior = ShellBehavior::normal; //protected by lockBehavior
}

void realMoveToRecycleBin(const Zstring& itemPath) __asm__("__real_" SYNC_TEST_WRAP_RECYCLER); //throw FileError, RecycleBinUnavailable
void wrapMoveToRecycleBin(const Zstring& itemPath) __asm__("__wrap_" SYNC_TEST_WRAP_RECYCLER); //

void wrapMoveToRecycleBin(const Zstring& itemPath) //throw FileError, RecycleBinUnavailable
{
    std::lock_guard dummy(lockBehavior);

    const auto reportLoss = [](const auto& error) //like zen/recycler_win.cpp
    {
        logExtraError(error.toString());
        throw error;
    };
    const std::filesystem::path path = toPath(itemPath);
    if (shellBehavior != ShellBehavior::normal && !pathExists(itemPath))
        throw FileError(L"TEST: " + fmtPath(itemPath) + L" not found");

    switch (shellBehavior)
    {
        case ShellBehavior::normal:
            break;
        case ShellBehavior::destroyItem:
            std::filesystem::remove_all(path);
            reportLoss(ErrorDeletedPermanently(L"TEST LOSS: " + fmtPath(itemPath)));
            break;
        case ShellBehavior::destroyUnknown:
            std::filesystem::remove_all(path);
            reportLoss(FileError(L"TEST LOSS: " + fmtPath(itemPath)));
            break;
        case ShellBehavior::destroyParts:
            if (std::filesystem::is_directory(path) && !std::filesystem::is_empty(path))
            {
                std::filesystem::remove_all(std::filesystem::directory_iterator(path)->path());
                reportLoss(FileError(L"TEST LOSS: " + fmtPath(itemPath)));
            }
            break;
    }
    realMoveToRecycleBin(itemPath); //throw FileError, RecycleBinUnavailable
}


SANDBOX_TEST_CASE(syncDeletedInsteadOfRecycled)
{
    const auto setShellBehavior = [](ShellBehavior value)
    {
        std::lock_guard dummy(lockBehavior);
        shellBehavior = value;
    };
    ZEN_ON_SCOPE_EXIT(setShellBehavior(ShellBehavior::normal));

    const time_t t0 = timeBase();
    const Tree source
    {
        {"changed.txt", {Entry::Type::file, "new version", t0 + TIME_STEP}},
        {"keep.txt",    {Entry::Type::file, "keep", t0}},
    };

    for (const ShellBehavior behavior : {ShellBehavior::destroyItem, ShellBehavior::destroyUnknown, ShellBehavior::destroyParts})
        for (const size_t autoRetryCount : {0, 2})
        {
            const Zstring name = numberTo<Zstring>(static_cast<int>(behavior)) + ' ' + numberTo<Zstring>(autoRetryCount);
            const Zstring left  = appendPath(testDir, "left "  + name);
            const Zstring right = appendPath(testDir, "right " + name);
            makeTree(left, source);
            makeTree(right,
            {
                {"changed.txt",            {Entry::Type::file, "old version", t0}},
                {"keep.txt",               {Entry::Type::file, "keep", t0}},
                {"gone.txt",               {Entry::Type::file, "x", t0}},
                {"gone folder",            {Entry::Type::folder}},
                {"gone folder/inside.txt", {Entry::Type::file, "x", t0}},
            });

            setShellBehavior(behavior);
            const RunResult res = runSync({.left = left, .right = right, .deletion = DeletionVariant::recycler, .autoRetryCount = autoRetryCount});
            setShellBehavior(ShellBehavior::normal);

            //one error in the log for each loss, whatever happens to the exception: file, folder, and the old version of the overwritten file
            const std::vector<std::string> losses = behavior == ShellBehavior::destroyParts ? std::vector<std::string>{"gone folder"} :
                                                    std::vector<std::string>{"gone.txt", "gone folder", "changed.txt"};
            CHECK_EQUAL(res.extraErrors.size(), losses.size());
            for (const std::string& loss : losses)
                CHECK(std::count_if(res.extraErrors.begin(), res.extraErrors.end(), [&](const std::string& msg) { return contains(msg, "TEST LOSS") && contains(msg, loss); }) == 1);

            //the exception itself: must not be taken for success (ErrorDeletedPermanently; a FileError is, if the item is missing)
            if (behavior == ShellBehavior::destroyItem)
                CHECK_EQUAL((autoRetryCount == 0 ? res.errors : res.retries).size(), losses.size());

            //the next run repairs what is missing
            CHECK_NO_ERRORS(runSync({.left = left, .right = right, .deletion = DeletionVariant::recycler}));
            CHECK_TREES_EQUAL(readTree(right), source);
        }

    //manual deletion doesn't use a RecycleSession
    const Zstring filePath = appendPath(testDir, "manual.txt");
    writeFile(filePath, "x");
    setShellBehavior(ShellBehavior::destroyItem);
    CHECK_THROWS(ErrorDeletedPermanently, AFS::moveToRecycleBinIfExists(createItemPathNative(filePath)));
    CHECK(!pathExists(filePath));
    CHECK_NO_THROW(AFS::moveToRecycleBinIfExists(createItemPathNative(appendPath(testDir, "never existed")))); //still no error
    CHECK_EQUAL(fetchExtraLog().size(), static_cast<size_t>(1));
}
#endif
