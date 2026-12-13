// Comparison test: the same spot measured with one thing changed at a time, without Windows. The launcher
// (compare.inc) starts the game with each test's setting and watches for the key; tests/compare_test.cpp runs
// this file alone.
//
//   1. Tests: what each one changes. The set between starts needs a start each; the "live" ones are programs left
//      out while the game runs (PascalVODKA), all in one sitting, taking turns so a drift hits each alike.
//   2. Schedule: which frame-rate lines count for which test. The two after a change are left out.
//   3. Results: one line of a CSV per measured stretch; only lines of the same setup are ever put together.
//   4. Compare: milliseconds a frame saved against "Normal", and whether that stands clear of chance.
//   5. CardTime: the emulator's own card timer (LARP_CARD_TIMES) added up by what was drawn.
#pragma once

#include "diagnose_core.hpp"
#include "shader_groups.hpp"

#include <iterator>
#include <set>

namespace compare
{
    // --- 1. The tests -------------------------------------------------------------------------------
    struct Test
    {
        const char* id;
        const char* name;
        bool live;
    };
    inline constexpr Test kTests[] = {
        { "normal", "Normal (Hleb's settings)", false },
        { "smaller", "Smaller picture", false },
        { "reflex", "NVIDIA Reflex on", false },
        { "farshadows", "Far shadows, 1 frame in 3", false },
        { "detail70", "Simpler distant objects, 70%", false },
        { "detail50", "Simpler distant objects, 50%", false },
        { "together", "Smaller picture + distant objects 70%", false },
        { "best", "Smaller picture + distant objects 70% + no leaf and fence shadows", false },
        { "plain", "None of the three: larger picture, Reflex on, far shadows drawn", false },
        { "farshadows-on", "Far shadows drawn (Hleb leaves them out)", false },
        { "live-normal", "Normal, same sitting", true },
        { "live-trees", "Trees and bushes left out", true },
        { "live-cutshadows", "Shadows of leaves and fences left out", true },
    };
    constexpr int kCount = static_cast<int>(std::size(kTests));
    inline int TestOf(const std::string& id)
    {
        for (int i = 0; i < kCount; ++i)
            if (id == kTests[i].id)
                return i;
        return -1;
    }
    enum : int { kNormal = 0, kSmaller, kReflex, kFarShadows, kDetail70, kDetail50, kTogether, kBest, kPlain, kFarShadowsOn, kLiveNormal, kLiveTrees, kLiveCutShadows };
    constexpr int kRepeats = 3;
    // Measured after all the others: PascalVODKA describes its shaders anew when far shadows are switched (a minute to
    // an hour), so those starts come in one go instead of taking turns with the rest.
    constexpr bool Last(int test) { return test == kPlain || test == kFarShadowsOn; }

    // The programs a live test leaves out. Trees: every program the game draws trees and bushes with (shader_groups.hpp).
    // Shadows: the eleven heavy ones of the pascal-gtx10 pack's list. Fences and leaves share those programs, so one
    // cannot be left out without the other. The emulator checks each draw against the whole list, which takes the
    // processor time: every live test, the normal one too, gets a list of the same length (made-up numbers after the
    // real ones), so only the drawing differs.
    inline constexpr const char* kCutShadowPrograms = "0689ff63c4110813,0f50af1be3633c5d,1da5c48360826443,21bd00836e1dfae5,2eae3bf926b79044,5611868d96681884,"
                                                      "65f77591e75b781c,93b71ecaee341239,99f5de5ca3f68845,f607be37ee4fba77,ff2afa5e9a460ff0";
    inline std::string LiveSkip(int test)
    {
        std::string s;
        int n = 0;
        if (test == kLiveTrees)
            for (const std::uint64_t h : shaders::kTrees)
            {
                char t[20];
                std::snprintf(t, sizeof(t), "%016llx", static_cast<unsigned long long>(h));
                s += (n++ ? "," : "") + std::string(t);
            }
        else if (test == kLiveCutShadows)
            s = kCutShadowPrograms, n = 11;
        else if (test != kLiveNormal)
            return s;
        for (; n < static_cast<int>(std::size(shaders::kTrees)); ++n)
        {
            char t[20];
            std::snprintf(t, sizeof(t), "ffffffffffff%04x", n);
            s += (n ? "," : "") + std::string(t);
        }
        return s;
    }

    // --- 2. What is measured when ---------------------------------------------------------------------
    struct Block
    {
        int test;
        int lines;   // of 5 s, counted
    };
    constexpr int kSettle = 2;   // lines left out after a change

    inline std::vector<Block> PlanOf(int startTest, bool live)
    {
        std::vector<Block> plan{ { startTest, 12 } };
        if (live)
            for (const int t : { kLiveNormal, kLiveTrees, kLiveCutShadows, kLiveCutShadows, kLiveTrees, kLiveNormal, kLiveNormal, kLiveTrees, kLiveCutShadows })
                plan.push_back({ t, 4 });
        return plan;
    }

    struct Result
    {
        std::string setup, date, session, place, test;
        double ms = 0, p95 = diag::kNone, p99 = diag::kNone, draws = 0, gpu = diag::kNone, thread = diag::kNone;
        int lines = 0;
        double fps() const { return ms > 0 ? 1000 / ms : 0; }
    };

    class Schedule
    {
    public:
        explicit Schedule(std::vector<Block> plan) : m_plan(std::move(plan)) {}
        bool Done() const { return m_at >= m_plan.size(); }
        int Test() const { return Done() ? -1 : m_plan[m_at].test; }
        // The key again: the stretch under way is measured anew.
        void Again() { m_in.clear(), m_settle = 0; }
        int BlocksLeft() const { return static_cast<int>(m_plan.size() - std::min(m_at, m_plan.size())); }
        // One frame-rate line. Gives the stretch when it is complete (Test() is then the next one's).
        std::optional<Result> Add(const diag::Window& w)
        {
            if (Done())
                return std::nullopt;
            const diag::Skip skip = diag::SkipOf(w);
            // Menus, loading and shaders being made are no measurement: the stretch waits, and settles again.
            if ((skip != diag::Skip::None && skip != diag::Skip::Capped) || w.m.making >= autoopt::kBuilding || w.m.dropped >= 5)
            {
                m_settle = 0;
                return std::nullopt;
            }
            if (m_settle < kSettle)
            {
                ++m_settle;
                return std::nullopt;
            }
            m_in.push_back(w);
            if (static_cast<int>(m_in.size()) < m_plan[m_at].lines)
                return std::nullopt;
            const auto mean = [&](auto get) {
                double sum = 0;
                int n = 0;
                for (const diag::Window& x : m_in)
                    if (const double v = get(x); diag::Known(v))
                        sum += v, ++n;
                return n ? sum / n : diag::kNone;
            };
            Result r;
            r.test = kTests[m_plan[m_at].test].id;
            r.ms = mean([](const diag::Window& x) { return 1000 / x.m.fps; });
            r.p95 = mean([](const diag::Window& x) { return x.p95; });
            r.p99 = mean([](const diag::Window& x) { return x.p99; });
            r.draws = mean([](const diag::Window& x) { return x.m.draws; });
            r.gpu = mean(diag::GpuOf);
            r.thread = mean([](const diag::Window& x) { return x.threadTop; });
            r.lines = static_cast<int>(m_in.size());
            m_in.clear();
            m_settle = 0;
            ++m_at;
            return r;
        }

    private:
        std::vector<Block> m_plan;
        std::size_t m_at = 0;
        int m_settle = 0;
        std::vector<diag::Window> m_in;
    };

    // --- 3. The results file --------------------------------------------------------------------------
    inline constexpr const char* kHeader = "setup,date,session,place,test,ms_per_frame,fps,frame_ms_p95,frame_ms_p99,draws,gpu_busy,busiest_thread,lines_5s";
    inline std::string ToLine(const Result& r)
    {
        const auto n = [](double v, int d) { return diag::Known(v) ? diag::JsonNumber(v, d) : std::string(); };
        return r.setup + "," + r.date + "," + r.session + "," + r.place + "," + r.test + "," + n(r.ms, 3) + "," + n(r.fps(), 2) + "," + n(r.p95, 1) + "," + n(r.p99, 1) + "," +
               n(r.draws, 0) + "," + n(r.gpu, 1) + "," + n(r.thread, 1) + "," + std::to_string(r.lines);
    }
    inline std::optional<Result> FromLine(std::string line)
    {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
            line.pop_back();
        std::vector<std::string> c(1);
        for (const char ch : line)
            if (ch == ',')
                c.emplace_back();
            else
                c.back() += ch;
        if (c.size() != 13 || TestOf(c[4]) < 0)
            return std::nullopt;
        const auto n = [](const std::string& s) { return s.empty() ? diag::kNone : std::strtod(s.c_str(), nullptr); };
        Result r;
        r.setup = c[0], r.date = c[1], r.session = c[2], r.place = c[3], r.test = c[4];
        r.ms = n(c[5]), r.p95 = n(c[7]), r.p99 = n(c[8]), r.draws = n(c[9]), r.gpu = n(c[10]), r.thread = n(c[11]);
        r.lines = std::atoi(c[12].c_str());
        return r.ms > 0 ? std::optional<Result>(r) : std::nullopt;
    }
    inline std::vector<Result> Of(const std::vector<Result>& all, const std::string& setup, const std::string& place)
    {
        std::vector<Result> v;
        for (const Result& r : all)
            if (r.setup == setup && r.place == place)
                v.push_back(r);
        return v;
    }
    inline int RunsOf(const std::vector<Result>& mine, int test)
    {
        return static_cast<int>(std::count_if(mine.begin(), mine.end(), [&](const Result& r) { return r.test == kTests[test].id; }));
    }
    // The next start's test: a whole round before the next round, so a warm PC or a new shader hits all alike.
    inline int NextOf(const std::vector<Result>& mine, const std::vector<int>& offered)
    {
        for (const bool last : { false, true })
        {
            int best = -1, fewest = kRepeats;
            for (const int t : offered)
                if (const int n = RunsOf(mine, t); Last(t) == last && n < fewest)
                    best = t, fewest = n;
            if (best >= 0)
                return best;
        }
        return -1;
    }
    inline int LeftOf(const std::vector<Result>& mine, const std::vector<int>& offered)
    {
        int left = 0;
        for (const int t : offered)
            left += std::max(0, kRepeats - RunsOf(mine, t));
        return left;
    }

    // --- 4. The comparison ------------------------------------------------------------------------------
    enum class Verdict { TooFew, Unclear, Saves, Costs };
    struct Row
    {
        int test = 0, runs = 0;
        double ms = 0, fps = 0, p99 = diag::kNone, draws = 0;
        double saved = 0, sure = 0;   // ms a frame less than normal, give or take
        Verdict verdict = Verdict::TooFew;
    };
    inline void MeanOf(const std::vector<Result>& mine, int test, int* n, double* mean, double* sd)
    {
        std::vector<double> v;
        for (const Result& r : mine)
            if (r.test == kTests[test].id)
                v.push_back(r.ms);
        *n = static_cast<int>(v.size());
        *mean = *sd = 0;
        for (const double x : v)
            *mean += x / static_cast<double>(v.size());
        for (const double x : v)
            *sd += (x - *mean) * (x - *mean);
        *sd = v.size() > 1 ? std::sqrt(*sd / static_cast<double>(v.size() - 1)) : 0;
    }
    inline std::vector<Row> CompareAll(const std::vector<Result>& mine)
    {
        std::vector<Row> rows;
        for (int t = 0; t < kCount; ++t)
        {
            Row r;
            r.test = t;
            double sd = 0, base = 0, baseSd = 0;
            int baseRuns = 0;
            MeanOf(mine, t, &r.runs, &r.ms, &sd);
            if (!r.runs)
                continue;
            const int against = kTests[t].live ? kLiveNormal : kNormal;
            MeanOf(mine, against, &baseRuns, &base, &baseSd);
            r.fps = 1000 / r.ms;
            double p99 = 0, draws = 0;
            for (const Result& x : mine)
                if (x.test == kTests[t].id)
                    p99 += x.p99 / r.runs, draws += x.draws / r.runs;
            r.p99 = p99, r.draws = draws;
            if (t != against && baseRuns)
            {
                r.saved = base - r.ms;
                // Three runs that agree by luck are not proof: never surer than 1% of a frame, each side.
                const double a = std::max(sd, 0.01 * base), b = std::max(baseSd, 0.01 * base);
                r.sure = 2 * std::sqrt(a * a / r.runs + b * b / baseRuns);
                r.verdict = r.runs < kRepeats || baseRuns < kRepeats ? Verdict::TooFew
                            : std::abs(r.saved) <= r.sure            ? Verdict::Unclear
                            : r.saved > 0                            ? Verdict::Saves
                                                                     : Verdict::Costs;
            }
            rows.push_back(r);
        }
        return rows;
    }

    // --- 5. The card's time by what was drawn --------------------------------------------------------------
    enum Group : int { kTrees, kCutShadows, kShadows, kMirror, kPeople, kDepth, kTrails, kWorld, kOtherDraws, kDispatches, kOther, kGroups };
    inline constexpr const char* kGroupIds[kGroups] = { "trees_and_bushes", "shadows_of_leaves_and_fences", "other_sun_shadows", "mirror_reflections", "people", "depth_pass",
                                                        "tracks_in_the_ground", "buildings_cars_and_objects", "other_draws", "compute_programs", "other_work" };
    inline Group GroupOf(std::uint64_t hash)
    {
        const auto in = [&](const auto& list) { return std::binary_search(std::begin(list), std::end(list), hash); };
        return in(shaders::kTrees) ? kTrees : in(shaders::kCutShadows) ? kCutShadows : in(shaders::kShadows) ? kShadows : in(shaders::kMirror) ? kMirror
               : in(shaders::kPeople) ? kPeople : in(shaders::kDepth) ? kDepth : in(shaders::kTrails) ? kTrails : in(shaders::kWorld) ? kWorld : kOtherDraws;
    }
    // "draws: pixel <hash> + mesh <hash>", "compute <hash>", "layer ...".
    inline Group GroupOfName(const std::string& name)
    {
        if (name.rfind("draws", 0) == 0)
        {
            for (const char* stage : { "mesh ", "vertex " })
                if (const auto at = name.find(stage); at != std::string::npos)
                    if (const Group g = GroupOf(std::strtoull(name.substr(at + std::char_traits<char>::length(stage), 16).c_str(), nullptr, 16)); g != kOtherDraws)
                        return g;
            return kOtherDraws;
        }
        return name.find("compute ") != std::string::npos || name.rfind("dispatches", 0) == 0 ? kDispatches : kOther;
    }

    struct CardTime
    {
        double frames = 0, graphics = 0, compute = 0;   // ms a frame, over `frames`
        double group[kGroups] = {};
        double runs[kGroups] = {};      // times a frame the card came to that group (runs of draws, not single draws)
        double idle = 0, waiting = 0;   // ms a frame: nothing sent yet; sent, but the queue had not begun it
        std::map<std::string, double> program;
        bool known() const { return frames > 0; }
    };
    // "the card's time by what ran (LARP_CARD_TIMES), per frame over 102 frames: graphics queue 41.20 ms in 800
    //  kinds, compute queue 3.10 ms in 20 kinds, 0.0 marks not taken (list full); the heaviest as ms a frame
    //  (stretches a frame, the longest stretch in ms): draws: pixel a + mesh b 1.234 (5.0, 0.321); ...; the draws
    //  of all pipelines by their last stage's program ...".
    inline std::optional<CardTime> ParseCardTime(const std::string& raw)
    {
        const auto at = raw.find("the card's time by what ran (LARP_CARD_TIMES), per frame over ");
        if (at == std::string::npos)
            return std::nullopt;
        CardTime c;
        int kinds = 0;
        if (std::sscanf(raw.c_str() + at, "the card's time by what ran (LARP_CARD_TIMES), per frame over %lf frames: graphics queue %lf ms in %d kinds, compute queue %lf ms", &c.frames, &c.graphics,
                        &kinds, &c.compute) != 4 || c.frames <= 0)
            return std::nullopt;
        static const std::string kFrom = "the longest stretch in ms): ", kTo = "; the draws of all pipelines by";
        auto from = raw.find(kFrom, at);
        if (from == std::string::npos)
            return c;
        from += kFrom.size();
        const std::string list = raw.substr(from, raw.find(kTo, from) == std::string::npos ? std::string::npos : raw.find(kTo, from) - from);
        // Entries end in "(n, n)"; a name may hold "; " of its own, so cut behind the closing bracket.
        for (std::size_t p = 0; p < list.size();)
        {
            auto end = list.find("); ", p);
            const std::string e = list.substr(p, end == std::string::npos ? std::string::npos : end + 1 - p);
            p = end == std::string::npos ? list.size() : end + 3;
            const auto bracket = e.rfind(" (");
            const auto space = bracket == std::string::npos || bracket == 0 ? std::string::npos : e.rfind(' ', bracket - 1);
            if (space == std::string::npos)
                continue;
            const std::string name = e.substr(0, space);
            const double ms = std::strtod(e.c_str() + space, nullptr);
            // Time between lists is the card idle or waiting, not work.
            if (name.rfind("between lists", 0) == 0)
            {
                if (name == "between lists: a submission not yet sent")
                    c.idle += ms;
                else if (name == "between lists: a submission sent and not begun")
                    c.waiting += ms;
                continue;
            }
            const Group g = GroupOfName(name);
            c.group[g] += ms;
            c.runs[g] += std::strtod(e.c_str() + bracket + 2, nullptr);
            c.program[name] += ms;
        }
        return c;
    }
    inline void AddCardTime(CardTime& sum, const CardTime& one)
    {
        const double all = sum.frames + one.frames;
        if (all <= 0)
            return;
        const auto mean = [&](double a, double b) { return (a * sum.frames + b * one.frames) / all; };
        sum.graphics = mean(sum.graphics, one.graphics);
        sum.compute = mean(sum.compute, one.compute);
        for (int i = 0; i < kGroups; ++i)
            sum.group[i] = mean(sum.group[i], one.group[i]), sum.runs[i] = mean(sum.runs[i], one.runs[i]);
        sum.idle = mean(sum.idle, one.idle);
        sum.waiting = mean(sum.waiting, one.waiting);
        for (auto& [name, ms] : sum.program)
            ms = mean(ms, 0);
        for (const auto& [name, ms] : one.program)
            sum.program[name] += ms * one.frames / all;
        sum.frames = all;
    }
    // "the card's work (LARP_CARD_TIMES), per frame over 102 frames: 9000000 vertex programs, 3000000 triangles sent,
    //  1200000 triangles drawn, 8000000 pixel programs" (our own PascalVODKA build only).
    struct CardWork
    {
        double frames = 0, vertices = 0, sent = 0, drawn = 0, pixels = 0;
        bool known() const { return frames > 0; }
    };
    inline std::optional<CardWork> ParseCardWork(const std::string& raw)
    {
        static const char* const kLine = "the card's work (LARP_CARD_TIMES), per frame over ";
        const auto at = raw.find(kLine);
        CardWork w;
        if (at == std::string::npos || std::sscanf(raw.c_str() + at + std::char_traits<char>::length(kLine), "%lf frames: %lf vertex programs, %lf triangles sent, %lf triangles drawn, %lf pixel programs", &w.frames,
                                                   &w.vertices, &w.sent, &w.drawn, &w.pixels) != 5 || w.frames <= 0)
            return std::nullopt;
        return w;
    }
    inline void AddCardWork(CardWork& sum, const CardWork& one)
    {
        const double all = sum.frames + one.frames;
        if (all <= 0)
            return;
        for (double CardWork::*v : { &CardWork::vertices, &CardWork::sent, &CardWork::drawn, &CardWork::pixels })
            sum.*v = (sum.*v * sum.frames + one.*v * one.frames) / all;
        sum.frames = all;
    }
    inline std::string CardWorkJson(const CardWork& w, const std::string& indent)
    {
        if (!w.known())
            return "null";
        return diag::JsonObject({ { "vertex_programs", diag::JsonNumber(w.vertices, 0) }, { "triangles_sent", diag::JsonNumber(w.sent, 0) }, { "triangles_drawn", diag::JsonNumber(w.drawn, 0) },
                                  { "pixel_programs", diag::JsonNumber(w.pixels, 0) }, { "vertex_programs_per_drawn_triangle", diag::JsonNumber(w.drawn > 0 ? w.vertices / w.drawn : diag::kNone, 2) } }, indent);
    }

    // "the title's frame in the layer (LARP_CARD_TIMES), per frame over 100 frames: its calls as ms inside (calls a
    //  frame, the longest in ms): draws 4.20 (6000.0, 0.31); ...; of the waits for a frame event 1.0 a frame slept,
    //  12.00 ms; from the title's signal ...": how long the game's own threads (all of them added up) stand in the
    // emulator. The rest of a busy game thread is the game's own code, which no emulator makes faster.
    struct LayerCalls
    {
        double frames = 0, slept = 0;
        std::map<std::string, std::pair<double, double>> call;   // ms, times a frame
        bool known() const { return frames > 0; }
    };
    inline std::optional<LayerCalls> ParseLayerCalls(const std::string& raw)
    {
        static const std::string kLine = "the title's frame in the layer (LARP_CARD_TIMES), per frame over ", kFrom = "the longest in ms): ", kTo = "; of the waits for a frame event ";
        const auto at = raw.find(kLine), from = raw.find(kFrom, at == std::string::npos ? 0 : at), to = raw.find(kTo, from == std::string::npos ? 0 : from);
        LayerCalls l;
        if (at == std::string::npos || from == std::string::npos || to == std::string::npos || (l.frames = std::strtod(raw.c_str() + at + kLine.size(), nullptr)) <= 0)
            return std::nullopt;
        for (std::size_t p = from + kFrom.size(); p < to;)
        {
            const auto end = std::min(raw.find("); ", p), to);
            const std::string e = raw.substr(p, end - p);
            p = end + 3;
            const auto bracket = e.rfind(" (");
            const auto space = bracket == std::string::npos || bracket == 0 ? std::string::npos : e.rfind(' ', bracket - 1);
            if (space != std::string::npos)
                l.call[e.substr(0, space)] = { std::strtod(e.c_str() + space, nullptr), std::strtod(e.c_str() + bracket + 2, nullptr) };
        }
        double times = 0;
        std::sscanf(raw.c_str() + to + kTo.size(), "%lf a frame slept, %lf ms", &times, &l.slept);
        return l;
    }
    inline void AddLayerCalls(LayerCalls& sum, const LayerCalls& one)
    {
        const double all = sum.frames + one.frames;
        if (all <= 0)
            return;
        for (auto& [name, v] : sum.call)
            v.first *= sum.frames / all, v.second *= sum.frames / all;
        for (const auto& [name, v] : one.call)
            sum.call[name].first += v.first * one.frames / all, sum.call[name].second += v.second * one.frames / all;
        sum.slept = (sum.slept * sum.frames + one.slept * one.frames) / all;
        sum.frames = all;
    }
    inline std::string LayerCallsJson(const LayerCalls& l, const std::string& indent)
    {
        if (!l.known())
            return "null";
        std::vector<std::pair<std::string, std::pair<double, double>>> v(l.call.begin(), l.call.end());
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.first > b.second.first; });
        diag::Fields f, n;
        double all = 0;
        for (const auto& [name, c] : v)
            f.push_back({ name, diag::JsonNumber(c.first, 2) }), n.push_back({ name, diag::JsonNumber(c.second, 1) }), all += c.first;
        return diag::JsonObject({ { "all_calls_all_game_threads", diag::JsonNumber(all, 2) }, { "asleep_waiting_for_a_frame", diag::JsonNumber(l.slept, 2) }, { "ms_by_call", diag::JsonObject(f, indent + "  ") },
                                  { "times_a_frame", diag::JsonObject(n, indent + "  ") } }, indent);
    }

    inline std::string CardTimeJson(const CardTime& c, const std::string& indent)
    {
        if (!c.known())
            return "null";
        diag::Fields groups, runs, top;
        for (int i = 0; i < kGroups; ++i)
            groups.push_back({ kGroupIds[i], diag::JsonNumber(c.group[i], 3) }), runs.push_back({ kGroupIds[i], diag::JsonNumber(c.runs[i], 1) });
        std::vector<std::pair<std::string, double>> v(c.program.begin(), c.program.end());
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        for (std::size_t i = 0; i < v.size() && i < 60; ++i)
            top.push_back({ v[i].first, diag::JsonNumber(v[i].second, 3) });
        return diag::JsonObject({ { "frames_timed", diag::JsonNumber(c.frames, 0) }, { "graphics_queue", diag::JsonNumber(c.graphics, 3) }, { "compute_queue", diag::JsonNumber(c.compute, 3) },
                                  { "idle_nothing_sent_yet", diag::JsonNumber(c.idle, 3) }, { "sent_but_waiting_in_the_queue", diag::JsonNumber(c.waiting, 3) },
                                  { "by_what_was_drawn", diag::JsonObject(groups, indent + "  ") }, { "runs_of_draws_a_frame", diag::JsonObject(runs, indent + "  ") }, { "heaviest_programs", diag::JsonObject(top, indent + "  ") } }, indent);
    }

    // The converter's own count of draws by path (proxy.cpp ClsLog), since the start of the game:
    // "  kind 0863: pixel shader, ...: 1200 / 0 / 35 / 0" (one step direct, indirect, two steps direct, indirect).
    struct Paths
    {
        double oneStep = 0, twoStep = 0;
        double share() const { return oneStep + twoStep > 0 ? 100 * oneStep / (oneStep + twoStep) : diag::kNone; }
    };
    class PathCounter
    {
    public:
        void Add(const std::string& raw)
        {
            if (raw.find("mesh draws by kind of pipeline since the start") != std::string::npos)
            {
                now = {};   // each report counts from the start of the game
                return;
            }
            const auto at = raw.find("  kind "), slash = raw.rfind(": ");
            unsigned long long a = 0, b = 0, c = 0, d = 0;
            if (at == std::string::npos || slash == std::string::npos || std::sscanf(raw.c_str() + slash, ": %llu / %llu / %llu / %llu", &a, &b, &c, &d) != 4)
                return;
            now.oneStep += static_cast<double>(a + b);
            now.twoStep += static_cast<double>(c + d);
        }
        Paths now;
    };

    // The converter timer's heaviest pipelines, "gpuprof:  1.   12.3 ms/s  4.5%     120 calls/s     9.9 us/call  mesh
    // <id> <id> (..)", by whether a one-step version of that mesh shader is in its cache: the card's time by path.
    struct PathTime
    {
        double oneStep = 0, twoStep = 0;   // ms of card time per second, added up over the reports
        double share() const { return oneStep + twoStep > 0 ? 100 * oneStep / (oneStep + twoStep) : diag::kNone; }
    };
    inline bool ParsePipelineTime(const std::string& raw, double* msPerSecond, std::string* pair)
    {
        const auto at = raw.find("gpuprof: "), name = raw.find(" us/call  mesh ");
        int place = 0;
        if (at == std::string::npos || name == std::string::npos || std::sscanf(raw.c_str() + at, "gpuprof: %d. %lf ms/s", &place, msPerSecond) != 2)
            return false;
        char ms[20] = "", ps[20] = "";
        const int n = std::sscanf(raw.c_str() + name + std::char_traits<char>::length(" us/call  mesh "), "%16[0-9a-f] %16[0-9a-f]", ms, ps);
        *pair = std::string(ms) + "_" + (n == 2 ? ps : "none");
        return n >= 1 && std::char_traits<char>::length(ms) == 16;
    }
}
