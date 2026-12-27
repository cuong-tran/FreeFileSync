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

/*  Command line of the user => command line for zen::consoleExecute(), which cmd.exe runs. Don't call expandMacros() before: this function
    expands environment variables and time macros, too, but only in the user's own text, never in the name of a file.
    - macros: replaced by their values in a single pass, each value as one argument (zen::escapeCommandArg())
    - RealTimeSync's %change_path% and %change_action%, which FreeFileSync finds in its environment when RealTimeSync has started it, are
      always macros: cmd.exe would insert the name of the changed file as it is
    - "%macro%" in quotes stays one quoted argument; quoted text that touches a macro becomes part of the same argument
    Refused, because a name could become part of a command or arrive changed: a macro
    - inside quotes with other text ("--file=%item_path%"), after a caret, or with cmd.exe's modifiers (%change_path:~0,3%)
    - anywhere in a command with a program that reads its command line as a command once more: cmd, call, for, PowerShell without -File,
      wscript, bash, ssh... (the list is in the .cpp), and "start", unless it starts a program (*.exe) or opens a single item
    and the special folder macros of the official version (%csidl_Desktop%), which this build doesn't support yet
    What is guaranteed, and what is best effort: see the comment at the start of the .cpp                                              */
Zstring expandCommandTemplate(const Zstring& cmdTemplate, const std::vector<CommandMacro>& macros); //throw SysError
}
