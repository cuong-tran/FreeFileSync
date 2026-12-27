// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#pragma once
#include <chrono>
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

/*  "E:\\": the only local drive with this volume name (ignoring case); not network and CD drives
    No value if there is none, or several, or if it isn't certain: a drive that doesn't answer, or goes away meanwhile, may be the one that is meant.
    Never take the only one that is known then! => getUnresolvedPathError() has the reason
    May block for slow USB sticks and idle HDDs, but not longer than some seconds                                                         */
std::optional<Zstring> getVolumeByName(const Zstring& volumeName);

/*  For display: the name of this drive alone, maybe not the only one with it; asks no other drive
    Empty if there is none, for network and CD drives, and if the drive doesn't answer at once                                            */
Zstring getVolumeName(const Zstring& rootPath);

std::wstring getUnresolvedPathError(const Zstring& pathPhrase); //why getResolvedFilePath() returned "?:\\<path phrase>"


namespace impl
{
//what the functions above know about drives: tests replace it by drives that hang, fail or go away. Never use outside of tests!
struct LocalDrive
{
    std::wstring rootPath;   //"E:\\"; empty for a volume without drive letter
    std::wstring volumePath; //"\\\\?\\Volume{<GUID>}\\": the volume that the drive letter leads to at the moment; empty if Windows doesn't tell
    bool operator==(const LocalDrive&) const = default;
};
struct VolumeInfo
{
    uint32_t ec = 0; //Windows error code
    bool removable = false; //card reader, CD drive...: may be empty
    std::wstring name;
    uint32_t serial = 0;
    bool operator==(const VolumeInfo&) const = default;
};
struct VolumeApi
{
    std::function<std::vector<LocalDrive>()> getDrives; //fast, without access to the drives
    std::function<VolumeInfo(const std::wstring& volumePath)> readVolumeInfo; //may block
    std::chrono::milliseconds timeLimit; //for all answers
};
VolumeApi setVolumeApi(const VolumeApi& api); //returns the previous one
}
}
