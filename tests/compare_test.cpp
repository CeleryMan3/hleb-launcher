// The comparison test on made-up play: g++ -std=c++20 -I src/launcher tests/compare_test.cpp
#include "compare_core.hpp"

#include <cstdio>

using namespace compare;

static int g_failed = 0;
#define CHECK(c)                                                       \
    do                                                                 \
    {                                                                  \
        if (!(c))                                                      \
        {                                                              \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); \
            ++g_failed;                                                \
        }                                                              \
    } while (0)

static diag::Window Play(double ms, double draws = 6000)
{
    diag::Window w;
    w.m.fps = 1000 / ms;
    w.m.frameMs = ms;
    w.m.draws = draws;
    w.gpu = 97;
    w.threadTop = 55;
    w.cap = 60;
    return w;
}
static Result Made(int test, double ms)
{
    Result r;
    r.setup = "s", r.place = "trees", r.session = "a", r.date = "d", r.test = kTests[test].id, r.ms = ms, r.lines = 12;
    return r;
}
static const Row* Find(const std::vector<Row>& rows, int test)
{
    for (const Row& r : rows)
        if (r.test == test)
            return &r;
    return nullptr;
}

int main()
{
    // One start: two lines settle, twelve count; menus and shaders being made do not.
    {
        Schedule s(PlanOf(kSmaller, false));
        CHECK(!s.Add(Play(90)) && !s.Add(Play(90)));
        diag::Window making = Play(90);
        making.m.making = 400;
        CHECK(!s.Add(Play(40)) && !s.Add(making) && !s.Add(Play(5, 50)));
        CHECK(!s.Add(Play(90)) && !s.Add(Play(90)));   // settles again after the break
        std::optional<Result> r;
        for (int i = 0; i < 11; ++i)
        {
            CHECK(!r);
            r = s.Add(Play(40));
        }
        CHECK(r && r->test == "smaller" && r->lines == 12 && std::abs(r->ms - 40) < 0.01 && std::abs(r->fps() - 25) < 0.01);
        CHECK(s.Done() && !s.Add(Play(40)));
    }
    // The long sitting: every live test three times, in turns.
    {
        Schedule s(PlanOf(kNormal, true));
        std::map<std::string, int> seen;
        for (int i = 0; i < 500 && !s.Done(); ++i)
            if (const auto r = s.Add(Play(45)))
                ++seen[r->test];
        CHECK(s.Done() && seen["normal"] == 1 && seen["live-normal"] == 3 && seen["live-trees"] == 3 && seen["live-cutshadows"] == 3);
        CHECK(LiveSkip(kNormal).empty());
        CHECK(LiveSkip(kLiveNormal).size() == 50 * 17 - 1 && LiveSkip(kLiveTrees).size() == 50 * 17 - 1 && LiveSkip(kLiveCutShadows).size() == 50 * 17 - 1);
    }
    // The programs left out are what their names say.
    for (const int t : { kLiveTrees, kLiveCutShadows })
    {
        std::istringstream in(LiveSkip(t));
        int n = 0, real = 0;
        for (std::string h; std::getline(in, h, ','); ++n)
        {
            CHECK(h.size() == 16);
            const bool madeUp = h.rfind("ffffffffffff", 0) == 0;
            CHECK(GroupOf(std::strtoull(h.c_str(), nullptr, 16)) == (madeUp ? kOtherDraws : t == kLiveTrees ? kTrees : kCutShadows));
            real += madeUp ? 0 : 1;
        }
        CHECK(n == 50 && real == (t == kLiveTrees ? 50 : 11));
    }
    // The file: written and read back; a broken line is nothing.
    {
        Result r = Made(kFarShadows, 41.25);
        r.p99 = 80;
        const auto b = FromLine(ToLine(r) + "\r");
        CHECK(b && b->test == "farshadows" && std::abs(b->ms - 41.25) < 0.001 && b->p99 == 80 && !diag::Known(b->gpu) && b->lines == 12);
        CHECK(!FromLine(kHeader) && !FromLine("") && !FromLine("a,b,c"));
    }
    // Whole rounds, and an end.
    {
        std::vector<Result> all;
        const std::vector<int> offered{ kNormal, kSmaller, kReflex };
        std::string order;
        for (int t; (t = NextOf(all, offered)) >= 0;)
            all.push_back(Made(t, 40)), order += static_cast<char>('0' + t);
        CHECK(order == "012012012");
        CHECK(LeftOf(all, offered) == 0 && LeftOf({}, offered) == 9);
        // Those that need their shaders described anew: after all the rest, together.
        std::vector<Result> more;
        std::string then;
        for (int t; (t = NextOf(more, { kNormal, kPlain, kReflex, kFarShadowsOn })) >= 0;)
            more.push_back(Made(t, 40)), then += t == kNormal ? 'n' : t == kReflex ? 'r' : t == kPlain ? 'P' : 'F';
        CHECK(then == "nrnrnrPFPFPF");
        all.push_back(Made(kNormal, 1));
        all.back().setup = "other";
        CHECK(Of(all, "s", "trees").size() == 9 && Of(all, "s", "city").empty());
    }
    // Clear gains, clear losses, chance, and too few runs.
    {
        std::vector<Result> all;
        for (const double x : { 45.0, 45.4, 44.8 })
            all.push_back(Made(kNormal, x));
        for (const double x : { 41.0, 41.3, 40.9 })
            all.push_back(Made(kSmaller, x));
        for (const double x : { 47.9, 48.2, 48.0 })
            all.push_back(Made(kReflex, x));
        for (const double x : { 41.0, 47.0, 45.0 })
            all.push_back(Made(kDetail70, x));
        all.push_back(Made(kDetail50, 30));
        const std::vector<Row> rows = CompareAll(all);
        CHECK(Find(rows, kSmaller)->verdict == Verdict::Saves && std::abs(Find(rows, kSmaller)->saved - 4) < 0.1);
        CHECK(Find(rows, kReflex)->verdict == Verdict::Costs);
        CHECK(Find(rows, kDetail70)->verdict == Verdict::Unclear);
        CHECK(Find(rows, kDetail50)->verdict == Verdict::TooFew);
        CHECK(!Find(rows, kTogether));
    }
    // Half a percent, three times alike, is still no proof.
    {
        std::vector<Result> all;
        for (int i = 0; i < 3; ++i)
            all.push_back(Made(kLiveNormal, 45)), all.push_back(Made(kLiveTrees, 44.8));
        CHECK(Find(CompareAll(all), kLiveTrees)->verdict == Verdict::Unclear);
    }
    // The emulator's card timer.
    {
        const std::string line = "2026-12-13T12:48:33Z  INFO ThreadId(68) larp_gpu::cardzones: the card's time by what ran (LARP_CARD_TIMES), per frame over 100 frames: graphics queue 41.20 ms in 800 kinds, "
                                 "compute queue 3.10 ms in 20 kinds, 0.0 marks not taken (list full); the heaviest as ms a frame (stretches a frame, the longest stretch in ms): "
                                 "draws: pixel 00000000000000aa + mesh 2261729d62078bd2 4.500 (5.0, 0.321); draws: mesh 0f50af1be3633c5d 2.250 (3.0, 0.100); compute 00000000000000bb 1.000 (1.0, 1.000); "
                                 "between lists: a list the queue had and not begun, behind x; y 9.000 (1.0, 9.000); between lists: a submission not yet sent 6.000 (2.0, 4.000); between lists: a submission sent and not begun 0.700 (2.0, 0.400); draws: vertex 0000000000000001 + pixel 00000000000000aa 0.500 (1.0, 0.500)"
                                 "; the draws of all pipelines by their last stage's program (the pixel program where there is one), the heaviest thirty of 9 as ms a frame: pixel 00000000000000aa 5.000";
        const auto c = ParseCardTime(line);
        CHECK(c && c->frames == 100 && c->graphics == 41.2 && c->compute == 3.1);
        CHECK(std::abs(c->group[kTrees] - 4.5) < 1e-6 && std::abs(c->group[kCutShadows] - 2.25) < 1e-6 && std::abs(c->group[kDispatches] - 1) < 1e-6 && std::abs(c->group[kOtherDraws] - 0.5) < 1e-6);
        CHECK(c->idle == 6 && c->waiting == 0.7 && c->runs[kTrees] == 5 && c->runs[kCutShadows] == 3);
        CHECK(c->group[kOther] == 0 && c->program.size() == 4);
        CardTime sum;
        AddCardTime(sum, *c);
        CardTime none;
        none.frames = 100;
        AddCardTime(sum, none);
        CHECK(sum.frames == 200 && std::abs(sum.group[kTrees] - 2.25) < 1e-6);
        CHECK(std::abs(sum.program.at("draws: mesh 0f50af1be3633c5d") - 1.125) < 1e-6);
        CHECK(CardTimeJson(sum, "").find("\"trees_and_bushes\": 2.250") != std::string::npos && CardTimeJson({}, "") == "null");
        CHECK(!ParseCardTime("60.0 fps, 16.6 ms/frame"));
        const auto w = ParseCardWork("larp_gpu::cardzones: the card's work (LARP_CARD_TIMES), per frame over 100 frames: 9000000 vertex programs, 3000000 triangles sent, 1200000 triangles drawn, 8000000 pixel programs");
        CHECK(w && w->vertices == 9e6 && w->sent == 3e6 && w->drawn == 1.2e6 && w->pixels == 8e6 && !ParseCardWork(line) && !ParseCardTime("the card's work (LARP_CARD_TIMES)"));
        CardWork works;
        AddCardWork(works, *w);
        AddCardWork(works, { 300, 1e6, 0, 0, 0 });
        CHECK(works.frames == 400 && works.vertices == 3e6 && CardWorkJson(works, "").find("\"vertex_programs_per_drawn_triangle\": 10.00") != std::string::npos && CardWorkJson({}, "") == "null");
    }
    // How long the game's calls stand in the emulator.
    {
        const auto l = ParseLayerCalls("INFO larp_gpu::framewaits: the title's frame in the layer (LARP_CARD_TIMES), per frame over 100 frames: its calls as ms inside (calls a frame, the longest in ms): draws, all 4.20 (6000.0, 0.31); Present 1.00 (1.0, 9.00); of the waits for a frame event 1.0 a frame slept, 12.50 ms; from the title's signal of a fence to the fence's value: none signalled");
        CHECK(l && l->frames == 100 && l->slept == 12.5 && l->call.size() == 2 && l->call.at("draws, all").first == 4.2 && l->call.at("draws, all").second == 6000 && l->call.at("Present").first == 1);
        LayerCalls sum;
        AddLayerCalls(sum, *l);
        LayerCalls idle;
        idle.frames = 100;
        AddLayerCalls(sum, idle);
        CHECK(sum.frames == 200 && std::abs(sum.call.at("Present").first - 0.5) < 1e-6 && LayerCallsJson(sum, "").find("\"all_calls_all_game_threads\": 2.60") != std::string::npos);
        CHECK(!ParseLayerCalls("60.0 fps") && LayerCallsJson({}, "") == "null");
    }
    // The converter's draws by path, each report from the start; and its time by pipeline.
    {
        PathCounter p;
        p.Add("x mesh draws by kind of pipeline since the start (corner direct / ...):");
        p.Add("x   kind 0863: pixel shader, depth greater-equal written, 3 targets, cull back: 900 / 50 / 50 / 0");
        p.Add("x mesh draws by kind of pipeline since the start (corner direct / ...):");
        p.Add("x   kind 0863: pixel shader, depth greater-equal written, 3 targets, cull back: 1800 / 100 / 100 / 0");
        CHECK(p.now.oneStep == 1900 && p.now.twoStep == 100 && std::abs(p.now.share() - 95) < 1e-6);
        double ms = 0;
        std::string pair;
        CHECK(ParsePipelineTime("gpuprof:  1.   12.3 ms/s   4.5%      120 calls/s       9.9 us/call  mesh 00003bcab985f457 de133fcb4019ee29 (12KB, 3KB)  [viewport 960x540]", &ms, &pair));
        CHECK(ms == 12.3 && pair == "00003bcab985f457_de133fcb4019ee29");
        CHECK(ParsePipelineTime("gpuprof:  2.   1.0 ms/s   4.5%      120 calls/s       9.9 us/call  mesh 00003bcab985f457 (12KB)", &ms, &pair) && pair == "00003bcab985f457_none");
        CHECK(!ParsePipelineTime("gpuprof:  2.   1.0 ms/s   4.5%      120 calls/s       9.9 us/call  cs 00003bcab985f457 (12KB)", &ms, &pair));
    }
    std::puts(g_failed ? "FAILED" : "all passed");
    return g_failed ? 1 : 0;
}
