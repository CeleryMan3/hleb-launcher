// Auto-optimizer: the decisions, without Windows. The launcher (optimizer.inc) probes the PC, feeds
// the figures here and applies what comes back; tests/optimizer_test.cpp runs this file on its own.
//
// What it does, in order:
//   1. Gate: the D3D12 features the emulators refuse to start without (mesh shaders at SM 6.6, barycentrics,
//      enhanced barriers, DXR). A card without them is told so before anything starts.
//   2. Ladder: eight rungs of console mode (Series S/X) and upscaler render scale, lightest first.
//      The first rung comes from the card's memory (50% at most on a GTX 10 card); texture detail and the streaming budget too.
//   3. Learning: each normal session, the emulator's own frame-rate line (every 5 s in its log) is read at
//      the next Play. Steady world play only: loading, menus and shader building are left out.
//      Below the target: one rung down. Plenty of headroom: one rung up, never into a rung that
//      already failed. When the card is not what limits the frame rate (CPU / emulation bound),
//      the ladder stops going down: lowering the picture would cost image and gain no frames.
//   4. Lighter world: when the ladder can do no more (the CPU is the limit, or the lightest rung still
//      misses), up to two steps of what the runtime offers beyond the picture size: fewer people and
//      cars and a shorter draw distance (Vodka; draw distance only on PascalVODKA), less ray tracing (Gimzzy). Each step is measured like a
//      rung: one that gains nothing worth it (5%, clear of chance: GainOf) is undone and not tried again.
//   5. Once settled: the frame-rate cap the measured lows can hold (60, 40 on 120/240 Hz, else 30).
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace autoopt
{
    // --- What the card can do (read from D3D12 by the launcher) ----------------------------
    struct Caps
    {
        bool read = false;            // false: the query failed; the emulator decides by itself then
        int shaderModel = 0;          // 0x66 for 6.6
        bool mesh = false;            // D3D12_OPTIONS7.MeshShaderTier
        bool barycentrics = false;    // D3D12_OPTIONS3.BarycentricsSupported
        bool enhancedBarriers = false;// D3D12_OPTIONS12.EnhancedBarriersSupported
        int rtTier = 0;               // 0 none, 10 = 1.0, 11 = 1.1
    };

    struct Hardware
    {
        std::string gpu;
        unsigned vendor = 0, device = 0;   // PCI ids: 0x10DE NVIDIA, 0x1002 AMD, 0x8086 Intel
        std::uint64_t vramMB = 0;          // dedicated memory
        int refreshHz = 60;
        int screenW = 0, screenH = 0;      // the main display's mode, pixels (0 unknown)
        int cores = 0, threads = 0;
        std::uint64_t ramMB = 0;
        bool avx2 = true;                  // the CPU runs AVX2 (x86-64-v3); unknown counts as yes
        Caps caps;
    };

    constexpr unsigned kNvidia = 0x10DE, kAmd = 0x1002, kIntel = 0x8086;

    // --- 1. Gate -----------------------------------------------------------------------------
    struct Gate
    {
        bool ok = true;
        std::vector<std::string> missing;   // what the card lacks, plain words
    };

    inline Gate GateOf(const Caps& c)
    {
        Gate g;
        if (!c.read)
            return g;   // unknown: let the emulator check for itself
        // Only what the card's hardware decides. Shader model 6.6 and enhanced barriers also depend on
        // the D3D12 runtime: the game's runner brings its own (Agility SDK, bin\\D3D12), newer than the
        // system's one this launcher sees, so a "no" here could be wrong; the runner checks them itself.
        if (!c.mesh)
            g.missing.push_back("mesh shaders");
        if (!c.barycentrics)
            g.missing.push_back("barycentrics (SV_Barycentrics)");
        if (c.rtTier == 0)
            g.missing.push_back("DirectX ray tracing");
        g.ok = g.missing.empty();
        return g;
    }

    // --- 2. Ladder ---------------------------------------------------------------------------
    struct Rung
    {
        bool seriesS;
        const char* upscalerMode;   // the name settings.ini gives this size
        const char* scale;          // render size per side, as LARP_UPSCALER_SCALE takes it (0.33-1)
        const char* name;
    };

    // Lightest first. Series S is the console's lighter build (less to draw for card and CPU);
    // the upscaler mode sets the render size under DLSS / FSR.
    inline constexpr std::array<Rung, 8> kLadder{ {
        { true, "ultra performance", "0.333", "Series S, ultra performance (33%)" },
        { true, "performance", "0.5", "Series S, performance (50%)" },
        { true, "balanced", "0.58", "Series S, balanced (58%)" },
        { true, "quality", "0.667", "Series S, quality (67%)" },
        { false, "balanced", "0.58", "Series X, balanced (58%)" },
        { false, "quality", "0.667", "Series X, quality (67%)" },
        { false, "ultra quality", "0.77", "Series X, ultra quality (77%)" },
        { false, "native", "1", "Series X, native (100%)" },
    } };
    constexpr int kTop = static_cast<int>(kLadder.size()) - 1;
    constexpr int kLastSeriesS = 3;

    // A card the usual runtimes cannot draw the world on (Gate), which a runtime that emulates mesh shaders
    // (PascalVODKA's meshemu) can.
    inline bool NeedsMeshEmulation(const Caps& c) { return c.read && (!c.mesh || !c.barycentrics); }

    // The first rung tried, from the card's memory (the emulators' guide: 16 GB+ Series X,
    // 12 GB Series S or X with a budget, 8-10 GB Series S, 6 GB Series S at performance).
    // A GTX 10 card has the memory but not the speed: a GTX 1080 Ti made 20-22 FPS in the city at 58%, the card
    // the limit, and 7-9% more at 50% (vp-fraps/pascal-gtx10, docs/NOTES.md). It starts at 50% at most.
    inline int StartRung(const Hardware& h)
    {
        const std::uint64_t gb = (h.vramMB + 512) / 1024;
        if (NeedsMeshEmulation(h.caps))
            return gb >= 6 ? 1 : 0;
        if (gb >= 15)
            return 5;
        if (gb >= 11)
            return 3;
        if (gb >= 8)
            return 2;
        if (gb >= 6)
            return 1;
        return 0;
    }

    // The card's maker. The name first: under Wine, DXVK reports an AMD id for an NVIDIA card unless
    // DXVK_ENABLE_NVAPI=1, but keeps the real name.
    inline unsigned VendorOf(const std::string& name, unsigned pciVendor)
    {
        std::string n = name;
        for (char& ch : n)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (n.find("nvidia") != std::string::npos || n.find("geforce") != std::string::npos)
            return kNvidia;
        if (n.find("radeon") != std::string::npos || n.find("amd") != std::string::npos)
            return kAmd;
        if (n.find("intel") != std::string::npos || n.find("arc") == 0)
            return kIntel;
        return pciVendor;
    }

    // DLSS on NVIDIA RTX cards (tensor cores), FSR elsewhere: GTX cards (a GTX 1080 Ti on a mesh-emulating
    // runtime, a GTX 16) have no DLSS.
    inline const char* Upscaler(const Hardware& h)
    {
        std::string n = h.gpu;
        for (char& ch : n)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return VendorOf(h.gpu, h.vendor) == kNvidia && n.find("rtx") != std::string::npos ? "dlss" : "fsr";
    }

    // NVIDIA's own driver number (58278 for 582.78) from the version Windows gives, 32.0.15.8278: its last five
    // digits. 0 when it is not one.
    inline int NvidiaDriver(const std::string& windowsVersion)
    {
        unsigned a = 0, b = 0, c = 0, d = 0;
        if (std::sscanf(windowsVersion.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d) != 4 || d > 9999)
            return 0;
        const int n = static_cast<int>(c % 10 * 10000 + d);
        return n >= 10000 ? n : 0;
    }
    // The driver a GTX 10 player reported stable, after frequent crashes on 560 (cicicitroen/pascal-gtx10 #23).
    constexpr int kGtx10Driver = 58278;
    inline bool OldGtx10Driver(const Hardware& h, const std::string& windowsVersion)
    {
        const int n = NvidiaDriver(windowsVersion);
        return NeedsMeshEmulation(h.caps) && VendorOf(h.gpu, h.vendor) == kNvidia && n > 0 && n < kGtx10Driver;
    }

    // Why such a card still cannot use PascalVODKA ("" when it can): it is built for NVIDIA GTX 10 (AMD cards
    // crash in their driver's shader compiler), its authors report 6 GB of video memory or more working, and
    // it needs a CPU with AVX2.
    inline std::string MeshEmulationMisfit(const Hardware& h)
    {
        if (h.vendor != kNvidia)
            return "it supports NVIDIA cards only (AMD cards crash in their driver)";
        if (h.vramMB != 0 && h.vramMB < 5632)
            return "it needs 6 GB of video memory or more";
        if (!h.avx2)
            return "it needs a CPU with AVX2 (Intel 4th generation / AMD Ryzen or newer)";
        return {};
    }

    // Streaming budget (MB) for --stream-budget: the game's own on big cards, the emulators' guide below;
    // each memory step (a crash for lack of memory) takes a fifth off.
    inline int StreamBudget(bool seriesS, std::uint64_t vramMB, int memStep)
    {
        const std::uint64_t gb = (vramMB + 512) / 1024;
        int b = 0;
        if (gb >= 15 || vramMB == 0)
            b = seriesS ? 3977 : 6236;
        else if (gb >= 11)
            b = seriesS ? 3977 : 3000;
        else if (gb >= 8)
            b = 2500;
        else
            b = 1500;
        b = b * (5 - std::clamp(memStep, 0, 2)) / 5;
        return std::max(b, 1000);
    }

    // settings.ini texture_detail: full on 10 GB+, a level down on 8 GB, two below; a memory step
    // takes one more level off.
    inline const char* TextureDetail(std::uint64_t vramMB, int memStep)
    {
        const std::uint64_t gb = (vramMB + 512) / 1024;
        int level = vramMB == 0 ? 0 : gb >= 10 ? 0 : gb >= 8 ? 1 : 2;
        level = std::min(level + std::clamp(memStep, 0, 2), 2);
        return level == 0 ? "full" : level == 1 ? "1 level down" : "2 levels down";
    }

    // --- 3. Measuring: the emulator's frame-rate line -----------------------------------------------
    // meshemu\convert-progress.txt: "<left> <of>", "reading" while it makes its list, anything else: not busy.
    struct ConverterProgress { bool busy = false; long long left = 0, of = 0; };
    inline ConverterProgress ReadConverterProgress(const std::string& text)
    {
        ConverterProgress p;
        if (text.rfind("reading", 0) == 0)
            p.busy = true;
        else if (std::sscanf(text.c_str(), "%lld %lld", &p.left, &p.of) == 2 && p.left > 0 && p.of >= p.left)
            p.busy = true;
        else
            p.left = p.of = 0;
        return p;
    }

    // "41.2 fps, 24.3 ms/frame (6.1 ms preparing: copies ...; 21.0 ms on the GPU; ...), 3120 draws/frame;
    //  dropped per frame: 0 without a host pipeline (0 being made), ...; the card about 97% busy"
    struct Interval
    {
        double fps = 0, frameMs = 0, prepMs = 0, gpuMs = 0, draws = 0, dropped = 0, making = 0, busy = -1;
        double copyMB = std::nan("");   // copied to the card, MB a frame
        // Whether the line says how long the card worked: larp / Gimzzy write "0.0 ms on the GPU"
        // unless their card timers are on (LARP_CARD_TIMES, which costs frame time).
        // A few tenths of a ms against a 60 ms frame (seen in Gimzzy's logs) is not the card's frame time.
        bool gpuKnown() const { return busy >= 0 || (frameMs > 0 && gpuMs >= 0.1 * frameMs); }
    };

    inline std::string StripAnsi(const std::string& s)
    {
        std::string out;
        out.reserve(s.size());
        for (std::size_t i = 0; i < s.size(); ++i)
        {
            if (s[i] == '\x1b' && i + 1 < s.size() && s[i + 1] == '[')
            {
                i += 2;
                while (i < s.size() && !(s[i] >= '@' && s[i] <= '~'))
                    ++i;
                continue;
            }
            out += s[i];
        }
        return out;
    }

    // The number just before `tail` (e.g. " fps,"), searching from `from`; NaN if none.
    inline double NumberBefore(const std::string& s, const std::string& tail, std::size_t from = 0)
    {
        const auto at = s.find(tail, from);
        if (at == std::string::npos || at == 0)
            return NAN;
        std::size_t b = at;
        while (b > 0 && (std::isdigit(static_cast<unsigned char>(s[b - 1])) || s[b - 1] == '.'))
            --b;
        if (b == at)
            return NAN;
        return std::strtod(s.c_str() + b, nullptr);
    }

    inline std::optional<Interval> ParseMeterLine(const std::string& raw)
    {
        if (raw.find(" fps, ") == std::string::npos || raw.find(" ms/frame") == std::string::npos || raw.find(" draws/frame") == std::string::npos)
            return std::nullopt;
        const std::string s = StripAnsi(raw);
        // The line's message starts at the rate: skip the timestamp / level / target before it.
        const auto fpsAt = s.find(" fps, ");
        Interval v;
        v.fps = NumberBefore(s, " fps, ");
        v.frameMs = NumberBefore(s, " ms/frame", fpsAt);
        v.prepMs = NumberBefore(s, " ms preparing", fpsAt);
        v.gpuMs = NumberBefore(s, " ms on the GPU", fpsAt);
        v.draws = NumberBefore(s, " draws/frame", fpsAt);
        if (const auto at = s.find("preparing: copies ", fpsAt); at != std::string::npos)
            v.copyMB = NumberBefore(s, " MB; ", at);
        v.dropped = NumberBefore(s, " without a host pipeline", fpsAt);
        v.making = NumberBefore(s, " being made", fpsAt);
        if (std::isnan(v.making))
            v.making = 0;
        const double busy = NumberBefore(s, "% busy", fpsAt);
        v.busy = std::isnan(busy) ? -1 : busy;
        if (std::isnan(v.fps) || std::isnan(v.frameMs) || std::isnan(v.draws))
            return std::nullopt;
        if (std::isnan(v.prepMs))
            v.prepMs = 0;
        if (std::isnan(v.gpuMs))
            v.gpuMs = 0;
        if (std::isnan(v.dropped))
            v.dropped = 0;
        return v;
    }

    // Draws a frame from which the title is drawing its world.
    constexpr double kWorldDraws = 300;
    // Steady play of at least this many 5-second lines makes a session worth learning from (2 min).
    constexpr int kMinIntervals = 24;
    // Pipelines still being built in the background from this many: the line is not steady play.
    constexpr double kBuilding = 50;

    struct Session
    {
        int intervals = 0;          // steady world lines
        double medianFps = 0;
        double lowFps = 0;          // 10th percentile of the lines: the slow stretches
        double medianBusy = 0;      // how long the card worked, % of the frame (0: not known)
        double gpuBoundShare = 0;   // share of lines where the card was the limit
        bool gpuKnown = false;      // some line said how long the card worked
        double noise = 0;           // how far the typical rate may be off by chance, as a share of it
        bool memoryCrash = false;   // the log ended on a lost device or out of memory
        bool valid() const { return intervals >= kMinIntervals; }
    };

    inline bool GpuBound(const Interval& v)
    {
        if (v.busy >= 0)
            return v.busy >= 90;
        return v.frameMs > 0 && v.gpuMs >= 0.85 * v.frameMs;
    }

    // Lines next to each other are one street: they say the same thing twice. The spread is taken between
    // half-minute blocks instead (standard error of their mean, as a share of the rate).
    inline double NoiseOf(const std::vector<double>& fpsInOrder)
    {
        constexpr std::size_t kBlock = 6;
        std::vector<double> blocks;
        for (std::size_t i = 0; i + kBlock <= fpsInOrder.size(); i += kBlock)
        {
            double sum = 0;
            for (std::size_t k = 0; k < kBlock; ++k)
                sum += fpsInOrder[i + k];
            blocks.push_back(sum / kBlock);
        }
        if (blocks.size() < 3)
            return 0;
        double mean = 0, var = 0;
        for (double b : blocks)
            mean += b / static_cast<double>(blocks.size());
        for (double b : blocks)
            var += (b - mean) * (b - mean) / static_cast<double>(blocks.size() - 1);
        return mean > 0 ? std::sqrt(var / static_cast<double>(blocks.size())) / mean : 0;
    }

    inline Session Summarize(const std::vector<Interval>& all, bool memoryCrash)
    {
        Session s;
        s.memoryCrash = memoryCrash;
        std::vector<double> fps, busy;
        int gpu = 0;
        for (const Interval& v : all)
        {
            if (v.draws < kWorldDraws || v.dropped >= 1 || v.making >= kBuilding || v.fps <= 0)
                continue;   // menus, loading, a map screen, pipelines still being made
            fps.push_back(v.fps);
            s.gpuKnown = s.gpuKnown || v.gpuKnown();
            if (v.gpuKnown())
                busy.push_back(v.busy >= 0 ? v.busy : 100.0 * v.gpuMs / v.frameMs);
            gpu += GpuBound(v) ? 1 : 0;
        }
        s.intervals = static_cast<int>(fps.size());
        if (fps.empty())
            return s;
        s.noise = NoiseOf(fps);
        std::sort(fps.begin(), fps.end());
        std::sort(busy.begin(), busy.end());
        if (!busy.empty())
            s.medianBusy = busy[busy.size() / 2];
        s.medianFps = fps[fps.size() / 2];
        s.lowFps = fps[fps.size() / 10];
        s.gpuBoundShare = static_cast<double>(gpu) / fps.size();
        return s;
    }

    // A log line that means the game ran out of memory (the PC's commit or the card's). Gimzzy's own launcher
    // reads the same marks in the log's last lines; a lost device (0x887A0005) is not one: it is a driver /
    // runner fault the settings do not cause, and an advisor's hint that names it is no crash either.
    inline bool IsMemoryCrashLine(const std::string& line)
    {
        if (line.rfind("[advisor]", 0) == 0)
            return false;
        static const char* const marks[] = { "paging file is too small", "LLVM ERROR: out of memory", "refused to commit pages",
                                             "E_OUTOFMEMORY", "0x8007000E", "0x8007000e", "out of video memory" };
        for (const char* m : marks)
            if (line.find(m) != std::string::npos)
                return true;
        // "memory allocation of 123 bytes failed" (Rust's allocation failure).
        const auto at = line.find("memory allocation of ");
        return at != std::string::npos && line.find(" bytes failed", at) != std::string::npos;
    }

    // Did a change help? One session says so only when the gain stands clear of chance (twice the spread of the
    // two sessions, play differs from one to the next); else the same settings are measured again, three sessions
    // at most, and their mean decides. Worth keeping: 5% on the typical rate, or 10% on the slow stretches with
    // the typical rate not worse.
    enum class Gain { Yes, No, Unsure };
    constexpr double kWorth = 0.05, kWorthLow = 0.10;
    constexpr int kMostTries = 3;
    struct Trial
    {
        int tries = 0;          // sessions measured at the new settings
        double sumMedian = 0, sumLow = 0, sumNoise2 = 0;
        void Add(const Session& m)
        {
            ++tries;
            sumMedian += m.medianFps;
            sumLow += m.lowFps;
            sumNoise2 += m.noise * m.noise;
        }
        double Median() const { return tries ? sumMedian / tries : 0; }
        double Low() const { return tries ? sumLow / tries : 0; }
    };
    inline Gain GainOf(double before, double lowBefore, double noiseBefore, const Trial& t)
    {
        if (before <= 0 || t.tries == 0)
            return Gain::Unsure;
        const double gain = t.Median() / before - 1;
        const double lowGain = lowBefore > 0 ? t.Low() / lowBefore - 1 : 0;
        const double doubt = 2 * std::sqrt(noiseBefore * noiseBefore + t.sumNoise2 / (t.tries * t.tries));
        if (gain - doubt >= kWorth - 1e-9 || (gain >= 0 && lowGain - doubt >= kWorthLow))
            return Gain::Yes;
        if (gain + doubt < kWorth && lowGain - doubt < kWorthLow)
            return Gain::No;
        if (t.tries < kMostTries)
            return Gain::Unsure;
        return gain >= kWorth || (gain >= 0 && lowGain >= kWorthLow) ? Gain::Yes : Gain::No;
    }

    // The log's last lines kept while reading it (a crash ends the log).
    constexpr std::size_t kTailLines = 40;

    // --- 4. What is learnt, kept per PC (launcher's auto-optimizer.ini) ----------------------
    enum class Phase { Searching, Settled, Unreachable, CpuLimited };

    // Lighter-world steps (4. above). What each step sets is the runtime's: the launcher maps it.
    constexpr int kMaxExtra = 2;

    struct State
    {
        std::string fingerprint;   // card, driver, runner and game: any change starts over
        int rung = -1;             // -1: not started
        int bestPass = -1;         // the highest rung that held the target
        int lowestFail = kTop + 1; // the lowest rung that did not
        int memStep = 0;           // 0..2: memory crashes so far
        int cap = 60;              // frame-rate cap given to the game
        int sessions = 0;          // sessions learnt from
        int settledMisses = 0;     // settled, then below the target: this many sessions in a row
        Phase phase = Phase::Searching;
        double lastMedian = 0, lastLow = 0, lastGpuShare = 0;
        std::string lastLog;       // the game log already learnt from (its name and time)
        int stepFrom = -1;         // the rung left by the last step down, to see what the step gained
        double stepFromMedian = 0; // the typical rate measured there
        std::string lastNote;      // what the last session decided, for Settings
        int extra = 0;             // 0..kMaxExtra: lighter-world steps taken
        int extraFail = kMaxExtra + 1;  // the lowest step that gained nothing: not tried again
        int extraFrom = -1;        // the step left by the last extra step, to see what it gained
        double extraFromMedian = 0;
        double fromLow = 0, fromNoise = 0;  // the slow stretches and the spread measured before the last step (either kind)
        Trial trial;               // the sessions at the settings after it
        bool extraCpu = false;     // the extra steps were taken because the CPU is the limit
        int target = 0;            // the rate aimed at, lowered when the card's own proved out of reach (0: the card's)
        double heldLow = 0;        // out of reach or CPU-limited: the slow stretches when the search ended (the rate pinned from it)
        std::string driver;        // the card's driver when last measured (a change rechecks, keeps the rest)
    };

    inline const char* PhaseName(Phase p)
    {
        switch (p)
        {
        case Phase::Settled: return "settled";
        case Phase::Unreachable: return "unreachable";
        case Phase::CpuLimited: return "cpu-limited";
        default: return "searching";
        }
    }

    inline Phase PhaseOf(const std::string& s)
    {
        return s == "settled" ? Phase::Settled : s == "unreachable" ? Phase::Unreachable : s == "cpu-limited" ? Phase::CpuLimited : Phase::Searching;
    }

    // The frame-rate cap the slow stretches can hold. 40 only where the screen shows it evenly.
    inline int CapFor(double lowFps, int refreshHz, int target)
    {
        if (lowFps >= 57)
            return 60;
        if (refreshHz > 0 && refreshHz % 40 == 0 && lowFps >= 39 && target <= 40)
            return 40;
        return 30;
    }

    inline State Fresh(const Hardware& h, const std::string& fingerprint)
    {
        State s;
        s.fingerprint = fingerprint;
        s.rung = StartRung(h);
        s.cap = 60;   // uncapped enough to see headroom while learning
        s.lastNote = "first start: " + std::string(kLadder[s.rung].name) + " chosen " +
                     (NeedsMeshEmulation(h.caps) ? std::string("for a GTX 10 card") : "from " + std::to_string((h.vramMB + 512) / 1024) + " GB of video memory");
        return s;
    }

    // A frame rate that sits on its cap says nothing of what is left: the card's busy time does. Room for the
    // next rung when its extra pixels (a third more at least) still fit in the frame.
    inline bool RoomUnderCap(const Session& m, int rung, int cap)
    {
        if (rung < 0 || rung >= kTop || m.medianBusy <= 0 || m.medianFps < cap * 0.97 || m.lowFps < cap * 0.93)
            return false;
        const double a = std::atof(kLadder[static_cast<std::size_t>(rung)].scale), b = std::atof(kLadder[static_cast<std::size_t>(rung) + 1].scale);
        return m.medianBusy * std::max(1.33, b * b / (a * a)) <= 90;
    }

    // A new driver: what held may no longer hold, and what failed may now pass. The settings stay where they
    // are (no start from the beginning); the search is open again in both directions.
    inline State Recheck(State s, const std::string& why)
    {
        s.phase = Phase::Searching;
        s.bestPass = -1;
        s.lowestFail = kTop + 1;
        s.extraFail = kMaxExtra + 1;
        s.stepFrom = s.extraFrom = -1;
        s.stepFromMedian = s.extraFromMedian = 0;
        s.fromLow = s.fromNoise = 0;
        s.trial = Trial{};
        s.settledMisses = 0;
        s.heldLow = 0;
        s.cap = 60;
        s.target = 0;
        s.lastNote = why + ": measuring again from " + kLadder[std::clamp(s.rung, 0, kTop)].name;
        return s;
    }

    // The real rate slow stretches of `low` can hold, at one of the runner's caps (20 is the lowest).
    inline int PinFor(double low) { return low >= 57 ? 60 : low >= 37 ? 40 : low >= 27 ? 30 : 20; }

    inline void Baseline(State& s, const Session& m)
    {
        s.fromLow = m.lowFps;
        s.fromNoise = m.noise;
        s.trial = Trial{};
    }

    // One session's lesson. `target`: the frame rate to hold (30). `maxExtra`: the lighter-world steps
    // the runtime offers (0: none, the ladder alone).
    inline State LearnStep(State s, const Session& m, int target, int refreshHz, int maxExtra)
    {
        maxExtra = std::clamp(maxExtra, 0, kMaxExtra);
        s.extra = std::min(s.extra, maxExtra);
        if (s.rung < 0)
            return s;
        std::ostringstream note;
        if (m.memoryCrash)
        {
            // Out of video memory / lost device: less texture memory, and one rung down.
            s.memStep = std::min(s.memStep + 1, 2);
            s.lowestFail = std::min(s.lowestFail, s.rung);
            if (s.rung > 0)
                --s.rung;
            s.bestPass = std::min(s.bestPass, s.rung);
            s.phase = Phase::Searching;
            s.cap = 60;
            s.settledMisses = 0;
            note << "the game ran out of video memory: textures lowered, " << kLadder[s.rung].name;
            s.lastNote = note.str();
            return s;
        }
        if (!m.valid())
        {
            s.lastNote = "last session too short to learn from (" + std::to_string(m.intervals * 5) + " s of steady play, 120 s needed)";
            return s;
        }
        ++s.sessions;
        s.lastMedian = m.medianFps;
        s.lastLow = m.lowFps;
        s.lastGpuShare = m.gpuBoundShare;
        // A capped game shows no more than its cap: the test is against the cap when it is lower.
        const bool pass = m.medianFps >= std::min(target * 1.10, s.cap * 0.95) && m.lowFps >= std::min(target * 0.90, s.cap * 0.90);
        const bool headroom = (m.medianFps >= target * 1.45 && m.lowFps >= target * 1.15) || RoomUnderCap(m, s.rung, s.cap);
        // Unknown (no card times in the log): taken as the card, the usual case at these settings.
        const bool cardLimited = !m.gpuKnown || m.gpuBoundShare >= 0.5;
        char figures[96];
        std::snprintf(figures, sizeof(figures), "%.0f FPS typical, %.0f FPS in slow stretches", m.medianFps, m.lowFps);
        note << figures << " at " << kLadder[s.rung].name << ": ";

        // One lighter-world step from here, if one is left. `baseline`: the typical rate it is measured against.
        auto tryExtra = [&](double baseline, bool cpu, const char* why) {
            if (s.extra >= maxExtra || s.extra + 1 >= s.extraFail)
                return false;
            note << why;
            s.extraFrom = s.extra;
            s.extraFromMedian = baseline;
            Baseline(s, m);
            s.extraCpu = cpu;
            ++s.extra;
            s.phase = Phase::Searching;
            s.cap = 60;
            note << "trying a lighter world, step " << s.extra << " of " << maxExtra;
            s.lastNote = note.str();
            return true;
        };

        // Too close to call: nothing moves, the same settings once more.
        auto again = [&] {
            note << "not clear yet whether the last change helped, measuring again (" << s.trial.tries << " of " << kMostTries << ")";
            s.lastNote = note.str();
            return s;
        };

        // The last lighter-world step, measured the same way as a rung: nothing worth it gained (GainOf) and still
        // short of the target, it is undone and not tried again.
        {
            const int from = s.extraFrom;
            const double fromMedian = s.extraFromMedian;
            const bool asked = from >= 0 && from < s.extra && fromMedian > 0 && !pass;
            if (asked)
                s.trial.Add(m);
            const Gain got = asked ? GainOf(fromMedian, s.fromLow, s.fromNoise, s.trial) : Gain::Yes;
            if (got == Gain::Unsure)
                return again();
            s.extraFrom = -1;
            s.extraFromMedian = 0;
            if (got == Gain::No)
            {
                char gain[64];
                std::snprintf(gain, sizeof(gain), "%+.0f%%", 100.0 * (s.trial.Median() / fromMedian - 1.0));
                note << "the lighter world (step " << s.extra << ") gained " << gain << ": undone";
                s.extraFail = s.extra;
                s.extra = from;
                s.phase = s.extraCpu ? Phase::CpuLimited : Phase::Unreachable;
                s.cap = target;
                s.lastNote = note.str();
                return s;
            }
        }

        // The last step down, measured: still short of the target and not faster than before (GainOf) means
        // the card was not what held the frame rate back (the CPU or the emulation was). The better picture
        // comes back and the ladder stops; no card timers are needed for this.
        const int stepFrom = s.stepFrom;
        const double stepFromMedian = s.stepFromMedian;
        const bool stepAsked = stepFrom > s.rung && stepFromMedian > 0 && !pass;
        if (stepAsked)
            s.trial.Add(m);
        const Gain stepGain = stepAsked ? GainOf(stepFromMedian, s.fromLow, s.fromNoise, s.trial) : Gain::Yes;
        if (stepGain == Gain::Unsure)
            return again();
        s.stepFrom = -1;
        s.stepFromMedian = 0;
        if (stepGain == Gain::No)
        {
            char gain[64];
            std::snprintf(gain, sizeof(gain), "%+.0f%%", 100.0 * (s.trial.Median() / stepFromMedian - 1.0));
            note << "the lighter settings gained " << gain << ": limited by the CPU / emulation, not the card; back to " << kLadder[stepFrom].name;
            s.lowestFail = std::min(s.lowestFail, s.rung);
            s.rung = stepFrom;
            if (tryExtra(stepFromMedian, true, "; "))
                return s;
            s.phase = Phase::CpuLimited;
            s.cap = target;
            s.lastNote = note.str();
            return s;
        }

        // The search ended without holding the target, and nothing lighter helps: the picture stays. A short rate is
        // no news there (on a GTX 10 card the real rate is even pinned under the target), and searching again
        // only moved the picture down, or up and down, every session. A new driver or emulator measures again.
        if (s.phase == Phase::Unreachable || s.phase == Phase::CpuLimited)
        {
            if (!pass)
            {
                // The pinned rate follows the slow stretches down only when they miss it twice in a row.
                if (m.lowFps >= PinFor(s.heldLow) * 0.9)
                    s.settledMisses = 0;
                else if (++s.settledMisses >= 2)
                {
                    s.heldLow = m.lowFps;
                    s.settledMisses = 0;
                }
                note << (s.phase == Phase::CpuLimited ? "still limited by the CPU / emulation" : "still the most this card makes") << ", nothing changed";
                s.lastNote = note.str();
                return s;
            }
            s.settledMisses = 0;
        }

        if (s.phase == Phase::Settled)
        {
            if (pass)
            {
                s.settledMisses = 0;
                s.cap = std::min(s.cap, CapFor(m.lowFps, refreshHz, target));   // slower lows: a lower cap, never a higher one
                note << "holding";
                s.lastNote = note.str();
                return s;
            }
            // A capped game cannot show more than its cap: only a miss below the target counts,
            // twice in a row (one heavy mission is not the PC).
            if (++s.settledMisses < 2)
            {
                note << "below " << target << " once, watching";
                s.lastNote = note.str();
                return s;
            }
            s.settledMisses = 0;
            s.phase = Phase::Searching;
            s.cap = 60;
        }

        if (pass)
        {
            s.bestPass = std::max(s.bestPass, s.rung);
            if (headroom && s.rung + 1 < s.lowestFail && s.rung < kTop)
            {
                ++s.rung;
                s.phase = Phase::Searching;
                s.cap = 60;
                note << "room to spare, trying " << kLadder[s.rung].name;
            }
            else
            {
                s.phase = Phase::Settled;
                s.cap = CapFor(m.lowFps, refreshHz, target);
                note << "settled, frame-rate cap " << s.cap;
            }
            s.lastNote = note.str();
            return s;
        }

        // Below the target. A rung that held before and fails now no longer counts as holding
        // (the rungs under it were never measured).
        s.lowestFail = std::min(s.lowestFail, s.rung);
        if (s.bestPass >= s.rung)
            s.bestPass = -1;
        if (!cardLimited)
        {
            // The card waits on the CPU / the emulation: a smaller picture gains nothing. Series S
            // still has less to prepare, so a Series X rung moves to Series S once (not again once
            // Series S was measured short of the target).
            if (s.rung > kLastSeriesS && s.lowestFail > kLastSeriesS)
            {
                s.stepFrom = s.rung;
                s.stepFromMedian = m.medianFps;
                Baseline(s, m);
                s.rung = kLastSeriesS;
                s.phase = Phase::Searching;
                note << "limited by the CPU, not the card: trying Series S (less for the CPU to prepare)";
            }
            else
            {
                if (tryExtra(m.medianFps, true, "limited by the CPU / emulation, not the card; "))
                    return s;
                s.phase = Phase::CpuLimited;
                s.cap = target;
                note << "limited by the CPU / emulation, not the card: lower graphics would not add frames";
            }
            s.lastNote = note.str();
            return s;
        }
        if (s.rung == 0)
        {
            if (tryExtra(m.medianFps, false, "lightest picture, still short; "))
                return s;
            s.phase = Phase::Unreachable;
            s.cap = target;
            note << "the lightest settings still miss " << target << " FPS on this card";
            s.lastNote = note.str();
            return s;
        }
        s.stepFrom = s.rung;
        s.stepFromMedian = m.medianFps;
        Baseline(s, m);
        --s.rung;
        if (s.rung <= s.bestPass)
        {
            s.rung = std::max(s.bestPass, 0);
            s.phase = Phase::Settled;
            s.cap = target;
            note << "back to " << kLadder[s.rung].name << ", the last that held " << target;
        }
        else
        {
            s.phase = Phase::Searching;
            s.cap = 60;
            note << "too slow, trying " << kLadder[s.rung].name;
        }
        s.lastNote = note.str();
        return s;
    }

    inline State Learn(const State& before, const Session& m, int target, int refreshHz, int maxExtra = 0)
    {
        State s = LearnStep(before, m, target, refreshHz, maxExtra);
        const auto ended = [](Phase p) { return p == Phase::Unreachable || p == Phase::CpuLimited; };
        if (!ended(s.phase))
            s.heldLow = 0;
        else if (!ended(before.phase) || s.heldLow <= 0)
        {
            s.heldLow = s.lastLow;
            s.settledMisses = 0;
        }
        return s;
    }

    // The frame rate to aim at on this card. 30 where that is the fight (GTX 10 on emulated mesh shaders, under
    // 11 GB: an RTX 3070 makes about 30 in the city), 45 from 11 GB, 60 from 15 GB (RTX 4080, 5070 Ti).
    inline int TargetFor(const Hardware& h)
    {
        const std::uint64_t gb = (h.vramMB + 512) / 1024;
        if ((h.caps.read && !h.caps.mesh) || gb < 11)
            return 30;
        return gb >= 15 ? 60 : 45;
    }
    inline int GoalOf(const State& s, const Hardware& h)
    {
        const int card = TargetFor(h);
        return s.target > 0 ? std::min(s.target, card) : card;
    }

    // One session's lesson at this card's target. Above 30 the target is a wish: when the search ends without
    // holding it, the aim drops to what was measured (45, else 30) and the picture starts again from the card's
    // first rung, never above it, rather than staying at the lightest one. Such a card is never capped under 60.
    inline State LearnForCard(const State& before, const Session& m, const Hardware& h, int maxExtra = 0)
    {
        const int card = TargetFor(h), goal = GoalOf(before, h);
        State s = Learn(before, m, goal, h.refreshHz, maxExtra);
        if (card <= 30 || s.rung < 0)
            return s;
        if (goal > 30 && m.valid() && !m.memoryCrash && (s.phase == Phase::Unreachable || s.phase == Phase::CpuLimited))
        {
            const int next = goal > 45 && m.medianFps >= 45 * 1.10 && m.lowFps >= 45 * 0.90 ? 45 : 30;
            const std::string note = s.lastNote;
            s = Recheck(s, "");
            s.target = next;
            s.rung = std::min(StartRung(h), kTop);
            s.lowestFail = s.rung + 1;
            s.extra = 0;
            s.lastNote = note + "; " + std::to_string(goal) + " FPS is out of reach here, aiming at " + std::to_string(next) + " with a better picture";
        }
        s.cap = 60;
        return s;
    }

    // --- Keeping the state (key=value lines) --------------------------------------------------
    inline std::string Save(const State& s)
    {
        std::ostringstream o;
        o << "fingerprint=" << s.fingerprint << "\n"
          << "rung=" << s.rung << "\n"
          << "best_pass=" << s.bestPass << "\n"
          << "lowest_fail=" << s.lowestFail << "\n"
          << "mem_step=" << s.memStep << "\n"
          << "cap=" << s.cap << "\n"
          << "sessions=" << s.sessions << "\n"
          << "settled_misses=" << s.settledMisses << "\n"
          << "phase=" << PhaseName(s.phase) << "\n"
          << "last_median=" << s.lastMedian << "\n"
          << "last_low=" << s.lastLow << "\n"
          << "last_gpu_share=" << s.lastGpuShare << "\n"
          << "last_log=" << s.lastLog << "\n"
          << "step_from=" << s.stepFrom << "\n"
          << "step_from_median=" << s.stepFromMedian << "\n"
          << "last_note=" << s.lastNote << "\n"
          << "extra=" << s.extra << "\n"
          << "extra_fail=" << s.extraFail << "\n"
          << "extra_from=" << s.extraFrom << "\n"
          << "extra_from_median=" << s.extraFromMedian << "\n"
          << "from_low=" << s.fromLow << "\n"
          << "from_noise=" << s.fromNoise << "\n"
          << "trial=" << s.trial.tries << " " << s.trial.sumMedian << " " << s.trial.sumLow << " " << s.trial.sumNoise2 << "\n"
          << "extra_cpu=" << (s.extraCpu ? 1 : 0) << "\n"
          << "target=" << s.target << "\n"
          << "held_low=" << s.heldLow << "\n"
          << "driver=" << s.driver << "\n";
        return o.str();
    }

    inline State Load(const std::string& text)
    {
        State s;
        std::istringstream in(text);
        std::map<std::string, std::string> kv;
        for (std::string line; std::getline(in, line);)
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (const auto eq = line.find('='); eq != std::string::npos)
                kv[line.substr(0, eq)] = line.substr(eq + 1);
        }
        auto i = [&](const char* k, int d) { const auto it = kv.find(k); return it == kv.end() ? d : std::atoi(it->second.c_str()); };
        auto f = [&](const char* k) { const auto it = kv.find(k); return it == kv.end() ? 0.0 : std::atof(it->second.c_str()); };
        s.fingerprint = kv["fingerprint"];
        s.rung = std::clamp(i("rung", -1), -1, kTop);
        s.bestPass = std::clamp(i("best_pass", -1), -1, kTop);
        s.lowestFail = std::clamp(i("lowest_fail", kTop + 1), 0, kTop + 1);
        s.memStep = std::clamp(i("mem_step", 0), 0, 2);
        s.cap = i("cap", 60);
        if (s.cap != 30 && s.cap != 40 && s.cap != 60)
            s.cap = 60;
        s.sessions = std::max(i("sessions", 0), 0);
        s.settledMisses = std::max(i("settled_misses", 0), 0);
        s.phase = PhaseOf(kv["phase"]);
        s.lastMedian = f("last_median");
        s.lastLow = f("last_low");
        s.lastGpuShare = f("last_gpu_share");
        s.lastLog = kv["last_log"];
        s.stepFrom = std::clamp(i("step_from", -1), -1, kTop);
        s.stepFromMedian = f("step_from_median");
        s.lastNote = kv["last_note"];
        s.extra = std::clamp(i("extra", 0), 0, kMaxExtra);
        s.extraFail = std::clamp(i("extra_fail", kMaxExtra + 1), 1, kMaxExtra + 1);
        s.extraFrom = std::clamp(i("extra_from", -1), -1, kMaxExtra);
        s.extraFromMedian = f("extra_from_median");
        s.fromLow = f("from_low");
        s.fromNoise = f("from_noise");
        std::istringstream trial(kv["trial"]);
        if (!(trial >> s.trial.tries >> s.trial.sumMedian >> s.trial.sumLow >> s.trial.sumNoise2))
            s.trial = Trial{};
        s.extraCpu = i("extra_cpu", 0) != 0;
        s.target = std::clamp(i("target", 0), 0, 60);
        s.heldLow = f("held_low");
        s.driver = kv["driver"];
        return s;
    }

    // Frame generation on a mesh-emulating runtime (a GTX 10 card makes about 20 real frames a second).
    // While searching the real rate stays free, to see what the card makes, and each real frame is shown
    // 3 times (4 above 60 Hz). Once it holds its target it is capped there; when the target proved out of reach the
    // real rate is pinned to what the slow stretches held then (not to the last session's: one heavy mission would
    // pin a card that makes 30 to 20, and the next session, capped at 20, would look too slow), at one of the runner's caps (20, 30, 40, 60), and the multiplier fills the screen evenly from
    // it: 20 x 3 on 60 Hz, 30 x 2. Without the pin 22 real frames x 3 would be 66 on a 60 Hz screen: uneven.
    struct FgPlan
    {
        int cap = 60;         // real frames a second (the runner's LARP_FRAME_RATE)
        int multiplier = 3;   // shown per real frame; 1: no frame generation
    };
    inline FgPlan PlanFrameGeneration(const State& s, int refreshHz)
    {
        FgPlan p;
        const int hz = refreshHz > 0 ? refreshHz : 60;
        if (s.phase == Phase::Searching || s.lastLow <= 0)
        {
            p.cap = s.cap;
            p.multiplier = hz > 60 ? 4 : 3;
            return p;
        }
        p.cap = std::max(s.cap, 20);
        if (s.phase != Phase::Settled)
            p.cap = std::min(PinFor(s.heldLow > 0 ? s.heldLow : s.lastLow), p.cap);
        p.multiplier = std::clamp(hz / p.cap, 1, 4);
        return p;
    }
}
