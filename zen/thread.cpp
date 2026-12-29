// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "thread.h"
#include "globals.h"
#include "build_info.h"
#if defined ZEN_LINUX
    #include <sys/prctl.h>
#elif defined ZEN_MAC
    #include <pthread.h>
#elif defined ZEN_WIN
    #include "win.h" //SetThreadDescription
#endif

using namespace zen;




void zen::setCurrentThreadName(const Zstring& threadName)
{
#if defined ZEN_LINUX
    ::prctl(PR_SET_NAME, threadName.c_str(), 0, 0, 0);
#elif defined ZEN_MAC
    ::pthread_setname_np(threadName.c_str()); //current thread only; longer names (> 63 bytes) fail with ENAMETOOLONG: best effort, like prctl()
#elif defined ZEN_WIN
    //Windows 10 1607+: shown by debuggers and in crash dumps; best effort, like prctl() (E_NOTIMPL e.g. on older Wine)
    (void)::SetThreadDescription(::GetCurrentThread(), utfTo<std::wstring>(threadName).c_str());
#else
    #error "not implemented for this platform"
#endif

}


namespace
{
constinit Global<const std::thread::id> globalMainThreadId;
//ensure no later initialization than during static construction
GLOBAL_RUN_ONCE(globalMainThreadId.set(std::make_unique<std::thread::id>(std::this_thread::get_id())));
}


bool zen::runningOnMainThread()
{
    if (const auto globalTId = globalMainThreadId.get())
        return std::this_thread::get_id() == *globalTId;

    //assert(false); -> fires on Linux when constructing file_path.cpp::globalEnvVars
    return true; //called during static initialization => "very likely" the main thread :>
}
