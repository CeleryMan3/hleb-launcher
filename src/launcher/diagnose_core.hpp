// Performance diagnosis: what held the frame rate back, without Windows. The launcher (diagnostics.inc)
// samples the game twice a second and feeds the figures here; tests/diagnose_test.cpp runs this file alone.
//
//   1. Window: one frame-rate line of the emulator (every 5 s) and the samples taken since the line before.
//   2. SkipOf: menus, loading, a minimized window and a rate held by its own cap say nothing of the PC.
//   3. FindingsOf: what one window points to, each with its strength and the figures behind it.
//   4. Tracker: the cause shown as the current one; it changes only when most of the last windows agree.
//   5. Diagnose: the whole session: the cause (or two, or unknown), how sure, the evidence, the next test.
//
// A figure this PC does not give is NaN (kNone): said as "not available", never counted as zero.
#pragma once

#include "optimizer_core.hpp"

#include <deque>
#include <limits>

namespace diag
{
    inline constexpr double kNone = std::numeric_limits<double>::quiet_NaN();
    inline bool Known(double v) { return !std::isnan(v); }

    enum class Cause { Unknown, Cpu, Gpu, Vram, Sync, Shader, Storage, Thermal };
    constexpr int kCauses = 8;
    inline const char* CauseId(Cause c)
    {
        static const char* const ids[kCauses] = { "unknown", "cpu", "gpu", "vram", "synchronization", "shader-compilation", "storage", "thermal" };
        return ids[static_cast<int>(c)];
    }
    inline Cause CauseOf(const std::string& id)
    {
        for (int i = 0; i < kCauses; ++i)
            if (id == CauseId(static_cast<Cause>(i)))
                return static_cast<Cause>(i);
        return Cause::Unknown;
    }

    // --- 1. One window --------------------------------------------------------------------------
    struct Window
    {
        double t = 0;                  // seconds since the start
        autoopt::Interval m;           // the emulator's line
        double threadTop = kNone;      // the busiest thread over the window, % of one core
        std::string threadName;
        double cores = kNone;          // the whole game, in cores
        double gpu = kNone;            // the card's busiest engine, every program, %
        double gpuGame = kNone;        // the same, the game alone
        double vramMB = kNone, vramTotalMB = kNone, sharedMB = kNone;
        double ramMB = kNone, ramFreeMB = kNone;
        double memClockMHz = kNone;    // the card's memory
        double readWaitMs = kNone;     // how long one read of the drive takes (every program's)
        double readMBs = kNone;        // what the game reads through Windows (DirectStorage may not be in it)
        double tempC = kNone, clockMHz = kNone, powerW = kNone;
        double hot = kNone;            // share of the samples where the card slowed down for heat, 0..1
        double p95 = kNone, p99 = kNone;   // frame times, ms
        double cap = 0;                // the rate the game is held to (0: none known)
        bool minimized = false;
    };

    // "times between presents over 102 frames: ..., 95th percentile 62.6, 99th 69.7, ...".
    inline bool ParsePresentLine(const std::string& raw, double* p95, double* p99)
    {
        if (raw.find("times between presents") == std::string::npos)
            return false;
        const auto after = [&](const char* mark) {
            const auto at = raw.find(mark);
            return at == std::string::npos ? kNone : std::strtod(raw.c_str() + at + std::char_traits<char>::length(mark), nullptr);
        };
        *p95 = after("95th percentile ");
        *p99 = after(", 99th ");
        return Known(*p95);
    }

    // "memory: the game 11988 MB RAM, 29601 MB RAM free on the PC; video memory 7269 of 14751 MB, 602 MB shared".
    inline bool ParseMemoryLine(const std::string& raw, double* used, double* total, double* shared)
    {
        const auto at = raw.find("video memory ");
        unsigned a = 0, b = 0, c = 0;
        if (at == std::string::npos || std::sscanf(raw.c_str() + at, "video memory %u of %u MB, %u MB shared", &a, &b, &c) < 2 || b == 0)
            return false;
        *used = a;
        *total = b;
        *shared = raw.find(" MB shared", at) == std::string::npos ? kNone : static_cast<double>(c);
        return true;
    }

    // The mesh converter's whole-frame timer (meshemu\gpuprof.txt), milliseconds of card time per second:
    // "gpuprof: ---- 5.0 s, GPU time per second 812 ms = draws 300 (9000 calls), dispatches 200 (800),
    //  indirect 12 (30), copies 5 (100), mesh emulation 295 (6000)". Each timed call waits for the one before
    // it: good for comparing the parts, not a frame time.
    struct Converter
    {
        double seconds = 0, total = 0, draws = 0, dispatches = 0, indirect = 0, copies = 0, mesh = 0;
        bool known() const { return seconds > 0 && total > 0; }
        double meshShare() const { return known() ? 100.0 * mesh / total : kNone; }
    };
    inline std::optional<Converter> ParseConverterLine(const std::string& raw)
    {
        const auto at = raw.find("gpuprof: ---- ");
        if (at == std::string::npos)
            return std::nullopt;
        Converter c;
        double calls = 0;
        if (std::sscanf(raw.c_str() + at,
                        "gpuprof: ---- %lf s, GPU time per second %lf ms = draws %lf (%lf calls), dispatches %lf (%lf), indirect %lf (%lf), copies %lf (%lf), mesh emulation %lf",
                        &c.seconds, &c.total, &c.draws, &calls, &c.dispatches, &calls, &c.indirect, &calls, &c.copies, &calls, &c.mesh) != 11)
            return std::nullopt;
        return c;
    }
    inline void AddConverter(Converter& sum, const Converter& one)
    {
        const double all = sum.seconds + one.seconds;
        if (all <= 0)
            return;
        const auto mean = [&](double a, double b) { return (a * sum.seconds + b * one.seconds) / all; };
        sum.total = mean(sum.total, one.total);
        sum.draws = mean(sum.draws, one.draws);
        sum.dispatches = mean(sum.dispatches, one.dispatches);
        sum.indirect = mean(sum.indirect, one.indirect);
        sum.copies = mean(sum.copies, one.copies);
        sum.mesh = mean(sum.mesh, one.mesh);
        sum.seconds = all;
    }

    // --- 2. What does not count ------------------------------------------------------------------
    enum class Skip { None, Menu, Minimized, Capped };
    constexpr int kSkips = 4;
    inline const char* SkipId(Skip s)
    {
        static const char* const ids[kSkips] = { "play", "menu-or-loading", "minimized", "at-its-cap" };
        return ids[static_cast<int>(s)];
    }
    inline Skip SkipOf(const Window& w)
    {
        if (w.minimized)
            return Skip::Minimized;
        if (w.m.draws < autoopt::kWorldDraws || w.m.fps <= 0)
            return Skip::Menu;
        if (w.cap > 0 && w.m.fps >= 0.97 * w.cap)
            return Skip::Capped;
        return Skip::None;
    }

    // --- 3. One window's findings ------------------------------------------------------------------
    struct Finding
    {
        Cause cause = Cause::Unknown;
        double strength = 0;   // 0..1
    };
    constexpr double kStrong = 0.75;

    // The card's busy time: measured by Windows, else said by the emulator itself.
    inline double GpuOf(const Window& w) { return Known(w.gpu) ? w.gpu : w.m.busy >= 0 ? w.m.busy : kNone; }

    inline std::vector<Finding> FindingsOf(const Window& w)
    {
        std::vector<Finding> f;
        if (w.m.making >= autoopt::kBuilding || w.m.dropped >= 5)
        {
            f.push_back({ Cause::Shader, 1.0 });   // everything else is measured beside that work
            return f;
        }
        const double gpu = GpuOf(w), cpu = w.threadTop;
        if (Known(w.hot) && w.hot >= 0.25 && !(gpu < 70))
            f.push_back({ Cause::Thermal, 0.95 });
        // Full, and spilling into the PC's memory: one without the other happens with nothing wrong.
        if (Known(w.vramMB) && w.vramTotalMB > 0 && w.vramMB >= 0.95 * w.vramTotalMB && w.sharedMB >= 1024)
            f.push_back({ Cause::Vram, 0.97 });
        if (gpu >= 85)
            f.push_back({ Cause::Gpu, gpu >= 95 ? 0.9 : gpu >= 90 ? 0.8 : 0.55 });
        if (cpu >= 80)
            f.push_back({ Cause::Cpu, cpu >= 90 ? 0.9 : cpu >= 85 ? 0.75 : 0.55 });
        if (f.empty() && Known(gpu) && Known(cpu))
            // Neither is full: something waits. Heavy reading says on what, else it is threads and card on each other.
            f.push_back({ w.readMBs >= 200 ? Cause::Storage : Cause::Sync, 0.6 });
        if (f.empty())
            f.push_back({ Cause::Unknown, 0 });
        std::stable_sort(f.begin(), f.end(), [](const Finding& a, const Finding& b) { return a.strength > b.strength; });
        return f;
    }

    // --- 4. The current cause, steady ----------------------------------------------------------------
    class Tracker
    {
    public:
        static constexpr std::size_t kLast = 6, kNeeded = 4;   // of the last 30 s of play
        Cause Add(Cause c)
        {
            m_last.push_back(c);
            if (m_last.size() > kLast)
                m_last.pop_front();
            if (static_cast<std::size_t>(std::count(m_last.begin(), m_last.end(), c)) >= kNeeded)
                m_now = c;
            return m_now;
        }
        Cause Now() const { return m_now; }

    private:
        std::deque<Cause> m_last;
        Cause m_now = Cause::Unknown;
    };

    // --- 5. The session ------------------------------------------------------------------------------
    inline double Percentile(std::vector<double> v, double share)
    {
        v.erase(std::remove_if(v.begin(), v.end(), [](double x) { return std::isnan(x); }), v.end());
        if (v.empty())
            return kNone;
        std::sort(v.begin(), v.end());
        return v[std::min(v.size() - 1, static_cast<std::size_t>(share * static_cast<double>(v.size())))];
    }

    constexpr double kFrameBudget = 1000.0 / 30;   // ms a frame, 30 FPS
    constexpr int kEnough = 24;                    // windows of play (2 min) a diagnosis needs
    constexpr int kPlenty = 60;                    // and 5 min for full confidence

    struct Report
    {
        int windows = 0;                  // of play, counted
        int skipped[kSkips] = {};         // by reason
        Cause first = Cause::Unknown, second = Cause::Unknown;   // second: mixed
        double confidence = 0;            // 0..1
        double share[kCauses] = {};       // of the windows, adding up to 1
        double fps = kNone, low = kNone, p95 = kNone, p99 = kNone;
        double gpu = kNone, thread = kNone, cores = kNone, prepMs = kNone;
        double vramMB = kNone, vramTotalMB = kNone, sharedMB = kNone, readMBs = kNone, ramFreeMB = kNone;
        double tempC = kNone, clockMHz = kNone, powerW = kNone;
        double memClockMHz = kNone, readWaitMs = kNone, copyMB = kNone;
        double spilledMB = kNone;         // pushed out of the card's memory into the PC's, all together
        double frameMs = kNone, gpuMs = kNone, threadMs = kNone;   // a frame, and the part the card / the busiest thread worked
        std::string threadName;
        std::vector<std::string> evidence, missing;
        std::string next;
        bool mixed() const { return second != Cause::Unknown; }
    };

    // Windows gives no figure for what it moves out of the card's memory. It shows as the game's shared memory growing
    // while the card's is nearly full; growth with room on the card is the game's own choice and does not count.
    inline double SpilledMB(const std::vector<Window>& all)
    {
        double sum = kNone, before = kNone;
        for (const Window& w : all)
        {
            if (!Known(w.sharedMB) || !Known(w.vramMB) || !(w.vramTotalMB > 0))
                continue;
            if (!Known(sum))
                sum = 0;
            if (Known(before) && w.vramMB >= 0.93 * w.vramTotalMB && w.sharedMB - before >= 8)
                sum += w.sharedMB - before;
            before = w.sharedMB;
        }
        return sum;
    }

    inline const char* ConfidenceId(double c) { return c >= 0.7 ? "high" : c >= 0.4 ? "medium" : "low"; }

    inline std::string Say(const char* format, double a, double b = 0, double c = 0)
    {
        char s[240];
        std::snprintf(s, sizeof(s), format, a, b, c);
        return s;
    }

    // `emulated`: the card's mesh shaders are emulated (GTX 10 on PascalVODKA).
    inline Report Diagnose(const std::vector<Window>& all, bool emulated)
    {
        Report r;
        std::vector<const Window*> play;
        for (const Window& w : all)
        {
            const Skip s = SkipOf(w);
            ++r.skipped[static_cast<int>(s)];
            if (s == Skip::None)
                play.push_back(&w);
        }
        r.windows = static_cast<int>(play.size());
        const auto at = [&](auto get, double share) {
            std::vector<double> v;
            for (const Window* w : play)
                v.push_back(get(*w));
            return Percentile(std::move(v), share);
        };
        r.fps = at([](const Window& w) { return w.m.fps; }, 0.5);
        r.low = at([](const Window& w) { return w.m.fps; }, 0.1);
        r.p95 = at([](const Window& w) { return w.p95; }, 0.5);
        r.p99 = at([](const Window& w) { return w.p99; }, 0.5);
        r.gpu = at(GpuOf, 0.5);
        r.thread = at([](const Window& w) { return w.threadTop; }, 0.5);
        r.cores = at([](const Window& w) { return w.cores; }, 0.5);
        r.prepMs = at([](const Window& w) { return w.m.prepMs; }, 0.5);
        r.vramMB = at([](const Window& w) { return w.vramMB; }, 0.9);
        r.vramTotalMB = at([](const Window& w) { return w.vramTotalMB; }, 0.5);
        r.sharedMB = at([](const Window& w) { return w.sharedMB; }, 0.9);
        r.spilledMB = SpilledMB(all);
        r.readMBs = at([](const Window& w) { return w.readMBs; }, 0.9);
        r.ramFreeMB = at([](const Window& w) { return w.ramFreeMB; }, 0.1);
        r.tempC = at([](const Window& w) { return w.tempC; }, 0.9);
        r.clockMHz = at([](const Window& w) { return w.clockMHz; }, 0.5);
        r.memClockMHz = at([](const Window& w) { return w.memClockMHz; }, 0.5);
        r.readWaitMs = at([](const Window& w) { return w.readWaitMs; }, 0.9);
        r.copyMB = at([](const Window& w) { return w.m.copyMB; }, 0.5);
        r.powerW = at([](const Window& w) { return w.powerW; }, 0.5);
        r.frameMs = at([](const Window& w) { return w.m.frameMs; }, 0.5);
        r.gpuMs = at([](const Window& w) { return w.m.frameMs * GpuOf(w) / 100; }, 0.5);
        r.threadMs = at([](const Window& w) { return w.m.frameMs * w.threadTop / 100; }, 0.5);
        // Asked of every window, menus too: no play yet is not the same as a figure this PC does not give.
        const auto never = [&](auto get, const char* what) {
            if (!all.empty() && std::none_of(all.begin(), all.end(), [&](const Window& w) { return Known(get(w)); }))
                r.missing.push_back(what);
        };
        never(GpuOf, "how busy the graphics card is");
        never([](const Window& w) { return w.threadTop; }, "how busy each game thread is");
        never([](const Window& w) { return w.vramMB; }, "video memory");
        never([](const Window& w) { return w.hot; }, "whether the card slows down for heat");
        never([](const Window& w) { return w.readMBs; }, "disk reading");

        if (play.empty())
        {
            r.next = "Play in the world for 10 minutes, then look again.";
            return r;
        }
        std::map<std::string, int> names;
        for (const Window* w : play)
        {
            // A window with two strong findings counts half for each.
            const std::vector<Finding> f = FindingsOf(*w);
            const auto strong = std::count_if(f.begin(), f.end(), [](const Finding& x) { return x.strength >= kStrong; });
            const std::size_t n = std::max<std::size_t>(1, static_cast<std::size_t>(strong));
            for (std::size_t i = 0; i < n; ++i)
                r.share[static_cast<int>(f[i].cause)] += 1.0 / static_cast<double>(n) / static_cast<double>(play.size());
            if (!w->threadName.empty())
                ++names[w->threadName];
        }
        for (const auto& [name, n] : names)
            if (r.threadName.empty() || n > names[r.threadName])
                r.threadName = name;

        int a = 0, b = -1;
        for (int i = 1; i < kCauses; ++i)
            if (r.share[i] > r.share[a])
                a = i;
        for (int i = 0; i < kCauses; ++i)
            if (i != a && (b < 0 || r.share[i] > r.share[b]))
                b = i;
        double agreed = r.share[a];
        if (agreed < 0.6 && a != 0 && b != 0 && r.share[b] >= 0.3)
        {
            r.second = static_cast<Cause>(b);
            agreed += r.share[b];
        }
        if (agreed >= 0.4)
            r.first = static_cast<Cause>(a);
        if (r.first != Cause::Unknown)
        {
            // Less play, figures missing, or a cause found only by leaving out the others: less sure.
            r.confidence = agreed * std::min(1.0, static_cast<double>(r.windows) / kPlenty);
            if (!Known(r.gpu) || !Known(r.thread))
                r.confidence *= 0.6;
            if (r.first == Cause::Sync || r.first == Cause::Storage)
                r.confidence *= 0.65;
            if (r.windows < kEnough)
                r.confidence = std::min(r.confidence, 0.3);
        }

        // The evidence: figures, and what share of play pointed each way.
        r.evidence.push_back(Say("%.1f real FPS typical, %.1f in slow stretches (a frame takes %.1f ms; 30 FPS needs 33.3)", r.fps, r.low, r.frameMs));
        if (Known(r.gpu))
            r.evidence.push_back(Say("the graphics card was busy %.0f%% of the time, about %.1f ms of each frame", r.gpu, r.gpuMs));
        if (Known(r.thread))
            r.evidence.push_back(Say("the busiest game thread used %.0f%% of a core, about %.1f ms of each frame", r.thread, r.threadMs));
        if (Known(r.cores))
            r.evidence.push_back(Say("the whole game used %.1f cores", r.cores));
        if (Known(r.vramMB) && r.vramTotalMB > 0)
            r.evidence.push_back(Say("video memory: %.0f of %.0f MB used at most", r.vramMB, r.vramTotalMB) + (Known(r.sharedMB) ? Say(", %.0f MB spilled into the PC's memory", r.sharedMB) : std::string()));
        if (Known(r.tempC))
            r.evidence.push_back(Say("the card reached %.0f C", r.tempC));
        for (int i = 0; i < kCauses; ++i)
            if (r.share[i] >= 0.05)
                r.evidence.push_back(Say("%.0f%% of play pointed to: ", 100 * r.share[i]) + CauseId(static_cast<Cause>(i)));

        switch (r.windows < kEnough ? Cause::Unknown : r.first)
        {
        case Cause::Cpu: r.next = "Same place again with the other programs closed; then with a shorter draw distance. The picture size should not matter."; break;
        case Cause::Gpu:
            r.next = emulated ? "Same place again with the converter timer on, before lowering the picture size."
                              : "Same place again at one picture size lower: the rate should rise.";
            break;
        case Cause::Vram: r.next = "Same place again with texture detail one level down."; break;
        case Cause::Sync: r.next = "Same place again with the other programs closed. The card and the threads wait on each other: a profiler trace is needed to see where."; break;
        case Cause::Shader: r.next = "Play the same route a second time: the shaders made now are kept."; break;
        case Cause::Storage: r.next = "Same route again: if the stalls go, it was reading from the drive."; break;
        case Cause::Thermal: r.next = "Clean the card's fans or raise their speed, then the same place again."; break;
        default: r.next = r.windows < kEnough ? "Play in the world for 10 minutes, then look again." : "Same route again: no cause stood out."; break;
        }
        return r;
    }

    // --- JSON ------------------------------------------------------------------------------------------
    inline std::string JsonText(const std::string& s)
    {
        std::string o = "\"";
        for (const char ch : s)
        {
            const auto c = static_cast<unsigned char>(ch);
            if (c == '"' || c == '\\')
                o += '\\', o += ch;
            else if (c < 0x20)
            {
                char b[8];
                std::snprintf(b, sizeof(b), "\\u%04x", c);
                o += b;
            }
            else
                o += ch;
        }
        return o + "\"";
    }
    inline std::string JsonNumber(double v, int digits = 1)
    {
        if (!std::isfinite(v))
            return "null";
        char b[48];
        std::snprintf(b, sizeof(b), "%.*f", digits, v);
        return b;
    }
    inline std::string JsonList(const std::vector<std::string>& all)
    {
        std::string o = "[";
        for (const std::string& s : all)
            o += (o.size() > 1 ? ", " : "") + JsonText(s);
        return o + "]";
    }

    // What the launcher knows of the PC and this start: names and already written JSON values.
    using Fields = std::vector<std::pair<std::string, std::string>>;
    inline std::string JsonObject(const Fields& f, const std::string& indent)
    {
        std::string o = "{";
        for (const auto& [k, v] : f)
            o += (o.size() > 1 ? ",\n" : "\n") + indent + "  " + JsonText(k) + ": " + v;
        return o + "\n" + indent + "}";
    }

    inline std::string ToJson(const Report& r, const Converter& conv, const Fields& about)
    {
        Fields shares, skipped, measured, budget, top = about;
        for (int i = 0; i < kCauses; ++i)
            shares.push_back({ CauseId(static_cast<Cause>(i)), JsonNumber(r.share[i], 3) });
        for (int i = 0; i < kSkips; ++i)
            skipped.push_back({ SkipId(static_cast<Skip>(i)), std::to_string(r.skipped[i]) });
        measured = { { "real_fps_typical", JsonNumber(r.fps) }, { "real_fps_slow_stretches", JsonNumber(r.low) }, { "frame_ms_p95", JsonNumber(r.p95) },
                     { "frame_ms_p99", JsonNumber(r.p99) }, { "gpu_busy_percent", JsonNumber(r.gpu) }, { "busiest_thread_percent", JsonNumber(r.thread) },
                     { "busiest_thread", r.threadName.empty() ? "null" : JsonText(r.threadName) }, { "cores_used", JsonNumber(r.cores) },
                     { "video_memory_mb", JsonNumber(r.vramMB, 0) }, { "video_memory_total_mb", JsonNumber(r.vramTotalMB, 0) }, { "shared_memory_mb", JsonNumber(r.sharedMB, 0) }, { "pushed_out_of_video_memory_mb", JsonNumber(r.spilledMB, 0) },
                     { "disk_read_mb_s", JsonNumber(r.readMBs) }, { "ram_free_mb", JsonNumber(r.ramFreeMB, 0) }, { "gpu_temperature_c", JsonNumber(r.tempC, 0) },
                     { "gpu_clock_mhz", JsonNumber(r.clockMHz, 0) }, { "gpu_power_w", JsonNumber(r.powerW, 0) }, { "gpu_memory_clock_mhz", JsonNumber(r.memClockMHz, 0) },
                     { "copied_to_the_card_mb_per_frame", JsonNumber(r.copyMB, 2) }, { "disk_read_wait_ms", JsonNumber(r.readWaitMs, 2) } };
        budget = { { "target_ms", JsonNumber(kFrameBudget, 2) }, { "frame_ms", JsonNumber(r.frameMs) }, { "card_busy_ms", JsonNumber(r.gpuMs) },
                   { "busiest_thread_ms", JsonNumber(r.threadMs) }, { "cpu_preparing_draws_ms", JsonNumber(r.prepMs) },
                   { "card_ms_over_target", JsonNumber(std::max(0.0, r.gpuMs - kFrameBudget)) }, { "thread_ms_over_target", JsonNumber(std::max(0.0, r.threadMs - kFrameBudget)) } };
        if (!Known(r.gpuMs))
            budget[5].second = "null";
        if (!Known(r.threadMs))
            budget[6].second = "null";
        top.push_back({ "cause", JsonText(CauseId(r.first)) });
        top.push_back({ "second_cause", r.mixed() ? JsonText(CauseId(r.second)) : "null" });
        top.push_back({ "confidence", JsonNumber(r.confidence, 2) });
        top.push_back({ "confidence_level", JsonText(ConfidenceId(r.confidence)) });
        top.push_back({ "evidence", JsonList(r.evidence) });
        top.push_back({ "next_test", JsonText(r.next) });
        top.push_back({ "not_available", JsonList(r.missing) });
        top.push_back({ "play_windows_5s", std::to_string(r.windows) });
        top.push_back({ "windows_by_state", JsonObject(skipped, "  ") });
        top.push_back({ "share_of_play_by_cause", JsonObject(shares, "  ") });
        top.push_back({ "measured", JsonObject(measured, "  ") });
        top.push_back({ "frame_budget_30fps", JsonObject(budget, "  ") });
        top.push_back({ "converter_gpu_ms_per_second",
                        conv.known() ? JsonObject({ { "timed_seconds", JsonNumber(conv.seconds) }, { "total", JsonNumber(conv.total) }, { "draws", JsonNumber(conv.draws) },
                                                    { "dispatches", JsonNumber(conv.dispatches) }, { "indirect", JsonNumber(conv.indirect) }, { "copies", JsonNumber(conv.copies) },
                                                    { "mesh_emulation", JsonNumber(conv.mesh) }, { "mesh_emulation_percent", JsonNumber(conv.meshShare()) } }, "  ")
                                     : "null" });
        return JsonObject(top, "") + "\n";
    }
}
