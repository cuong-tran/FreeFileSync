// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************
#pragma once

#include "zstring.h"
#include "build_info.h"

namespace zen
{
#if defined ZEN_WIN
    const Zchar FILE_NAME_SEPARATOR = '\\';
#else
    const Zchar FILE_NAME_SEPARATOR = '/';
#endif

/* forbidden characters in file names:
   Windows: <>:"/\|?*   https://learn.microsoft.com/en-us/windows/win32/fileio/naming-a-file#naming-conventions
   Linux: /
   macOS: :
*/
const Zchar fileNameForbiddenChars[] = Zstr(R"(<>:"/\|?*)");


struct PathComponents
{
    Zstring rootPath; //itemPath = rootPath + (FILE_NAME_SEPARATOR?) + relPath
    Zstring relPath;  //
};
std::optional<PathComponents> parsePathComponents(const Zstring& itemPath); //no value on error

std::optional<Zstring> getParentFolderPath(const Zstring& itemPath);
inline Zstring getItemName(const Zstring& itemPath) { return afterLast(itemPath, FILE_NAME_SEPARATOR, IfNotFoundReturn::all); }

Zstring getFileExtension(const ZstringView filePath);

Zstring appendSeparator(Zstring path); //support rvalue references!

bool isValidRelPath(const ZstringView relPath);

Zstring appendPath(const Zstring& basePath, const Zstring& relPath);

//------------------------------------------------------------------------------------------
/* Compare *local* file paths:
     Windows: igore case (but distinguish Unicode normalization forms!)
     Linux:   byte-wise comparison
     macOS:   ignore case + Unicode normalization forms                    */
std::weak_ordering compareNativePath(const Zstring& lhs, const Zstring& rhs);

inline bool equalNativePath(const Zstring& lhs, const Zstring& rhs) { return compareNativePath(lhs, rhs) == std::weak_ordering::equivalent; }

struct LessNativePath { bool operator()(const Zstring& lhs, const Zstring& rhs) const { return compareNativePath(lhs, rhs) < 0; } };
//------------------------------------------------------------------------------------------

std::optional<Zstring> getEnvironmentVar(const ZstringView name);

#if defined ZEN_WIN
/*  The one place where a path meets the Win32 API: Zstring is UTF-8 on every platform, Win32 takes UTF-16.
    toWinApiPath(): UTF-16, and absolute paths get the "\\?\" prefix, which lifts MAX_PATH (260 characters) without the
    application manifest's longPathAware setting, and passes names that Win32 would otherwise alter (trailing dots and blanks):
        C:\folder           ->  \\?\C:\folder
        \\server\share\dir  ->  \\?\UNC\server\share\dir
    A prefixed path is used as is: it must be absolute, with backslash separators and without "." or ".." elements. So "/" is
    turned into a backslash (never part of a Windows name), and a path with a "." or ".." element, a relative path or a device path is passed
    without prefix (subject to MAX_PATH).
    fromWinApiPath(): UTF-8, and a "\\?\" or "\\?\UNC\" prefix removed (e.g. from GetFinalPathNameByHandleW()).          */
std::wstring toWinApiPath(const Zstring& path);
Zstring fromWinApiPath(std::wstring_view path);
#endif


}
