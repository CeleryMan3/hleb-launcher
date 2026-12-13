// The performance diagnosis on made-up play: g++ -std=c++20 -I src/launcher tests/diagnose_test.cpp
#include "diagnose_core.hpp"
#include "pcparts.hpp"

#include <cstdio>

using namespace diag;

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

static Window Play(double fps, double gpu, double thread)
{
    Window w;
    w.m.fps = fps;
    w.m.frameMs = 1000 / fps;
    w.m.draws = 6000;
    w.m.prepMs = 8;
    w.m.busy = -1;
    w.gpu = gpu;
    w.threadTop = thread;
    w.cap = 60;
    w.vramMB = 7000;
    w.vramTotalMB = 11000;
    w.sharedMB = 300;
    w.readMBs = 20;
    w.hot = 0;
    return w;
}
static Report Of(const Window& w, int n = 120, bool emulated = false) { return Diagnose(std::vector<Window>(static_cast<std::size_t>(n), w), emulated); }

int main()
{
    // What is copied to the card, from the emulator's line (not what is copied back).
    {
        const auto v = autoopt::ParseMeterLine("x larp_gpu::host: 58.1 fps, 17.2 ms/frame (1.5 ms preparing: copies 0.1 ms 0.2 MB; 0.0 ms on the GPU; 0.0 ms copying back 3.0 MB), 82 draws/frame; dropped per frame: 0 without a host pipeline (0 being made), 0 indirect executions");
        CHECK(v && v->copyMB == 0.2 && v->draws == 82);
    }
    // The processor: this PC's drive in Gimzzy (card 34-54% busy, one thread at 94%).
    {
        const Report r = Of(Play(14, 45, 94));
        CHECK(r.first == Cause::Cpu && !r.mixed());
        CHECK(r.confidence >= 0.7);
        CHECK(std::abs(r.threadMs - 67.1) < 0.2 && std::abs(r.gpuMs - 32.1) < 0.2);
    }
    // The card: what a GTX 1080 Ti is expected to look like.
    {
        const Report r = Of(Play(22, 98, 60), 120, true);
        CHECK(r.first == Cause::Gpu && !r.mixed());
        CHECK(r.next.find("converter timer") != std::string::npos);
        CHECK(Of(Play(22, 98, 60)).next.find("converter") == std::string::npos);
    }
    // Memory full and spilling, with the card busy or not; full alone or spilling alone is not it.
    {
        Window w = Play(12, 60, 50);
        w.vramMB = 10900;
        w.sharedMB = 2500;
        CHECK(Of(w).first == Cause::Vram);
        w.sharedMB = 300;
        CHECK(Of(w).first != Cause::Vram);
        w.vramMB = 7000;
        w.sharedMB = 2500;
        CHECK(Of(w).first != Cause::Vram);
    }
    // Neither full: waiting on each other, said with less confidence; heavy reading: the drive.
    {
        Window w = Play(20, 55, 60);
        const Report r = Of(w);
        CHECK(r.first == Cause::Sync);
        CHECK(r.confidence < 0.7);
        w.readMBs = 400;
        CHECK(Of(w).first == Cause::Storage);
    }
    // Shaders being made hide the rest; heat.
    {
        Window w = Play(15, 98, 95);
        w.m.making = 900;
        CHECK(Of(w).first == Cause::Shader);
        w = Play(20, 97, 50);
        w.hot = 0.6;
        const Report r = Of(w);
        CHECK(r.first == Cause::Thermal || r.second == Cause::Thermal);
    }
    // Both full at once, or one half of the play each: mixed.
    {
        const Report r = Of(Play(18, 97, 95));
        CHECK(r.mixed() && r.first != r.second);
        CHECK((r.first == Cause::Cpu || r.first == Cause::Gpu) && (r.second == Cause::Cpu || r.second == Cause::Gpu));
        std::vector<Window> half(50, Play(18, 98, 50));
        half.insert(half.end(), 50, Play(18, 50, 96));
        CHECK(Diagnose(half, false).mixed());
    }
    // Menus, the cap and a minimized window do not count.
    {
        std::vector<Window> v(40, Play(20, 98, 50));
        Window menu = Play(60, 10, 10), capped = Play(59.8, 40, 40), away = Play(20, 5, 95);
        menu.m.draws = 81;
        away.minimized = true;
        v.insert(v.end(), 200, menu);
        v.insert(v.end(), 200, capped);
        v.insert(v.end(), 200, away);
        const Report r = Diagnose(v, false);
        CHECK(r.windows == 40 && r.first == Cause::Gpu);
        CHECK(r.skipped[static_cast<int>(Skip::Menu)] == 200 && r.skipped[static_cast<int>(Skip::Capped)] == 200 && r.skipped[static_cast<int>(Skip::Minimized)] == 200);
        CHECK(std::abs(r.fps - 20) < 0.01);
    }
    // Figures this PC does not give: unknown stays unknown, never zero.
    {
        Window w = Play(20, kNone, kNone);
        w.vramMB = w.vramTotalMB = w.sharedMB = w.readMBs = w.hot = kNone;
        const Report r = Of(w);
        CHECK(r.first == Cause::Unknown && r.confidence == 0);
        CHECK(r.missing.size() == 5);
        const std::string j = ToJson(r, {}, {});
        CHECK(j.find("\"gpu_busy_percent\": null") != std::string::npos);
        CHECK(j.find("\"card_ms_over_target\": null") != std::string::npos);
        CHECK(j.find("nan") == std::string::npos);
        w.threadTop = 95;   // the thread alone: the processor, less sure than with the card known
        const Report c = Of(w);
        CHECK(c.first == Cause::Cpu && c.confidence < 0.7);
        w.threadTop = 40;   // nothing to say without the card
        CHECK(Of(w).first == Cause::Unknown);
        w.m.busy = 98;      // the emulator says it itself
        CHECK(Of(w).first == Cause::Gpu);
    }
    // Too little play: low confidence whatever it shows. None: nothing.
    {
        CHECK(std::string(ConfidenceId(Of(Play(20, 98, 50), 10).confidence)) == "low");
        CHECK(Diagnose({}, false).first == Cause::Unknown);
        Window menu = Play(60, 10, 40);
        menu.m.draws = 11;
        CHECK(Of(menu).windows == 0 && Of(menu).missing.empty());   // only the menu: the figures were there
        CHECK(ToJson(Diagnose({}, false), {}, {}).find("nan") == std::string::npos);
    }
    // The current cause does not follow a single window.
    {
        Tracker t;
        for (int i = 0; i < 3; ++i)
            CHECK(t.Add(Cause::Gpu) == Cause::Unknown);
        CHECK(t.Add(Cause::Gpu) == Cause::Gpu);
        CHECK(t.Add(Cause::Cpu) == Cause::Gpu);
        CHECK(t.Add(Cause::Gpu) == Cause::Gpu);
        for (int i = 0; i < 3; ++i)
            CHECK(t.Add(Cause::Cpu) == (i < 2 ? Cause::Gpu : Cause::Cpu));
    }
    // The lines read, as the emulators write them.
    {
        double a = 0, b = 0, c = 0;
        CHECK(ParsePresentLine("larp_gpu::host: times between presents over 105 frames: shortest 35.4 ms, median 49.0, 95th percentile 62.6, 99th 69.7, longest 70.0; change from one to the next: median 2.8 ms, 95th percentile 11.2, largest 17.7", &a, &b));
        CHECK(a == 62.6 && b == 69.7);
        CHECK(ParseMemoryLine("memory: the game 11988 MB RAM, 29601 MB RAM free on the PC; video memory 7269 of 14751 MB, 602 MB shared", &a, &b, &c));
        CHECK(a == 7269 && b == 14751 && c == 602);
        CHECK(!ParseMemoryLine("memory: the game 11988 MB RAM", &a, &b, &c));
        const auto v = ParseConverterLine("13:20:01.100 [ 88] gpuprof: ---- 5.0 s, GPU time per second 812 ms = draws 300 (9000 calls), dispatches 200 (800), indirect 12 (30), copies 5 (100), mesh emulation 295 (6000)");
        CHECK(v && v->total == 812 && v->mesh == 295);
        CHECK(!ParseConverterLine("gpuprof:  1.    12.0 ms/s   1.5%"));
        Converter sum;
        if (v)
        {
            Converter other = *v;
            other.mesh = 395;
            AddConverter(sum, *v);
            AddConverter(sum, other);
            CHECK(sum.mesh == 345 && sum.seconds == 10 && sum.total == 812);
        }
    }
    // Pushed out of the card's memory: only growth while the card is nearly full.
    {
        const auto w = [](double used, double shared) { Window x; x.vramMB = used, x.vramTotalMB = 11264, x.sharedMB = shared; return x; };
        CHECK(SpilledMB({ w(8000, 300), w(8000, 900), w(11000, 900), w(11000, 1100), w(11100, 1000), w(11100, 1250), w(11100, 1253) }) == 450);
        CHECK(!Known(SpilledMB({})) && SpilledMB({ w(8000, 300) }) == 0);
    }
    // Memory sticks out of an SMBIOS table, and the drive.
    {
        using namespace pcparts;
        std::vector<std::uint8_t> t = { 1, 4, 0, 0, 0, 0 };   // another kind, no names
        const auto stick = [&](unsigned mb, unsigned rated, unsigned running, const std::string& slot) {
            std::vector<std::uint8_t> s(0x22, 0);
            s[0] = 17, s[1] = 0x22, s[0x0C] = mb & 255, s[0x0D] = mb >> 8, s[0x10] = slot.empty() ? 0 : 1, s[0x15] = rated & 255, s[0x16] = rated >> 8, s[0x20] = running & 255, s[0x21] = running >> 8;
            t.insert(t.end(), s.begin(), s.end());
            t.insert(t.end(), slot.begin(), slot.end());
            t.insert(t.end(), 2, 0);
        };
        stick(16384, 3200, 2133, "ChannelA-DIMM1");
        stick(0, 0, 0, "ChannelA-DIMM2");
        stick(16384, 3200, 2133, "ChannelB-DIMM1");
        const auto v = SticksOf(t);
        CHECK(v.size() == 2 && v[0].mb == 16384 && v[0].running == 2133 && v[1].slot == "ChannelB-DIMM1");
        CHECK(Channels(v) == 2 && Slower(v).first == 2133 && Slower(v).second == 3200);
        CHECK(Channels({ v[0] }) == 1 && Channels({ v[0], v[0] }) == 1 && Channels({}) == 0);
        CHECK(Channels({ { 8192, 0, 0, "DIMM_A2" }, { 8192, 0, 0, "DIMM_B2" } }) == 2 && Channels({ { 8192, 0, 0, "DIMM 0" }, { 8192, 0, 0, "DIMM 1" } }) == 0);
        CHECK(Slower({ { 8192, 2667, 2666, "" } }).first == 0 && Slower({ { 8192, 0, 2666, "" } }).first == 0);
        CHECK(SticksOf({ 17, 200, 0, 0 }).empty() && SticksOf({}).empty());
        CHECK(DriveOf(17, 0) == Drive::Nvme && DriveOf(11, 1) == Drive::Hard && DriveOf(11, 0) == Drive::Sata && DriveOf(11, -1) == Drive::Unknown && DriveOf(8, 0) == Drive::OtherSsd);
    }
    CHECK(JsonText("a\"b\\c\n") == "\"a\\\"b\\\\c\\u000a\"");
    for (int i = 0; i < kCauses; ++i)
        CHECK(CauseOf(CauseId(static_cast<Cause>(i))) == static_cast<Cause>(i));

    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
