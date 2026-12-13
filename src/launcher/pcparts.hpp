// The parts of the PC that Windows' usual calls do not tell: the memory sticks (SMBIOS) and the kind of drive the
// game is on. Nothing here changes a setting; Hleb only says what it found. No Windows headers: tests/diagnose_test.cpp.
#pragma once
#include "diagnose_core.hpp"
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace pcparts
{
    struct Stick
    {
        unsigned mb = 0, rated = 0, running = 0;   // MT/s: what the stick can do, what it is set to (0: not told)
        std::string slot;                          // "ChannelA-DIMM1", "DIMM_A2 BANK 0", ...
    };

    // The sticks in an SMBIOS table (type 17, "Memory Device").
    inline std::vector<Stick> SticksOf(const std::vector<std::uint8_t>& t)
    {
        std::vector<Stick> out;
        for (std::size_t p = 0; p + 4 <= t.size();)
        {
            const std::size_t length = t[p + 1];
            if (length < 4 || p + length > t.size())
                break;
            std::vector<std::string> names;   // behind the fixed part, each ended by 0, the last by two
            std::size_t q = p + length;
            while (q < t.size() && t[q])
            {
                std::string s;
                for (; q < t.size() && t[q]; ++q)
                    s += static_cast<char>(t[q]);
                ++q;
                names.push_back(std::move(s));
            }
            const auto byte = [&](std::size_t at) -> unsigned { return at < length ? t[p + at] : 0u; };
            const auto word = [&](std::size_t at) -> unsigned { return at + 1 < length ? t[p + at] | t[p + at + 1] << 8 : 0u; };
            const auto name = [&](std::size_t at) { const unsigned n = byte(at); return n && n <= names.size() ? names[n - 1] : std::string(); };
            if (t[p] == 17)
            {
                Stick s;
                const unsigned size = word(0x0C);
                if (size == 0x7FFF)
                    s.mb = (word(0x1C) | word(0x1E) << 16) & 0x7FFFFFFFu;
                else if (size != 0xFFFF)
                    s.mb = size & 0x8000 ? (size & 0x7FFF) / 1024 : size;
                s.rated = word(0x15) == 0xFFFF ? 0 : word(0x15);
                s.running = word(0x20) == 0xFFFF ? 0 : word(0x20);
                s.slot = name(0x10) + (name(0x11).empty() ? "" : " " + name(0x11));
                if (s.mb >= 512)   // an empty slot is 0; firmware chips are small
                    out.push_back(std::move(s));
            }
            p = q < t.size() && q == p + length ? q + 2 : q + 1;   // no names: two zeros
        }
        return out;
    }

    // The letter behind "Channel" or "DIMM" in a slot's name, 0 if it has none.
    inline char ChannelOf(const std::string& slot)
    {
        std::string s;
        for (const char c : slot)
            if (c != ' ' && c != '_' && c != '-')
                s += static_cast<char>(c >= 'a' && c <= 'z' ? c - 32 : c);
        for (const char* mark : { "CHANNEL", "DIMM" })
            if (const auto at = s.find(mark); at != std::string::npos)
                if (const char c = at + std::string(mark).size() < s.size() ? s[at + std::string(mark).size()] : '\0'; c >= 'A' && c <= 'H')
                    return c;
        return 0;
    }
    // 1: one channel for certain. 2: more than one. 0: the board does not say.
    inline int Channels(const std::vector<Stick>& v)
    {
        if (v.empty())
            return 0;
        if (v.size() == 1)
            return 1;
        std::set<char> seen;
        for (const Stick& s : v)
            seen.insert(ChannelOf(s.slot));
        return seen.count(0) ? 0 : seen.size() > 1 ? 2 : 1;
    }
    // Sticks set to less than they can do (XMP off): the two speeds; 0, 0 otherwise. DDR speeds come rounded, so near counts as equal.
    inline std::pair<unsigned, unsigned> Slower(const std::vector<Stick>& v)
    {
        for (const Stick& s : v)
            if (s.running && s.rated && s.running * 100 < s.rated * 95)
                return { s.running, s.rated };
        return { 0, 0 };
    }

    enum class Drive { Unknown, Hard, Sata, Nvme, Usb, OtherSsd };
    // STORAGE_BUS_TYPE, and whether seeking costs time (-1: not told).
    inline Drive DriveOf(int bus, int seeks)
    {
        if (bus == 17)
            return Drive::Nvme;
        if (bus == 7)
            return Drive::Usb;
        if (seeks == 1)
            return Drive::Hard;
        if (seeks != 0)
            return Drive::Unknown;
        return bus == 11 ? Drive::Sata : Drive::OtherSsd;
    }
    inline const char* DriveId(Drive d)
    {
        static const char* const ids[] = { "unknown", "hard disk", "SATA SSD", "NVMe SSD", "USB drive", "SSD" };
        return ids[static_cast<int>(d)];
    }

    inline std::string SticksJson(const std::vector<Stick>& v)
    {
        if (v.empty())
            return "null";
        std::string s = "[";
        for (const Stick& x : v)
            s += std::string(s.size() > 1 ? ", " : "") + "{ \"mb\": " + std::to_string(x.mb) + ", \"running_mts\": " + (x.running ? std::to_string(x.running) : "null") +
                 ", \"rated_mts\": " + (x.rated ? std::to_string(x.rated) : "null") + ", \"slot\": " + diag::JsonText(x.slot) + " }";
        return s + "]";
    }
}
