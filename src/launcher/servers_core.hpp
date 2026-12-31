// The AmericasM server list: read from its JSON, made safe to show, and the link that joins one.
// No Windows here, so tests/servers_test.cpp runs it as it is.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace amservers
{
    struct Server
    {
        std::string id;   // "cta:" and 32 hex digits
        std::wstring name, about, tags;
        int players = 0, max = 0;
        bool whitelisted = false;
        bool full() const { return max > 0 && players >= max; }
    };

    // --- JSON, as much as the list needs ---------------------------------------------
    struct Json
    {
        enum class Kind { Null, Bool, Number, Text, List, Object } kind = Kind::Null;
        bool yes = false;
        double number = 0;
        std::string text;
        std::vector<Json> list;
        std::vector<std::pair<std::string, Json>> object;
        const Json* at(const char* key) const
        {
            for (const auto& [k, v] : object)
                if (k == key)
                    return &v;
            return nullptr;
        }
    };

    inline void AppendUtf8(std::string& out, std::uint32_t c)
    {
        if (c < 0x80)
            out += static_cast<char>(c);
        else if (c < 0x800)
            out += { static_cast<char>(0xC0 | (c >> 6)), static_cast<char>(0x80 | (c & 63)) };
        else if (c < 0x10000)
            out += { static_cast<char>(0xE0 | (c >> 12)), static_cast<char>(0x80 | ((c >> 6) & 63)), static_cast<char>(0x80 | (c & 63)) };
        else
            out += { static_cast<char>(0xF0 | (c >> 18)), static_cast<char>(0x80 | ((c >> 12) & 63)), static_cast<char>(0x80 | ((c >> 6) & 63)), static_cast<char>(0x80 | (c & 63)) };
    }

    class Reader
    {
    public:
        explicit Reader(const std::string& body) : s(body) {}
        bool Read(Json* out)
        {
            if (!Value(out, 0))
                return false;
            Space();
            return i == s.size();
        }

    private:
        const std::string& s;
        std::size_t i = 0;

        void Space()
        {
            while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
                ++i;
        }
        bool Word(const char* w)
        {
            const std::string word = w;
            if (s.compare(i, word.size(), word) != 0)
                return false;
            i += word.size();
            return true;
        }
        bool Hex4(std::uint32_t* out)
        {
            if (i + 4 > s.size())
                return false;
            *out = 0;
            for (int k = 0; k < 4; ++k)
            {
                const char c = s[i++];
                const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
                if (d < 0)
                    return false;
                *out = *out * 16 + static_cast<std::uint32_t>(d);
            }
            return true;
        }
        bool Text(std::string* out)
        {
            if (i >= s.size() || s[i] != '"')
                return false;
            for (++i; i < s.size();)
            {
                const char c = s[i++];
                if (c == '"')
                    return true;
                if (c != '\\')
                {
                    *out += c;
                    continue;
                }
                if (i >= s.size())
                    return false;
                const char e = s[i++];
                if (e == 'u')
                {
                    std::uint32_t c1 = 0, c2 = 0;
                    if (!Hex4(&c1))
                        return false;
                    if (c1 >= 0xD800 && c1 < 0xDC00 && s.compare(i, 2, "\\u") == 0)
                    {
                        i += 2;
                        if (!Hex4(&c2))
                            return false;
                        c1 = c2 >= 0xDC00 && c2 < 0xE000 ? 0x10000 + ((c1 - 0xD800) << 10) + (c2 - 0xDC00) : 0xFFFD;
                    }
                    AppendUtf8(*out, c1 >= 0xD800 && c1 < 0xE000 ? 0xFFFD : c1);
                }
                else if (e == 'n' || e == 'r' || e == 't' || e == 'b' || e == 'f')
                    *out += ' ';
                else if (e == '"' || e == '\\' || e == '/')
                    *out += e;
                else
                    return false;
            }
            return false;
        }
        bool Value(Json* out, int depth)
        {
            Space();
            if (depth > 16 || i >= s.size())
                return false;
            const char c = s[i];
            if (c == '"')
            {
                out->kind = Json::Kind::Text;
                return Text(&out->text);
            }
            if (c == '[')
            {
                out->kind = Json::Kind::List;
                ++i;
                Space();
                if (i < s.size() && s[i] == ']')
                    return ++i, true;
                for (;;)
                {
                    out->list.emplace_back();
                    if (!Value(&out->list.back(), depth + 1))
                        return false;
                    Space();
                    if (i >= s.size() || (s[i] != ',' && s[i] != ']'))
                        return false;
                    if (s[i++] == ']')
                        return true;
                }
            }
            if (c == '{')
            {
                out->kind = Json::Kind::Object;
                ++i;
                Space();
                if (i < s.size() && s[i] == '}')
                    return ++i, true;
                for (;;)
                {
                    Space();
                    out->object.emplace_back();
                    if (!Text(&out->object.back().first))
                        return false;
                    Space();
                    if (i >= s.size() || s[i++] != ':' || !Value(&out->object.back().second, depth + 1))
                        return false;
                    Space();
                    if (i >= s.size() || (s[i] != ',' && s[i] != '}'))
                        return false;
                    if (s[i++] == '}')
                        return true;
                }
            }
            if (Word("null"))
                return true;
            if (Word("true") || Word("false"))
            {
                out->kind = Json::Kind::Bool;
                out->yes = s[i - 2] == 'u';   // tr-u-e, fal-s-e
                return true;
            }
            const std::size_t end = s.find_first_not_of("+-.0123456789eE", i);
            const std::string digits = s.substr(i, end == std::string::npos ? end : end - i);
            char* stop = nullptr;
            out->kind = Json::Kind::Number;
            out->number = std::strtod(digits.c_str(), &stop);
            i += digits.size();
            return !digits.empty() && *stop == '\0';
        }
    };

    // --- What a server says about itself ---------------------------------------------
    // Written by whoever runs it: one line of plain text, at most `most` characters, without control
    // characters or the ones that turn the direction of the text around or can't be seen.
    inline std::wstring Clean(const std::string& utf8, std::size_t most)
    {
        std::wstring out;
        std::size_t count = 0;
        bool space = false;
        for (std::size_t i = 0; i < utf8.size();)
        {
            const auto b = static_cast<unsigned char>(utf8[i]);
            const int n = b < 0x80 ? 1 : b >= 0xC2 && b < 0xE0 ? 2 : b >= 0xE0 && b < 0xF0 ? 3 : b >= 0xF0 && b < 0xF5 ? 4 : 0;
            std::uint32_t c = n == 1 ? b : n == 2 ? b & 0x1Fu : n == 3 ? b & 0x0Fu : b & 0x07u;
            bool good = n > 0 && i + static_cast<std::size_t>(n) <= utf8.size();
            for (int k = 1; good && k < n; ++k)
            {
                const auto t = static_cast<unsigned char>(utf8[i + static_cast<std::size_t>(k)]);
                good = (t & 0xC0) == 0x80;
                c = (c << 6) | (t & 0x3Fu);
            }
            if (!good)
            {
                ++i;
                continue;
            }
            i += static_cast<std::size_t>(n);
            if (c <= 0x20 || (c >= 0x7F && c <= 0xA0) || c == 0x2028 || c == 0x2029)
            {
                space = !out.empty();
                continue;
            }
            if ((c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) || (c >= 0xD800 && c < 0xE000) ||
                c == 0x061C || c == 0xFEFF || c == 0x00AD || (c >= 0xE0000 && c <= 0xE007F) || c > 0x10FFFF)
                continue;
            if (count + (space ? 1 : 0) >= most)
            {
                out += L"\x2026";
                break;
            }
            if (space)
            {
                out += L' ';
                ++count;
                space = false;
            }
            if (c < 0x10000)
                out += static_cast<wchar_t>(c);
            else
            {
                out += static_cast<wchar_t>(0xD800 + ((c - 0x10000) >> 10));
                out += static_cast<wchar_t>(0xDC00 + ((c - 0x10000) & 0x3FF));
            }
            ++count;
        }
        return out;
    }

    // Only ids of this form ever reach a link.
    inline bool ValidId(const std::string& id)
    {
        return id.size() == 36 && id.compare(0, 4, "cta:") == 0 &&
               std::all_of(id.begin() + 4, id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
    }
    // The link AmericasM registers in Windows; "" for anything that isn't an id.
    inline std::wstring JoinLink(const std::string& id)
    {
        return ValidId(id) ? L"americasm://connect/" + std::wstring(id.begin(), id.end()) : std::wstring();
    }

    // The list, the busiest server first. False when it isn't a server list.
    inline bool ParseServers(const std::string& body, std::vector<Server>* out)
    {
        out->clear();
        Json root;
        if (!Reader(body).Read(&root) || root.kind != Json::Kind::List)
            return false;
        const auto text = [](const Json& o, const char* key, std::size_t most) {
            const Json* v = o.at(key);
            return v && v->kind == Json::Kind::Text ? Clean(v->text, most) : std::wstring();
        };
        const auto count = [](const Json& o, const char* key) {
            const Json* v = o.at(key);
            return v && v->kind == Json::Kind::Number ? static_cast<int>(std::clamp(v->number, 0.0, 99999.0)) : 0;
        };
        for (const Json& o : root.list)
        {
            const Json* id = o.at("server_id");
            if (out->size() >= 500 || !id || id->kind != Json::Kind::Text || !ValidId(id->text))
                continue;
            Server s;
            s.id = id->text;
            s.name = text(o, "name", 80);
            if (s.name.empty())
                continue;
            s.about = text(o, "description", 400);
            s.players = count(o, "players");
            s.max = count(o, "max_players");
            if (const Json* w = o.at("whitelisted"))
                s.whitelisted = w->yes;
            if (const Json* tags = o.at("tags"))
                for (std::size_t i = 0, n = 0; i < tags->list.size() && n < 6; ++i)
                    if (const std::wstring tag = Clean(tags->list[i].text, 24); !tag.empty())
                        s.tags += (n++ ? L", " : L"") + tag;
            out->push_back(std::move(s));
        }
        std::stable_sort(out->begin(), out->end(), [](const Server& a, const Server& b) { return a.players > b.players; });
        return true;
    }

    // "C:\...\AmericasM.exe" --connect-uri "%1" -> the program's path.
    inline std::wstring ProgramOf(const std::wstring& command)
    {
        const std::size_t start = command.find_first_not_of(L" \t");
        if (start == std::wstring::npos)
            return {};
        if (command[start] == L'"')
        {
            const std::size_t end = command.find(L'"', start + 1);
            return end == std::wstring::npos ? std::wstring() : command.substr(start + 1, end - start - 1);
        }
        return command.substr(start, command.find(L' ', start) - start);
    }
}
