    // --- Comparison test (compare_core.hpp): what each change is worth at one spot ----------------------
    // Settings > Performance > Comparison test. While it is on, each start gives the game the next test's setting
    // and nothing else; the player goes to the same spot, stands still and presses Home. Hleb beeps once, measures
    // a minute (PascalVODKA's first start: five, leaving trees and leaf shadows out in turns while the game runs)
    // and beeps three times when the game can be closed. Auto-optimize does not learn from these sessions, and
    // settings.ini is put back as it was afterwards. Results: Content\logs\diagnostics\compare-<emulator>.csv/.txt.
    fs::path LogsDir();   // logs.inc

    bool g_compare = false;                // launcher.ini compare=
    bool g_compareCity = false;            // launcher.ini compare_place=: results are kept apart by place
    int g_timer = 0;                       // launcher.ini converter_timer=: 1 the card's work, 2 the GTX 10 converter
    bool g_timedOnce = false;              // this session has the card's timer on by Hleb's own choice (diagrun::TimeThisOne)
    int g_test = -1;                       // the test of the game being run, -1: none

    namespace comparing
    {
        fs::path Results(const std::wstring& rt) { return LogsDir() / L"diagnostics" / (L"compare-" + rt + L".csv"); }
        fs::path Report(const std::wstring& rt) { return LogsDir() / L"diagnostics" / (L"compare-" + rt + L".txt"); }
        std::string Place() { return g_compareCity ? "city" : "trees"; }
        bool IsVodka() { return _wcsicmp(RunnerPath().filename().wstring().c_str(), L"vodka.exe") == 0; }
        fs::path LiveFile() { return g_content / L"runtimes" / ActiveRuntime() / L"ambient-live.txt"; }

        // What must be the same for two results to be compared, as a short number: the emulator's file, the driver,
        // the card, the output size and Auto's own step. A change starts a new comparison; the old lines stay.
        std::string Setup()
        {
            LoadAutoState();
            std::error_code ec;
            std::ostringstream o;
            o << Narrow(ActiveRuntime()) << '|' << fs::file_size(RunnerPath(), ec) << '|' << Narrow(g_hwDriver) << '|' << g_hw.gpu << '|' << g_hw.screenW << 'x' << g_hw.screenH << '|' << g_opt.rung << '|' << g_opt.extra
              << '|' << g_opt.memStep << '|' << (GetEnvironmentVariableW(L"HLEB_PRETEND_GPU", nullptr, 0) > 0) << '|' << (OnMeshEmulation() ? 1 : 0);
            std::uint64_t h = 1469598103934665603ull;
            for (const char ch : o.str())
                h = (h ^ static_cast<unsigned char>(ch)) * 1099511628211ull;
            char s[20];
            std::snprintf(s, sizeof(s), "%016llx", static_cast<unsigned long long>(h));
            return s;
        }

        std::vector<compare::Result> Read(const std::wstring& rt)
        {
            std::vector<compare::Result> all;
            std::ifstream in(Results(rt), std::ios::binary);
            for (std::string line; std::getline(in, line);)
                if (auto r = compare::FromLine(line))
                    all.push_back(std::move(*r));
            return compare::Of(all, Setup(), Place());
        }

        bool CanLeaveOut()
        {
            std::error_code ec;
            return OnMeshEmulation() && IsVodka() && fs::exists(LiveFile(), ec);
        }

        // The tests this emulator and card can do, each a setting of its own.
        std::vector<int> Offered()
        {
            LoadAutoState();
            std::vector<int> v{ compare::kNormal };
            const bool smaller = g_opt.rung > 0 && autoopt::kLadder[static_cast<std::size_t>(g_opt.rung - 1)].seriesS == autoopt::kLadder[static_cast<std::size_t>(g_opt.rung)].seriesS;
            if (smaller)
                v.push_back(compare::kSmaller);
            if (g_hw.vendor == autoopt::kNvidia)
                v.push_back(compare::kReflex);
            if (IsVodka())
            {
                if (OnMeshEmulation())
                    v.push_back(compare::kFarShadows);
                v.push_back(compare::kDetail70);
                v.push_back(compare::kDetail50);
                if (smaller)
                    v.push_back(compare::kTogether);
                if (smaller && CanLeaveOut())
                    v.push_back(compare::kBest);
                if (OnMeshEmulation())
                {
                    v.push_back(compare::kPlain);
                    v.push_back(compare::kFarShadowsOn);
                }
            }
            return v;
        }

        // --- The programs left out while the game runs: two lines at the end of the emulator's own live file, which
        // it reads again within half a second. Only those two lines are ever taken away.
        const std::string kMark = "# Hleb comparison test\n";
        void LeaveOut(const std::string& hashes)
        {
            const fs::path file = LiveFile();
            std::error_code ec;
            if (!fs::exists(file, ec))
                return;
            std::string text;
            {
                std::ifstream in(file, std::ios::binary);
                text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }
            const std::string before = text;
            if (const auto at = text.find(kMark); at != std::string::npos)
            {
                text.resize(at);
                if (text.size() > 1 && text.compare(text.size() - 2, 2, "\n\n") == 0)
                    text.pop_back();   // the line end added below
            }
            if (!hashes.empty())
                text += (text.empty() || text.back() == '\n' ? "\n" : "\n\n") + kMark + "skip=" + hashes + "\n";
            if (text != before)
                WriteWhole(file, text);
        }
        // --- settings.ini as it was before a test ---
        fs::path Kept(const wchar_t* name) { return ConfigFile((std::wstring(L"before-test-") + name).c_str()); }
        void PutBack()
        {
            std::error_code ec;
            if (fs::exists(Kept(L"settings.ini"), ec) && fs::copy_file(Kept(L"settings.ini"), SettingsFile(), fs::copy_options::overwrite_existing, ec))
                fs::remove(Kept(L"settings.ini"), ec);
            if (fs::exists(Kept(L"auto-wrote.ini"), ec) && fs::copy_file(Kept(L"auto-wrote.ini"), AutoWroteFile(), fs::copy_options::overwrite_existing, ec))
                fs::remove(Kept(L"auto-wrote.ini"), ec);
            LeaveOut("");
        }

        // Before a start: what a test that ended badly left is put back, and the next test chosen.
        void Choose()
        {
            PutBack();
            g_test = -1;
            if (!g_compare || !g_auto)
                return;
            g_test = compare::NextOf(Read(ActiveRuntime()), Offered());
        }

        // The test's own setting, after everything else (later ones win).
        void Variables(std::vector<std::wstring>& vars)
        {
            if (g_test < 0)
                return;
            std::error_code ec;
            if (fs::exists(SettingsFile(), ec))
            {
                fs::copy_file(SettingsFile(), Kept(L"settings.ini"), fs::copy_options::overwrite_existing, ec);
                if (fs::exists(AutoWroteFile(), ec))
                    fs::copy_file(AutoWroteFile(), Kept(L"auto-wrote.ini"), fs::copy_options::overwrite_existing, ec);
                // A file an older emulator wrote lacks the newer keys; as variables they would make every shader
                // description anew (KeysPipelinesOnVariables).
                if (IsVodka())
                {
                    std::string text;
                    {
                        std::ifstream in(SettingsFile(), std::ios::binary);
                        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                    }
                    const auto at = text.find("\ntexture_detail");
                    const auto end = at == std::string::npos ? at : text.find('\n', at + 1);
                    if (end != std::string::npos)
                    {
                        std::string add;
                        for (const char* key : { "draw_scale", "far_shadows" })
                            if (SettingsIniValue(SettingsFile(), key).empty())
                                add += std::string(key) + " = default\n";
                        if (!add.empty())
                            WriteWhole(SettingsFile(), text.insert(end + 1, add));
                    }
                }
            }
            vars.push_back(L"LARP_FRAME_GENERATION=off");
            vars.push_back(L"LARP_FRAME_RATE=60");
            if (g_test == compare::kSmaller || g_test == compare::kTogether || g_test == compare::kBest)
                vars.push_back(L"LARP_UPSCALER_SCALE=" + Widen(autoopt::kLadder[static_cast<std::size_t>(std::max(0, g_opt.rung - 1))].scale));
            if (g_test == compare::kPlain && g_opt.rung < autoopt::kTop && autoopt::kLadder[static_cast<std::size_t>(g_opt.rung + 1)].seriesS == autoopt::kLadder[static_cast<std::size_t>(g_opt.rung)].seriesS)
                vars.push_back(L"LARP_UPSCALER_SCALE=" + Widen(autoopt::kLadder[static_cast<std::size_t>(g_opt.rung + 1)].scale));
            if (g_test == compare::kPlain || g_test == compare::kFarShadowsOn)
                vars.push_back(L"LARP_SKIP_SHADOW_MESH=off");
            if (g_test == compare::kBest)
                LeaveOut(compare::kCutShadowPrograms);
            if (g_test == compare::kReflex || g_test == compare::kPlain)
                vars.push_back(L"LARP_REFLEX=on");
            if (g_test == compare::kFarShadows)
                vars.push_back(L"LARP_SHADOW_FAR_EVERY=3");
            if (g_test == compare::kDetail70 || g_test == compare::kTogether || g_test == compare::kBest)
                vars.push_back(L"LARP_DRAW_SCALE=0.7");
            if (g_test == compare::kDetail50)
                vars.push_back(L"LARP_DRAW_SCALE=0.5");
        }

        std::string Number(double v, int d) { return diag::Known(v) ? diag::JsonNumber(v, d) : "?"; }
        std::string VerdictText(const compare::Row& r)
        {
            switch (r.verdict)
            {
            case compare::Verdict::Saves: return "saves " + Number(r.saved, 1) + " ms a frame (give or take " + Number(r.sure, 1) + ")";
            case compare::Verdict::Costs: return "costs " + Number(-r.saved, 1) + " ms a frame (give or take " + Number(r.sure, 1) + ")";
            case compare::Verdict::Unclear: return "no clear difference (" + Number(r.saved, 1) + " ms, give or take " + Number(r.sure, 1) + ")";
            default: return r.test == compare::kNormal || r.test == compare::kLiveNormal ? "what the others are held against" : "needs 3 runs of each";
            }
        }
        void WriteReport(const std::wstring& rt)
        {
            std::ostringstream o;
            o << "Comparison test, " << Narrow(rt) << ", place: " << Place() << ", setup " << Setup() << "\r\n30 FPS needs 33.3 ms a frame. Real frames, no frame generation.\r\n\r\n";
            for (const compare::Row& r : compare::CompareAll(Read(rt)))
                o << compare::kTests[r.test].name << ": " << Number(r.fps, 1) << " FPS, " << Number(r.ms, 1) << " ms, slowest 1% " << Number(r.p99, 0) << " ms, " << Number(r.draws, 0) << " draws, " << r.runs
                  << (r.runs == 1 ? " run: " : " runs: ") << VerdictText(r) << "\r\n";
            o << "\r\n\"None of the three\" against \"Normal\" is what Hleb's settings are worth together: smaller picture, Reflex off, far shadows left out.\r\n"
                 "The programs that draw the shadows of leaves draw those of fences too; the two cannot be told apart.\r\n"
                 "Reflex is there to shorten the delay between the key and the picture. That delay is not measured here.\r\n";
            WriteWhole(Report(rt), o.str());
        }
        void Save(const std::wstring& rt, const compare::Result& r)
        {
            std::error_code ec;
            const bool first = !fs::exists(Results(rt), ec);
            std::ofstream out(Results(rt), std::ios::binary | std::ios::app);
            if (first)
                out << compare::kHeader << "\r\n";
            out << compare::ToLine(r) << "\r\n";
        }

        // --- Settings > Performance ---
        const wchar_t* TestName(int t)
        {
            switch (t)
            {
            case compare::kNormal: return T(L"Normal", L"Normal");
            case compare::kSmaller: return T(L"Smaller picture", L"Image plus petite");
            case compare::kReflex: return T(L"NVIDIA Reflex on", L"NVIDIA Reflex activé");
            case compare::kFarShadows: return T(L"Far shadows, 1 frame in 3", L"Ombres lointaines, 1 image sur 3");
            case compare::kDetail70: return T(L"Simpler distant objects (70%)", L"Objets lointains simplifiés (70 %)");
            case compare::kDetail50: return T(L"Simpler distant objects (50%)", L"Objets lointains simplifiés (50 %)");
            case compare::kTogether: return T(L"Smaller picture + distant 70%", L"Image plus petite + lointain 70 %");
            case compare::kBest: return T(L"Best together", L"Le mieux ensemble");
            case compare::kPlain: return T(L"Nothing changed", L"Rien de changé");
            case compare::kFarShadowsOn: return T(L"Far shadows drawn", L"Ombres lointaines dessinées");
            case compare::kLiveNormal: return T(L"Normal, same sitting", L"Normal, même session");
            case compare::kLiveTrees: return T(L"Without trees and bushes", L"Sans arbres ni buissons");
            default: return T(L"Without leaf and fence shadows", L"Sans ombres de feuilles et grilles");
            }
        }
        std::wstring Value()
        {
            if (!g_compare)
                return T(L"Off", L"Désactivé");
            const std::vector<int> offered = Offered();
            const int all = static_cast<int>(offered.size()) * compare::kRepeats, left = compare::LeftOf(Read(ActiveRuntime()), offered);
            return std::to_wstring(all - left) + L" / " + std::to_wstring(all);
        }
        std::wstring About()
        {
            std::wstring s = T(L"Measures what each change is worth at one spot. Each start tests one thing. Go to the same spot, stand still and press Home. One beep: measuring. Three beeps: close the game and start the next one.",
                               L"Mesure ce que vaut chaque changement à un même endroit. Chaque lancement teste une chose. Allez au même endroit, ne bougez plus et appuyez sur Début (Home). Un bip : mesure. Trois bips : fermez le jeu et lancez le suivant.");
            if (!g_auto)
                return s + L"\n\n" + T(L"Needs Auto-optimize on.", L"Nécessite l'optimisation auto.");
            const std::vector<compare::Result> mine = Read(ActiveRuntime());
            if (g_compare)
            {
                const std::vector<int> offered = Offered();
                const int next = compare::NextOf(mine, offered);
                s += std::wstring(L"\n\n") + (next < 0 ? std::wstring(T(L"All done.", L"Terminé.")) : T(L"Next: ", L"Prochain : ") + std::wstring(TestName(next)) + L" (" + std::to_wstring(compare::LeftOf(mine, offered)) + T(L" left)", L" restants)"));
                if (next >= 0 && compare::Last(next))
                    s += std::wstring(L"\n") + T(L"This start can take much longer to load.", L"Ce lancement peut être bien plus long à charger.");
            }
            for (const compare::Row& r : compare::CompareAll(mine))
            {
                s += L"\n" + std::wstring(TestName(r.test)) + L": " + Widen(Number(r.fps, 1)) + L" FPS";
                if (r.verdict == compare::Verdict::Saves || r.verdict == compare::Verdict::Costs)
                    s += std::wstring(r.saved > 0 ? L", -" : L", +") + Widen(Number(std::abs(r.saved), 1)) + L" ms";
                else if (r.verdict == compare::Verdict::Unclear)
                    s += std::wstring(L", ") + T(L"no clear difference", L"pas de différence nette");
            }
            return s;
        }
    }

    // Sessions that say nothing of the settings Auto chose: it does not learn from them.
    bool CardTimed() { return (g_timer == 1 || (g_timer == 0 && g_timedOnce)) && g_test < 0; }
    bool ConverterTimed() { return g_timer == 2 && g_test < 0 && IsMeshEmulatingRuntime(ActiveRuntime()); }
    bool NotForAuto() { return g_test >= 0 || CardTimed() || ConverterTimed(); }
