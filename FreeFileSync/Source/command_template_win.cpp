// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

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


struct Word //of the command so far, as a program sees it
{
    Zstring text; //without quotes and carets
    bool startsWithQuote = false;
    bool haveQuote       = false; //anywhere
    bool haveCaretQuote  = false; //^": a literal quote here, but one that counts for a second cmd.exe
};

std::vector<Word> getWordsOfLastCommand(const Zstring& cmdLine, const char* separators = "&|()")
{
    std::vector<Word> words;
    std::optional<Word> word;
    bool insideQuotes = false;
    bool redirection = false; //the next word is its target, no argument: "cmd >log.txt /c", "cmd 2>&1 /c"
    auto endWord = [&]
    {
        if (word && !std::exchange(redirection, false))
            words.push_back(*word);
        word.reset();
    };
    for (size_t pos = 0; pos < cmdLine.size(); ++pos)
    {
        const Zchar c = cmdLine[pos];
        if (!insideQuotes)
        {
            if (contains(" \t,;=", c)) //cmd.exe takes all of them for blanks
            {
                endWord();
                continue;
            }
            if (c == Zstr('<') || c == Zstr('>'))
            {
                if (word && word->text.size() == 1 && isDigit(word->text[0]) && !word->haveQuote) //2>
                    word.reset();
                endWord();
                redirection = true;
                if (pos + 1 < cmdLine.size() && (cmdLine[pos + 1] == Zstr('&') || cmdLine[pos + 1] == Zstr('>')))
                    ++pos;
                continue;
            }
            if (contains(separators, c)) //another command
            {
                endWord();
                words.clear();
                redirection = false;
                continue;
            }
        }
        if (!word)
            word = Word{.startsWithQuote = c == Zstr('"')};

        if (c == Zstr('"'))
        {
            insideQuotes = !insideQuotes;
            word->haveQuote = true;
        }
        else if (c == Zstr('^') && !insideQuotes)
        {
            if (pos + 1 < cmdLine.size())
            {
                word->text += cmdLine[++pos];
                if (cmdLine[pos] == Zstr('"'))
                    word->haveCaretQuote = true;
            }
        }
        else
            word->text += c;
    }
    endWord();
    return words;
}


//"C:\Windows\System32\cmd.exe", "cmd", "cmd/c": what follows the program's name, else no value
std::optional<Zstring> getCmdExeSwitches(const Zstring& word)
{
    for (size_t pos = 0; pos < word.size(); ++pos)
        if (pos == 0 || word[pos - 1] == Zstr('\\') || word[pos - 1] == Zstr('/'))
            for (const Zstring name : {"cmd.exe", "cmd"})
                if (startsWithAsciiNoCase(ZstringView(word.c_str() + pos, word.size() - pos), name))
                    if (const size_t posEnd = pos + name.size();
                        posEnd == word.size() || word[posEnd] == Zstr('/'))
                        return Zstring(word.c_str() + posEnd, word.size() - posEnd);
    return std::nullopt;
}


std::optional<size_t> findCmdExeCommand(const Zstring& switches) //"/c", "/k", "/r" (same as /c), also in "/s/c" and "/cdir": position after it
{
    for (size_t pos = 0; pos + 2 <= switches.size(); ++pos)
        for (const Zstring option : {"/c", "/k", "/r"})
            if (startsWithAsciiNoCase(ZstringView(switches.c_str() + pos, switches.size() - pos), option))
                return pos + 2;
    return std::nullopt;
}


//start ["title"] [/switch...] "C:\my scripts\backup.cmd" <macro>: cmd.exe runs a script with "cmd /k", which would remove the outer quotes
bool isStartOfQuotedScript(std::vector<Word>::const_iterator itAfterStart, std::vector<Word>::const_iterator itEnd)
{
    bool haveTitle = false;
    for (auto it = itAfterStart; it != itEnd; ++it)
        if (startsWith(it->text, Zstr('/')))
        {
            for (const char* option : {"/d", "/affinity", "/node"}) //have a value
                if (equalAsciiNoCase(it->text, option) && it + 1 != itEnd)
                {
                    ++it;
                    break;
                }
        }
        else if (it->startsWithQuote && !haveTitle)
            haveTitle = true;
        else //may also be a script if it has no extension
            return it->haveQuote && !endsWithAsciiNoCase(it->text, ".exe") && !endsWithAsciiNoCase(it->text, ".com");
    return false;
}


//programs that parse their command line as a command once more, after cmd.exe has removed our carets and with their own rules for quotes
void checkInnerShell(const Zstring& cmdLine, const Zstring& macroName) //throw SysError
{
    //for /f %i in ('"tool" <macro>') do ...: runs the text in brackets with "cmd /c"
    const std::vector<Word> wordsFor = getWordsOfLastCommand(cmdLine, "&|");
    for (auto it = wordsFor.begin(); it != wordsFor.end(); ++it)
        if (equalAsciiNoCase(it->text, "for") && it + 1 != wordsFor.end() && startsWithAsciiNoCase((it + 1)->text, "/f") &&
            std::none_of(it + 1, wordsFor.end(), [](const Word& w) { return equalAsciiNoCase(w.text, "do") || equalAsciiNoCase(w.text, ")do"); }))
            refuse(L"The macro %x cannot be used in the brackets of a \"for /f\" command: cmd.exe would run parts of a name such as \"a&b\". Use a script instead.", macroName);

    const std::vector<Word> words = getWordsOfLastCommand(cmdLine);

    for (auto it = words.begin(); it != words.end(); ++it)
    {
        const Zstring program = afterLast(afterLast(it->text, Zstr('\\'), IfNotFoundReturn::all), Zstr('/'), IfNotFoundReturn::all);

        if (const std::optional<Zstring> firstSwitches = getCmdExeSwitches(it->text))
        {
            std::vector<Word> args{Word{*firstSwitches}}; //cmd/c needs no blank
            args.insert(args.end(), it + 1, words.end());

            for (auto itSw = args.begin(); itSw != args.end() && (itSw->text.empty() || startsWith(itSw->text, Zstr('/'))); ++itSw)
                if (const std::optional<size_t> posCommand = findCmdExeCommand(itSw->text))
                {
                    /*  the rest is the command. If it begins with a quote, cmd.exe may remove this one and the last one:
                        cmd /c "C:\a&calc&.txt" would be three commands; cmd /c type "C:\a&calc&.txt" is no problem         */
                    const bool beginsWithQuote = *posCommand < itSw->text.size() ? itSw->haveQuote : itSw + 1 == args.end() || (itSw + 1)->startsWithQuote;
                    if (beginsWithQuote || std::any_of(itSw, args.end(), [](const Word& w) { return w.haveCaretQuote; }))
                        refuse(L"The macro %x cannot be used in a command for \"cmd /c\" that begins with a quotation mark or with the macro: "
                               L"cmd.exe would remove the quotation marks. Leave out \"cmd /c\", which is not needed.", macroName);
                    break;
                }
        }
        else if (equalAsciiNoCase(it->text, "start") && isStartOfQuotedScript(it + 1, words.end()))
            refuse(L"The macro %x cannot be used in a \"start\" command for a script in quotation marks: cmd.exe would remove the quotation marks. "
                   L"Leave out \"start\".", macroName);
        else if (equalAsciiNoCase(program, "powershell") || equalAsciiNoCase(program, "powershell.exe") ||
                 equalAsciiNoCase(program, "pwsh")       || equalAsciiNoCase(program, "pwsh.exe"))
        {
            const bool haveFileOption = std::any_of(it + 1, words.end(), [](const Word& w) //-File, also abbreviated
            {
                const Zstring option(w.text.begin() + (w.text.empty() ? 0 : 1), w.text.end());
                return (startsWith(w.text, Zstr('-')) || startsWith(w.text, Zstr('/'))) && !option.empty() && startsWithAsciiNoCase(Zstring("file"), option);
            });
            if (!haveFileOption)
                refuse(L"The macro %x cannot be used in a PowerShell command: PowerShell would run parts of a name such as $(...) or \"a;b\". "
                       L"Use a script: powershell -File <script.ps1> %x", macroName);
        }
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
    {
        text = expandMacros(text);

        if (containsAsciiNoCase(text, "%csidl_"))
            throw SysError(L"Special folder macros (%csidl_...%) are not supported by this Windows build yet.");

        for (const CommandMacro& macro : macros) //from the value of another environment variable: cmd.exe would expand it
            if (containsAsciiNoCase(text, beforeLast(macro.name, Zstr('%'), IfNotFoundReturn::none)))
                refuse(L"The macro %x cannot come from the value of an environment variable in a Windows command.", macro.name);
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
                            if (!openArg)
                                checkInnerShell(output, usedMacros[i]->name); //throw SysError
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
                    {
                        if (macroFollows)
                            checkInnerShell(output, usedMacros[i]->name); //throw SysError
                        openArg = Zstring();
                    }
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
            if (!openArg)
                checkInnerShell(output, macro.name); //throw SysError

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
