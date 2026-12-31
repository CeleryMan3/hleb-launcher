// The server list on made-up answers: g++ -std=c++20 -I src/launcher tests/servers_test.cpp
#include "servers_core.hpp"

#include <cstdio>

using namespace amservers;

static int g_failed = 0;
#define CHECK(c)                                                              \
    do                                                                        \
    {                                                                         \
        if (!(c))                                                             \
        {                                                                     \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c);        \
            ++g_failed;                                                       \
        }                                                                     \
    } while (0)

static const std::string kA = "cta:0123456789abcdef0123456789abcdef", kB = "cta:ffffffffffffffffffffffffffffffff";

int main()
{
    // Ids and links: "cta:" and 32 small hex digits, nothing else reaches Windows.
    {
        CHECK(ValidId(kA));
        CHECK(JoinLink(kA) == L"americasm://connect/cta:0123456789abcdef0123456789abcdef");
        const std::string bads[] = { "", "cta:", kA + "0", kA.substr(0, 35), "abc:" + kA.substr(4), "cta:0123456789ABCDEF0123456789abcdef",
                                     "cta:0123456789abcdef0123456789abcd\" ", "cta:0123456789abcdef0123456789abc/.." };
        for (const std::string& bad : bads)
            CHECK(!ValidId(bad) && JoinLink(bad).empty());
    }
    // The list: the busiest first, what is missing left out, entries without a usable id or name skipped.
    {
        std::vector<Server> s;
        CHECK(ParseServers("[{\"server_id\":\"" + kA + "\",\"name\":\"Quiet\",\"players\":0,\"max_players\":64,\"tags\":[\"rp\",\"\",\"de\"],\"whitelisted\":true,\"locale\":null},"
                           "{\"server_id\":\"" + kB + "\",\"name\":\"Busy\",\"description\":\"Two\\nlines\",\"players\":32,\"max_players\":32,\"whitelisted\":false,\"x\":{\"y\":[1,-2.5e3]}},"
                           "{\"server_id\":\"nope\",\"name\":\"Bad id\"},{\"server_id\":\"" + kA + "\",\"name\":\" \"},{\"name\":\"No id\"},7]", &s));
        CHECK(s.size() == 2);
        CHECK(s[0].name == L"Busy" && s[0].full() && !s[0].whitelisted && s[0].about == L"Two lines" && s[0].tags.empty());
        CHECK(s[1].name == L"Quiet" && !s[1].full() && s[1].whitelisted && s[1].tags == L"rp, de" && s[1].max == 64);
        CHECK(ParseServers("[]", &s) && s.empty());
        // Numbers out of range.
        CHECK(ParseServers("[{\"server_id\":\"" + kA + "\",\"name\":\"N\",\"players\":-5,\"max_players\":1e300}]", &s) && s[0].players == 0 && s[0].max == 99999);
    }
    // Not a list: an error page, half an answer, a wall of brackets.
    {
        std::vector<Server> s;
        const std::string bads[] = { "", "<html>", "{\"error\":1}", "[{\"name\":\"x", "[1,]", "[] []", "[\"\\q\"]", "[\"\\u12\"]", std::string(100000, '[') };
        for (const std::string& bad : bads)
            CHECK(!ParseServers(bad, &s) && s.empty());
    }
    // Names are plain text: one line, no control or direction characters, broken UTF-8 dropped, cut with an ellipsis.
    {
        CHECK(Clean("  a\t\n b\x01 ", 80) == L"a b");
        CHECK(Clean("x\xE2\x80\xAEy\xE2\x80\x8Bz\xEF\xBB\xBF", 80) == L"xyz");
        CHECK(Clean("a\xFF\xC3", 80) == L"a");
        CHECK(Clean("abcdef", 3) == L"abc\x2026");
        CHECK(Clean("abc", 3) == L"abc");
        CHECK(Clean("ab cd", 2) == L"ab\x2026");
        CHECK(Clean("\xF0\x9F\x8C\xB4", 80) == L"\xD83C\xDF34");
        std::vector<Server> s;
        CHECK(ParseServers("[{\"server_id\":\"" + kA + "\",\"name\":\"\\ud83c\\udf34 \\u00e9 \\\"q\\\" \\ud83c\"}]", &s) && s[0].name == L"\xD83C\xDF34 \xE9 \"q\" \xFFFD");
    }
    // Where AmericasM is, from the command Windows keeps for its links.
    {
        CHECK(ProgramOf(L"\"C:\\Some Games\\AmericasM.exe\" --connect-uri \"%1\"") == L"C:\\Some Games\\AmericasM.exe");
        CHECK(ProgramOf(L"C:\\AmericasM.exe --connect-uri %1") == L"C:\\AmericasM.exe");
        CHECK(ProgramOf(L"C:\\AmericasM.exe") == L"C:\\AmericasM.exe");
        CHECK(ProgramOf(L"").empty() && ProgramOf(L"\"C:\\x").empty());
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
