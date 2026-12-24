// Network check for the Windows port: zen/socket.h, zen/http.h (libcurl) and zen/open_ssl.h, built by "windows-report.sh net-check-exe"
// with llvm-mingw against the static libraries in the deps prefix, and run under Wine and on Windows by run-windows-check.sh.
// Apart from the checks in windows-check.cpp, which are about the libraries, these are about zen's code on top of them.
//
// Usage: windows-net-check.exe [--https <url> <CA file>] [--https-bad <url> <CA file>]
//   Without options: sockets and HTTP against a server in this program, on 127.0.0.1
//   --https <url> <CA file>      GET <url>: the server certificate must verify against the certificates in <CA file>
//   --https-bad <url> <CA file>  GET <url>: the request must fail certificate verification
// Exit code: the number of failed checks.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <zen/http.h>
#include <zen/open_ssl.h>
#include <zen/socket.h>
#include <libcurl/curl_wrap.h>

using namespace zen;


namespace
{
int failures = 0;

void check(bool ok, const std::string& what)
{
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what.c_str());
    std::fflush(stdout);
    if (!ok)
        ++failures;
}

std::string toStr(const std::wstring& str) { return utfTo<std::string>(replaceCpy(str, L'\n', L' ')); }


template <class Function>
std::string getError(Function fun) //returns empty string if there was none
{
    try
    {
        fun(); //throw SysError
        return {};
    }
    catch (const SysError& e) { return toStr(e.toString()); }
}


//Winsock itself, not zen's code: a server on 127.0.0.1 that handles one connection after the other
class LocalServer
{
public:
    LocalServer()
    {
        initWinsock(); //throw SysError
        listener_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
        int addrLen = sizeof(addr);
        if (listener_ == INVALID_SOCKET ||
            ::bind(listener_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
            ::listen(listener_, SOMAXCONN) != 0 ||
            ::getsockname(listener_, reinterpret_cast<sockaddr*>(&addr), &addrLen) != 0)
            throw SysError(L"local server: can't listen: " + numberTo<std::wstring>(::WSAGetLastError()));
        port_ = ::ntohs(addr.sin_port);

        worker_ = std::thread([this]
        {
            for (;;)
            {
                const SOCKET s = ::accept(listener_, nullptr, nullptr);
                if (s == INVALID_SOCKET) //closed by destructor
                    return;
                handle(s);
                ::closesocket(s);
            }
        });
    }

    ~LocalServer()
    {
        ::closesocket(listener_);
        worker_.join();
    }

    Zstring getPort() const { return numberTo<Zstring>(port_); }
    std::string getUrl(const std::string& path) const { return "http://127.0.0.1:" + numberTo<std::string>(port_) + path; }

private:
    static void sendAll(SOCKET s, const std::string& data)
    {
        for (size_t pos = 0; pos < data.size();)
        {
            const int rv = ::send(s, data.data() + pos, static_cast<int>(std::min<size_t>(data.size() - pos, 1024 * 1024)), 0);
            if (rv <= 0)
                return;
            pos += rv;
        }
    }

    void handle(SOCKET s) const
    {
        std::string request;
        char buf[64 * 1024];
        auto receive = [&]
        {
            const int rv = ::recv(s, buf, sizeof(buf), 0);
            if (rv > 0)
                request.append(buf, rv);
            return rv > 0;
        };
        while (!contains(request, "\r\n\r\n"))
            if (!receive())
            {
                sendAll(s, "echo:" + request); //no HTTP: answer after the client has ended its side of the connection
                return;
            }

        size_t contentLength = 0;
        for (const std::string_view line : splitCpy<std::string_view>(request, '\n', SplitOnEmpty::skip))
            if (startsWithAsciiNoCase(line, "Content-Length:"))
                contentLength = stringTo<size_t>(afterFirst(line, ':', IfNotFoundReturn::none));
        while (afterFirst(request, "\r\n\r\n", IfNotFoundReturn::none).size() < contentLength)
            if (!receive())
                return;

        const std::string path = beforeFirst(afterFirst(request, ' ', IfNotFoundReturn::none), ' ', IfNotFoundReturn::none);
        auto respond = [&](const std::string& status, const std::string& headers, const std::string& body)
        {
            sendAll(s, "HTTP/1.1 " + status + "\r\n" + headers + "Content-Length: " + numberTo<std::string>(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        };
        if (path == "/hello")
            respond("200 OK", "", "hello");
        else if (path == "/big")
            respond("200 OK", "", std::string(5'000'000, 'x'));
        else if (path == "/redirect")
            respond("302 Found", "Location: " + getUrl("/hello") + "\r\n", "");
        else if (path == "/post")
            respond("200 OK", "", beforeFirst(request, ' ', IfNotFoundReturn::none) + ' ' + afterFirst(request, "\r\n\r\n", IfNotFoundReturn::none));
        else
            respond("404 Not Found", "", "no such page");
    }

    SOCKET listener_ = INVALID_SOCKET;
    unsigned short port_ = 0;
    std::thread worker_;
};


std::string readAll(const Socket& socket) //throw SysError
{
    std::string output;
    char buf[1024];
    while (const size_t bytesRead = tryReadSocket(socket.get(), buf, sizeof(buf))) //throw SysError
        output.append(buf, bytesRead);
    return output;
}


void checkSockets(const LocalServer& server)
{
    try
    {
        const Socket socket("127.0.0.1", server.getPort(), 10 /*timeoutSec*/); //throw SysError

        DWORD handleFlags = 0;
        check(::GetHandleInformation(reinterpret_cast<HANDLE>(socket.get()), &handleFlags) && !(handleFlags & HANDLE_FLAG_INHERIT), "socket: not inherited by child processes");

        BOOL noDelay = FALSE;
        int optLen = sizeof(noDelay);
        check(::getsockopt(socket.get(), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char*>(&noDelay), &optLen) == 0 && noDelay, "socket: TCP_NODELAY");

        const std::string text = "ping \xE6\x97\xA5";
        const size_t bytesWritten = tryWriteSocket(socket.get(), text.data(), text.size()); //throw SysError
        shutdownSocketSend(socket.get()); //throw SysError
        check(bytesWritten == text.size() && readAll(socket) == "echo:" + text, "socket: write, end of transmission, blocking read until end of stream");
    }
    catch (const SysError& e) { check(false, "socket: " + toStr(e.toString())); }

    //errors: named after the Winsock codes
    std::string error = getError([] { Socket("127.0.0.1", "1", 10 /*timeoutSec*/); }); //a port without a server
    check(contains(error, "WSAECONNREFUSED"), "socket: connection refused: " + error);

    error = getError([] { Socket("no-such-host.invalid", "80", 10 /*timeoutSec*/); });
    check(contains(error, "WSA") && contains(error, "[getaddrinfo]"), "socket: unknown host: " + error);

    error = getError([] { Socket("b\xC3\xBC" "cher.invalid", "80", 10 /*timeoutSec*/); }); //punycode by libidn2
    check(contains(error, "WSA") && contains(error, "[getaddrinfo]"), "socket: unknown international host: " + error);

    error = getError([] { Socket(" ", "80", 10 /*timeoutSec*/); });
    check(!error.empty(), "socket: empty host: " + error);

    const auto startTime = std::chrono::steady_clock::now();
    error = getError([] { Socket("192.0.2.1", "80", 2 /*timeoutSec*/); }); //TEST-NET-1: never answers (or the network says so at once)
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - startTime).count();
    check(contains(error, "WSA") && seconds <= 5, "socket: no answer: " + error);
}


void checkHttp(const LocalServer& server)
{
    auto get = [](const std::string& url) { return sendHttpGet(utfTo<Zstring>(url), "FFS-Net-Check", Zstring()).readAll(nullptr); }; //throw SysError

    std::string error = getError([&]
    {
        check(get(server.getUrl("/hello")) == "hello", "HTTP GET");
        check(get(server.getUrl("/redirect")) == "hello", "HTTP GET with redirect");
        check(get(server.getUrl("/big")) == std::string(5'000'000, 'x'), "HTTP GET of 5 MB");
        check(sendHttpPost(utfTo<Zstring>(server.getUrl("/post")), {{"name", "a b&c"}}, nullptr, "FFS-Net-Check", Zstring()).readAll(nullptr) == "POST name=a+b%26c", "HTTP POST");
    });
    check(error.empty(), "HTTP: no error " + error);

    error = getError([&] { get(server.getUrl("/missing")); });
    check(contains(error, "404"), "HTTP status 404: " + error);

    error = getError([&] { get("http://127.0.0.1:1/"); });
    check(contains(error, "CURLE_COULDNT_CONNECT"), "HTTP without a server: " + error);

    error = getError([&] { get("http://b\xC3\xBC" "cher.invalid/"); }); //UTF-8 => punycode by libcurl
    check(contains(error, "CURLE_COULDNT_RESOLVE_HOST"), "HTTP: unknown international host: " + error);

    //downloads on several threads
    std::atomic<int> okCount = 0;
    std::vector<std::thread> workers;
    for (int i = 0; i < 8; ++i)
        workers.emplace_back([&] { getError([&] { if (get(server.getUrl("/big")).size() == 5'000'000) ++okCount; }); });
    for (std::thread& worker : workers)
        worker.join();
    check(okCount == 8, "HTTP: 8 downloads at a time");
}


void checkOpenSsl()
{
    const std::string error = getError([]
    {
        std::string error2 = getError([] { convertRsaKey("not a key", RsaStreamType::pkix, RsaStreamType::raw, true /*publicKey*/); });
        check(contains(error2, "PEM_read_bio_PUBKEY"), "OpenSSL: invalid key: " + error2);

        error2 = getError([] { verifySignature("message", "signature", "not a key", RsaStreamType::pkix); });
        check(!error2.empty(), "OpenSSL: signature without a key: " + error2);

        //made for this check with openssl genrsa, openssl dgst -sha256 -sign; the private key was deleted
        const std::string publicKey =
            "-----BEGIN PUBLIC KEY-----\n"
            "MIGfMA0GCSqGSIb3DQEBAQUAA4GNADCBiQKBgQDveyTX44il1guGFa9nTv6UK08u\n"
            "j04lsPxBoxGJar5XTL5hoFmt/uPWg5/yeXU85WFzAwSV+claNk3WwphBZafCto2u\n"
            "t2BZdy9sL5YwoTVJzuJup18q59CJhRLr11ZcKKXAhJ20wsbBLG9E0wwmDtfA+HVm\n"
            "GrMyA2ffJjZ3Bn07PwIDAQAB\n"
            "-----END PUBLIC KEY-----\n";
        const std::string pkcs1 = convertRsaKey(publicKey, RsaStreamType::pkix,  RsaStreamType::pkcs1, true /*publicKey*/); //throw SysError
        const std::string raw   = convertRsaKey(pkcs1,     RsaStreamType::pkcs1, RsaStreamType::raw,   true);              //
        const std::string pkix  = convertRsaKey(raw,       RsaStreamType::raw,   RsaStreamType::pkix,  true);              //
        check(contains(pkcs1, "BEGIN RSA PUBLIC KEY") && raw.size() == 140 && replaceCpy(pkix, "\n", "") == replaceCpy(publicKey, "\n", ""), "OpenSSL: public key PKIX => PKCS#1 => raw => PKIX");

        const std::string signatureHex =
            "86bb31289488a83a137b1693f0edbf7370cf84112503e627b961374c087c7abe"
            "6875eac4f743ab0b0b6052010b97d96ed4dff84e55a64b3b55b4f47914a51066"
            "9ee6c1f419318355ccff7774f51dc01834ecdd23d4880eb26fccaa3f751e6c77"
            "c506655632ed4d3fe6417feaf20bbd7da5736e2c52aa3b42eeb215f57f0e2a9f";
        std::string signature;
        for (size_t i = 0; i < signatureHex.size(); i += 2)
            signature += unhexify(signatureHex[i], signatureHex[i + 1]);
        verifySignature("signed message", signature, publicKey, RsaStreamType::pkix); //throw SysError
        error2 = getError([&] { verifySignature("signed massage", signature, publicKey, RsaStreamType::pkix); });
        check(!error2.empty(), "OpenSSL: signature of another message: " + error2);
    });
    check(error.empty(), "OpenSSL: no error " + error);
}
}


int main(int argc, char* argv[])
{
    libcurlInit(); //includes openSslInit()
    try
    {
        const LocalServer server; //throw SysError
        checkSockets(server);
        checkHttp(server);
    }
    catch (const SysError& e) { check(false, toStr(e.toString())); }
    checkOpenSsl();

    for (int i = 1; i + 2 < argc; i += 3)
    {
        const std::string option = argv[i];
        const Zstring url = argv[i + 1];
        const Zstring caFile = argv[i + 2];
        if (option != "--https" && option != "--https-bad")
        {
            std::printf("unknown option %s\n", argv[i]);
            return 100;
        }
        size_t bytesReceived = 0;
        const std::string error = getError([&] { bytesReceived = sendHttpGet(url, "FFS-Net-Check", caFile).readAll(nullptr).size(); });
        if (option == "--https")
            check(error.empty() && bytesReceived > 0, "HTTPS GET " + utfTo<std::string>(url) + ", certificates in " + utfTo<std::string>(caFile) + ": " +
                  (error.empty() ? numberTo<std::string>(bytesReceived) + " bytes" : error));
        else
            check(contains(error, "CURLE_PEER_FAILED_VERIFICATION"), "HTTPS GET " + utfTo<std::string>(url) + ", certificates in " + utfTo<std::string>(caFile) + ", is refused: " + error);
    }
    libcurlTearDown();

    std::printf("%d failed\n", failures);
    return failures;
}
