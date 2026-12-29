// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

/*  What this code guarantees, and what it doesn't:

    Guaranteed (Tests/sync/test_windows.cpp, with real cmd.exe): the value of a macro arrives as exactly one argument, byte for byte, at the program
    that the user's template starts through cmd.exe, and no part of it runs as a command there. A batch file gets one argument, too (%1), and a program
    to which it passes %1 or "%~1" on gets the value unchanged. This is for programs that take their arguments in the usual way (C runtime).

    Best effort only: templates that hand a value to a program which takes its arguments for code (shells, PowerShell -Command, script hosts, programs
    that start one of these) are refused, see checkSecondInterpreter(). That finds the well-known ones, in the spellings we know. Whoever passes the name
    of a file to another one ("python -c", a tool's own "--exec") is responsible for it: MANUAL.md says so and names the safe alternatives.
    Known spellings that are not found: C:cmd, C:\tools\cmd: and cmd.exe::$DATA (a colon in the name), and in the quoted text for another program
    "/c cd x&&powershell -c type" (looks like an option) and "x>cmd".
    => a program missing in the list is worth adding, but it is no hole in the guarantee                                                     */

#include "command_template_win.h"
#include <algorithm>
#include <optional>
#include <zen/i18n.h>
#include <zen/process_exec.h>
#include <zen/resolve_path.h>
#include <zen/string_tools.h>
#include <zen/build_info.h>

#if defined ZEN_WIN
#include <zen/win.h>

using namespace zen;
using namespace fff;


namespace
{
[[noreturn]] void refuse(const wchar_t* msg, const Zstring& macroName) //throw SysError
{
    throw SysError(replaceCpy<std::wstring>(msg, L"%x", utfTo<std::wstring>(macroName)));
}


std::optional<Zstring> getRawEnvironmentVar(const wchar_t* name)
{
    std::wstring buf(32767 /*maximum*/, L'\0');
    ::SetLastError(ERROR_SUCCESS);
    const DWORD len = ::GetEnvironmentVariableW(name, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0 && ::GetLastError() != ERROR_SUCCESS)
        return std::nullopt;
    return utfTo<Zstring>(std::wstring_view(buf.data(), len));
}


bool containsAsciiNoCase(const Zstring& text, const Zstring& phrase)
{
    for (size_t pos = 0; pos + phrase.size() <= text.size(); ++pos)
        if (startsWithAsciiNoCase(ZstringView(text.c_str() + pos, text.size() - pos), phrase))
            return true;
    return false;
}


constexpr Zchar macroMark     = Zstr('\1'); //stands for a macro in the text of the template
constexpr Zchar macroMarkList = Zstr('\2'); //the same for one with several values: %item_paths%, %local_paths%, ...

bool haveMacro(const Zstring& word) { return contains(word, macroMark) || contains(word, macroMarkList); }

struct Word //of the command template, as cmd.exe sees it
{
    Zstring text; //without quotes and carets
    bool quoted = false; //anywhere in the word
    Zstring separators;  //before it: blanks, or what else cmd.exe takes for one, brackets, operators
    std::vector<size_t> quoteEnds {}; //where a closing quotation mark was: position in "text"
    std::optional<size_t> openSlash {}; //the first "/" outside of quotation marks: ends the name of a program, for cmd.exe

    bool isNewCommand() const { return contains(separators, Zstr('&')) || contains(separators, Zstr('|')) || contains(separators, Zstr('\n')); }
    bool afterBlanks () const { return std::all_of(separators.begin(), separators.end(), [](Zchar c) { return c == Zstr(' ') || c == Zstr('\t'); }); }
};

std::vector<Word> getWords(const Zstring& cmdLine)
{
    std::vector<Word> words;
    std::optional<Word> word;
    Zstring separators;
    bool insideQuotes = false;

    for (size_t pos = 0; pos < cmdLine.size(); ++pos)
    {
        const Zchar c = cmdLine[pos];
        if (!insideQuotes && contains(" \t\v\f\r\n,;=()<>&|", c))
        {
            if (word)
                words.push_back(*std::exchange(word, std::nullopt));
            separators += c;
            continue;
        }
        if (!word)
            word = Word{.separators = std::exchange(separators, Zstring())};

        if (c == Zstr('"'))
        {
            insideQuotes = !insideQuotes;
            word->quoted = true;
            if (!insideQuotes)
                word->quoteEnds.push_back(word->text.size());
        }
        else
        {
            Zchar literal = c;
            if (c == Zstr('^') && !insideQuotes)
            {
                if (++pos == cmdLine.size())
                    break;
                literal = cmdLine[pos];
            }
            if (literal == Zstr('/') && !insideQuotes && !word->openSlash)
                word->openSlash = word->text.size();
            word->text += literal;
        }
    }
    if (word)
        words.push_back(*word);
    return words;
}


//programs that take a part of their command line for a command, or start one through another shell
const char* const commandInterpreters[]
{
    "cmd", "powershell", "powershell_ise", "pwsh", "pwsh-preview", "wscript", "cscript", "mshta", "forfiles", "schtasks", "wmic",
    "wt", "conhost", "mintty", "runas", "sudo", "gsudo", "psexec", "psexec64", "winrs", "ssh", "plink", "adb",
    "bash", "git-bash", "sh", "dash", "zsh", "ksh", "csh", "tcsh", "fish", "busybox", "env", "wsl", "debian",
};
const char* const linuxLaunchers[] {"ubuntu", "kali", "opensuse", "opensuse-leap", "opensuse-tumbleweed", "sles", "suse-linux-enterprise", "fedora", "fedoraremix", "almalinux", "oraclelinux"}; //also with a version: ubuntu2404.exe


/*  These names, and those of linuxLaunchers, are also everyday names of folders: "D:\env" (settings, Python), "D:\Photos\fish", "D:\iso\ubuntu-24.04".
    Only for them, and only without an extension, a path is accepted as the argument of another program: isProgramArgument()
    All other names are refused in every place, whatever is before them: also a folder "D:\backup\ssh"                            */
const char* const everydayNames[] {"env", "fish", "debian"};

const char* const programExtensions[] {".exe", ".com", ".cmd", ".bat"};

Zstring getProgramName(Zstring name) //without extension
{
    trim(name, TrimSide::right, [](Zchar c) { return c == Zstr('.') || c == Zstr('\'') || c == Zstr('`') || c == Zstr(' '); });
    for (const char* ext : programExtensions)
        if (endsWithAsciiNoCase(name, ext))
            return Zstring(name.begin(), name.end() - 4);
    return name;
}


struct Interpreter
{
    Zstring name;
    bool isEverydayName = false;
};
std::optional<Interpreter> findInterpreter(const Zstring& programFileName)
{
    const Zstring name = getProgramName(programFileName);
    for (const Zstring interpreter : commandInterpreters)
        if (equalAsciiNoCase(name, interpreter))
            return Interpreter{interpreter, std::find(std::begin(everydayNames), std::end(everydayNames), interpreter) != std::end(everydayNames)};

    for (const Zstring launcher : linuxLaunchers)
        if (startsWithAsciiNoCase(name, launcher) &&
            std::all_of(name.begin() + launcher.size(), name.end(), [](Zchar c) { return isDigit(c) || contains(".-_", c); }))
            return Interpreter{launcher, true};

    for (const Zstring shortName : {"powers~", "pwsh-p~"}) //8.3 names of the long ones
        if (startsWithAsciiNoCase(name, shortName))
            return Interpreter{name, false};
    return std::nullopt;
}


/*  "cmd", "@cmd", "'cmd", "C:\Windows\System32\CMD.exe", "C:/Git/bin/bash", "/usr/bin/bash", "cmd/c", and in quotation marks: "cmd /c type"
    The last name of a path counts, whatever its folder is and wherever the path stands, but not a folder in the middle: "C:/bash/my.ps1"
    Quoted text may be a command line for another program: "cd x&&cmd /c type"
    isArgument: see isProgramArgument(); matters for everydayNames only                                                                    */
std::optional<Zstring> getCommandInterpreter(const Word& cmdWord, bool isArgument) //no value if it is none
{
    Zstring word = cmdWord.text;
    trim(word, TrimSide::left, [](Zchar c) { return c == Zstr('@') || c == Zstr('\'') || c == Zstr('`') || c == Zstr(' ') || c == Zstr('\t'); });

    const bool unixPath = startsWith(word, Zstr('/'));
    if (unixPath && std::none_of(word.begin() + 1, word.end(), [](Zchar c) { return c == Zstr('/') || c == Zstr('\\'); }))
        return std::nullopt; //an option

    auto afterOperator = [&](size_t pos) //"cd x && env tool", "cd x&&C:\tools\env tool", "(C:\tools\env tool)"; not "D:\Photos (new)\fish"
    {
        size_t openBrackets = 0;
        for (size_t i = 0; i < pos; ++i)
            if (word[i] == Zstr('&') || word[i] == Zstr('|'))
                return true;
            else if (word[i] == Zstr('('))
                ++openBrackets;
            else if (word[i] == Zstr(')') && openBrackets > 0)
                --openBrackets;

        while (pos > 0 && (word[pos - 1] == Zstr(' ') || word[pos - 1] == Zstr('\t')))
            --pos;
        return openBrackets > 0 || (pos > 0 && word[pos - 1] == Zstr(')'));
    };
    //the "/" after the name begins an option: "C:/tools/cmd"/c, "C:/tools/"cmd/v:on/c, C:/tools/cmd/c, C:/tools/cmd/s/c; not "C:/bash/my.ps1", "C:/cmd/my.ps1"
    auto isProgramEnd = [&](size_t posName, size_t pos, bool isShell)
    {
        const size_t trimmed = cmdWord.text.size() - word.size();
        if (std::find(cmdWord.quoteEnds.begin(), cmdWord.quoteEnds.end(), pos + trimmed) != cmdWord.quoteEnds.end())
            return true;
        if (cmdWord.openSlash == pos + trimmed && (isShell || (posName > 0 && word[posName - 1] == Zstr('/')))) //all "/" before it are quoted
            return true;
        if (isShell) //in a file path there is a file name with an extension, and no colon
        {
            const auto itEnd = std::find_if(word.begin() + pos, word.end(), [](Zchar c) { return c == Zstr(' ') || c == Zstr('\t'); });
            const Zstring rest(word.begin() + pos, itEnd);
            if (!contains(rest, Zstr('.')) || contains(rest, Zstr(':')))
                return true;
        }
        size_t letters = 0;
        for (++pos; pos < word.size() && word[pos] != Zstr(' ') && word[pos] != Zstr('\t'); ++pos)
            if (word[pos] == Zstr('/'))
                letters = 0;
            else if (!isAsciiAlpha(word[pos]) || ++letters > 2)
                return false;
        return true;
    };

    Zstring folder; //of the current name
    for (size_t pos = 0; pos <= word.size();)
    {
        const size_t posEnd = std::find_if(word.begin() + pos, word.end(), [](Zchar c) { return contains("\\/ \t&|()", c); }) - word.begin();
        Zstring name(word.c_str() + pos, posEnd - pos);
        if (pos > 0 && word[pos - 1] != Zstr('\\') && word[pos - 1] != Zstr('/')) //"cd x&&@cmd /c type"
            trim(name, TrimSide::left, [](Zchar c) { return c == Zstr('@') || c == Zstr('\'') || c == Zstr('`'); });
        const Zchar next = posEnd < word.size() ? word[posEnd] : Zstr('\0');

        if (const std::optional<Interpreter> interpreter = findInterpreter(name);
            interpreter && next != Zstr('\\'))
        {
            const bool isShell         = interpreter->name == "cmd" || startsWithAsciiNoCase(interpreter->name, "powers") || startsWithAsciiNoCase(interpreter->name, "pwsh");
            const bool haveExtension   = std::any_of(std::begin(programExtensions), std::end(programExtensions), [&](const char* ext) { return endsWithAsciiNoCase(name, ext); });
            const bool inProgramFolder = [&]
            {
                for (const char* folderName : {"bin", "sbin", "System32", "SysWOW64", "Sysnative", "WindowsApps"})
                    if (equalAsciiNoCase(folder, folderName))
                        return true;
                return false;
            }();
            if (haveExtension || inProgramFolder)
                return interpreter->name;

            if (next != Zstr('/')) //the end of the path, or a blank inside of quotation marks
            {
                if (!interpreter->isEverydayName || !isArgument || pos == 0 /*no path*/ || unixPath || afterOperator(pos))
                    return interpreter->name;
            }
            else if (isProgramEnd(pos, posEnd, isShell))
                return interpreter->name;
            else if (pos == 0 || word[pos - 1] != Zstr('/')) //"cmd/c", "C:\x\cmd/c", "bash/my.ps1"; not "C:/bash/my.ps1"
                if (!isArgument || isShell || std::none_of(word.begin() + posEnd, word.end(), [](Zchar c) { return c == Zstr('.') || c == Zstr('\\'); }))
                    return interpreter->name;
        }
        folder = next == Zstr('\\') || next == Zstr('/') ? name : Zstring();
        pos = posEnd + 1;
    }
    return std::nullopt;
}


bool isBuiltIn(Zstring word, const char* name) //commands of cmd.exe itself: "start", "@start", "start/b"
{
    trim(word, TrimSide::left, [](Zchar c) { return c == Zstr('@') || c == Zstr('\'') || c == Zstr('`'); });
    word = beforeFirst(word, Zstr('/'), IfNotFoundReturn::all);
    trim(word, TrimSide::right, [](Zchar c) { return c == Zstr('.') || c == Zstr(':'); });
    return equalAsciiNoCase(word, name);
}


/*  Is there an ordinary program before this word, in the same command? "robocopy C:\x D:\env"
    If in doubt, it is none: the word may be the program itself after "if exist x", "else", ">log.txt", "2>&1", or a bracket  */
bool isProgramArgument(const std::vector<Word>& words, std::vector<Word>::const_iterator itWord)
{
    auto isNewStart    = [](const Word& w) { return w.isNewCommand() || contains(w.separators, Zstr('(')) || contains(w.separators, Zstr(')')); };
    auto isRedirection = [&](std::vector<Word>::const_iterator it) //the file of ">log.txt", the numbers of "2>&1"
    {
        if (contains(it->separators, Zstr('<')) || contains(it->separators, Zstr('>')))
            return true;
        return std::all_of(it->text.begin(), it->text.end(), [](Zchar c) { return isDigit(c); }) &&
               it + 1 != words.end() && (startsWith((it + 1)->separators, Zstr('<')) || startsWith((it + 1)->separators, Zstr('>')));
    };
    auto it = itWord;
    while (it != words.begin() && !isNewStart(*it))
        --it;

    for (; it != itWord; ++it)
        if (!isRedirection(it) && std::any_of(it->text.begin(), it->text.end(), [](Zchar c) { return c != Zstr('@'); })) //"@ tool"
            return !isBuiltIn(it->text, "if") && !isBuiltIn(it->text, "else"); //their command comes later, who knows where
    return false;
}


//PowerShell takes everything after its options for code, unless it is a script and its arguments: only options known to be harmless, then -File
bool runsScriptFile(std::vector<Word>::const_iterator it, std::vector<Word>::const_iterator itEnd)
{
    auto isOneOf = [](const Zstring& word, const std::initializer_list<const char*>& names)
    {
        return std::any_of(names.begin(), names.end(), [&](const char* name) { return equalAsciiNoCase(word, name); });
    };
    //a word that PowerShell sees in the same way
    auto isPlainWord = [&] { return it != itEnd && it->afterBlanks() && !it->text.empty() && !haveMacro(it->text); };

    for (; isPlainWord(); ++it)
        if (isOneOf(it->text, {"-File"}))
        {
            ++it;
            return isPlainWord() && !startsWith(it->text, Zstr('-')); //"-": code from standard input
        }
        else if (isOneOf(it->text, {"-ExecutionPolicy", "-WindowStyle", "-Version", "-InputFormat", "-OutputFormat"}))
        {
            ++it;
            if (!isPlainWord())
                return false;
        }
        else if (!isOneOf(it->text, {"-NoProfile", "-NoLogo", "-NonInteractive", "-NoExit", "-Sta", "-Mta"}))
            return false;
    return false;
}


/*  start ["title"] [/option...] <program> [<argument>...]
    A script is run by "cmd /k", which removes quotation marks from the command line => only programs, and the item alone (opens it),
    or nothing: opens a console, e.g. in the folder of /D. Not with several items: the second one would be an argument of the first */
bool startsProgram(const std::vector<Word>::const_iterator itFirst, const std::vector<Word>::const_iterator itEnd)
{
    auto it = itFirst;
    auto atEnd     = [&] { return it == itEnd || it->isNewCommand(); };
    auto isProgram = [&] { return endsWithAsciiNoCase(it->text, ".exe") || endsWithAsciiNoCase(it->text, ".com"); };

    bool haveTitle = false;
    for (; !atEnd(); ++it)
        if (contains(it->text, macroMarkList))
            return false;
        else if (startsWith(it->text, Zstr('/')))
        {
            for (const char* option : {"/d", "/affinity", "/node", "/machine"}) //have a value
                if (equalAsciiNoCase(it->text, option))
                {
                    ++it;
                    if (atEnd())
                        return true;
                    if (contains(it->text, macroMarkList))
                        return false;
                    break;
                }
        }
        else if (it->quoted && !haveTitle) //the title, also after options (Windows Server 2025); there it has to be good as a program, too
        {
            if (it != itFirst && !it->text.empty() && !isProgram())
                return false;
            haveTitle = true;
        }
        else if (it->text == Zstring(1, macroMark))
        {
            ++it;
            return atEnd();
        }
        else
            return isProgram();
    return true;
}


/*  Our quotation marks and carets are right for one pass through cmd.exe and the program's C runtime. A program that reads its command line as a
    command once more would run parts of a name: "a&b", "$(b)". Such a program is refused wherever it stands in a template with a macro: also
    if it is harmless there. That is on purpose: where exactly a command begins is up to cmd.exe, and a mistake here would run a file's name
    The only exception are paths that end with one of everydayNames                                                                      */
void checkSecondInterpreter(const Zstring& markedTemplate, const Zstring& macroName) //throw SysError
{
    auto refuseProgram = [&](const std::wstring& program)
    {
        throw SysError(replaceCpy(replaceCpy<std::wstring>(L"The macro %x cannot be used in a command with \"%y\", which reads its command line as a command once more "
                                                           L"and could run a part of a file name, e.g. \"a&b.txt\". See \"External applications\" in MANUAL.md for alternatives.",
                                                           L"%x", utfTo<std::wstring>(macroName)), L"%y", program));
    };
    if (containsAsciiNoCase(markedTemplate, "%comspec")) //not defined, or with a modifier
        refuseProgram(L"cmd");

    const std::vector<Word> words = getWords(markedTemplate);
    for (auto it = words.begin(); it != words.end(); ++it)
    {
        if (const std::optional<Zstring> interpreter = getCommandInterpreter(*it, isProgramArgument(words, it)))
        {
            Zstring programName = getProgramName(afterLast(afterLast(it->text, Zstr('\\'), IfNotFoundReturn::all), Zstr('/'), IfNotFoundReturn::all));
            trim(programName, TrimSide::left, [](Zchar c) { return c == Zstr('@'); });
            const bool isPowerShell = (*interpreter == "powershell" || *interpreter == "pwsh") && equalAsciiNoCase(programName, *interpreter); //not "powershell/c"
            if (!isPowerShell || !runsScriptFile(it + 1, words.end()))
                refuseProgram(utfTo<std::wstring>(*interpreter));
        }
        if (isBuiltIn(it->text, "call"))
            refuseProgram(L"call");
        if (isBuiltIn(it->text, "start") && !startsProgram(it + 1, words.end()))
            refuseProgram(L"start"); //needs a program with its extension: "start tool.exe"
        if (isBuiltIn(it->text, "for")) //"for /f": runs a command; also "for %i in (<macro>) do echo %~i| clip": %~i without quotes, for the pipe's own cmd.exe
            refuseProgram(L"for");
    }
}


//%name:~0,3% and %name:a=b%, also of a variable that the command itself sets: only cmd.exe replaces them, when it is too late to check the result
void checkVariableModifiers(const Zstring& markedTemplate, const Zstring& macroName) //throw SysError
{
    for (auto it = markedTemplate.begin(); it != markedTemplate.end(); ++it)
        if (*it == Zstr('%') && it + 1 != markedTemplate.end() && *(it + 1) != Zstr(' ')) //"100% C:\folder" is no variable
        {
            const auto itColon = std::find_if(it + 1, markedTemplate.end(), [](Zchar c) { return c == Zstr(':') || c == Zstr('%'); });
            if (itColon != markedTemplate.end() && *itColon == Zstr(':') && itColon != it + 1)
                refuse(L"The macro %x cannot be used in a Windows command together with a variable that has a modifier (\":\").", macroName);
        }
}
}


Zstring fff::expandCommandTemplate(const Zstring& cmdTemplate, const std::vector<CommandMacro>& macrosUser) //throw SysError
{
    std::vector<CommandMacro> macros = macrosUser;
    for (const auto& [name, envName] : {std::pair{"%change_path%", L"change_path"}, std::pair{"%change_action%", L"change_action"}})
        if (std::none_of(macros.begin(), macros.end(), [&, &macroName = name](const CommandMacro& macro) { return macro.name == macroName; }))
            if (const std::optional<Zstring> value = getRawEnvironmentVar(envName))
                macros.push_back({name, {*value}});

    //------------ 1. text of the user | macro | text | macro ... | text --------------------
    std::vector<Zstring> texts(1); //one more than macros
    std::vector<const CommandMacro*> usedMacros;

    for (size_t pos = 0; pos < cmdTemplate.size();)
    {
        const CommandMacro* found = nullptr;
        if (cmdTemplate[pos] == Zstr('%'))
            for (const CommandMacro& macro : macros)
            {
                assert(startsWith(macro.name, Zstr('%')) && endsWith(macro.name, Zstr('%')));
                const ZstringView templ(cmdTemplate.c_str() + pos, cmdTemplate.size() - pos);

                if (startsWithAsciiNoCase(templ, macro.name)) //ignore case: cmd.exe does, for environment variables
                {
                    found = &macro;
                    break;
                }
                if (startsWithAsciiNoCase(templ, beforeLast(macro.name, Zstr('%'), IfNotFoundReturn::none) + Zstr(':')))
                    refuse(L"The macro %x cannot be used with a modifier (\":\") in a Windows command.", macro.name);
            }
        if (found)
        {
            usedMacros.push_back(found);
            texts.emplace_back();
            pos += found->name.size();
        }
        else
            texts.back() += cmdTemplate[pos++];
    }

    for (Zstring& text : texts)
        for (int i = 0; ; ++i) //a value may contain other variables: cmd.exe would expand them
        {
            /*  %CMDCMDLINE%: the command line of cmd.exe, with the name of the file. %__APPDIR__%: the folder of the program, for cmd.exe another one than for us
                Before the expansion: Windows knows the second one in GetEnvironmentVariable(), too                                     */
            if (!usedMacros.empty())
                for (const Zstring name : {"%cmdcmdline", "%__"})
                    if (containsAsciiNoCase(text, name))
                        refuse(L"The macro %x cannot be used in a Windows command together with the variables %CMDCMDLINE% and %__APPDIR__%.", usedMacros[0]->name);

            const Zstring textExp = expandMacros(text);

            for (const CommandMacro& macro : macros) //from the value of another variable: must not be expanded, neither here (as it is) nor by cmd.exe
                if (containsAsciiNoCase(textExp, beforeLast(macro.name, Zstr('%'), IfNotFoundReturn::none)))
                    refuse(L"The macro %x cannot come from the value of an environment variable in a Windows command.", macro.name);

            if (textExp == text)
                break;
            if (i == 10)
                throw SysError(L"An environment variable refers to itself in a Windows command.");
            text = textExp;
        }

    for (const Zstring& text : texts) //misspelled, or not available: cmd.exe would leave it as it is => e.g. a folder with this name
        for (size_t pos = 0; pos < text.size(); ++pos)
            if (startsWithAsciiNoCase(ZstringView(text.c_str() + pos, text.size() - pos), "%csidl_"))
            {
                const Zstring macroName = beforeFirst(Zstring(text.c_str() + pos + 1, text.size() - pos - 1), Zstr('%'), IfNotFoundReturn::all);
                throw SysError(_("The special folder macro is not known:") + L" %" + utfTo<std::wstring>(macroName) + L"%");
            }

    if (!usedMacros.empty())
    {
        Zstring markedTemplate = texts[0];
        for (size_t i = 1; i < texts.size(); ++i)
            markedTemplate += Zstring(1, endsWithAsciiNoCase(usedMacros[i - 1]->name, "s%") ? macroMarkList : macroMark) + texts[i];

        checkSecondInterpreter(markedTemplate, usedMacros[0]->name); //throw SysError
        checkVariableModifiers(markedTemplate, usedMacros[0]->name); //
    }

    //------------ 2. put together, each argument with a macro escaped as a whole --------------------
    Zstring output;
    std::optional<Zstring> openArg; //raw text of an argument (or its last part) that is still to be escaped
    bool openArgQuote = false;      //quotes even if not needed

    auto closeArg = [&](Zchar nextChar) //throw SysError
    {
        if (!openArg)
            return;
        Zstring arg = escapeCommandArg(*openArg); //throw SysError

        if ((openArgQuote || nextChar == Zstr('%') || endsWith(output, Zstr('%'))) && //the name "PATH" between percent signs of the user
            !startsWith(arg, Zstr('"'))) //only simple characters then
        {
            const size_t backslashes = arg.end() - std::find_if(std::make_reverse_iterator(arg.end()), std::make_reverse_iterator(arg.begin()), [](Zchar c) { return c != Zstr('\\'); }).base();
            arg = Zstr('"') + arg + Zstring(backslashes, Zstr('\\')) + Zstr('"');
        }
        if (startsWith(arg, Zstr('"'))) //C:\folder\%item_name%: backslashes before a quote have to be doubled for the program's C runtime
        {
            size_t backslashes = 0;
            while (backslashes < output.size() && output[output.size() - 1 - backslashes] == Zstr('\\'))
                ++backslashes;
            output += Zstring(backslashes, Zstr('\\'));
        }
        output += arg;
        openArg.reset();
        openArgQuote = false;
    };

    for (size_t i = 0; i < texts.size(); ++i)
    {
        const Zstring& text = texts[i];
        const bool macroFollows = i < usedMacros.size();

        for (size_t pos = 0; pos < text.size();)
            if (text[pos] == Zstr('"')) //for cmd.exe every quote toggles, whatever is before it
            {
                const size_t posEnd = std::find(text.begin() + pos + 1, text.end(), Zstr('"')) - text.begin();
                if (posEnd == text.size())
                {
                    if (macroFollows)
                    {
                        //exactly "%macro%"?
                        if (pos + 1 == text.size() && startsWith(texts[i + 1], Zstr('"')) && !endsWith(output, Zstr('\\')))
                        {
                            openArgQuote = true;
                            break;
                        }
                        refuse(L"The macro %x cannot be used inside quotation marks with other text in a Windows command. "
                               L"Remove the quotation marks: the name is quoted automatically.", usedMacros[i]->name);
                    }
                    closeArg(Zstr('"')); //throw SysError
                    output.append(text.c_str() + pos, text.size() - pos); //no closing quote: leave it to cmd.exe
                    break;
                }

                if (openArg || (macroFollows && posEnd + 1 == text.size())) //touches a macro: "a""b" would be a"b for the C runtime
                {
                    Zstring quoted(text.c_str() + pos + 1, posEnd - pos - 1);
                    size_t backslashes = 0;
                    while (backslashes < quoted.size() && quoted[quoted.size() - 1 - backslashes] == Zstr('\\'))
                        ++backslashes;
                    if (backslashes % 2 != 0) //\" is no end of the quotes for the C runtime
                        refuse(L"The macro %x cannot be next to a quotation mark with a backslash before it in a Windows command.", usedMacros[openArg ? i - 1 : i]->name);
                    quoted.resize(quoted.size() - backslashes / 2);

                    if (!openArg)
                        openArg = Zstring();
                    *openArg += quoted;
                }
                else
                    output.append(text.c_str() + pos, posEnd + 1 - pos);
                pos = posEnd + 1;
            }
            else
            {
                closeArg(text[pos]); //throw SysError

                if (text[pos] == Zstr('^')) //takes the next character literally, e.g. a quote, which doesn't toggle then
                {
                    if (pos + 1 == text.size() && macroFollows)
                        refuse(L"The macro %x cannot follow a caret (^) in a Windows command.", usedMacros[i]->name);
                    output += text[pos++];
                    if (pos == text.size())
                        break;
                }
                output += text[pos++];
            }

        if (macroFollows)
        {
            const CommandMacro& macro = *usedMacros[i];
            const bool quoteAll = openArgQuote;
            for (size_t k = 0; k < macro.values.size(); ++k)
            {
                if (k > 0)
                {
                    closeArg(Zstr(' ')); //throw SysError
                    output += Zstr(' ');
                }
                openArg = (openArg ? *openArg : Zstring()) + macro.values[k];
                openArgQuote = quoteAll;
            }
            if (quoteAll) //the closing quote of "%macro%"
                texts[i + 1] = Zstring(texts[i + 1].begin() + 1, texts[i + 1].end());
        }
    }
    closeArg(Zstr(' ')); //throw SysError
    return output;
}
#endif
