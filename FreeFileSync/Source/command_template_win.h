// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************
#pragma once

#include <vector>
#include <zen/zstring.h>
#include <zen/sys_error.h>


//Windows only: command lines of the user (external applications, RealTimeSync) with macros for names of files and folders
namespace fff
{
struct CommandMacro
{
    Zstring name; //including the percent signs: "%item_path%"
    std::vector<Zstring> values; //several: separated by blanks
};

/*  replaces the macros by their values, each as one argument (zen::escapeCommandArg()), in a single pass: a name like "%item_name%" is not
    expanded again. Quotes around a macro ("%item_path%") are removed, as on Linux and macOS.
    The command line is run by cmd.exe, so a macro is refused where its value could become part of a command: inside other quotes
    ("--file=%item_path%"), after a caret, and with cmd.exe's own modifiers (%change_path:~0,3%)                                       */
Zstring expandCommandTemplate(const Zstring& cmdTemplate, const std::vector<CommandMacro>& macros); //throw SysError
}
