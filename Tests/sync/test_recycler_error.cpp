// An item that was deleted permanently instead of being moved to the recycle bin (ErrorDeletedPermanently, zen/recycler_win.cpp) has to end
// as an error in the log. The item doesn't exist anymore then, which the engine otherwise takes for "nothing left to do".
//
// Only Windows' shell can do that, and only if it doesn't keep its promises. So the engine's calls of zen::moveToRecycleBin() are redirected
// to a function of this file by the linker (--wrap, see run.sh), and everything above it is the real code. Linux only: Apple's linker
// has no such option; the code is the same.

#include <mutex>
#include <set>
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
std::mutex lockDestroyed; //the engine calls from worker threads
bool destroyItems = false;       //protected by lockDestroyed
std::set<Zstring> destroyedPaths; //
}

void realMoveToRecycleBin(const Zstring& itemPath) __asm__("__real_" SYNC_TEST_WRAP_RECYCLER); //throw FileError, RecycleBinUnavailable
void wrapMoveToRecycleBin(const Zstring& itemPath) __asm__("__wrap_" SYNC_TEST_WRAP_RECYCLER); //

void wrapMoveToRecycleBin(const Zstring& itemPath) //throw FileError, RecycleBinUnavailable
{
    {
        std::lock_guard dummy(lockDestroyed);
        if (destroyItems) //like zen/recycler_win.cpp, which also repeats the error when it is called again for the missing item
        {
            if (pathExists(itemPath))
            {
                std::filesystem::remove_all(toPath(itemPath));
                destroyedPaths.insert(itemPath);
            }
            if (destroyedPaths.contains(itemPath))
                throw ErrorDeletedPermanently(L"TEST: " + fmtPath(itemPath) + L" was deleted permanently");
            throw FileError(L"TEST: " + fmtPath(itemPath) + L" not found");
        }
    }
    realMoveToRecycleBin(itemPath); //throw FileError, RecycleBinUnavailable
}


TEST_CASE(syncDeletedInsteadOfRecycled)
{
    const auto setDestroyItems = [](bool value)
    {
        std::lock_guard dummy(lockDestroyed);
        destroyItems = value;
        destroyedPaths.clear();
    };
    ZEN_ON_SCOPE_EXIT(setDestroyItems(false));

    const time_t t0 = timeBase();
    const Tree source
    {
        {"changed.txt", {Entry::Type::file, "new version", t0 + TIME_STEP}},
        {"keep.txt",    {Entry::Type::file, "keep", t0}},
    };

    for (const size_t autoRetryCount : {0, 2}) //a retry must not hide the error: FreeFileSync logs the first attempts as information only
    {
        const Zstring left  = appendPath(testDir, "left "  + numberTo<Zstring>(autoRetryCount));
        const Zstring right = appendPath(testDir, "right " + numberTo<Zstring>(autoRetryCount));
        makeTree(left, source);
        makeTree(right,
        {
            {"changed.txt",            {Entry::Type::file, "old version", t0}},
            {"keep.txt",               {Entry::Type::file, "keep", t0}},
            {"gone.txt",               {Entry::Type::file, "x", t0}},
            {"gone folder",            {Entry::Type::folder}},
            {"gone folder/inside.txt", {Entry::Type::file, "x", t0}},
        });

        setDestroyItems(true);
        const RunResult res = runSync({.left = left, .right = right, .deletion = DeletionVariant::recycler, .autoRetryCount = autoRetryCount});
        setDestroyItems(false);

        //one error for each: file, folder, and the old version of the overwritten file
        CHECK_EQUAL(res.errors.size(), static_cast<size_t>(3));
        for (const char* name : {"gone.txt", "gone folder", "changed.txt"})
            CHECK(std::count_if(res.errors.begin(), res.errors.end(), [&](const std::string& msg) { return contains(msg, name) && contains(msg, "deleted permanently"); }) == 1);
        CHECK_EQUAL(res.retries.size(), 3 * autoRetryCount); //the number of retries is limited as usual
        if (res.errors.size() != 3)
            std::cerr << res.toString();

        //the next run repairs what is missing
        CHECK_NO_ERRORS(runSync({.left = left, .right = right, .deletion = DeletionVariant::recycler}));
        CHECK_TREES_EQUAL(readTree(right), source);
    }

    //manual deletion doesn't use a RecycleSession
    const Zstring filePath = appendPath(testDir, "manual.txt");
    writeFile(filePath, "x");
    setDestroyItems(true);
    CHECK_THROWS(ErrorDeletedPermanently, AFS::moveToRecycleBinIfExists(createItemPathNative(filePath)));
    CHECK(!pathExists(filePath));
    CHECK_NO_THROW(AFS::moveToRecycleBinIfExists(createItemPathNative(appendPath(testDir, "never existed")))); //still no error
}
#endif
