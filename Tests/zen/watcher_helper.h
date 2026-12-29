// Helpers for the tests of zen/dir_watcher.h (test_dir_watcher.cpp, test_windows.cpp)
#pragma once

#include <thread>
#include <zen/dir_watcher.h>
#include "test.h"


namespace zentest
{
inline const auto eventTimeout = std::chrono::seconds(10); //generous for slow CI machines; the loop ends as soon as the event arrived

//poll fetchChanges() until a change accepted by "pred" arrives or the timeout is reached
//changes fetched but not matched stay in "backlog" for the next call: one fetch may return the events of several file operations
template <class Predicate>
bool waitForChange(zen::DirWatcher& watcher, Predicate pred, std::vector<zen::DirWatcher::Change>& backlog, //throw FileError
                   std::vector<zen::DirWatcher::Change>* history = nullptr) //optional: every change fetched
{
    const auto stopTime = std::chrono::steady_clock::now() + eventTimeout;
    for (;;)
    {
        if (auto it = std::find_if(backlog.begin(), backlog.end(), pred);
            it != backlog.end())
        {
            backlog.erase(it);
            return true;
        }
        if (std::chrono::steady_clock::now() > stopTime)
            return false;

        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        for (const zen::DirWatcher::Change& change : watcher.fetchChanges([] {}, std::chrono::milliseconds(50))) //throw FileError
        {
            backlog.push_back(change);
            if (history)
                history->push_back(change);
        }
    }
}


inline void dumpChanges(const std::vector<zen::DirWatcher::Change>& changes)
{
    for (const zen::DirWatcher::Change& change : changes)
        std::cerr << "    change type " << static_cast<int>(change.type) << ": " << toPrintable(change.itemPath) << '\n';
}
}
