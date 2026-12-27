// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#pragma once
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "zstring.h"


//Windows only, for resolve_path.cpp: special folder macros and paths by volume name
namespace zen
{
//"csidl_Desktop" => "C:\\Users\\<user>\\Desktop"; without percent signs, any case
std::optional<Zstring> getSpecialFolder(ZstringView macroName);

std::vector<std::pair<Zstring /*macro name*/, Zstring /*folder path*/>> getSpecialFolders(); //each folder once, with the names of MANUAL.md

/*  the root folders ("E:\\") of all local drives with this volume name (ignoring case); not network and CD drives
    may block for slow USB sticks and idle HDDs, but not longer than some seconds: a drive that doesn't answer until then is left out      */
std::vector<Zstring> getVolumesByName(const Zstring& volumeName);

Zstring getVolumeName(const Zstring& rootPath); //empty if there is none, for network and CD drives, and if several volumes have it

std::wstring getUnresolvedPathError(const Zstring& pathPhrase); //why getResolvedFilePath() returned "?:\\<path phrase>"
}
