// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#pragma once
#include <chrono>
#include <compare>
#include <cstdint>
#include <functional>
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

struct VolumesByName
{
    std::vector<Zstring> rootPaths; //"E:\\"
    std::vector<std::pair<Zstring /*root path*/, std::wstring /*reason*/>> unknownDrives; //may have this name, too
};
/*  all local drives with this volume name (ignoring case); not network and CD drives
    May block for slow USB sticks and idle HDDs, but not longer than some seconds. A drive that doesn't answer until then, answers with an error, or
    goes away meanwhile is one of "unknownDrives": never take a single result for the right volume then, the other drive may be the one that is meant */
VolumesByName getVolumesByName(const Zstring& volumeName);

/*  For display: the name of this drive alone, maybe not the only one with it; asks no other drive
    Empty if there is none, for network and CD drives, and if the drive doesn't answer at once                                            */
Zstring getVolumeName(const Zstring& rootPath);

std::wstring getUnresolvedPathError(const Zstring& pathPhrase); //why getResolvedFilePath() returned "?:\\<path phrase>"


namespace impl
{
//what the functions above know about drives: tests replace it by drives that hang, fail or go away. Never use outside of tests!
struct LocalDrive
{
    std::wstring rootPath; //"E:\\"
    std::wstring device;   //"\\Device\\HarddiskVolume3": another one after a drive was replaced
    std::strong_ordering operator<=>(const LocalDrive&) const = default;
};
struct VolumeApi
{
    std::function<std::vector<LocalDrive>()> getDrives; //fast, without access to the drives
    std::function<uint32_t /*Windows error code*/(const std::wstring& rootPath, std::wstring& volumeName)> readVolumeName; //may block
    std::chrono::milliseconds timeLimit; //for an answer
};
VolumeApi setVolumeApi(const VolumeApi& api); //returns the previous one
}
}
