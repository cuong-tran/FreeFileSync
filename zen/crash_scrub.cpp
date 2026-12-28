// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "crash_scrub.h"
#include <algorithm>
#include <array>

using namespace zen;


namespace
{
const std::string_view PATH_PLACEHOLDER     = "<path>";
const std::string_view REDACTED_PLACEHOLDER = "<redacted>";

bool isAsciiAlpha(char c) { return ('A' <= c && c <= 'Z') || ('a' <= c && c <= 'z'); }
bool isAsciiAlnum(char c) { return isAsciiAlpha(c) || ('0' <= c && c <= '9'); }
bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

char asciiLower(char c) { return 'A' <= c && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool startsWithNoCase(std::string_view str, std::string_view prefix)
{
    return str.size() >= prefix.size() &&
           std::equal(prefix.begin(), prefix.end(), str.begin(), [](char a, char b) { return asciiLower(a) == asciiLower(b); });
}

//quote characters as UTF-8 sequences, with their closing counterpart
struct QuotePair { std::string_view open; std::string_view close; };
constexpr std::array<QuotePair, 5> QUOTES
{{
    {"\"", "\""},
    {"'", "'"},
    {"\xE2\x80\x9C", "\xE2\x80\x9D"}, //“ ”
    {"\xE2\x80\x98", "\xE2\x80\x99"}, //‘ ’
    {"\xC2\xAB", "\xC2\xBB"},         //« »
}};

bool startsWithQuote(std::string_view str)
{
    return std::any_of(QUOTES.begin(), QUOTES.end(), [&](const QuotePair& q) { return str.starts_with(q.open) || str.starts_with(q.close); });
}


//a quote that ends a word: any double or typographic quote; an apostrophe only when not between letters ("John's" goes on)
bool isQuoteAt(std::string_view text, size_t i)
{
    if (text[i] == '\'')
        return !(i > 0 && isAsciiAlnum(text[i - 1]) && i + 1 < text.size() && isAsciiAlnum(text[i + 1]));
    return startsWithQuote(text.substr(i));
}

//does the word look like more of a path: it contains a path separator, or ends in a file extension ("b.txt")
bool looksLikePathPart(std::string_view word)
{
    if (word.find_first_of("/\\") != std::string_view::npos)
        return true;
    const size_t dot = word.rfind('.');
    return dot != std::string_view::npos && dot > 0 && dot + 1 < word.size() && word.size() - dot - 1 <= 8 &&
           std::all_of(word.begin() + dot + 1, word.end(), isAsciiAlnum);
}

size_t findWordEnd(std::string_view text, size_t i)
{
    while (i < text.size() && !isSpace(text[i]) && !isQuoteAt(text, i))
        ++i;
    return i;
}

/*  Windows path without a drive: "\Users\jane\x", "\??\C:\Users\jane", "\Device\HarddiskVolume3\Users\jane". A single backslash means other
    things too ("\n", "\d+"), so there must be more of a path: in the word itself, or a backslash in the next one ("\Jane Doe\x").
    Several escapes in one word look the same and are scrubbed ("\d+\.\d+"): when in doubt, more is scrubbed.
    Quoted: in all of the text between the quotes.                                                                                  */
bool isRootedPathStart(std::string_view str, bool quoted)
{
    if (str.size() < 2 || str[0] != '\\' || isSpace(str[1]) || startsWithQuote(str.substr(1)))
        return false;
    if (quoted)
        return looksLikePathPart(str.substr(1));

    const size_t end = findWordEnd(str, 1);
    if (looksLikePathPart(str.substr(1, end - 1)))
        return true;
    if (end + 1 >= str.size() || str[end] != ' ')
        return false;
    const std::string_view nextWord = str.substr(end + 1, findWordEnd(str, end + 1) - (end + 1));
    return nextWord.find('\\', 1) != std::string_view::npos; //not at its start: a path of its own
}


//schemes of FreeFileSync's path phrases and of URLs that may carry user names, host names or credentials
constexpr std::array<std::string_view, 4> PHRASE_PREFIXES{"gdrive:", "mtp:", "zip:", "sftp:"}; //"sftp:" also without "//"

//does a path or path phrase start here? quoted: str is the text between quotes
bool isPathStart(std::string_view str, bool quoted)
{
    if (str.size() < 2)
        return false;

    //POSIX absolute path or network path: "/x", "//server"; not a lone "/" or "/ "
    if (str[0] == '/')
        return !isSpace(str[1]) && !startsWithQuote(str.substr(1));
    //home folder: "~/x"
    if (str[0] == '~' && str[1] == '/')
        return true;
    //UNC or long path: "\\server\share", "\\?\C:\"
    if (str[0] == '\\' && str[1] == '\\')
        return str.size() > 2 && !isSpace(str[2]);
    if (isRootedPathStart(str, quoted))
        return true;
    //drive: "C:\", "C:/"
    if (str.size() >= 3 && isAsciiAlpha(str[0]) && str[1] == ':' && (str[2] == '\\' || str[2] == '/'))
        return true;

    for (std::string_view prefix : PHRASE_PREFIXES)
        if (startsWithNoCase(str, prefix) && str.size() > prefix.size() && !isSpace(str[prefix.size()]))
            return true;

    //any URL: "<scheme>://..." (ftp, https with credentials, file, smb, ...)
    size_t i = 0;
    while (i < str.size() && (isAsciiAlnum(str[i]) || str[i] == '+' || str[i] == '-' || str[i] == '.'))
        ++i;
    return i > 0 && isAsciiAlpha(str[0]) && str.substr(i).starts_with("://");
}


//text before a path start: not inside a word ("and/or", "1/2" stay), but after a space, bracket, separator or quote
bool isBoundaryBefore(std::string_view text, size_t pos)
{
    if (pos == 0)
        return true;
    const char c = text[pos - 1];
    if (isSpace(c) || c == '(' || c == '[' || c == '{' || c == '<' || c == '=' || c == ',' || c == ';' || c == '|' ||
        c == '>' || c == ':')
        return true;
    const std::string_view before = text.substr(0, pos);
    return std::any_of(QUOTES.begin(), QUOTES.end(), [&](const QuotePair& q) { return before.ends_with(q.open) || before.ends_with(q.close); });
}


//"<path>" plus the extension of the last path component, if it has a short one (letters, digits, "_")
std::string makePlaceholder(std::string_view path)
{
    std::string out(PATH_PLACEHOLDER);
    const std::string_view name = getPathFileName(path);
    if (const size_t dot = name.rfind('.');
        dot != std::string_view::npos && dot > 0 && dot + 1 < name.size())
    {
        const std::string_view ext = name.substr(dot + 1);
        if (ext.size() <= 8 && std::all_of(ext.begin(), ext.end(), [](char c) { return isAsciiAlnum(c) || c == '_'; })) //e.g. ".ffs_gui"
            (out += '.') += ext;
    }
    return out;
}


/*  End of an unquoted path starting at "pos": the next whitespace or quote; trailing sentence punctuation is not part of
    it. Paths have spaces too ("C:\Program Files\x", "/home/john/John's Files/tax.txt"): the path goes on over spaces (not
    over a line break) while the next word still looks like a part of it. When in doubt, more is scrubbed.
    Each character is looked at a bounded number of times: linear time.                                                */
size_t findUnquotedPathEnd(std::string_view text, size_t pos)
{
    size_t end = findWordEnd(text, pos);
    for (;;)
    {
        size_t next = end;
        while (next < text.size() && (text[next] == ' ' || text[next] == '\t'))
            ++next;
        if (next == end || next >= text.size())
            break;
        const size_t nextEnd = findWordEnd(text, next);
        if (nextEnd == next || !looksLikePathPart(text.substr(next, nextEnd - next)))
            break;
        end = nextEnd;
    }

    while (end > pos && (text[end - 1] == '.' || text[end - 1] == ',' || text[end - 1] == ';' ||
                         text[end - 1] == ':' || text[end - 1] == ')' || text[end - 1] == ']' || text[end - 1] == '!' || text[end - 1] == '?'))
        --end;
    return end;
}


/*  text.find(needle, from) for "from" values that only grow (the main loop moves forward): remembers the last answer, so
    each part of the text is searched once per needle, not once per quote character before it (which could be quadratic) */
class ForwardFinder
{
public:
    ForwardFinder(std::string_view text, std::string_view needle) : text_(text), needle_(needle) {}

    size_t find(size_t from)
    {
        if (!(searched_ && from >= from_ && (result_ == std::string_view::npos || result_ >= from)))
        {
            result_ = text_.find(needle_, from);
            from_ = from;
            searched_ = true;
        }
        return result_;
    }

private:
    std::string_view text_;
    std::string_view needle_;
    bool searched_ = false;
    size_t from_ = 0;
    size_t result_ = std::string_view::npos;
};


//call onHit(<position>) for each place where the word stands as a whole word; short ones ("a", "pc") are too likely to be a part of normal text
template <class Function>
void forEachSensitiveWord(std::string_view text, std::string_view word, Function onHit)
{
    if (word.size() < 3)
        return;
    for (size_t pos = 0; pos + word.size() <= text.size();)
        if (!startsWithNoCase(text.substr(pos), word))
            ++pos;
        else
        {
            if ((pos == 0 || !isAsciiAlnum(text[pos - 1])) &&
                (pos + word.size() == text.size() || !isAsciiAlnum(text[pos + word.size()])))
                onHit(pos);
            pos += word.size();
        }
}


std::string replaceSensitiveWords(const std::string& text, const std::vector<std::string>& words)
{
    std::string out = text;
    for (const std::string& word : words)
    {
        std::string tmp;
        size_t done = 0;
        forEachSensitiveWord(out, word, [&](size_t pos)
        {
            tmp.append(out, done, pos - done);
            tmp += REDACTED_PLACEHOLDER;
            done = pos + word.size();
        });
        tmp.append(out, done);
        out = std::move(tmp);
    }
    return out;
}


/*  An unquoted path ends at a blank: "C:\Users\Jane Doe: access denied" would leave "Doe". The blanks inside of a known name are no
    end: they are another character while the paths are looked for. (Not the names replaced first: that would change what looks
    like a path, e.g. "gdrive:/x" for the user "gdrive".)                                                                  */
const char BLANK_IN_NAME = '\x01';

std::string joinSensitiveWords(std::string_view text, const std::vector<std::string>& words)
{
    std::string out(text);
    for (const std::string& word : words)
        if (word.find(' ') != std::string::npos)
            forEachSensitiveWord(text, word, [&](size_t pos)
        {
            for (size_t i = pos; i < pos + word.size(); ++i)
                if (out[i] == ' ')
                    out[i] = BLANK_IN_NAME;
        });
    return out;
}
}


std::string_view zen::getPathFileName(std::string_view path)
{
    while (!path.empty() && (path.back() == '/' || path.back() == '\\'))
        path.remove_suffix(1);
    const size_t sep = path.find_last_of("/\\");
    return sep == std::string_view::npos ? path : path.substr(sep + 1);
}


std::string zen::scrubPaths(std::string_view originalText, const std::vector<std::string>& sensitiveWords)
{
    const std::string joinedText = joinSensitiveWords(originalText, sensitiveWords);
    const std::string_view text = joinedText;

    std::string out;
    out.reserve(text.size());

    std::vector<ForwardFinder> closeFinders;
    for (const QuotePair& q : QUOTES)
        closeFinders.emplace_back(text, q.close);
    ForwardFinder lineEndFinder(text, "\n");

    size_t i = 0;
    while (i < text.size())
    {
        const std::string_view rest = text.substr(i);

        //quoted text that starts like a path: replace all of it, spaces included. An apostrophe opens a quote only at the
        //start of a word ("John's" doesn't).
        if (const auto itQ = std::find_if(QUOTES.begin(), QUOTES.end(), [&](const QuotePair& q) { return rest.starts_with(q.open); });
            itQ != QUOTES.end() && (*itQ->open.data() != '\'' || i == 0 || !isAsciiAlnum(text[i - 1])))
        {
            const size_t contentPos = i + itQ->open.size();
            const size_t lineEnd = std::min(lineEndFinder.find(contentPos), text.size());
            size_t closePos = closeFinders[itQ - QUOTES.begin()].find(contentPos);
            if (closePos > lineEnd)
                closePos = std::string_view::npos; //a quoted path doesn't span lines

            if (isPathStart(text.substr(contentPos, (closePos == std::string_view::npos ? lineEnd : closePos) - contentPos), true /*quoted*/))
            {
                out += itQ->open;
                if (closePos != std::string_view::npos)
                {
                    out += makePlaceholder(text.substr(contentPos, closePos - contentPos));
                    out += itQ->close;
                    i = closePos + itQ->close.size();
                }
                else //unterminated: the rest of the line may all be path
                {
                    out += PATH_PLACEHOLDER;
                    i = lineEnd;
                }
                continue;
            }
            out += itQ->open;
            i = contentPos;
            continue;
        }

        if (isBoundaryBefore(text, i) && isPathStart(rest, false /*quoted*/))
        {
            const size_t end = findUnquotedPathEnd(text, i);
            out += makePlaceholder(text.substr(i, end - i));
            i = end;
            continue;
        }

        out += text[i];
        ++i;
    }

    if (joinedText != originalText)
        std::replace(out.begin(), out.end(), BLANK_IN_NAME, ' ');
    return replaceSensitiveWords(out, sensitiveWords);
}
