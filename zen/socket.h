// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************
#pragma once

#include "sys_error.h"

    #include <idn2.h>
#if defined ZEN_WIN
    #include <winsock2.h> //Winsock 2, not windows.h's old winsock.h (left out by WIN32_LEAN_AND_MEAN: win.h)
    #include <ws2tcpip.h> //getaddrinfo
#else
    #include <unistd.h> //close
    #include <signal.h>
    #include <sys/socket.h>
    #include <netinet/tcp.h> //TCP_NODELAY
    #include <netdb.h> //getaddrinfo
#endif
#if defined ZEN_MAC
    #include <fcntl.h> //FD_CLOEXEC
    #include "process_exec.h" //lockFdInheritance
#endif

namespace zen
{
#if defined ZEN_WIN
#define THROW_LAST_SYS_ERROR_WSA(functionName)                       \
    do { const ErrorCode ecInternal = ::WSAGetLastError(); throw SysError(formatSystemError(functionName, ecInternal)); } while (false)


//Winsock's EAI_* codes are WSA* error codes: "use of the gai_strerror functions to print error messages is not recommended", they are not thread-safe
#define THROW_LAST_SYS_ERROR_GAI(rcGai) \
    throw SysError(formatSystemError("getaddrinfo", static_cast<ErrorCode>(rcGai)))
#else
#define THROW_LAST_SYS_ERROR_WSA(functionName)                       \
    do { const ErrorCode ecInternal = getLastError(); throw SysError(formatSystemError(functionName, ecInternal)); } while (false)


#define THROW_LAST_SYS_ERROR_GAI(rcGai)                        \
    do {                                                       \
        if (rcGai == EAI_SYSTEM) /*"check errno for details"*/ \
            THROW_LAST_SYS_ERROR("getaddrinfo");               \
        \
        throw SysError(formatSystemError("getaddrinfo", formatGaiErrorCode(rcGai), utfTo<std::wstring>(::gai_strerror(rcGai)))); \
    } while (false)

inline
std::wstring formatGaiErrorCode(int ec)
{
    switch (ec) //codes used on both Linux and macOS
    {
            ZEN_CASE_RETURN_STRING(EAI_ADDRFAMILY);
            ZEN_CASE_RETURN_STRING(EAI_AGAIN);
            ZEN_CASE_RETURN_STRING(EAI_BADFLAGS);
            ZEN_CASE_RETURN_STRING(EAI_FAIL);
            ZEN_CASE_RETURN_STRING(EAI_FAMILY);
            ZEN_CASE_RETURN_STRING(EAI_MEMORY);
            ZEN_CASE_RETURN_STRING(EAI_NODATA);
            ZEN_CASE_RETURN_STRING(EAI_NONAME);
            ZEN_CASE_RETURN_STRING(EAI_SERVICE);
            ZEN_CASE_RETURN_STRING(EAI_SOCKTYPE);
            ZEN_CASE_RETURN_STRING(EAI_SYSTEM);
            ZEN_CASE_RETURN_STRING(EAI_OVERFLOW);
#if defined ZEN_LINUX //glibc extensions
            ZEN_CASE_RETURN_STRING(EAI_INPROGRESS);
            ZEN_CASE_RETURN_STRING(EAI_CANCELED);
            ZEN_CASE_RETURN_STRING(EAI_NOTCANCELED);
            ZEN_CASE_RETURN_STRING(EAI_ALLDONE);
            ZEN_CASE_RETURN_STRING(EAI_INTR);
            ZEN_CASE_RETURN_STRING(EAI_IDN_ENCODE);
#elif defined ZEN_MAC
            ZEN_CASE_RETURN_STRING(EAI_BADHINTS);
            ZEN_CASE_RETURN_STRING(EAI_PROTOCOL);
#endif
        default:
            return replaceCpy(_("Error code %x"), L"%x", numberTo<std::wstring>(ec));
    }
}
#endif

//patch up socket portability:
#if defined ZEN_WIN
using SocketType = SOCKET;
const SocketType invalidSocket = INVALID_SOCKET;
inline void closeSocket(SocketType s) { ::closesocket(s); }
#else
using SocketType = int;
const SocketType invalidSocket = -1;
inline void closeSocket(SocketType s) { ::close(s); }
#endif

void setNonBlocking(SocketType socket, bool value); //throw SysError


//Winsock needs to be initialized before calling any of these functions! (WSAStartup/WSACleanup)
#if defined ZEN_WIN
/*  Socket does it; code that calls Winsock without a zen::Socket (e.g. getaddrinfo(), a listening socket) has to call this first.
    Once per process and without WSACleanup(): the last one would cancel the socket operations of all threads still running, and
    Windows cleans up when the process ends. Libraries (libcurl, libssh2) count their own WSAStartup()/WSACleanup() pairs.        */
inline
void initWinsock() //throw SysError
{
    static const int rcStartup = []
    {
        WSADATA wsaData = {};
        return ::WSAStartup(MAKEWORD(2, 2), &wsaData); //"returns the extended error code directly": no WSAGetLastError()
    }();
    if (rcStartup != 0)
        throw SysError(formatSystemError("WSAStartup", static_cast<ErrorCode>(rcStartup)));
}
#endif



class Socket //throw SysError
{
public:
    Socket(const Zstring& server, const Zstring& serviceName, int timeoutSec) //throw SysError
    {
        //GetAddrInfo(): "If the pNodeName parameter contains an empty string, all registered addresses on the local computer are returned."
        //               "If the pNodeName parameter points to a string equal to "localhost", all loopback addresses on the local computer are returned."
        if (trimCpy(server).empty())
            throw SysError(_("Server name must not be empty."));

#if defined ZEN_WIN //no SIGPIPE on Windows
        initWinsock(); //throw SysError
#else
        //verify that ::signal(SIGPIPE, SIG_IGN) was set globally for this process
        // => better alternative to ::send(..., MSG_NOSIGNAL) on Linux and ::setsockopt(SO_NOSIGPIPE) on macOS
        [[maybe_unused]] struct sigaction act {};
        assert(::sigaction(SIGPIPE, nullptr, &act) == 0 && act.sa_handler == SIG_IGN);
#endif

        Zstring nodeName = server; //macOS supports IDN out of the box, it seems :) - unlike Linux:
        if (!isAsciiString(server))
        {
            char* punyEncoded = nullptr;
#if defined ZEN_WIN //idn2_lookup_ul() expects the locale's encoding, which is not UTF-8 on Windows
            const auto idn2_lookup_ul = [](const char* src, char** lookupname, int flags)
            {
                return ::idn2_lookup_u8(reinterpret_cast<const uint8_t*>(src), reinterpret_cast<uint8_t**>(lookupname), flags);
            };
#endif
            int rc = idn2_lookup_ul(server.c_str(), &punyEncoded, IDN2_NFC_INPUT | IDN2_NONTRANSITIONAL); //follow libcurl/src/lib/idn.c
            if (rc != IDN2_OK)
                rc = idn2_lookup_ul(server.c_str(), &punyEncoded, IDN2_TRANSITIONAL); //fallback to TR46 Transitional mode for better IDNA2003 compatibility
            if (rc != IDN2_OK)
                throw SysError(formatSystemError("idn2_lookup_ul", replaceCpy(_("Error code %x"), L"%x", numberTo<std::wstring>(rc)), L""));
            ZEN_ON_SCOPE_EXIT(idn2_free(punyEncoded));

            nodeName = punyEncoded;
        }
        const addrinfo hints
        {
            .ai_flags    = AI_ADDRCONFIG, //return IPv4 address iff system supports it; dito for IPv6
            .ai_family   = AF_UNSPEC, //don't care if AF_INET or AF_INET6
            .ai_socktype = SOCK_STREAM, //we *do* care about this one!
        };

        addrinfo* servinfo = nullptr;
        ZEN_ON_SCOPE_EXIT(if (servinfo) ::freeaddrinfo(servinfo));

        const int rcGai = ::getaddrinfo(nodeName.c_str(), serviceName.c_str(), &hints, &servinfo);
        if (rcGai != 0)
            THROW_LAST_SYS_ERROR_GAI(rcGai);
        if (!servinfo)
            throw SysError(formatSystemError("getaddrinfo", L"", L"Empty server info."));

        const auto getConnectedSocket = [timeoutSec](const auto& /*addrinfo*/ ai)
        {
#if defined ZEN_MAC //no SOCK_CLOEXEC/SOCK_NONBLOCK: set them right after creation, with forks by zen locked out in between
            std::unique_lock fdLock = lockFdInheritance();
            SocketType testSocket = ::socket(ai.ai_family,    //int socket_family
                                             ai.ai_socktype,  //int socket_type
                                             ai.ai_protocol); //int protocol
            if (testSocket == invalidSocket)
                THROW_LAST_SYS_ERROR_WSA("socket");
            ZEN_ON_SCOPE_FAIL(closeSocket(testSocket));

            if (::fcntl(testSocket, F_SETFD, FD_CLOEXEC) == -1)
                THROW_LAST_SYS_ERROR_WSA("fcntl(FD_CLOEXEC)");
            fdLock.unlock();

            setNonBlocking(testSocket, true); //throw SysError

            //SIGPIPE is ignored process-wide (see assert above), but a library or a debugger may change that: no SIGPIPE for this socket
            int noSigPipe = 1;
            if (::setsockopt(testSocket, SOL_SOCKET, SO_NOSIGPIPE, &noSigPipe, sizeof(noSigPipe)) != 0)
                THROW_LAST_SYS_ERROR_WSA("setsockopt(SO_NOSIGPIPE)");
#elif defined ZEN_WIN
            //a socket handle is inheritable by default; with WSA_FLAG_NO_HANDLE_INHERIT it never is => no lockFdInheritance() needed
            SocketType testSocket = ::WSASocketW(ai.ai_family,    //int af
                                                 ai.ai_socktype,  //int type
                                                 ai.ai_protocol,  //int protocol
                                                 nullptr,         //LPWSAPROTOCOL_INFOW lpProtocolInfo
                                                 0,               //GROUP g
                                                 WSA_FLAG_OVERLAPPED /*like socket()*/ | WSA_FLAG_NO_HANDLE_INHERIT); //DWORD dwFlags
            if (testSocket == invalidSocket)
                THROW_LAST_SYS_ERROR_WSA("WSASocket");
            ZEN_ON_SCOPE_FAIL(closeSocket(testSocket));

            setNonBlocking(testSocket, true); //throw SysError
#else
            SocketType testSocket = ::socket(ai.ai_family,    //int socket_family
                                             SOCK_CLOEXEC | SOCK_NONBLOCK |
                                             ai.ai_socktype,  //int socket_type
                                             ai.ai_protocol); //int protocol
            if (testSocket == invalidSocket)
                THROW_LAST_SYS_ERROR_WSA("socket");
            ZEN_ON_SCOPE_FAIL(closeSocket(testSocket));
#endif

            if (::connect(testSocket, ai.ai_addr, static_cast<int>(ai.ai_addrlen)) != 0) //0 or SOCKET_ERROR(-1)
            {
#if defined ZEN_WIN
                if (::WSAGetLastError() != WSAEWOULDBLOCK)
                    THROW_LAST_SYS_ERROR_WSA("connect");
#else
                if (errno != EINPROGRESS)
                    THROW_LAST_SYS_ERROR_WSA("connect");
#endif

                fd_set writefds{};
                fd_set exceptfds{}; //mostly only relevant for connect()
                FD_SET(testSocket, &writefds);
                FD_SET(testSocket, &exceptfds);

                /*const*/ timeval tv{.tv_sec = timeoutSec};

                const int rv = ::select(
#if defined ZEN_WIN
                                   0,              //int nfds: "ignored"
#else
                                   testSocket + 1, //int nfds = "highest-numbered file descriptor in any of the three sets, plus 1"
#endif
                                   nullptr,       //fd_set* readfds
                                   &writefds,     //fd_set* writefds
                                   &exceptfds,    //fd_set* exceptfds
                                   &tv);          //const timeval* timeout
                if (rv < 0)
                    THROW_LAST_SYS_ERROR_WSA("select");

                if (rv == 0) //time-out!
#if defined ZEN_WIN
                    throw SysError(formatSystemError("select, " + utfTo<std::string>(_P("1 sec", "%x sec", timeoutSec)), static_cast<ErrorCode>(WSAETIMEDOUT)));
#else
                    throw SysError(formatSystemError("select, " + utfTo<std::string>(_P("1 sec", "%x sec", timeoutSec)), ETIMEDOUT));
#endif
                int error = 0;
                socklen_t optLen = sizeof(error);
                if (::getsockopt(testSocket, //[in]      SOCKET s
                                 SOL_SOCKET, //[in]      int    level
                                 SO_ERROR,   //[in]      int    optname
                                 reinterpret_cast<char*>(&error), //[out]     char*   optval
                                 &optLen)    //[in, out] socklen_t* optlen
                    != 0)
                    THROW_LAST_SYS_ERROR_WSA("getsockopt(SO_ERROR)");

                if (error != 0)
                    throw SysError(formatSystemError("connect, SO_ERROR", static_cast<ErrorCode>(error))/*== system error code, apparently!?*/);
            }

            setNonBlocking(testSocket, false); //throw SysError

            return testSocket;
        };

        /* getAddrInfo() often returns only one ai_family == AF_INET address, but more items are possible:
            facebook.com:  1 x AF_INET6, 3 x AF_INET
            microsoft.com: 5 x AF_INET            => server not allowing connection: hanging for 5x timeoutSec :(       */
        std::optional<SysError> firstError;
        for (const auto* /*::addrinfo*/ si = servinfo; si; si = si->ai_next)
            try
            {
                socket_ = getConnectedSocket(*si); //throw SysError; pass ownership
                firstError = std::nullopt;
                break;
            }
            catch (const SysError& e) { if (!firstError) firstError = e; }

        if (firstError)
            throw* firstError;
        assert(socket_ != invalidSocket); //list was non-empty, so there's either an error, or a valid socket
        ZEN_ON_SCOPE_FAIL(closeSocket(socket_));
        //-----------------------------------------------------------
        //configure *after* selecting appropriate socket: cfg-failure should not discard otherwise fine connection!

        int noDelay = 1; //disable Nagle algorithm: https://brooker.co.za/blog/2024/05/09/nagle.html
        //e.g. test case "website sync": 23% shorter comparison time!
        if (::setsockopt(socket_,                                 //_In_       SOCKET s
                         IPPROTO_TCP,                             //_In_       int    level
                         TCP_NODELAY,                             //_In_       int    optname
                         reinterpret_cast<const char*>(&noDelay), //_In_ const char*  optval
                         sizeof(noDelay)) != 0)                   //_In_       int    optlen
            THROW_LAST_SYS_ERROR_WSA("setsockopt(TCP_NODELAY)");
    }

    ~Socket() { closeSocket(socket_); }

    SocketType get() const { return socket_; }

private:
    Socket           (const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    SocketType socket_ = invalidSocket;
};


//more socket helper functions:
namespace
{
size_t tryReadSocket(SocketType socket, void* buffer, size_t bytesToRead) //throw SysError; may return short, only 0 means EOF!
{
    if (bytesToRead == 0) //"read() with a count of 0 returns zero" => indistinguishable from end of file! => check!
        throw std::logic_error(std::string(__FILE__) + '[' + numberTo<std::string>(__LINE__) + "] Contract violation!");

    int bytesReceived = 0;
    for (;;)
    {
        bytesReceived = ::recv(socket,                        //_In_  SOCKET s
                               static_cast<char*>(buffer),    //_Out_ char*  buf
                               static_cast<int>(bytesToRead), //_In_  int    len
                               0);                            //_In_  int    flags
#if defined ZEN_WIN
        if (bytesReceived >= 0 || ::WSAGetLastError() != WSAEINTR)
            break;
#else
        if (bytesReceived >= 0 || errno != EINTR)
            break;
#endif
    }
    if (bytesReceived < 0)
        THROW_LAST_SYS_ERROR_WSA("recv");

    ASSERT_SYSERROR(makeUnsigned(bytesReceived) <= bytesToRead); //better safe than sorry

    return bytesReceived; //"zero indicates end of file"
}


size_t tryWriteSocket(SocketType socket, const void* buffer, size_t bytesToWrite) //throw SysError; may return short! CONTRACT: bytesToWrite > 0
{
    if (bytesToWrite == 0)
        throw std::logic_error(std::string(__FILE__) + '[' + numberTo<std::string>(__LINE__) + "] Contract violation!");

    int bytesWritten = 0;
    for (;;)
    {
        bytesWritten = ::send(socket,                           //_In_       SOCKET s
                              static_cast<const char*>(buffer), //_In_ const char*  buf
                              static_cast<int>(bytesToWrite),   //_In_       int    len
                              0);                               //_In_       int    flags
#if defined ZEN_WIN
        if (bytesWritten >= 0 || ::WSAGetLastError() != WSAEINTR)
            break;
#else
        if (bytesWritten >= 0 || errno != EINTR)
            break;
#endif
    }
    if (bytesWritten < 0)
        THROW_LAST_SYS_ERROR_WSA("send");

    if (bytesWritten == 0)
        throw SysError(formatSystemError("send", L"", L"Zero bytes processed."));

    ASSERT_SYSERROR(makeUnsigned(bytesWritten) <= bytesToWrite); //better safe than sorry

    return bytesWritten;
}
}


//initiate termination of connection by sending TCP FIN package
inline
void shutdownSocketSend(SocketType socket) //throw SysError
{
#if defined ZEN_WIN
    if (::shutdown(socket, SD_SEND) != 0)
        THROW_LAST_SYS_ERROR_WSA("shutdown");
#else
    if (::shutdown(socket, SHUT_WR) != 0)
        THROW_LAST_SYS_ERROR_WSA("shutdown");
#endif
}


inline
void setNonBlocking(SocketType socket, bool nonBlocking) //throw SysError
{
#if defined ZEN_WIN
    u_long mode = nonBlocking ? 1 : 0;
    if (::ioctlsocket(socket, FIONBIO, &mode) != 0)
        THROW_LAST_SYS_ERROR_WSA(nonBlocking ? "ioctlsocket(FIONBIO, 1)" : "ioctlsocket(FIONBIO, 0)");
#else
    int flags = ::fcntl(socket, F_GETFL);
    if (flags == -1)
        THROW_LAST_SYS_ERROR("fcntl(F_GETFL)");

    if (nonBlocking)
        flags |= O_NONBLOCK;
    else
        flags &= ~O_NONBLOCK;

    if (::fcntl(socket, F_SETFL, flags) != 0)
        THROW_LAST_SYS_ERROR(nonBlocking ? "fcntl(F_SETFL, O_NONBLOCK)" : "fcntl(F_SETFL, ~O_NONBLOCK)");
#endif
}
}
