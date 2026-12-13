// The auto-optimizer's decisions, on their own: g++ -std=c++20 -I src/launcher tests/optimizer_test.cpp
#include "optimizer_core.hpp"

#include <cstdio>
#include <string>

using namespace autoopt;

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

static Caps Turing()
{
    Caps c;
    c.read = true;
    c.shaderModel = 0x66;
    c.mesh = c.barycentrics = c.enhancedBarriers = true;
    c.rtTier = 11;
    return c;
}

// A session of `n` steady lines at `fps`, `slow` of them at `lowFps`; the card busy or not.
static Session Steady(int n, double fps, int slow, double lowFps, bool card)
{
    std::vector<Interval> v;
    for (int i = 0; i < n; ++i)
    {
        Interval x;
        // The slow lines evenly through the session: the same play all along.
        x.fps = (i + 1) * slow / n != i * slow / n ? lowFps : fps;
        x.frameMs = 1000.0 / x.fps;
        x.gpuMs = card ? x.frameMs * 0.95 : x.frameMs * 0.4;
        x.draws = 3000;
        x.busy = card ? 98 : 40;
        v.push_back(x);
    }
    return Summarize(v, false);
}

// The same session played again while its gain is too close to call (three at most, GainOf).
static State Decided(State s, const Session& m, int target, int hz, int extra = 0)
{
    int played = 0;
    do
        s = Learn(s, m, target, hz, extra);
    while (s.lastNote.find("not clear yet") != std::string::npos && ++played < 5);
    CHECK(played < kMostTries);
    return s;
}

int main()
{
    // Gate: a GTX 1080 Ti (Pascal) as it reports itself; a Turing+ card passes.
    {
        Caps pascal;
        pascal.read = true;
        pascal.shaderModel = 0x68;
        pascal.enhancedBarriers = true;
        pascal.rtTier = 10;
        const Gate g = GateOf(pascal);
        CHECK(!g.ok);
        CHECK(g.missing.size() == 2);   // mesh shaders, barycentrics
        Caps oldRuntime = Turing();
        oldRuntime.shaderModel = 0x65;   // the system's D3D12, older than the runner's own
        oldRuntime.enhancedBarriers = false;
        CHECK(GateOf(oldRuntime).ok);
        CHECK(GateOf(Turing()).ok);
        CHECK(GateOf(Caps{}).ok);       // unread: the emulator decides
    }

    // The meter line, with colour codes and a timestamp before it.
    {
        const std::string line =
            "\x1b[2m2026-12-12T20:00:00Z\x1b[0m \x1b[32m INFO\x1b[0m \x1b[2mvi_sp_gpu::host\x1b[0m\x1b[2m:\x1b[0m 41.2 fps, 24.3 ms/frame (6.1 ms preparing: "
            "copies 0.4 ms 1.2 MB; 21.0 ms on the GPU; 0.0 ms copying back 0.0 MB), 3120 draws/frame; dropped per frame: 0 without a host "
            "pipeline (0 being made), 12 indirect executions; the card about 97% busy";
        const auto v = ParseMeterLine(line);
        CHECK(v.has_value());
        if (v)
        {
            CHECK(v->fps > 41.1 && v->fps < 41.3);
            CHECK(v->frameMs > 24.2 && v->frameMs < 24.4);
            CHECK(v->prepMs > 6.0 && v->prepMs < 6.2);
            CHECK(v->gpuMs > 20.9 && v->gpuMs < 21.1);
            CHECK(v->draws == 3120);
            CHECK(v->dropped == 0);
            CHECK(v->busy == 97);
            CHECK(GpuBound(*v));
        }
        const auto u = ParseMeterLine("12.0 fps, 83.3 ms/frame (1.0 ms preparing; 2.0 ms on the GPU), 40 draws/frame; dropped per frame: 3 without a host pipeline (9 being made); the card's busy share unknown (no card clock)");
        CHECK(u.has_value() && u->busy == -1 && u->dropped == 3);
        CHECK(!ParseMeterLine("host device: mesh shaders supported=true").has_value());
        // A real larp / Gimzzy line (Gimzzy 2.0 log, 2026-12-06): no card times, pipelines being built.
        const auto g = ParseMeterLine("\x1b[2m2026-12-06T19:54:18.533131Z\x1b[0m \x1b[32m INFO\x1b[0m \x1b[2mlarp_gpu::host\x1b[0m\x1b[2m:\x1b[0m 52.4 fps, 19.1 ms/frame "
                                      "(0.7 ms preparing: copies 0.0 ms 0.0 MB; 0.0 ms on the GPU; 0.0 ms copying back 0.0 MB), 3 draws/frame; dropped per frame: "
                                      "0 without a host pipeline (81604 being made), 0 indirect executions");
        CHECK(g.has_value() && g->fps > 52.3 && g->fps < 52.5 && g->making == 81604 && !g->gpuKnown() && g->draws == 3);
    }

    // Summaries leave out menus, loading and pipeline building.
    {
        std::vector<Interval> v(30);
        for (auto& x : v)
        {
            x.fps = 40;
            x.frameMs = 25;
            x.gpuMs = 24;
            x.draws = 3000;
        }
        v[0].draws = 20;   // menu
        v[1].dropped = 5;  // pipelines being made
        const Session s = Summarize(v, false);
        CHECK(s.intervals == 28);
        CHECK(s.valid());
        CHECK(s.medianFps == 40);
        CHECK(s.gpuBoundShare == 1.0);
    }

    // Start rungs and budgets by video memory.
    {
        Hardware h;
        h.vramMB = 16303;   // RTX 5070 Ti
        CHECK(StartRung(h) == 5);
        h.vramMB = 11264;   // 11 GB
        CHECK(StartRung(h) == 3);
        h.vramMB = 8192;
        CHECK(StartRung(h) == 2);
        h.vramMB = 6144;
        CHECK(StartRung(h) == 1);
        // GTX 10 (no mesh shaders): the memory, not the speed. 50% at most.
        Hardware ten;
        ten.gpu = "NVIDIA GeForce GTX 1080 Ti";
        ten.vendor = kNvidia;
        ten.vramMB = 11264;
        CHECK(StartRung(ten) == 3);   // card not read: by its memory
        ten.caps.read = true;
        CHECK(StartRung(ten) == 1);
        CHECK(Fresh(ten, "x").lastNote.find("GTX 10") != std::string::npos);
        // Holding 30 with room there still climbs.
        CHECK(LearnForCard(Fresh(ten, "x"), Steady(60, 46, 6, 40, true), ten).rung == 2);
        ten.vramMB = 8192;
        CHECK(StartRung(ten) == 1);
        ten.vramMB = 4096;
        CHECK(StartRung(ten) == 0);
        // Its driver: NVIDIA's number is the last five digits of Windows'.
        CHECK(NvidiaDriver("32.0.15.8278") == 58278);
        CHECK(NvidiaDriver("27.21.14.5671") == 45671);
        CHECK(NvidiaDriver("32.0.15.6094") == 56094);
        CHECK(NvidiaDriver("n/a") == 0 && NvidiaDriver("") == 0 && NvidiaDriver("6.14.10.99999") == 0);
        CHECK(OldGtx10Driver(ten, "32.0.15.6094"));
        CHECK(!OldGtx10Driver(ten, "32.0.15.8278"));
        CHECK(!OldGtx10Driver(ten, "32.0.15.8301"));
        CHECK(!OldGtx10Driver(ten, "n/a"));
        Hardware rtx = ten;
        rtx.caps.mesh = rtx.caps.barycentrics = true;
        CHECK(!OldGtx10Driver(rtx, "32.0.15.6094"));   // only said for GTX 10
        CHECK(StreamBudget(true, 16303, 0) == 3977);
        CHECK(StreamBudget(false, 16303, 0) == 6236);
        CHECK(StreamBudget(true, 8192, 0) == 2500);
        CHECK(StreamBudget(true, 8192, 1) == 2000);
        CHECK(std::string(TextureDetail(16303, 0)) == "full");
        CHECK(std::string(TextureDetail(8192, 0)) == "1 level down");
        CHECK(std::string(TextureDetail(8192, 2)) == "2 levels down");
    }

    // Learning: a card-limited PC at 25 FPS on rung 5 steps down until it holds 30, then settles.
    {
        Hardware h;
        h.vramMB = 16303;
        State s = Fresh(h, "fp");
        CHECK(s.rung == 5 && s.cap == 60);
        s = Learn(s, Steady(60, 25, 6, 20, true), 30, 60);
        CHECK(s.rung == 4 && s.phase == Phase::Searching && s.lowestFail == 5);
        s = Learn(s, Steady(60, 29, 6, 24, true), 30, 60);
        CHECK(s.rung == 3);
        s = Learn(s, Steady(60, 36, 6, 30, true), 30, 60);   // holds, little headroom
        CHECK(s.rung == 3 && s.phase == Phase::Settled && s.cap == 30);
        // Settled at a 30 cap the game shows ~30: still a pass, nothing changes.
        s = Learn(s, Steady(60, 29.9, 6, 28, true), 30, 60);
        CHECK(s.rung == 3 && s.phase == Phase::Settled && s.cap == 30 && s.settledMisses == 0);
        // Two sessions in a row well below: one more rung down.
        s = Learn(s, Steady(60, 24, 6, 20, true), 30, 60);
        CHECK(s.phase == Phase::Settled && s.settledMisses == 1);
        s = Learn(s, Steady(60, 24, 6, 20, true), 30, 60);
        CHECK(s.rung == 2 && s.phase == Phase::Searching);
    }

    // Headroom: climbs, never into a rung that failed, settles at 60 when the lows allow.
    {
        Hardware h;
        h.vramMB = 11264;
        State s = Fresh(h, "fp");
        CHECK(s.rung == 3);
        s = Learn(s, Steady(60, 70, 6, 62, true), 30, 60);
        CHECK(s.rung == 4);
        s = Learn(s, Steady(60, 27, 6, 22, true), 30, 60);   // rung 4 fails: back to 3, settled
        CHECK(s.rung == 3 && s.phase == Phase::Settled && s.lowestFail == 4);
        State t = Fresh(h, "fp");
        t.rung = 6;
        t.lowestFail = 8;
        t = Learn(t, Steady(60, 75, 6, 60, true), 30, 60);
        CHECK(t.rung == 7);
        t = Learn(t, Steady(60, 66, 6, 58, true), 30, 60);   // top rung, lows 58: cap 60
        CHECK(t.rung == 7 && t.phase == Phase::Settled && t.cap == 60);
    }

    // CPU-bound: Series X tries Series S once; it gained 4%, so Series X comes back and the ladder stops.
    {
        Hardware h;
        h.vramMB = 16303;
        State s = Fresh(h, "fp");
        s = Learn(s, Steady(60, 24, 6, 18, false), 30, 60);
        CHECK(s.rung == kLastSeriesS);
        s = Decided(s, Steady(60, 25, 6, 19, false), 30, 60);
        CHECK(s.rung == 5 && s.phase == Phase::CpuLimited && s.cap == 30);
        // Series S at the start and CPU-bound: stops there.
        State t = Fresh(h, "fp");
        t.rung = 2;
        t = Learn(t, Steady(60, 24, 6, 18, false), 30, 60);
        CHECK(t.rung == 2 && t.phase == Phase::CpuLimited);
        // Later sessions, still short: Series S is not tried again.
        s = Learn(s, Steady(60, 25, 6, 19, false), 30, 60);
        CHECK(s.rung == 5 && s.phase == Phase::CpuLimited && s.stepFrom == -1);
    }

    // No card times (Gimzzy): below the target is taken as the card's limit, so the ladder goes down.
    {
        Hardware h;
        h.vramMB = 16303;
        State s = Fresh(h, "fp");
        std::vector<Interval> v(60);
        for (auto& x : v)
        {
            x.fps = 24;
            x.frameMs = 41.7;
            x.draws = 3000;
        }
        const Session m = Summarize(v, false);
        CHECK(!m.gpuKnown);
        s = Learn(s, m, 30, 60);
        CHECK(s.rung == 4 && s.phase == Phase::Searching);
    }

    // No timers, and a step down gains nothing: the CPU / emulation is the limit; the better rung comes back.
    {
        Hardware h;
        h.vramMB = 16303;
        State s = Fresh(h, "fp");
        auto blind = [](double fps) {
            std::vector<Interval> v(60);
            for (auto& x : v)
            {
                x.fps = fps;
                x.frameMs = 1000 / fps;
                x.gpuMs = 0.3;   // Gimzzy's line without card times
                x.draws = 5000;
            }
            return Summarize(v, false);
        };
        CHECK(!blind(19).gpuKnown);
        s = Learn(s, blind(19), 30, 60);   // rung 5 -> 4
        CHECK(s.rung == 4 && s.stepFrom == 5);
        s = Learn(s, blind(19.5), 30, 60); // +3%: not the card
        CHECK(s.rung == 5 && s.phase == Phase::CpuLimited && s.cap == 30 && s.stepFrom == -1);
        // A step down that does help keeps going.
        State t = Fresh(h, "fp");
        t = Learn(t, blind(22), 30, 60);
        t = Learn(t, blind(26), 30, 60);   // +18%
        CHECK(t.rung == 3 && t.phase == Phase::Searching);
        const State r = Load(Save(t));
        CHECK(r.stepFrom == t.stepFrom && r.stepFromMedian == t.stepFromMedian);
    }

    // Lightest rung still too slow: told, not pushed further.
    {
        Hardware h;
        h.vramMB = 4096;
        State s = Fresh(h, "fp");
        CHECK(s.rung == 0);
        s = Learn(s, Steady(60, 18, 6, 14, true), 30, 60);
        CHECK(s.phase == Phase::Unreachable && s.rung == 0);
    }

    // Short sessions teach nothing; a memory crash lowers textures and a rung.
    {
        Hardware h;
        h.vramMB = 8192;
        State s = Fresh(h, "fp");
        const State before = s;
        s = Learn(s, Steady(10, 20, 0, 20, true), 30, 60);
        CHECK(s.rung == before.rung && s.sessions == 0);
        Session crash;
        crash.memoryCrash = true;
        s = Learn(s, crash, 30, 60);
        CHECK(s.memStep == 1 && s.rung == before.rung - 1);
        CHECK(!IsMemoryCrashLine("larp: host GPU failure: host GPU device removed after 31 submissions; device removed: 0x887A0005"));
        CHECK(!IsMemoryCrashLine("[advisor] NVIDIA shader heap is at default 512 MiB (can cause 0x887A0005 Device Lost crashes)."));
        CHECK(IsMemoryCrashLine("memory allocation of 268435456 bytes failed"));
        CHECK(IsMemoryCrashLine("thread 'x' panicked: The paging file is too small for this operation to complete."));
    }

    // Under Wine, DXVK hides an NVIDIA card behind an AMD id: the name decides, DLSS kept.
    {
        Hardware h;
        h.gpu = "NVIDIA GeForce RTX 5070 Ti";
        h.vendor = 0x1002;
        CHECK(std::string(Upscaler(h)) == "dlss");
        h.gpu = "AMD Radeon RX 7800 XT";
        CHECK(std::string(Upscaler(h)) == "fsr");
    }

    // 40 FPS cap only on screens that show it evenly.
    CHECK(CapFor(45, 60, 30) == 30);
    CHECK(CapFor(45, 120, 30) == 40);
    CHECK(CapFor(58, 60, 30) == 60);

    // Lighter world, CPU-bound with card timers: Series S, then two extra steps; the second gains nothing
    // and is undone, and is not tried again.
    {
        Hardware h;
        h.vramMB = 16303;
        State s = Fresh(h, "fp");
        s = Learn(s, Steady(60, 24, 6, 18, false), 30, 60, 2);
        CHECK(s.rung == kLastSeriesS && s.extra == 0);
        s = Decided(s, Steady(60, 25, 6, 19, false), 30, 60, 2);   // Series S +4%: back to X, extra step 1
        CHECK(s.rung == 5 && s.extra == 1 && s.extraFrom == 0 && s.phase == Phase::Searching && s.cap == 60);
        s = Decided(s, Steady(60, 27, 6, 22, false), 30, 60, 2);   // +12% from 24: kept, still short: step 2
        CHECK(s.extra == 2 && s.extraFrom == 1 && s.phase == Phase::Searching);
        s = Decided(s, Steady(60, 27.5, 6, 22, false), 30, 60, 2); // +2%: undone
        CHECK(s.extra == 1 && s.extraFail == 2 && s.phase == Phase::CpuLimited && s.cap == 30);
        s = Learn(s, Steady(60, 27, 6, 22, false), 30, 60, 2);   // still short: nothing left to try
        CHECK(s.extra == 1 && s.phase == Phase::CpuLimited);
        // Round trip keeps it.
        const State r = Load(Save(s));
        CHECK(r.extra == 1 && r.extraFail == 2 && r.extraFrom == -1 && r.phase == Phase::CpuLimited);
    }

    // Lighter world without card timers (Gimzzy): the rung step finds the CPU, the extra step reaches 30.
    {
        Hardware h;
        h.vramMB = 16303;
        auto blind = [](double fps) {
            std::vector<Interval> v(60);
            for (auto& x : v)
            {
                x.fps = fps;
                x.frameMs = 1000 / fps;
                x.gpuMs = 0.3;
                x.draws = 5000;
            }
            return Summarize(v, false);
        };
        State s = Fresh(h, "fp");
        s = Learn(s, blind(27), 30, 60, 2);   // rung 5 -> 4
        s = Learn(s, blind(27.5), 30, 60, 2); // +2%: back to 5, extra 1 measured against 27
        CHECK(s.rung == 5 && s.extra == 1 && s.extraFromMedian == 27);
        s = Learn(s, blind(34), 30, 60, 2);   // holds 30
        CHECK(s.rung == 5 && s.extra == 1 && s.phase == Phase::Settled && s.cap == 30);
        // A runtime with no extra steps: as before.
        State t = Fresh(h, "fp");
        t = Learn(t, blind(27), 30, 60);
        t = Learn(t, blind(27.5), 30, 60);
        CHECK(t.rung == 5 && t.extra == 0 && t.phase == Phase::CpuLimited);
    }

    // Lightest rung, card-bound: an extra step; it gains nothing: undone, out of reach.
    {
        Hardware h;
        h.vramMB = 4096;
        State s = Fresh(h, "fp");
        CHECK(s.rung == 0);
        s = Learn(s, Steady(60, 20, 6, 16, true), 30, 60, 2);
        CHECK(s.extra == 1 && !s.extraCpu && s.phase == Phase::Searching);
        s = Learn(s, Steady(60, 20.4, 6, 16, true), 30, 60, 2);
        CHECK(s.extra == 0 && s.extraFail == 1 && s.phase == Phase::Unreachable);
        s = Learn(s, Steady(60, 20, 6, 16, true), 30, 60, 2);   // step 1 failed: not again
        CHECK(s.extra == 0 && s.phase == Phase::Unreachable);
    }

    // A new driver: settings kept, the search open again.
    {
        State s;
        s.rung = 3;
        s.extra = 1;
        s.bestPass = 3;
        s.lowestFail = 4;
        s.extraFail = 2;
        s.phase = Phase::Settled;
        s.cap = 30;
        s = Recheck(s, "new driver");
        CHECK(s.rung == 3 && s.extra == 1 && s.bestPass == -1 && s.lowestFail == kTop + 1 && s.extraFail == kMaxExtra + 1 &&
              s.phase == Phase::Searching && s.cap == 60);
    }

    // Upscaler: DLSS only on RTX; a GTX (Pascal on a mesh-emulating runtime) gets FSR. Mesh emulation needed.
    {
        Hardware rtx;
        rtx.gpu = "NVIDIA GeForce RTX 5070 Ti";
        rtx.vendor = kNvidia;
        CHECK(std::string(Upscaler(rtx)) == "dlss");
        Hardware gtx;
        gtx.gpu = "NVIDIA GeForce GTX 1080 Ti";
        gtx.vendor = kNvidia;
        CHECK(std::string(Upscaler(gtx)) == "fsr");
        Hardware amd;
        amd.gpu = "AMD Radeon RX 7800 XT";
        CHECK(std::string(Upscaler(amd)) == "fsr");
        Caps pascal;
        pascal.read = true;
        pascal.rtTier = 10;
        CHECK(NeedsMeshEmulation(pascal));
        CHECK(!NeedsMeshEmulation(Turing()));
        CHECK(!NeedsMeshEmulation(Caps{}));   // unread: not assumed
    }

    // Which cards PascalVODKA can run on.
    {
        Hardware gtx;
        gtx.gpu = "NVIDIA GeForce GTX 1080 Ti";
        gtx.vendor = kNvidia;
        gtx.vramMB = 11264;
        CHECK(MeshEmulationMisfit(gtx).empty());
        Hardware six = gtx;
        six.vramMB = 6144;
        CHECK(MeshEmulationMisfit(six).empty());   // GTX 1060 6 GB: reported working
        Hardware three = gtx;
        three.vramMB = 3072;
        CHECK(!MeshEmulationMisfit(three).empty());
        Hardware amd = gtx;
        amd.vendor = kAmd;
        CHECK(!MeshEmulationMisfit(amd).empty());   // RX 5700: no mesh shaders, and PascalVODKA crashes there
        Hardware old = gtx;
        old.avx2 = false;
        CHECK(!MeshEmulationMisfit(old).empty());
    }

    // Frame generation pacing on a GTX 10 card.
    {
        State s;
        s.phase = Phase::Searching;
        s.cap = 60;
        FgPlan p = PlanFrameGeneration(s, 60);
        CHECK(p.cap == 60 && p.multiplier == 3);   // learning: the real rate free
        CHECK(PlanFrameGeneration(s, 144).multiplier == 4);
        s.phase = Phase::CpuLimited;
        s.cap = 30;
        s.lastLow = 21.5;
        p = PlanFrameGeneration(s, 60);
        CHECK(p.cap == 20 && p.multiplier == 3);   // 20 x 3 = 60, even
        s.lastLow = 18;
        CHECK(PlanFrameGeneration(s, 60).cap == 20);   // lows under 20: still the runner's lowest cap
        s.lastLow = 29;
        p = PlanFrameGeneration(s, 60);
        CHECK(p.cap == 30 && p.multiplier == 2);
        p = PlanFrameGeneration(s, 120);
        CHECK(p.cap == 30 && p.multiplier == 4);
        s.phase = Phase::Settled;
        s.lastLow = 58;
        p = PlanFrameGeneration(s, 60);
        CHECK(p.cap == 30 && p.multiplier == 2);   // never above the learnt cap
        s.cap = 60;
        p = PlanFrameGeneration(s, 60);
        CHECK(p.cap == 60 && p.multiplier == 1);   // the card holds the screen's rate: no generated frames
    }

    // A GTX 10 card that settled at 30: one heavy session neither pins it to 20 nor lowers the picture.
    {
        Hardware ti;
        ti.vramMB = 11264;
        ti.caps.read = true;
        ti.caps.mesh = false;
        const auto blind = [](double fps, double low) {
            std::vector<Interval> v(60);
            for (std::size_t i = 0; i < v.size(); ++i)
            {
                v[i].fps = i < 10 ? low : fps;
                v[i].frameMs = 1000 / v[i].fps;
                v[i].draws = 3000;
            }
            return Summarize(v, false);
        };
        State s = LearnForCard(Fresh(ti, "x"), blind(36, 31), ti);
        const int rung = s.rung;
        CHECK(s.phase == Phase::Settled && PlanFrameGeneration(s, 60).cap == 30);
        s = LearnForCard(s, blind(27, 22), ti);
        CHECK(s.rung == rung && s.phase == Phase::Settled && PlanFrameGeneration(s, 60).cap == 30 && PlanFrameGeneration(s, 60).multiplier == 2);
        s = LearnForCard(s, blind(30, 29), ti);
        CHECK(s.rung == rung && s.phase == Phase::Settled && s.settledMisses == 0);

        // CPU-limited at 22: the better picture comes back and stays, though the rate is then pinned to 20.
        State c = Fresh(ti, "x");
        for (int i = 0; i < 12; ++i)
        {
            const double cap = PlanFrameGeneration(c, 60).cap;
            c = LearnForCard(c, blind(std::min(22.0, cap), std::min(20.0, cap)), ti);
        }
        CHECK(c.rung == Fresh(ti, "x").rung && c.phase == Phase::CpuLimited && PlanFrameGeneration(c, 60).cap == 20);

        // Pinned at 30 from what was measured: one heavy session changes nothing, two in a row do.
        State h = c;
        h.heldLow = 28;
        CHECK(PlanFrameGeneration(h, 60).cap == 30);
        h = LearnForCard(h, blind(25, 21), ti);
        CHECK(PlanFrameGeneration(h, 60).cap == 30);
        CHECK(Load(Save(h)).heldLow == 28);
        h = LearnForCard(h, blind(25, 21), ti);
        CHECK(PlanFrameGeneration(h, 60).cap == 20 && h.rung == c.rung);

        // An 8 GB RTX card at 25 whatever the picture, no card times: it stops, instead of going up and down.
        Hardware rtx;
        rtx.vramMB = 8192;
        rtx.caps.read = rtx.caps.mesh = rtx.caps.barycentrics = true;
        State r = Fresh(rtx, "x");
        const int start = r.rung;
        for (int i = 0; i < 6; ++i)
        {
            r = LearnForCard(r, blind(25, 22), rtx);
            CHECK(i == 0 || (r.rung == start && r.phase == Phase::CpuLimited));
        }
        // It holds the target after all: settled.
        r = LearnForCard(r, blind(34, 30), rtx);
        CHECK(r.phase == Phase::Settled && r.heldLow == 0);
    }

    // State round trip.
    {
        State s;
        s.fingerprint = "10de:2c05:595.112|runner 123|game 456";
        s.rung = 4;
        s.bestPass = 3;
        s.lowestFail = 5;
        s.memStep = 1;
        s.cap = 40;
        s.sessions = 7;
        s.phase = Phase::Settled;
        s.lastMedian = 41.5;
        s.lastNote = "settled, frame-rate cap 40";
        s.lastLog = "perf.log 133800000000";
        const State r = Load(Save(s));
        CHECK(r.fingerprint == s.fingerprint && r.rung == 4 && r.bestPass == 3 && r.lowestFail == 5 && r.memStep == 1 && r.cap == 40 &&
              r.sessions == 7 && r.phase == Phase::Settled && r.lastMedian == 41.5 && r.lastNote == s.lastNote && r.lastLog == s.lastLog);
        const State junk = Load("rung=99\ncap=17\n");
        CHECK(junk.rung == kTop && junk.cap == 60);
    }

    // The target follows the card: 30 on a GTX 1080 Ti, 60 on an RTX 5070 Ti, lowered when out of reach.
    {
        Hardware ti;
        ti.vramMB = 11264;
        ti.caps.read = true;
        ti.caps.mesh = false;
        Hardware rtx = ti;
        rtx.vramMB = 16303;
        rtx.caps.mesh = rtx.caps.barycentrics = true;
        Hardware r3070 = rtx;
        r3070.vramMB = 8192;
        Hardware r4070 = rtx;
        r4070.vramMB = 12282;
        CHECK(TargetFor(ti) == 30 && TargetFor(rtx) == 60 && TargetFor(r3070) == 30 && TargetFor(r4070) == 45);
        // 70 FPS at 60 wanted: holds, settles, never capped under 60.
        State s = LearnForCard(Fresh(rtx, "x"), Steady(60, 70, 6, 62, true), rtx);
        CHECK(s.phase == Phase::Settled && s.rung == 5 && s.cap == 60);
        // Stuck at 52 whatever the picture (CPU): the aim drops to 45, from the card's first rung, and holds there.
        s = Fresh(rtx, "x");
        for (int i = 0; i < 8 && s.phase != Phase::Settled; ++i)
            s = LearnForCard(s, Steady(60, 52, 6, 46, false), rtx);
        CHECK(s.phase == Phase::Settled && s.target == 45 && GoalOf(s, rtx) == 45 && s.rung == 5 && s.cap == 60);
        // Stuck at 38: 30, and the picture never goes above the first rung.
        s = Fresh(rtx, "x");
        for (int i = 0; i < 12 && s.phase != Phase::Settled; ++i)
            s = LearnForCard(s, Steady(60, 38, 6, 33, false), rtx);
        CHECK(s.phase == Phase::Settled && s.target == 30 && s.rung == 5 && s.cap == 60);
        CHECK(Load(Save(s)).target == 30);
        // The 1080 Ti learns exactly as before.
        const State a = LearnForCard(Fresh(ti, "x"), Steady(60, 36, 6, 30, true), ti), b = Learn(Fresh(ti, "x"), Steady(60, 36, 6, 30, true), 30, ti.refreshHz);
        CHECK(Save(a) == Save(b) && a.cap == 30);
    }

    // A rate on its cap: the card's busy time says whether a better picture fits.
    {
        Hardware rtx;
        rtx.vramMB = 16303;
        rtx.caps.read = rtx.caps.mesh = rtx.caps.barycentrics = true;
        const auto capped = [](double busy) {
            std::vector<Interval> v(60);
            for (Interval& x : v)
                x.fps = 60, x.frameMs = 16.7, x.gpuMs = 0, x.draws = 3000, x.busy = busy;
            return Summarize(v, false);
        };
        CHECK(capped(50).medianBusy == 50);
        CHECK(LearnForCard(Fresh(rtx, "x"), capped(50), rtx).rung == 6);    // room: one up
        CHECK(LearnForCard(Fresh(rtx, "x"), capped(85), rtx).rung == 5);    // full: stays
        CHECK(LearnForCard(Fresh(rtx, "x"), capped(-1), rtx).rung == 5);    // not known: stays
        State top = Fresh(rtx, "x");
        top.rung = 6;
        CHECK(LearnForCard(top, capped(60), rtx).rung == 6);                // native is 1.7 times the pixels
        CHECK(LearnForCard(top, capped(50), rtx).rung == 7);
        // The step up that failed is not tried again.
        State s = LearnForCard(Fresh(rtx, "x"), capped(60), rtx);
        s = LearnForCard(s, Steady(60, 48, 6, 44, true), rtx);
        CHECK(s.rung == 5 && s.phase == Phase::Settled);
    }

    // Did a change help: clear gains and clear misses at once, close ones measured again, three sessions at most.
    {
        const auto session = [](double median, double low, double noise) {
            Session m;
            m.intervals = 60;
            m.medianFps = median, m.lowFps = low, m.noise = noise;
            m.medianBusy = 97, m.gpuBoundShare = 1, m.gpuKnown = true;
            return m;
        };
        const auto gain = [&](double after, double low, double noise) {
            Trial t;
            t.Add(session(after, low, noise));
            return GainOf(20, 14, noise, t);
        };
        CHECK(gain(24, 16, 0.02) == Gain::Yes);
        CHECK(gain(20, 14, 0.01) == Gain::No);
        CHECK(gain(21, 14, 0.03) == Gain::Unsure);     // +5%, the play itself varies as much
        CHECK(gain(20.2, 17, 0.02) == Gain::Yes);      // the slow stretches gained 21%
        CHECK(gain(19, 17, 0.02) != Gain::Yes);        // but not at the cost of the typical rate
        Trial three;
        for (int i = 0; i < 3; ++i)
            three.Add(session(20.4, 14, 0.06));
        CHECK(GainOf(20, 14, 0.06, three) == Gain::No);   // never undecided for ever

        Hardware card;
        card.vramMB = 8192;
        card.caps = Turing();
        State s = Learn(Fresh(card, "x"), session(20, 14, 0.05), 30, 60);
        CHECK(s.rung == 1 && s.stepFrom == 2);
        s = Learn(Load(Save(s)), session(21.2, 14.5, 0.05), 30, 60);
        CHECK(s.rung == 1 && s.stepFrom == 2 && s.trial.tries == 1);   // same settings again
        s = Learn(Load(Save(s)), session(20.6, 14.2, 0.05), 30, 60);
        CHECK(s.trial.tries == 2 && s.rung == 1);
        s = Learn(Load(Save(s)), session(20.2, 14.1, 0.05), 30, 60);
        CHECK(s.rung == 2 && s.phase == Phase::CpuLimited);            // three sessions, +3%: the picture comes back
        // A short session in between says nothing and costs no try.
        State u = Learn(Fresh(card, "x"), session(20, 14, 0.05), 30, 60);
        Session brief = session(21, 14, 0.05);
        brief.intervals = 5;
        CHECK(Learn(u, brief, 30, 60).trial.tries == 0 && Learn(u, brief, 30, 60).stepFrom == 2);

        // The spread between half-minutes: none in an even session, seen in an uneven one.
        CHECK(Steady(60, 30, 0, 0, true).noise < 1e-9);
        std::vector<Interval> uneven(60);
        for (std::size_t i = 0; i < uneven.size(); ++i)
            uneven[i].fps = i < 30 ? 15 : 30, uneven[i].frameMs = 1000 / uneven[i].fps, uneven[i].draws = 3000;
        CHECK(Summarize(uneven, false).noise > 0.05);
    }

    {
        // The mesh converter's progress file.
        CHECK(ReadConverterProgress("reading").busy && ReadConverterProgress("reading").left == 0);
        CHECK(ReadConverterProgress("1477 1684").busy && ReadConverterProgress("1477 1684").left == 1477 && ReadConverterProgress("1477 1684").of == 1684);
        CHECK(!ReadConverterProgress("0 1684").busy && !ReadConverterProgress("").busy && !ReadConverterProgress("x y").busy);
        CHECK(!ReadConverterProgress("9 3").busy && ReadConverterProgress("9 3").left == 0);
    }

    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
