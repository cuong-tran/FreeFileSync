// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************
#pragma once

#include <zen/sys_error.h>
#if defined ZEN_WIN
    #include "win.h"
    #include <bcrypt.h> //BCryptGenRandom
#else
    #include <fcntl.h> //open
    #include <unistd.h> //close, getentropy
#endif
#if defined ZEN_MAC
    #include <sys/random.h> //getentropy (macOS 10.12+)
#endif
    //#include <uuid/uuid.h> -> uuid_generate(), uuid_unparse(); avoid additional dependency for "sudo apt-get install uuid-dev"

namespace zen
{
inline
std::string generateGUID() //creates a 16-byte GUID
{
    std::string guid(16, '\0');

#if defined ZEN_WIN
    //the system's preferred random number generator (no algorithm handle to open): cryptographically secure, like getentropy()
    if (const NTSTATUS rv = ::BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(guid.data()), static_cast<ULONG>(guid.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        rv != 0 /*STATUS_SUCCESS*/)
        throw std::runtime_error(std::string(__FILE__) + '[' + numberTo<std::string>(__LINE__) + "] Failed to generate GUID." + "\n\n" +
                                 utfTo<std::string>(formatSystemError("BCryptGenRandom", L"NTSTATUS 0x" + printNumber<std::wstring>(L"%08x", static_cast<unsigned int>(rv)), L"")));
#elif defined ZEN_MAC
    if (::getentropy(guid.data(), guid.size()) != 0)  //"The maximum permitted value for the length argument is 256"
        throw std::runtime_error(std::string(__FILE__) + '[' + numberTo<std::string>(__LINE__) + "] Failed to generate GUID." + "\n\n" +
                                 utfTo<std::string>(formatSystemError("getentropy", errno)));
#else
#ifndef __GLIBC_PREREQ
#error Where is Glibc?
#endif

#if __GLIBC_PREREQ(2, 25) //getentropy() requires Glibc 2.25 (ldd --version) PS: CentOS 7 is on 2.17
    if (::getentropy(guid.data(), guid.size()) != 0)  //"The maximum permitted value for the length argument is 256"
        throw std::runtime_error(std::string(__FILE__) + '[' + numberTo<std::string>(__LINE__) + "] Failed to generate GUID." + "\n\n" +
                                 utfTo<std::string>(formatSystemError("getentropy", errno)));
#else
    //keep fd open and thread_local? NO! susceptible to global destruction fiasco: e.g. used by setFileContent() + getPathWithTempName() by globalShutdownTasks
    const int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd == -1)
        throw std::runtime_error(std::string(__FILE__) + '[' + numberTo<std::string>(__LINE__) + "] Failed to generate GUID." + "\n\n" +
                                 utfTo<std::string>(formatSystemError("open", errno)));
    ZEN_ON_SCOPE_EXIT(::close(fd));

    for (size_t offset = 0; offset < guid.size(); )
    {
        const ssize_t bytesRead = ::read(fd, guid.data() + offset, guid.size() - offset);
        if (bytesRead <= 0) //0 means EOF => error in this context (should check for buffer overflow, too?)
            throw std::runtime_error(std::string(__FILE__) + '[' + numberTo<std::string>(__LINE__) + "] Failed to generate GUID." + "\n\n" +
                                     utfTo<std::string>(formatSystemError("read", bytesRead < 0 ? errno : EIO)));
        offset += bytesRead;
        assert(offset <= guid.size());
    }
#endif
#endif
    return guid;

}
}
