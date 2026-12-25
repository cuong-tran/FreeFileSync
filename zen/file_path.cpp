// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "file_path.h"
#include "thread.h"
#include "zstring.h"
#include "build_info.h"
#if defined ZEN_WIN
    #include "win.h"
#else
    #include <unistd.h>
#endif
#if defined ZEN_MAC
    #include <crt_externs.h> //_NSGetEnviron
#endif

using namespace zen;


std::optional<PathComponents> zen::parsePathComponents(const Zstring& itemPath)
{
    auto doParse = [&](int sepCountVolumeRoot, bool rootWithSep) -> std::optional<PathComponents>
    {
        assert(sepCountVolumeRoot > 0);
        const Zstring itemPathPf = appendSeparator(itemPath); //simplify analysis of root without separator, e.g. \\server-name\share

        for (auto it = itemPathPf.begin(); it != itemPathPf.end(); ++it)
            if (*it == FILE_NAME_SEPARATOR)
                if (--sepCountVolumeRoot == 0)
                {
                    Zstring rootPath(itemPathPf.begin(), rootWithSep ? it + 1 : it);

                    Zstring relPath(it + 1, itemPathPf.end());
                    trim(relPath, TrimSide::both, [](Zchar c) { return c == FILE_NAME_SEPARATOR; });

                    return PathComponents{std::move(rootPath), std::move(relPath)};
                }
        return {};
    };

    std::optional<PathComponents> pc; //"/media/zenju/" and "/Volumes/" should not fail to parse

#if defined ZEN_WIN
    //drive: "C:\" (also "C:", which appendSeparator() completes); network share: "\\server\share" (without separator, like the
    //volume roots above); a share needs both names
    //"?:\": a volume that could not be found, see zen/resolve_path.cpp: a valid path for us, but not for any file access
    if (itemPath.size() >= 2 && (isAsciiAlpha(itemPath[0]) || itemPath[0] == '?') && itemPath[1] == ':' && (itemPath.size() == 2 || itemPath[2] == FILE_NAME_SEPARATOR))
        pc = doParse(1 /*sepCountVolumeRoot*/, true /*rootWithSep*/);
    else if (startsWith(itemPath, Zstr("\\\\")) && !startsWith(itemPath, Zstr("\\\\?\\")) && !startsWith(itemPath, Zstr("\\\\.\\")))
    {
        const Zstring share = afterFirst(Zstring(itemPath.begin() + 2, itemPath.end()), FILE_NAME_SEPARATOR, IfNotFoundReturn::none);
        if (!startsWith(itemPath, Zstr("\\\\") + Zstring(1, FILE_NAME_SEPARATOR)) && !beforeFirst(share, FILE_NAME_SEPARATOR, IfNotFoundReturn::all).empty())
            pc = doParse(4 /*sepCountVolumeRoot*/, false /*rootWithSep*/);
    }
    return pc;
#endif

#if defined ZEN_MAC
    if (!pc && startsWith(itemPath, "/Volumes/")) //e.g. /Volumes/DEVICE_NAME: mount points of external/network volumes
        pc = doParse(3 /*sepCountVolumeRoot*/, false /*rootWithSep*/);
#elif defined ZEN_LINUX
    if (!pc && startsWith(itemPath, "/mnt/")) //e.g. /mnt/DEVICE_NAME
        pc = doParse(3 /*sepCountVolumeRoot*/, false /*rootWithSep*/);

    if (!pc && startsWith(itemPath, "/media/")) //Ubuntu: e.g. /media/zenju/DEVICE_NAME
        if (const std::optional<Zstring> username = getEnvironmentVar("USER"))
            if (startsWith(itemPath, "/media/" + *username + "/"))
                pc = doParse(4 /*sepCountVolumeRoot*/, false /*rootWithSep*/);

    if (!pc && startsWith(itemPath, "/run/media/")) //CentOS, Suse: e.g. /run/media/zenju/DEVICE_NAME
        if (const std::optional<Zstring> username = getEnvironmentVar("USER"))
            if (startsWith(itemPath, "/run/media/" + *username + "/"))
                pc = doParse(5 /*sepCountVolumeRoot*/, false /*rootWithSep*/);

    if (!pc && startsWith(itemPath, "/run/user/")) //Ubuntu, e.g.: /run/user/1000/gvfs/smb-share:server=192.168.62.145,share=folder
    {
        Zstring tmp(itemPath.begin() + strSize("/run/user/"), itemPath.end());
        tmp = beforeFirst(tmp, "/gvfs/", IfNotFoundReturn::none);
        if (!tmp.empty() && std::all_of(tmp.begin(), tmp.end(), [](const char c) { return isDigit(c); }))
        /**/pc = doParse(6 /*sepCountVolumeRoot*/, false /*rootWithSep*/);
    }
#endif


    if (!pc && startsWith(itemPath, "/"))
        pc = doParse(1 /*sepCountVolumeRoot*/, true /*rootWithSep*/);

    return pc;
}


std::optional<Zstring> zen::getParentFolderPath(const Zstring& itemPath)
{
    if (const std::optional<PathComponents> pc = parsePathComponents(itemPath))
    {
        if (pc->relPath.empty())
            return std::nullopt;

        return appendPath(pc->rootPath, beforeLast(pc->relPath, FILE_NAME_SEPARATOR, IfNotFoundReturn::none));
    }
    assert(itemPath.empty());
    return std::nullopt;
}


Zstring zen::getFileExtension(const ZstringView filePath)
{
    const ZstringView fileName = afterLast(filePath, FILE_NAME_SEPARATOR, IfNotFoundReturn::all);
    return Zstring(afterLast(fileName, Zstr('.'), IfNotFoundReturn::none));
}


Zstring zen::appendSeparator(Zstring path) //support rvalue references!
{
    assert(!endsWith(path, FILE_NAME_SEPARATOR == Zstr('/') ? Zstr('\\' ) : Zstr('/' )));

    if (!endsWith(path, FILE_NAME_SEPARATOR))
        path += FILE_NAME_SEPARATOR;
    return path; //returning a by-value parameter => RVO if possible, r-value otherwise!
}


bool zen::isValidRelPath(const ZstringView relPath)
{
    //relPath is expected to use FILE_NAME_SEPARATOR!
    if constexpr (FILE_NAME_SEPARATOR != Zstr('/' )) if (contains(relPath, Zstr('/' ))) return false;
    if constexpr (FILE_NAME_SEPARATOR != Zstr('\\')) if (contains(relPath, Zstr('\\'))) return false;

    const Zchar doubleSep[] = {FILE_NAME_SEPARATOR, FILE_NAME_SEPARATOR, 0};
    return !startsWith(relPath, FILE_NAME_SEPARATOR) && !endsWith(relPath, FILE_NAME_SEPARATOR) &&
           !contains(relPath, doubleSep);
}


Zstring zen::appendPath(const Zstring& basePath, const Zstring& relPath)
{
    assert(isValidRelPath(relPath));
    if (relPath.empty())
        return basePath; //with or without path separator, e.g. C:\ or C:\folder

    //assert(!basePath.empty());
    if (basePath.empty()) //basePath might be a relative path, too!
        return relPath;

    if (endsWith(basePath, FILE_NAME_SEPARATOR))
        return basePath + relPath;

    Zstring output = basePath;
    output.reserve(basePath.size() + 1 + relPath.size());     //append all three strings using a single memory allocation
    return std::move(output) + FILE_NAME_SEPARATOR + relPath; //
}


/* https://docs.microsoft.com/de-de/windows/desktop/Intl/handling-sorting-in-your-applications

    Perf test: compare strings 10 mio times; 64 bit build
    -----------------------------------------------------
        string a = "Fjk84$%kgfj$%T\\\\Gffg\\gsdgf\\fgsx----------d-"
        string b = "fjK84$%kgfj$%T\\\\gfFg\\gsdgf\\fgSy----------dfdf"

    Windows (UTF16 wchar_t)
      4 ns | wcscmp
     67 ns | CompareStringOrdinalFunc+ + bIgnoreCase
    314 ns | LCMapString + wmemcmp

    OS X (UTF8 char)
       6 ns | strcmp
      98 ns | strcasecmp
     120 ns | strncasecmp + std::min(sizeLhs, sizeRhs);
     856 ns | CFStringCreateWithCString       + CFStringCompare(kCFCompareCaseInsensitive)
    1110 ns | CFStringCreateWithCStringNoCopy + CFStringCompare(kCFCompareCaseInsensitive)
    ________________________
    time per call | function                                                   */

std::weak_ordering zen::compareNativePath(const Zstring& lhs, const Zstring& rhs)
{
    assert(!contains(lhs, Zchar('\0'))); //don't expect embedded nulls!
    assert(!contains(rhs, Zchar('\0'))); //

#if defined ZEN_MAC
    /*  APFS/HFS+ volumes are case-insensitive (but case-preserving) by default and always normalization-insensitive
        => follow the default, independent of the actual volume: equal if equal after Unicode normalization and upper-case
        mapping; a case-sensitive APFS volume still compares "a" and "A" as the same path here */
    return compareNoCase(lhs, rhs);
#elif defined ZEN_WIN
    /*  NTFS, FAT, exFAT and SMB shares are case-insensitive (but case-preserving) and normalization-sensitive: they upper-case
        each UTF-16 code unit by a fixed table and keep NFC and NFD names apart => compare the same way (like upstream's
        CompareStringOrdinal(bIgnoreCase)); a folder with per-directory case sensitivity (WSL) still compares "a" and "A" as equal */
    return compareNoCaseOrdinal(lhs, rhs);
#else
    return lhs <=> rhs;
#endif

}


namespace
{
    constinit Global<const std::unordered_map<Zstring, Zstring>> globalEnvVars;
#if !defined ZEN_WIN
    GLOBAL_RUN_ONCE(getEnvironmentVar("")); //ensure init happens during static construction at the latest (=> very likely on main thread)
    //                                        so that accessing environ/_NSGetEnviron should be thread-safe
#endif
}


std::optional<Zstring> zen::getEnvironmentVar(const ZstringView name)
{
    /*  const char* buffer = ::getenv(name); => NO! *not* thread-safe: returns pointer to internal memory!
                                                might change after setenv(), allegedly possible even after another getenv()!

        getenv_s() to the rescue!? not implemented on GCC, apparently *still* not threadsafe!!!

        => *eff* this: make a global copy during start up! */
#if defined ZEN_WIN
    //GetEnvironmentVariableW() is thread-safe (unlike getenv()), and Windows variable names are case-insensitive, so ask Windows
    //each time instead of keeping a copy
    (void)globalEnvVars;
    if (name.empty())
        return {};
    const std::wstring nameW = utfTo<std::wstring>(name);
    std::wstring buf(1024, L'\0');
    for (;;)
    {
        ::SetLastError(ERROR_SUCCESS); //an empty variable returns 0, like an unset one
        const DWORD len = ::GetEnvironmentVariableW(nameW.c_str(), buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0)
        {
            if (::GetLastError() == ERROR_ENVVAR_NOT_FOUND)
                return {};
            return Zstring(); //set, but empty
        }
        if (len < buf.size())
            return utfTo<Zstring>(std::wstring_view(buf.data(), len));
        buf.resize(len); //len includes the terminating null when the buffer is too small
    }
#endif
    globalEnvVars.setOnce([] //don't just rely on GLOBAL_RUN_ONCE: allow calling this function at ANY time during static initialization
    {
        assert(runningOnMainThread());

        auto envVars = std::make_unique<std::unordered_map<Zstring, Zstring>>();
#if defined ZEN_MAC
        if (char** line = *::_NSGetEnviron()) //"environ" is not available to shared libraries/bundles on macOS
#else
        if (char** line = environ)
#endif
            for (; *line; ++line)
            {
                const std::string_view l(*line);
                envVars->emplace(beforeFirst(l, '=', IfNotFoundReturn::all),
                                 afterFirst (l, '=', IfNotFoundReturn::none));
            }

        return envVars;
    });

    if (auto envVars = globalEnvVars.get())
    {
        if (const auto it = envVars->find(name);
            it != envVars->end())
            return it->second;
    }
    else
        assert(false); //access during global shutdown => SOL!

    return {};
}




#if defined ZEN_WIN
std::wstring zen::toWinApiPath(const Zstring& path)
{
    std::wstring pathW = utfTo<std::wstring>(path);

    if (startsWith(pathW, LR"(\\?\)") || startsWith(pathW, LR"(\\.\)")) //prefixed already, or a device path (\\.\PhysicalDrive0)
        return pathW;

    const bool drivePath = pathW.size() >= 3 && isAsciiAlpha(pathW[0]) && pathW[1] == L':' && (pathW[2] == L'\\' || pathW[2] == L'/');
    const bool uncPath   = pathW.size() >= 3 && (pathW[0] == L'\\' || pathW[0] == L'/') && (pathW[1] == L'\\' || pathW[1] == L'/') &&
                           pathW[2] != L'\\' && pathW[2] != L'/';
    if (!drivePath && !uncPath) //relative ("folder\file", "C:file", "\\file"): resolved by Win32 against the current directory
        return pathW;

    std::replace(pathW.begin(), pathW.end(), L'/', L'\\');

    //"." and ".." elements are not resolved for a prefixed path: leave those to Win32 (FreeFileSync's paths never have them)
    bool hasDotElement = false;
    split(pathW, L'\\', [&](const std::wstring_view elem) { if (elem == L"." || elem == L"..") hasDotElement = true; });
    if (hasDotElement)
        return pathW;

    if (drivePath)
        return LR"(\\?\)" + pathW;
    else
        return LR"(\\?\UNC\)" + pathW.substr(2);
}


Zstring zen::fromWinApiPath(std::wstring_view path)
{
    if (startsWith(path, LR"(\\?\UNC\)"))
        return utfTo<Zstring>(LR"(\\)" + std::wstring(path.substr(8)));
    if (startsWith(path, LR"(\\?\)") && path.size() >= 6 && isAsciiAlpha(path[4]) && path[5] == L':') //\\?\C:..., not \\?\Volume{GUID}\...
        return utfTo<Zstring>(path.substr(4));
    return utfTo<Zstring>(path);
}
#endif
