    // --- Logs (Settings > Logs) and the watch kept on a running game ----------------------------
    // Each start writes one log: the full one (Logs or Debug on), else only the frame-rate lines and errors.
    // When the game closes, one line goes into Content\logs\sessions.csv (emulator, minutes, FPS, exit code,
    // last error); a crashed session's log is kept aside. "Save a report" zips all of it for a bug report.
    // "Copy logs" puts the newest of it on the clipboard, for a chat.
    bool Launch();   // launcher.cpp

    fs::path LogsDir() { return g_content / L"logs"; }
    fs::path SessionsFile() { return LogsDir() / L"sessions.csv"; }
    // The log this start writes. Auto off: a file of its own, so Auto never learns from settings it did not choose.
    fs::path SessionLogFile()
    {
        if (g_logs || g_debug)
            return LogsDir() / RunLogName();
        return g_auto && !NotForAuto() ? PerfLogFile() : LogsDir() / (L"play-" + ActiveRuntime() + L".log");
    }

    std::string TailOf(const fs::path& p, std::uintmax_t most)
    {
        std::ifstream in(p, std::ios::binary | std::ios::ate);
        if (!in)
            return {};
        const std::uintmax_t size = static_cast<std::uintmax_t>(in.tellg());
        in.seekg(static_cast<std::streamoff>(size > most ? size - most : 0));
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    // The folders in dir whose name starts with `head`, oldest first; all but the last `keep` deleted.
    void KeepNewest(const fs::path& dir, const std::wstring& head, std::size_t keep)
    {
        std::error_code ec;
        std::vector<fs::path> all;
        for (const auto& e : fs::directory_iterator(dir, ec))
            if (e.path().filename().wstring().rfind(head, 0) == 0)
                all.push_back(e.path());
        std::sort(all.begin(), all.end());   // the names carry the date
        for (std::size_t i = 0; i + keep < all.size(); ++i)
            fs::remove_all(all[i], ec);
    }

    fs::file_time_type NewestFile(const fs::path& dir)
    {
        std::error_code ec;
        fs::file_time_type newest{};
        bool any = false;
        for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        {
            std::error_code e2;
            if (it->is_regular_file(e2))
                if (const auto t = fs::last_write_time(it->path(), e2); !e2 && (!any || t > newest))
                    newest = t, any = true;
        }
        return newest;
    }

    // Before each start: saves and storage copied to Content\save-backups\<date>, the last 5 kept. Not when
    // nothing was saved since the last copy, so starts that fail never push a good one out.
    void BackupSaves()
    {
        std::error_code ec;
        const fs::path saves = SavesDir(), root = g_content / L"save-backups";
        if (!fs::exists(saves, ec) || fs::is_empty(saves, ec))
            return;
        fs::path last;
        for (const auto& e : fs::directory_iterator(root, ec))
            if (e.path().filename().wstring().rfind(L"20", 0) == 0 && e.path() > last)
                last = e.path();
        if (!last.empty() && NewestFile(last / L"saves") == NewestFile(saves))
            return;
        // Copied under another name first: a half copy never counts as one of the five.
        const fs::path to = root / DateText(true), part = root / L"copying";
        fs::remove_all(part, ec);
        fs::create_directories(part, ec);
        fs::copy(saves, part / L"saves", fs::copy_options::recursive, ec);
        bool ok = !ec;
        if (const fs::path storage = saves.parent_path() / L"storage"; ok && fs::exists(storage, ec))
        {
            fs::copy(storage, part / L"storage", fs::copy_options::recursive, ec);
            ok = !ec;
        }
        if (ok)
        {
            fs::rename(part, to, ec);
            ok = !ec;
        }
        if (!ok)
            fs::remove_all(part, ec);
        LayerLog(ok ? L"saves backed up: " + to.filename().wstring() : std::wstring(L"saves NOT backed up"));
        if (ok)
            KeepNewest(root, L"20", 5);
    }

    std::string CsvField(std::string s)
    {
        for (char& c : s)
            if (c == '"' || c == '\r' || c == '\n')
                c = c == '"' ? '\'' : ' ';
        return "\"" + s + "\"";
    }

    struct GameEnd
    {
        bool crashed = false, memory = false, frozen = false;
        std::wstring code;    // 0xC0000005, or decimal
        std::string error;    // the emulator's own last error line
    };

    // The session that just ended, from its log and exit code.
    GameEnd RecordSession(const fs::path& log, DWORD code, double minutes)
    {
        GameEnd end;
        std::vector<autoopt::Interval> lines;
        bool memory = false;
        {
            std::ifstream in(log, std::ios::binary);
            std::deque<std::string> tail;
            for (std::string line; std::getline(in, line);)
            {
                // The emulator writes every thread's stack when the game has stopped drawing; a rate line after
                // that: it went on.
                if (line.rfind("larp: stacks of", 0) == 0)
                    end.frozen = true;
                if (const auto v = autoopt::ParseMeterLine(line))
                {
                    lines.push_back(*v);
                    end.frozen = false;
                }
                tail.push_back(std::move(line));
                if (tail.size() > autoopt::kTailLines)
                    tail.pop_front();
            }
            for (const std::string& raw : tail)
            {
                memory = memory || autoopt::IsMemoryCrashLine(raw);
                const std::string line = autoopt::StripAnsi(raw);
                for (const char* mark : { "Error: ", "panicked at", "device removed", "unhandled exception" })
                    if (line.find(mark) != std::string::npos)
                        end.error = Narrow(Trim(Widen(line.substr(0, 300))));
            }
        }
        end.memory = memory;
        const autoopt::Session s = autoopt::Summarize(lines, memory);
        wchar_t b[32];
        swprintf_s(b, code >= 0x80000000 ? L"0x%08X" : L"%u", code);
        end.code = b;
        // 0x887A0005 (the graphics device lost) and 0xC... (Windows' own); 3: abort(), with nothing in the log.
        end.crashed = code >= 0x80000000 || code == 3 || (code != 0 && code != 199 && !end.error.empty());
        std::error_code ec;
        fs::create_directories(LogsDir(), ec);
        const bool fresh = !fs::exists(SessionsFile(), ec);
        std::ofstream out(SessionsFile(), std::ios::app | std::ios::binary);
        if (fresh)
            out << "date,emulator,gpu,auto,minutes,typical_fps,slow_fps,exit_code,crashed,last_error\r\n";
        char num[96];
        sprintf_s(num, "%.1f,%.1f,%.1f", minutes, s.medianFps, s.lowFps);
        out << Narrow(DateText(false)) << "," << CsvField(Narrow(ActiveRuntime())) << "," << CsvField(g_hw.gpu) << "," << (g_auto ? "on" : "off") << ","
            << num << "," << Narrow(end.code) << "," << (end.crashed ? "yes" : "no") << "," << CsvField(end.error) << "\r\n";
        LayerLog(L"game ended, exit code " + end.code);
        if (end.crashed)
        {
            std::ofstream(LogsDir() / (L"crash-" + DateText(true) + L"-" + ActiveRuntime() + L".log"), std::ios::binary) << TailOf(log, 2 << 20);
            KeepNewest(LogsDir(), L"crash-", 10);
        }
        return end;
    }

    // The last sessions, newest first, for the Logs tab.
    std::wstring RecentSessions()
    {
        std::istringstream in(TailOf(SessionsFile(), 16 << 10));
        std::deque<std::string> last;
        for (std::string line; std::getline(in, line);)
            if (line.rfind("20", 0) == 0)
            {
                last.push_front(line);
                if (last.size() > 6)
                    last.pop_back();
            }
        if (last.empty())
            return T(L"No game played yet with this version.", L"Aucune partie jouée avec cette version.");
        std::wstring s;
        for (const std::string& line : last)
        {
            std::vector<std::string> f(1);
            bool quoted = false;
            for (char c : line)
                if (c == '"')
                    quoted = !quoted;
                else if (c == ',' && !quoted)
                    f.emplace_back();
                else if (c != '\r')
                    f.back() += c;
            if (f.size() < 10)
                continue;
            s += Widen(f[0]) + L"  " + Widen(f[1]) + L"  " + Widen(f[4]) + L" min  ";
            s += f[5] == "0.0" ? std::wstring(T(L"no FPS measured", L"FPS non mesurés")) : Widen(f[5]) + L" FPS (" + Widen(f[6]) + T(L" slow)", L" lent)");
            if (f[8] == "yes")
                s += T(L"  CRASHED ", L"  PLANTÉ ") + Widen(f[7]);
            s += L"\n";
        }
        return s;
    }

    // The text without the Windows user name in its paths.
    std::string WithoutUser(std::string text)
    {
        // The user's folder name, whichever way a log writes the path (any case, \, \\ or /, and /home under Wine).
        std::vector<std::string> users;
        for (const wchar_t* var : { L"USERPROFILE", L"USERNAME" })
            if (wchar_t u[512]{}; GetEnvironmentVariableW(var, u, 512))
                if (const std::string name = Narrow(fs::path(u).filename().wstring()); !name.empty())
                    users.push_back(name);
        const auto lower = [](std::string t) {
            for (char& c : t)
                c = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
            return t;
        };
        for (const std::string& user : users)
            for (const char* head : { "\\users\\", "\\\\users\\\\", "/users/", "/home/", "\\home\\", "\\\\home\\\\" })
            {
                const std::string find = head + lower(user);
                std::string low = lower(text);
                for (std::size_t p = 0; (p = low.find(find, p)) != std::string::npos;)
                {
                    const std::size_t at = p + strlen(head), end = at + user.size();
                    if (end < low.size() && (std::isalnum(static_cast<unsigned char>(low[end])) || low[end] == '_'))
                    {
                        p = end;   // a longer name
                        continue;
                    }
                    text.replace(at, user.size(), "USER");
                    low.replace(at, user.size(), "user");
                    p = at + 4;
                }
            }
        return text;
    }

    // This PC, the emulator and the last sessions: the top of a report.
    std::wstring PcSummary()
    {
        ProbeHardware();
        std::wstring s = L"Hleb Launcher " + std::wstring(kVersion) + L"\r\n" + DateText(false) + L"\r\n\r\nGPU: " + Widen(g_hw.gpu) + L", " + std::to_wstring(g_hw.vramMB) +
                         L" MB, driver " + g_hwDriver + L"\r\nCPU: " + CpuName() + L"\r\nRAM: " + std::to_wstring(g_hw.ramMB) + L" MB\r\nScreen: " +
                         std::to_wstring(g_hw.screenW) + L"x" + std::to_wstring(g_hw.screenH) + L", " + std::to_wstring(g_hw.refreshHz) + L" Hz\r\nOS: " + WindowsVersion() +
                         (OnWine() ? L" (Wine)" : L"") + L"\r\n\r\nEmulator: " + ActiveRuntime() + L"\r\nInstalled: ";
        for (const std::wstring& r : Runtimes())
            s += r + L"  ";
        s += std::wstring(L"\r\nAuto-optimize: ") + (g_auto ? L"on" : L"off") + L"\r\nMode: " + (g_seriesS ? L"Series S" : L"Series X") + L"\r\n\r\nLast sessions:\r\n" + RecentSessions();
        return s;
    }

    // Content\reports\hleb-report-<date>.zip: what a bug report needs. No saves, no game files; the Windows
    // user name is taken out of the paths. Empty: it could not be written.
    fs::path SaveReport()
    {
        ProbeHardware();
        std::error_code ec;
        mz_zip_archive za{};
        if (!mz_zip_writer_init_heap(&za, 0, 0))
            return {};
        const auto add = [&](const std::string& name, std::string text) {
            text = WithoutUser(std::move(text));
            mz_zip_writer_add_mem(&za, name.c_str(), text.data(), text.size(), 6);
        };
        const auto addFile = [&](const std::string& folder, const fs::path& p) {
            if (fs::is_regular_file(p, ec))
                add(folder + Narrow(p.filename().wstring()), TailOf(p, 4 << 20));
        };
        add("report.txt", Narrow(PcSummary()));
        for (const auto& e : fs::directory_iterator(LogsDir(), ec))
            addFile("logs/", e.path());
        // The last three performance measurements.
        std::vector<fs::path> runs;
        for (const auto& e : fs::directory_iterator(diagrun::Dir(), ec))
            if (e.path().extension() == L".json")
                runs.push_back(e.path());
        std::sort(runs.rbegin(), runs.rend());
        for (const auto& e : fs::directory_iterator(diagrun::Dir(), ec))
            if (e.path().filename().wstring().rfind(L"compare-", 0) == 0)
                addFile("performance/", e.path());
        for (std::size_t i = 0; i < runs.size() && i < 3; ++i)
        {
            addFile("performance/", runs[i]);
            addFile("performance/", fs::path(runs[i]).replace_extension(L".csv"));
        }
        const fs::path data = g_content / L"data" / kTitleId;
        for (const wchar_t* f : { L"crashes.log", L"settings.ini", L"menu_style.ini" })
            addFile("game/", data / f);
        addFile("game/", g_content / L"options.ini");
        // Hleb's own files there, by name: nothing the player may have put beside them.
        for (const wchar_t* f : { L"launcher.ini", L"extra-env.txt", L"auto-wrote.ini" })
            addFile("config/", ConfigFile(f));
        for (const std::wstring& r : Runtimes())
            addFile("config/", AutoStateFileOf(r));
        for (const auto& e : fs::directory_iterator(g_content / L"runtimes" / ActiveRuntime(), ec))
            if (_wcsicmp(e.path().extension().c_str(), L".log") == 0)
                addFile("emulator/", e.path());
        void* buf = nullptr;
        std::size_t size = 0;
        fs::path out;
        if (mz_zip_writer_finalize_heap_archive(&za, &buf, &size))
        {
            fs::create_directories(g_content / L"reports", ec);
            out = g_content / L"reports" / (L"hleb-report-" + DateText(true) + L".zip");
            std::ofstream o(out, std::ios::binary | std::ios::trunc);
            o.write(static_cast<const char*>(buf), static_cast<std::streamsize>(size));
            if (!o)
                out.clear();
            mz_free(buf);
        }
        mz_zip_writer_end(&za);
        return out;
    }

    // The text without the colour codes the emulator writes.
    std::string PlainLog(const std::string& in)
    {
        std::string out;
        out.reserve(in.size());
        for (std::size_t i = 0; i < in.size(); ++i)
            if (in[i] == '\x1b' && i + 1 < in.size() && in[i + 1] == '[')
                for (i += 2; i < in.size() && !(in[i] >= '@' && in[i] <= '~');)
                    ++i;
            else if (in[i] != '\0')
                out += in[i];
        return out;
    }

    // A long log's start (the card and the settings it ran with) and its end (what went wrong).
    std::string StartAndEnd(const fs::path& p)
    {
        constexpr std::size_t kStart = 128 << 10, kEnd = 768 << 10;
        std::error_code ec;
        const std::uintmax_t size = fs::file_size(p, ec);
        if (ec || size <= kStart + kEnd)
            return TailOf(p, kStart + kEnd);
        std::string start(kStart, '\0');
        std::ifstream in(p, std::ios::binary);
        in.read(start.data(), kStart);
        start.resize(static_cast<std::size_t>(in.gcount()));
        return start + "\r\n\r\n[... " + std::to_string((size - kStart - kEnd) >> 10) + " KB left out ...]\r\n\r\n" + TailOf(p, kEnd);
    }

    // Puts a file on the clipboard: pasted as an attachment in a chat or a folder, as its text in a text box.
    bool FileToClipboard(const fs::path& file, const std::wstring& text)
    {
        // The clipboard wants an owner, and after a crash Hleb's own window is gone.
        const HWND owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!owner)
            return false;
        bool open = false;
        for (int i = 0; i < 20 && !(open = OpenClipboard(owner) != 0); ++i)
            Sleep(25);   // another program has it open
        bool done = false;
        if (open)
        {
            const auto put = [](UINT format, const void* head, std::size_t headSize, const std::wstring& s, std::size_t zeros) {
                const HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, headSize + (s.size() + zeros) * sizeof(wchar_t));
                if (!mem)
                    return false;
                char* to = static_cast<char*>(GlobalLock(mem));
                if (headSize)
                    std::memcpy(to, head, headSize);
                std::memcpy(to + headSize, s.data(), s.size() * sizeof(wchar_t));
                GlobalUnlock(mem);
                if (SetClipboardData(format, mem))
                    return true;
                GlobalFree(mem);
                return false;
            };
            DROPFILES files{};
            files.pFiles = sizeof(files);
            files.fWide = TRUE;
            EmptyClipboard();
            done = put(CF_HDROP, &files, sizeof(files), file.wstring(), 2);
            done = put(CF_UNICODETEXT, nullptr, 0, text, 1) || done;
            CloseClipboard();
        }
        DestroyWindow(owner);
        return done;
    }

    // Copy logs: this PC, the settings, Hleb's log and the newest game log in one text file
    // (Content\reports\hleb-logs.txt, the same file each time), ready to paste.
    bool CopyLogs()
    {
        std::error_code ec;
        fs::path newest;
        fs::file_time_type when{};
        for (const auto& e : fs::directory_iterator(LogsDir(), ec))
        {
            std::error_code gone;
            const fs::file_time_type t = e.last_write_time(gone);
            if (!gone && _wcsicmp(e.path().extension().c_str(), L".log") == 0 && _wcsicmp(e.path().filename().c_str(), L"Hleb-Launcher.log") != 0 &&
                (newest.empty() || t > when))
            {
                newest = e.path();
                when = t;
            }
        }
        std::string s = Narrow(PcSummary());
        const auto add = [&](const fs::path& p, std::string text) {
            if (!text.empty())
                s += "\r\n\r\n===== " + Narrow(p.filename().wstring()) + " =====\r\n" + PlainLog(text);
        };
        for (const fs::path& p : { g_content / L"options.ini", AutoStateFileOf(ActiveRuntime()), LogsDir() / L"Hleb-Launcher.log", g_content / L"data" / kTitleId / L"crashes.log" })
            add(p, TailOf(p, 32 << 10));
        fs::path run;
        for (const auto& e : fs::directory_iterator(diagrun::Dir(), ec))
            if (e.path().extension() == L".json" && e.path().filename().wstring()[0] == L'2' && e.path() > run)   // "2026-..": a session
                run = e.path();
        if (!run.empty())
            add(run, TailOf(run, 64 << 10));
        if (const fs::path timed = diagrun::TimedFile(ActiveRuntime()); fs::exists(timed, ec))
            add(timed, TailOf(timed, 16 << 10));
        if (const fs::path table = comparing::Report(ActiveRuntime()); fs::exists(table, ec))
            add(table, TailOf(table, 16 << 10));
        if (!newest.empty())
            add(newest, StartAndEnd(newest));
        s = WithoutUser(std::move(s));
        const fs::path out = g_content / L"reports" / L"hleb-logs.txt";
        fs::create_directories(out.parent_path(), ec);
        std::ofstream o(out, std::ios::binary | std::ios::trunc);
        o << s;
        o.close();
        return o && FileToClipboard(out, Widen(s));
    }

    void FollowGame(HANDLE game);   // launcher.cpp, after debug_overlay.inc

    // After the launcher's window has closed on a started game: waits for it without a window, records the
    // session, and starts it again when F10 > Restart now asked for it (exit code 199, as Gimzzy's launch.ps1).
    void WatchGame()
    {
        // Gone, not only hidden: a window that no longer answers holds up programs that ask every window.
        if (const HWND hidden = std::exchange(g_main, nullptr); hidden && IsWindow(hidden))
            DestroyWindow(hidden);
        // Both the menu and the loading cover may have asked to quit: one such message left over would close
        // the boxes below the moment they open.
        for (MSG left; PeekMessageW(&left, nullptr, 0, 0, PM_REMOVE);)
            DispatchMessageW(&left);
        while (g_runner)
        {
            FILETIME made{}, gone{}, k{}, u{};
            const fs::path log = SessionLogFile();
            FollowGame(g_runner);
            diagrun::Stop();
            comparing::PutBack();
            DWORD code = 0;
            GetExitCodeProcess(g_runner, &code);
            GetProcessTimes(g_runner, &made, &gone, &k, &u);
            const auto ticks = [](const FILETIME& f) { return (static_cast<std::uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
            const double minutes = ticks(gone) > ticks(made) ? static_cast<double>(ticks(gone) - ticks(made)) / 6e8 : 0;
            CloseHandle(g_runner);
            g_runner = nullptr;
            const GameEnd end = RecordSession(log, code, minutes);
            g_test = -1;
            if (code == 199)
            {
                // Another Hleb may have changed the choices while the game ran.
                ReadPrefs();
                g_optLoaded = false;
                if (Launch())
                    continue;
                return;
            }
            if (!end.crashed)
                return;
            using notices::CrashKind;
            const CrashKind kind = end.memory ? CrashKind::Memory
                                   : code == 0x887A0005 || code == 0x887A0006 || code == 0x887A0007 ? CrashKind::Card
                                   : end.frozen ? CrashKind::Frozen : CrashKind::Other;
            // Copying leaves the box open: the next step is still to be chosen.
            int answer;
            auto copied = notices::Copied::No;
            while ((answer = Ask(notices::Crashed(kind, g_auto, end.code, Widen(end.error), copied))) == 1)
                copied = CopyLogs() ? notices::Copied::Yes : notices::Copied::Failed;
            if (answer == 0)
            {
                ReadPrefs();
                g_optLoaded = false;
                Launch();
            }
            else if (answer == 2)
            {
                if (const fs::path zip = SaveReport(); zip.empty())
                    Ask(notices::ReportNotSaved());
                else
                    ShellExecuteW(nullptr, nullptr, L"explorer.exe", (L"/select,\"" + zip.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
            }
        }
    }
