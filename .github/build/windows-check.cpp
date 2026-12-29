// Toolchain check for the Windows cross build (FFS_TARGET=win-x86_64): a console program built by
// "windows-report.sh check-exe" with llvm-mingw against the static libraries in the deps prefix. It proves that the
// toolchain's output runs and that each library links and works, under Wine and on Windows; it contains no FreeFileSync code.
//
// Usage: windows-check.exe [--https <url>] [--https-bad <url>]
//   --https <url>      GET <url> with libcurl's defaults: the server certificate must verify against the Windows store
//   --https-bad <url>  GET <url>, whose certificate is not trusted: the request must fail certificate verification
// Exit code: the number of failed checks.
#include <windows.h>

#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#include <curl/curl.h>
#include <idn2.h>
#include <libssh2.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <zlib.h>

#include <wx/image.h>
#include <wx/init.h>
#include <wx/string.h>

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

void info(const std::string& text)
{
    std::printf("     %s\n", text.c_str());
    std::fflush(stdout);
}

void checkWindows()
{
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    OSVERSIONINFOW vi{};
    vi.dwOSVersionInfoSize = sizeof(vi);
    //GetVersionEx() reports Windows 8 to a program without a manifest; RtlGetVersion() doesn't lie
    if (auto rtlGetVersion = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(::GetProcAddress(ntdll, "RtlGetVersion"))))
        rtlGetVersion(&vi);
    std::string text = std::format("Windows {}.{}.{}", vi.dwMajorVersion, vi.dwMinorVersion, vi.dwBuildNumber);
    using WineGetVersionFn = const char*(CDECL*)();
    if (auto wineGetVersion = reinterpret_cast<WineGetVersionFn>(reinterpret_cast<void*>(::GetProcAddress(ntdll, "wine_get_version"))))
        text += std::format(" (Wine {})", wineGetVersion());
    check(vi.dwMajorVersion >= 10, text);
    info(std::format("built with {}, libc++ {}, mingw-w64 {}, _WIN32_WINNT 0x{:04X}", __VERSION__, _LIBCPP_VERSION, __MINGW64_VERSION_STR, _WIN32_WINNT));
}

void checkCppLibrary()
{
    char buf[64];
    const auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), 0.1);
    double back = 0;
    const auto [ptr, ec2] = std::from_chars(buf, end, back);
    check(ec == std::errc() && ec2 == std::errc() && std::string_view(buf, end) == "0.1" && back == 0.1 && ptr == end,
          "to_chars/from_chars(double) round trip: " + std::string(buf, end));

    check(std::format("{:.3f} {:>4}", 3.14159, 42) == "3.142   42", "std::format");

    std::atomic<int> counter = 0;
    {
        std::jthread worker([&](std::stop_token stop)
        {
            while (!stop.stop_requested())
                std::this_thread::yield();
            counter = 1;
        });
    } //jthread requests stop and joins
    check(counter == 1, "std::jthread with stop_token");

    //non-ASCII names through std::filesystem and fstream: libc++ has to call the wide (UTF-16) Win32 functions
    namespace fs = std::filesystem;
    std::error_code fsEc;
    const fs::path dir = fs::temp_directory_path(fsEc) / fs::path(u8"ffs-check-\u00fc\u65e5\u672c");
    fs::remove_all(dir, fsEc);
    const bool created = fs::create_directory(dir, fsEc);
    const fs::path file = dir / fs::path(u8"\u00e4\u00f6\u00fc.txt");
    {
        std::ofstream out(file);
        out << "content";
    }
    const DWORD attr = ::GetFileAttributesW(file.wstring().c_str());
    const bool exists = attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
    const auto size = fs::file_size(file, fsEc);
    fs::remove_all(dir, fsEc);
    check(created && exists && size == 7 && !fs::exists(dir), "std::filesystem and fstream with a non-ASCII path: " + std::string(reinterpret_cast<const char*>(dir.u8string().c_str())));
}

void checkZlib()
{
    const std::string input(1000, 'x');
    uLongf packedLen = compressBound(static_cast<uLong>(input.size()));
    std::string packed(packedLen, '\0');
    bool ok = compress(reinterpret_cast<Bytef*>(packed.data()), &packedLen, reinterpret_cast<const Bytef*>(input.data()), static_cast<uLong>(input.size())) == Z_OK;
    std::string output(input.size(), '\0');
    uLongf outputLen = static_cast<uLongf>(output.size());
    ok = ok && uncompress(reinterpret_cast<Bytef*>(output.data()), &outputLen, reinterpret_cast<const Bytef*>(packed.data()), packedLen) == Z_OK;
    check(ok && output == input && packedLen < 100, std::format("zlib {}: compress and uncompress", zlibVersion()));
}

void checkOpenSsl()
{
    check(OPENSSL_init_ssl(0, nullptr) == 1, std::string("OpenSSL: ") + OpenSSL_version(OPENSSL_VERSION));
    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int mdLen = 0;
    std::string hex;
    if (EVP_Digest("abc", 3, md, &mdLen, EVP_sha256(), nullptr) == 1)
        for (unsigned int i = 0; i < mdLen; ++i)
            hex += std::format("{:02x}", md[i]);
    check(hex == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "OpenSSL SHA-256");
    //the built-in directories must be Windows paths that only administrators can write to, never a path of the build machine
    for (const int which : {OPENSSL_DIR, OPENSSL_ENGINES_DIR, OPENSSL_MODULES_DIR})
    {
        const std::string dir = OpenSSL_version(which);
        check(dir.find("\"C:/Program Files/") != std::string::npos && dir.find("/home/") == std::string::npos, "OpenSSL " + dir);
    }
}

void checkLibssh2()
{
    const char* version = libssh2_version(0);
    check(version != nullptr && libssh2_init(0) == 0, std::string("libssh2 ") + (version ? version : "?") + ": init");
    libssh2_exit();
}

void checkLibidn2()
{
    char* ascii = nullptr;
    const int rc = idn2_to_ascii_8z("b\xC3\xBC" "cher.example", &ascii, IDN2_NFC_INPUT | IDN2_NONTRANSITIONAL);
    check(rc == IDN2_OK && ascii && std::strcmp(ascii, "xn--bcher-kva.example") == 0,
          std::string("libidn2 ") + idn2_check_version(nullptr) + ": b\xC3\xBC" "cher.example -> " + (ascii ? ascii : idn2_strerror(rc)));
    idn2_free(ascii);
}

bool hasProtocol(const curl_version_info_data* vi, std::string_view name)
{
    for (const char* const* p = vi->protocols; *p; ++p)
        if (name == *p)
            return true;
    return false;
}

void checkCurl()
{
    check(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK, std::string("libcurl: ") + curl_version());
    const curl_version_info_data* vi = curl_version_info(CURLVERSION_NOW);
    check(vi->features & CURL_VERSION_SSL && vi->ssl_version && std::string_view(vi->ssl_version).starts_with("OpenSSL"), "libcurl uses OpenSSL");
    check(vi->features & CURL_VERSION_LIBZ, "libcurl has zlib");
    check(vi->features & CURL_VERSION_IDN, "libcurl has IDN (libidn2)");
    check(hasProtocol(vi, "https") && hasProtocol(vi, "ftp") && hasProtocol(vi, "ftps") && hasProtocol(vi, "sftp"), "libcurl has HTTPS, FTP, FTPS and SFTP");
    //no CA bundle or path of the build machine: certificates come from the Windows store (--enable-ca-native)
    check(vi->cainfo == nullptr && vi->capath == nullptr,
          std::format("libcurl has no built-in CA bundle or path (cainfo {}, capath {})", vi->cainfo ? vi->cainfo : "none", vi->capath ? vi->capath : "none"));
}

size_t discard(char*, size_t size, size_t count, void*) { return size * count; }

CURLcode httpsGet(const char* url, std::string& error)
{
    char errorBuf[CURL_ERROR_SIZE] = {};
    CURL* curl = curl_easy_init();
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discard);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errorBuf);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
    const CURLcode rc = curl_easy_perform(curl);
    curl_easy_cleanup(curl);
    error = errorBuf[0] ? errorBuf : curl_easy_strerror(rc);
    return rc;
}

void checkWx()
{
    wxInitializer init;
    check(init.IsOk(), wxString(wxVERSION_STRING).utf8_string() + ": initialized");
    const wxString s = wxString::FromUTF8("\xC3\xBC\xE6\x97\xA5");
    check(s.length() == 2 && s.utf8_string() == "\xC3\xBC\xE6\x97\xA5", "wxString UTF-8 round trip");
    wxImage image(4, 4);
    image.SetRGB(1, 2, 200, 100, 50);
    check(image.IsOk() && image.GetRed(1, 2) == 200 && image.GetBlue(1, 2) == 50, "wxImage (wx core)");
}
}


int main(int argc, char* argv[])
{
    checkWindows();
    checkCppLibrary();
    checkZlib();
    checkOpenSsl();
    checkLibssh2();
    checkLibidn2();
    checkCurl();
    checkWx();

    for (int i = 1; i + 1 < argc; i += 2)
    {
        const std::string_view option = argv[i];
        const char* url = argv[i + 1];
        std::string error;
        if (option == "--https")
        {
            const CURLcode rc = httpsGet(url, error);
            check(rc == CURLE_OK, std::format("HTTPS GET {} verifies the server certificate: {}", url, rc == CURLE_OK ? "done" : error));
        }
        else if (option == "--https-bad")
        {
            const CURLcode rc = httpsGet(url, error);
            check(rc == CURLE_PEER_FAILED_VERIFICATION, std::format("HTTPS GET {} is refused for its certificate: {} ({})", url, error, static_cast<int>(rc)));
        }
        else
        {
            std::printf("unknown option %s\n", argv[i]);
            return 100;
        }
    }
    curl_global_cleanup();

    std::printf("%d failed\n", failures);
    return failures;
}
