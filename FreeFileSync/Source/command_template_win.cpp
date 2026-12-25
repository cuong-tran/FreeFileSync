// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "command_template_win.h"
#include <zen/i18n.h>
#include <zen/process_exec.h>
#include <zen/string_tools.h>
#include <zen/build_info.h>

#if defined ZEN_WIN
using namespace zen;
using namespace fff;


Zstring fff::expandCommandTemplate(const Zstring& cmdTemplate, const std::vector<CommandMacro>& macros) //throw SysError
{
    //ignore case: cmd.exe does, for environment variables such as RealTimeSync's %change_path%
    auto findMacro = [&](size_t pos) -> const CommandMacro*
    {
        for (const CommandMacro& macro : macros)
        {
            assert(startsWith(macro.name, Zstr('%')) && endsWith(macro.name, Zstr('%')));
            const ZstringView templ = ZstringView(cmdTemplate.c_str() + pos, cmdTemplate.size() - pos);

            if (startsWithAsciiNoCase(templ, macro.name))
                return &macro;

            const Zstring modifierStart = beforeLast(macro.name, Zstr('%'), IfNotFoundReturn::none) + Zstr(':');
            if (startsWithAsciiNoCase(templ, modifierStart))
                throw SysError(replaceCpy<std::wstring>(L"The macro %x cannot be used with a modifier (\":\") in a Windows command.", L"%x", utfTo<std::wstring>(macro.name)));
        }
        return nullptr;
    };

    Zstring output;
    auto addValues = [&](const CommandMacro& macro) //throw SysError
    {
        Zstring values;
        for (const Zstring& value : macro.values)
        {
            if (!values.empty())
                values += Zstr(' ');
            values += escapeCommandArg(value); //throw SysError
        }
        //C:\folder\%item_name%: for the program's C runtime, backslashes before a quote have to be doubled, or the quote is part of the name
        if (startsWith(values, Zstr('"')))
        {
            size_t backslashes = 0;
            while (backslashes < output.size() && output[output.size() - 1 - backslashes] == Zstr('\\'))
                ++backslashes;
            for (size_t i = 0; i < backslashes; ++i)
                output += Zstr('\\');
        }
        output += values;
    };

    bool insideQuotes = false; //as cmd.exe sees it: every quote toggles

    for (size_t pos = 0; pos < cmdTemplate.size();)
    {
        const Zchar c = cmdTemplate[pos];

        if (c == Zstr('"'))
        {
            //exactly "%macro%"
            if (!insideQuotes && !endsWith(output, Zstr('\\')))
                if (const CommandMacro* macro = findMacro(pos + 1)) //throw SysError
                    if (const size_t posEnd = pos + 1 + macro->name.size();
                        posEnd < cmdTemplate.size() && cmdTemplate[posEnd] == Zstr('"'))
                    {
                        addValues(*macro); //throw SysError
                        pos = posEnd + 1;
                        continue;
                    }
            insideQuotes = !insideQuotes;
        }
        else if (c == Zstr('^') && !insideQuotes) //takes the next character literally, e.g. a quote, which doesn't toggle then
        {
            if (const CommandMacro* macro = findMacro(pos + 1)) //throw SysError
                throw SysError(replaceCpy<std::wstring>(L"The macro %x cannot follow a caret (^) in a Windows command.", L"%x", utfTo<std::wstring>(macro->name)));
            output += c;
            if (++pos < cmdTemplate.size())
                output += cmdTemplate[pos++];
            continue;
        }
        else if (c == Zstr('%'))
            if (const CommandMacro* macro = findMacro(pos)) //throw SysError
            {
                if (insideQuotes)
                    throw SysError(replaceCpy<std::wstring>(L"The macro %x cannot be used inside quotation marks with other text in a Windows command. "
                                                            L"Remove the quotation marks: the name is quoted automatically.", L"%x", utfTo<std::wstring>(macro->name)));
                addValues(*macro); //throw SysError
                pos += macro->name.size();
                continue;
            }

        output += c;
        ++pos;
    }
    return output;
}
#endif
