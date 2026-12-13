    // --- Auto-optimizer (optimizer_core.hpp): the PC probed, the card checked, the settings chosen and
    // learnt from each session. On (launcher.ini auto=on, the default), Play does everything:
    //   - the card's D3D12 features: a card the game cannot draw on is told so before anything starts;
    //   - console mode, upscaler and its render size, texture detail, streaming budget, frame-rate cap;
    //   - the last session's frame-rate lines (the runner's log) read, the settings moved a step if needed.
    // The choices are given to the runner as LARP_* variables, which win over settings.ini, so the
    // player's file stays as it is. Off: the launcher's and the F10 menu's settings, as before.
    autoopt::Hardware g_hw;
    std::wstring g_hwDriver;
    bool g_hwDriverPretend = false;
    bool g_hwProbed = false;
    autoopt::State g_opt;
    bool g_optLoaded = false;

    bool OnWine()
    {
        const HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        return nt && GetProcAddress(nt, "wine_get_version");
    }

    // The card the game will use (DXGI's high-performance choice, else the one with the most memory of its
    // own), and what its D3D12 device says it can do. d3d12.dll and dxgi.dll are loaded here, not linked:
    // the launcher still starts on a PC without them.
    std::string SettingsIniValue(const fs::path& path, const char* key);   // below
    std::string PlayersValue(const char* key);                             // below
    void ProbeHardware()
    {
        if (g_hwProbed)
            return;
        g_hwProbed = true;
        autoopt::Hardware h;
        g_hwDriver = L"n/a";
        using CreateFactory = HRESULT(WINAPI*)(REFIID, void**);
        using CreateDevice = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
        const HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
        const auto createFactory = dxgi ? reinterpret_cast<CreateFactory>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
        ComPtr<IDXGIFactory1> factory;
        ComPtr<IDXGIAdapter1> adapter;
        if (createFactory && SUCCEEDED(createFactory(IID_PPV_ARGS(&factory))))
        {
            ComPtr<IDXGIFactory6> f6;
            if (SUCCEEDED(factory.As(&f6)))
                f6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
            DXGI_ADAPTER_DESC1 d{};
            if (!adapter || FAILED(adapter->GetDesc1(&d)) || (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            {
                adapter.Reset();
                SIZE_T best = 0;
                ComPtr<IDXGIAdapter1> a;
                for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i, a.Reset())
                    if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.DedicatedVideoMemory > best)
                    {
                        best = d.DedicatedVideoMemory;
                        adapter = a;
                    }
            }
        }
        if (adapter)
        {
            DXGI_ADAPTER_DESC1 d{};
            adapter->GetDesc1(&d);
            h.gpu = Narrow(d.Description);
            h.vendor = d.VendorId;
            h.device = d.DeviceId;
            h.vramMB = d.DedicatedVideoMemory >> 20;
            if (h.vramMB > 256 * 1024)   // over 256 GB: a driver that could not answer (unknown)
                h.vramMB = 0;
            LARGE_INTEGER umd{};
            if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd)))
            {
                wchar_t v[64];
                swprintf_s(v, L"%u.%u.%u.%u", HIWORD(umd.HighPart), LOWORD(umd.HighPart), HIWORD(umd.LowPart), LOWORD(umd.LowPart));
                g_hwDriver = v;
            }
            const HMODULE d3d12 = LoadLibraryW(L"d3d12.dll");
            const auto createDevice = d3d12 ? reinterpret_cast<CreateDevice>(GetProcAddress(d3d12, "D3D12CreateDevice")) : nullptr;
            ComPtr<ID3D12Device> device;
            if (createDevice && SUCCEEDED(createDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
            {
                autoopt::Caps& c = h.caps;
                D3D12_FEATURE_DATA_SHADER_MODEL sm{ D3D_SHADER_MODEL_6_6 };
                const bool smOk = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &sm, sizeof(sm)));
                c.shaderModel = smOk ? static_cast<int>(sm.HighestShaderModel) : 0;
                D3D12_FEATURE_DATA_D3D12_OPTIONS7 o7{};
                const bool o7Ok = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &o7, sizeof(o7)));
                c.mesh = o7Ok && o7.MeshShaderTier != D3D12_MESH_SHADER_TIER_NOT_SUPPORTED;
                D3D12_FEATURE_DATA_D3D12_OPTIONS3 o3{};
                const bool o3Ok = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS3, &o3, sizeof(o3)));
                c.barycentrics = o3Ok && o3.BarycentricsSupported;
                D3D12_FEATURE_DATA_D3D12_OPTIONS12 o12{};
                c.enhancedBarriers = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS12, &o12, sizeof(o12))) && o12.EnhancedBarriersSupported;
                D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5{};
                const bool o5Ok = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &o5, sizeof(o5)));
                c.rtTier = !o5Ok ? 0 : o5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1 ? 11 : o5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_0 ? 10 : 0;
                c.read = o7Ok && o3Ok && o5Ok;   // all three the gate reads
            }
        }
        DWORD bytes = 0;
        GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes);
        std::vector<char> buffer(bytes);
        if (bytes && GetLogicalProcessorInformationEx(RelationProcessorCore, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()), &bytes))
            for (DWORD at = 0; at < bytes;)
            {
                const auto* p = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + at);
                ++h.cores;
                at += p->Size;
            }
        h.threads = static_cast<int>(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
        {   // AVX2: the CPU has it (leaf 7, EBX bit 5) and Windows saves its registers (OSXSAVE, XCR0 bits 1-2).
            int r[4]{};
            __cpuid(r, 0);
            const int top = r[0];
            __cpuid(r, 1);
            const bool osxsave = (r[2] & (1 << 27)) != 0;
            bool avx2 = false;
            if (top >= 7 && osxsave && (_xgetbv(0) & 6) == 6)
            {
                __cpuidex(r, 7, 0);
                avx2 = (r[1] & (1 << 5)) != 0;
            }
            h.avx2 = avx2;
        }
        MEMORYSTATUSEX m{ sizeof(m) };
        if (GlobalMemoryStatusEx(&m))
            h.ramMB = m.ullTotalPhys >> 20;
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode))
        {
            if (mode.dmDisplayFrequency > 1)
                h.refreshHz = static_cast<int>(mode.dmDisplayFrequency);
            h.screenW = static_cast<int>(mode.dmPelsWidth);
            h.screenH = static_cast<int>(mode.dmPelsHeight);
        }
        // HLEB_PRETEND_GPU=pascal: this card taken for a GTX 1080 Ti (11 GB, no mesh shaders, no barycentrics,
        // ray tracing 1.0 only), to try a GTX 10 card's path on a bigger one; Gimzzy's runner is told the
        // same (LARP_PRETEND_GPU). For testing: not its speed.
        if (wchar_t v[16]{}; GetEnvironmentVariableW(L"HLEB_PRETEND_GPU", v, 16) && _wcsicmp(v, L"pascal") == 0)
        {
            h.gpu = "NVIDIA GeForce GTX 1080 Ti (pretend)";
            h.vendor = autoopt::kNvidia;
            h.device = 0x1B06;   // its own learnt settings, not the real card's
            h.vramMB = 11264;
            h.caps.read = true;
            h.caps.mesh = h.caps.barycentrics = false;
            h.caps.rtTier = std::min(h.caps.rtTier, 10);
            // HLEB_PRETEND_DRIVER=32.0.15.6094: its driver too (560.94), to see the old-driver message.
            if (wchar_t d[32]{}; GetEnvironmentVariableW(L"HLEB_PRETEND_DRIVER", d, 32))
            {
                g_hwDriver = d;
                g_hwDriverPretend = true;
            }
        }
        g_hw = h;
        LayerLog(L"auto: " + Widen(h.gpu) + L", " + std::to_wstring(h.vramMB) + L" MB, driver " + g_hwDriver + L", caps " +
                 (h.caps.read ? (std::wstring(L"mesh ") + (h.caps.mesh ? L"yes" : L"no") + L" barycentrics " + (h.caps.barycentrics ? L"yes" : L"no") +
                                 L" rt " + std::to_wstring(h.caps.rtTier) + L" sm " + std::to_wstring(h.caps.shaderModel))
                              : std::wstring(L"unread")) +
                 L", " + std::to_wstring(h.cores) + L"C/" + std::to_wstring(h.threads) + L"T, " + std::to_wstring(h.ramMB >> 10) + L" GB, " +
                 std::to_wstring(h.refreshHz) + L" Hz" + (OnWine() ? L", Wine" : L""));
    }

    // A file's size and last write, as text: a changed runner, game or log is seen by it.
    std::string FileStamp(const fs::path& p)
    {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a))
            return "none";
        const unsigned long long size = (static_cast<unsigned long long>(a.nFileSizeHigh) << 32) | a.nFileSizeLow;
        const unsigned long long time = (static_cast<unsigned long long>(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime;
        return std::to_string(size) + "@" + std::to_string(time);
    }

    // What has to stay the same for what was learnt to hold: the card, its driver, the runner, the game.
    std::string Fingerprint()
    {
        char ids[32];
        snprintf(ids, sizeof(ids), "%04x:%04x", g_hw.vendor, g_hw.device);
        // The game not found at this start (its drive unplugged, the search still running): taken as the one learnt with.
        const fs::path dir = GameDir();
        std::string game = dir.empty() ? "none" : FileStamp(dir / kGameExe);
        if (const std::size_t at = g_opt.fingerprint.rfind('|'); game == "none" && at != std::string::npos)
            game = g_opt.fingerprint.substr(at + 1);
        // Not the driver: a new one rechecks what was learnt instead of starting over (LoadAutoState).
        return std::string(ids) + "|" + Narrow(RunnerPath().filename().wstring()) + " " + FileStamp(RunnerPath()) + "|" + game;
    }

    // One file per runtime: each learns its own settings (and Settings > Runtime compares them).
    fs::path AutoStateFileOf(const std::wstring& runtime)
    {
        const std::wstring base = L"auto-optimizer";
        return ConfigFile((base + (runtime.empty() ? L"" : L"-" + runtime) + L".ini").c_str());
    }
    fs::path AutoStateFile() { return AutoStateFileOf(ActiveRuntime()); }
    // The runner's output while Logs is off: only its frame-rate lines and errors (a few KB an hour).
    fs::path PerfLogFile()
    {
        const std::wstring rt = ActiveRuntime();
        return g_content / L"logs" / (L"perf" + (rt.empty() ? L"" : L"-" + rt) + L".log");
    }
    // Which runtime wrote the full log (Logs or Debug on): Content\logs\<log>.runtime.
    fs::path RunLogRuntimeFile() { return g_content / L"logs" / (std::wstring(RunLogName()) + L".runtime"); }

    // The last settings a whole session of play ran on without running out of memory, beside the current ones.
    fs::path AutoGoodFile() { return AutoStateFile().replace_extension(L".good.ini"); }
    void SaveAutoState()
    {
        WriteWhole(AutoStateFile(), autoopt::Save(g_opt));
    }

    void LoadAutoState()
    {
        ProbeHardware();
        if (!g_optLoaded)
        {
            g_optLoaded = true;
            std::ifstream in(AutoStateFile(), std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            g_opt = autoopt::Load(text);
            // The file lost or unreadable: the last settings that worked, if they are for this PC, emulator and game.
            if (g_opt.rung < 0)
            {
                std::ifstream good(AutoGoodFile(), std::ios::binary);
                const autoopt::State kept = autoopt::Load(std::string((std::istreambuf_iterator<char>(good)), std::istreambuf_iterator<char>()));
                if (kept.rung >= 0 && kept.fingerprint == Fingerprint())
                {
                    g_opt = kept;
                    LayerLog(L"auto: settings file unreadable, back to the last ones that worked");
                }
            }
        }
        // New PC, card, runner or game: start again from the card's memory. The log from before the change
        // is not learnt from. A new driver keeps the settings and measures again. Under Wine the driver
        // version is DXVK's made-up one and changes with its options: not compared there.
        const std::string driver = OnWine() ? std::string() : Narrow(g_hwDriver);
        // A new version of the emulator too: the same card and game, only the middle part differs.
        const auto card = [](const std::string& f) { return f.substr(0, f.find('|')); };
        const auto game = [](const std::string& f) { return f.substr(f.rfind('|') + 1); };
        if (const std::string fp = Fingerprint();
            g_opt.rung >= 0 && !g_opt.fingerprint.empty() && g_opt.fingerprint != fp && card(g_opt.fingerprint) == card(fp) && game(g_opt.fingerprint) == game(fp))
        {
            g_opt = autoopt::Recheck(g_opt, "new version of the emulator");
            g_opt.fingerprint = fp;
            g_opt.driver = driver;
            SaveAutoState();
        }
        // Chosen by an older Hleb that started higher on this card, and never played: this one's start.
        else if (std::error_code ec; g_opt.fingerprint != fp || g_opt.rung < 0 ||
                 (g_opt.sessions == 0 && g_opt.memStep == 0 && g_opt.rung > autoopt::StartRung(g_hw) && !fs::exists(PerfLogFile(), ec)))
        {
            const std::string last = g_opt.lastLog;
            g_opt = autoopt::Fresh(g_hw, fp);
            g_opt.lastLog = last;
            g_opt.driver = driver;
            SaveAutoState();
        }
        else if (g_opt.driver != driver)
        {
            if (!g_opt.driver.empty() && !driver.empty())
                g_opt = autoopt::Recheck(g_opt, "new graphics driver " + driver);
            g_opt.driver = driver;
            SaveAutoState();
        }
    }

    int ExtraStepsOffered();

    // The last session's frame-rate lines, from whichever log the runner wrote last, once.
    void LearnFromLastSession()
    {
        fs::path log;
        std::error_code ec;
        fs::file_time_type newest{};
        std::wstring fullLogRuntime;
        if (std::wifstream in(RunLogRuntimeFile()); in)
            std::getline(in, fullLogRuntime);
        for (const fs::path& p : { PerfLogFile(), g_content / L"logs" / RunLogName() })
            if (fs::exists(p, ec) && (p == PerfLogFile() || fullLogRuntime == ActiveRuntime()))
                if (const auto t = fs::last_write_time(p, ec); !ec && (log.empty() || t > newest))
                {
                    log = p;
                    newest = t;
                }
        if (log.empty())
            return;
        const std::string stamp = Narrow(log.filename().wstring()) + " " + FileStamp(log);
        if (stamp == g_opt.lastLog)
            return;   // already learnt from
        std::ifstream in(log, std::ios::binary);
        std::vector<autoopt::Interval> lines;
        std::deque<std::string> tail;   // a crash for lack of memory ends the log
        for (std::string line; std::getline(in, line);)
        {
            if (const auto v = autoopt::ParseMeterLine(line))
                lines.push_back(*v);
            tail.push_back(std::move(line));
            if (tail.size() > autoopt::kTailLines)
                tail.pop_front();
        }
        bool crash = false;
        for (const std::string& line : tail)
            crash = crash || autoopt::IsMemoryCrashLine(line);
        const autoopt::Session session = autoopt::Summarize(lines, crash);
        const int before = g_opt.rung;
        if (session.valid() && !session.memoryCrash)
            WriteWhole(AutoGoodFile(), autoopt::Save(g_opt));
        g_opt = autoopt::LearnForCard(g_opt, session, g_hw, ExtraStepsOffered());
        g_opt.lastLog = stamp;
        SaveAutoState();
        LayerLog(L"auto: " + Widen(g_opt.lastNote) + L" (rung " + std::to_wstring(before) + L" -> " + std::to_wstring(g_opt.rung) + L", " +
                 std::to_wstring(session.intervals) + L" steady lines from " + log.filename().wstring() + L")");
    }

    // A card without mesh shaders or barycentrics (GTX 10), and the runtimes that draw on one anyway: those
    // that carry a mesh-shader emulator (PascalVODKA: d3d12.dll and meshemu\ beside the runner).
    bool CardNeedsMeshEmulation()
    {
        ProbeHardware();
        return autoopt::NeedsMeshEmulation(g_hw.caps);
    }
    bool IsMeshEmulatingRuntime(const std::wstring& runtime)
    {
        std::error_code ec;
        const fs::path dir = g_content / L"runtimes" / runtime;
        return !runtime.empty() && fs::exists(dir / L"meshemu", ec) && fs::exists(dir / L"d3d12.dll", ec);
    }
    // Such a card that PascalVODKA can also run on (NVIDIA, 6 GB or more, AVX2).
    bool CanUseMeshEmulation() { return CardNeedsMeshEmulation() && autoopt::MeshEmulationMisfit(g_hw).empty(); }
    bool OnMeshEmulation() { return CanUseMeshEmulation() && IsMeshEmulatingRuntime(ActiveRuntime()); }

    // LarpCity ships one build per vendor (windows: NVIDIA, -amd, -arc). A runtime folder named ...-amd or
    // ...-arc is that vendor's build: 2 on its own vendor's card, 0 on others. Any other runtime: 1 (fits).
    int RuntimeVendorFit(const std::wstring& runtime)
    {
        ProbeHardware();
        std::wstring n = runtime;
        CharLowerBuffW(n.data(), static_cast<DWORD>(n.size()));
        const auto endsWith = [&](const wchar_t* tail) {
            const std::wstring t(tail);
            return n.size() >= t.size() && n.compare(n.size() - t.size(), t.size(), t) == 0;
        };
        if (endsWith(L"-amd"))
            return g_hw.vendor == autoopt::kAmd ? 2 : 0;
        if (endsWith(L"-arc"))
            return g_hw.vendor == autoopt::kIntel ? 2 : 0;
        // Vodka (and PascalVODKA, its fork): NVIDIA only since 0.4.12 (vodka #20, #23: AMD crashes in amdxc64),
        // and built for x86-64-v3: without AVX2 it exits at once with 0xC000001D (vodka #815).
        std::error_code ec;
        if (fs::exists(g_content / L"runtimes" / runtime / L"vodka.exe", ec))
            if ((g_hw.vendor != 0 && g_hw.vendor != autoopt::kNvidia) || !g_hw.avx2)
                return 0;
        // A LarpCity folder without -amd or -arc is its NVIDIA build; AMD's fixes are only in the other one (larp #1138).
        if (n.rfind(L"larpcity", 0) == 0 && (g_hw.vendor == autoopt::kAmd || g_hw.vendor == autoopt::kIntel))
            return 0;
        return 1;
    }

    // The card or the emulator cannot draw this game: said before the start, with what to do about it.
    // A card that lacks the hardware may start anyway (a runner may learn a way around it).
    void OfferReinstall(const std::wstring& files)
    {
        const std::wstring now = ActiveRuntime();
        const std::size_t i = EmuIndexOf(now);
        if (Ask(notices::EmulatorIncomplete(EmuTitle(now), files, i != SIZE_MAX)) != 0)
            return;
        if (i != SIZE_MAX)
        {
            // What is installed is the newest version: chosen from here on, or Play would stay on the older, broken one.
            if (const std::wstring newest = EmuInstalled(i); !newest.empty() && newest != now)
            {
                g_runtime = newest;
                g_optLoaded = false;
                WritePrefs();
                WriteOptions();
                RefreshAutoValues();
            }
            GetEmulator(i, true);
        }
        else
            ShellExecuteW(g_main, L"explore", (g_content / L"runtimes" / now).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void QuickenConverter(const fs::path& bin);   // emuupdate.inc

    bool GateAllowsStart()
    {
        ProbeHardware();
        const autoopt::Gate gate = autoopt::GateOf(g_hw.caps);
        if (OnMeshEmulation())
        {
            // What its own check-install.ps1 requires: without the converter every mesh draw is dropped (an
            // empty world, pascalvodka #1, #4); without the Agility runtime no device on Windows 10 to 11 23H2 (#2).
            const fs::path bin = g_content / L"runtimes" / ActiveRuntime();
            std::wstring missing;
            std::error_code ec;
            for (const wchar_t* f : { L"tools\\meshemu-conv.exe", L"tools\\dxcompiler.dll", L"D3D12\\D3D12Core.dll", L"meshemu\\skip.txt", L"shader-replace" })
                if (!fs::exists(bin / f, ec))
                    missing += (missing.empty() ? L"" : L"\n") + std::wstring(f);
            if (!missing.empty())
                OfferReinstall(missing);
            else
                QuickenConverter(bin);
            return missing.empty();   // whole: what a GTX 10 card lacks is emulated
        }
        // Vodka without its replacement shaders exits at once with "no replacement shaders" (vodka #21, #136, #476).
        if (const fs::path runner = RunnerPath(); _wcsicmp(runner.filename().wstring().c_str(), L"vodka.exe") == 0)
            if (std::error_code ec; !fs::exists(runner.parent_path() / L"shader-replace", ec))
            {
                OfferReinstall(L"shader-replace");
                return false;
            }
        if (gate.ok)
            return true;
        if (CanUseMeshEmulation())
        {
            if (Ask(notices::PascalNeeded()) == 0)
                GetEmulator(EmuIndexOf(L"pascalvodka"));
            return false;
        }
        std::wstring missing;
        for (const std::string& m : gate.missing)
            missing += (missing.empty() ? L"" : L", ") + Widen(m);
        // A card with no mesh shaders that PascalVODKA would suit, but for one thing; nothing to say for other brands.
        const std::string misfit = CardNeedsMeshEmulation() && g_hw.vendor == autoopt::kNvidia ? autoopt::MeshEmulationMisfit(g_hw) : std::string();
        return Ask(notices::CardCannot(Widen(g_hw.gpu), missing, Widen(misfit))) == 1;
    }

    // "560.94" when a GTX 10 card has a driver older than the one reported stable there, else "". Not under Wine:
    // the version it gives is not the driver's.
    std::wstring OldDriver()
    {
        ProbeHardware();
        const std::string version = Narrow(g_hwDriver);
        if ((OnWine() && !g_hwDriverPretend) || !autoopt::OldGtx10Driver(g_hw, version))
            return {};
        const int n = autoopt::NvidiaDriver(version);
        wchar_t text[16];
        swprintf_s(text, L"%d.%02d", n / 100, n % 100);
        return text;
    }
    // Said once per driver, before a start. False: the player went to NVIDIA's page instead of playing.
    bool OldDriverAllowsStart()
    {
        const std::wstring version = OldDriver();
        if (version.empty() || version == g_driverTold)
            return true;
        g_driverTold = version;
        WritePrefs();
        if (const int answer = Ask(notices::OldDriver(version)); answer != 0)
            return answer > 0;
        ShellExecuteW(g_main, L"open", L"https://www.nvidia.com/en-us/drivers/", nullptr, nullptr, SW_SHOWNORMAL);
        return false;
    }

    // NVIDIA's Linux driver keeps its compiled shaders in one file a program, with 32-bit places in the index: what it
    // writes past 4 GB is never found again and is compiled, and written once more, at every start (larpcity/larp
    // #1841). Windows' driver has another cache. The files past the limit: GLCache/<..>/<..>/<name>.bin and .toc.
    std::vector<fs::path> DriverCachesPast4GB()
    {
        std::vector<fs::path> full;
        if (!OnWine())
            return full;
        auto env = [](const wchar_t* name) {
            wchar_t text[1024];
            const DWORD n = GetEnvironmentVariableW(name, text, 1024);
            return n && n < 1024 ? std::wstring(text) : std::wstring();
        };
        std::wstring root = env(L"__GL_SHADER_DISK_CACHE_PATH");
        if (root.empty())
            if (const std::wstring cache = env(L"XDG_CACHE_HOME"); !cache.empty())
                root = cache + L"/nvidia";
        if (!root.empty())
            root = L"Z:" + root;
        else if (std::wstring home = env(L"WINEHOMEDIR"); !home.empty())   // \??\unix\home\name, or \??\Z:\home\name
        {
            for (const std::wstring& prefix : { std::wstring(L"\\??\\unix"), std::wstring(L"\\??\\Z:") })
                if (home.rfind(prefix, 0) == 0)
                    home = L"Z:" + home.substr(prefix.size());
            root = home + L"/.cache/nvidia";
        }
        std::error_code ec;
        for (fs::recursive_directory_iterator it(fs::path(root) / L"GLCache", fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
        {
            std::error_code no;
            if (it->path().extension() == L".bin" && it->is_regular_file(no) && it->file_size(no) >= (4ull << 30) && !no)
                full.push_back(it->path());
        }
        return full;
    }
    // Wine without fsync or ntsync: an uncontended semaphore up and down costs two requests to the wineserver
    // (36 us measured, 1 us with fsync; the game went from 21 to 34 FPS in like scenes with it). Microseconds each.
    double SemaphoreCost()
    {
        const HANDLE s = CreateSemaphoreW(nullptr, 0, 1, nullptr);
        if (!s)
            return 0.0;
        LARGE_INTEGER f{}, a{}, b{};
        QueryPerformanceFrequency(&f);
        constexpr int kTimes = 500;
        QueryPerformanceCounter(&a);
        for (int i = 0; i < kTimes; ++i)
        {
            ReleaseSemaphore(s, 1, nullptr);
            WaitForSingleObject(s, 0);
        }
        QueryPerformanceCounter(&b);
        CloseHandle(s);
        return static_cast<double>(b.QuadPart - a.QuadPart) * 1e6 / static_cast<double>(f.QuadPart) / kTimes;
    }

    // Told once for good (config\\slow-wine-told.txt). False: the player went back.
    bool WineAllowsStart()
    {
        std::error_code ec;
        const fs::path told = ConfigFile(L"slow-wine-told.txt");
        if (!OnWine() || fs::exists(told, ec))
            return true;
        const double cost = SemaphoreCost();
        LayerLog(L"Wine: a semaphore up and down takes " + std::to_wstring(cost) + L" us");
        if (cost < 8.0)
            return true;
        std::ofstream(told) << cost << " us\n";
        return Ask(notices::SlowWine()) == 0;
    }

    // Asked once a run of Hleb, before a start. False: the player went back instead of answering.
    bool DriverCacheAllowsStart()
    {
        static bool asked = false;
        if (asked)
            return true;
        const std::vector<fs::path> full = DriverCachesPast4GB();
        if (full.empty())
            return true;
        asked = true;
        for (const fs::path& f : full)
            LayerLog(L"NVIDIA's shader cache is past 4 GB, what it adds is lost: " + f.wstring());
        if (const int answer = Ask(notices::DriverCacheFull()); answer != 0)
            return answer > 0;
        for (const fs::path& f : full)
        {
            std::error_code ec;
            fs::remove(fs::path(f).replace_extension(L".toc"), ec);
            fs::remove(f, ec);
            LayerLog(L"shader cache deleted: " + f.wstring());
        }
        return true;
    }

    // Before a start: learn from the last session, then the console mode and frame-rate cap the launcher
    // passes itself (g_seriesS, g_rate: options.ini and the command line).
    void AutoBeforeLaunch()
    {
        LoadAutoState();
        LearnFromLastSession();
        const autoopt::Rung& r = autoopt::kLadder[static_cast<std::size_t>(g_opt.rung)];
        g_seriesS = r.seriesS;
        g_rate = std::to_wstring(OnMeshEmulation() ? autoopt::PlanFrameGeneration(g_opt, g_hw.refreshHz).cap : g_opt.cap);
        WritePrefs();
    }

    // The streaming budget the auto-optimizer gives (Budget() when it is on).
    std::wstring AutoBudget()
    {
        LoadAutoState();
        return std::to_wstring(autoopt::StreamBudget(g_seriesS, g_hw.vramMB, g_opt.memStep));
    }

    // NAME=value lines of a file (LARP_* only), as Gimzzy's bin\extra-env.txt has them.
    void ReadEnvFile(const fs::path& file, std::vector<std::wstring>& vars)
    {
        std::ifstream in(file, std::ios::binary);
        for (std::string line; std::getline(in, line);)
        {
            const std::wstring t = Trim(Widen(line));
            const auto eq = t.find(L'=');
            if (t.empty() || t[0] == L'#' || t[0] == L';' || eq == std::wstring::npos || _wcsnicmp(t.c_str(), L"LARP_", 5) != 0)
                continue;
            vars.push_back(Trim(t.substr(0, eq)) + L"=" + Trim(t.substr(eq + 1)));
        }
    }

    // Lighter-world steps (optimizer_core.hpp, 4.): what each runtime offers beyond the picture size.
    //   Vodka:  1 = draw distance 80%, crowds and traffic 75%; 2 = 60%, 50% and 50% (its own live settings,
    //           which cut the CPU's simulation and draw calls).
    //   PascalVODKA: draw distance only. There the card is the limit, and fewer people and cars changed nothing
    //           measurable on a GTX 1080 Ti (vp-fraps/pascal-gtx10, docs/NOTES.md).
    //   Gimzzy: 1 = ray tracing reduced, 2 = off (its options.ini's ray_tracing).
    // None when the player's own extra-env.txt already sets them (it wins: the step would change nothing).
    struct ExtraStep
    {
        const wchar_t* name;
        const wchar_t* value[autoopt::kMaxExtra];
    };
    std::vector<ExtraStep> ExtraStepsOfRunner()
    {
        const std::wstring exe = RunnerPath().filename().wstring();
        if (_wcsicmp(exe.c_str(), L"vodka.exe") == 0 && OnMeshEmulation())
            return { { L"DRAW_SCALE", { L"0.8", L"0.6" } } };
        if (_wcsicmp(exe.c_str(), L"vodka.exe") == 0)
            return { { L"DRAW_SCALE", { L"0.8", L"0.6" } }, { L"CROWD_DENSITY", { L"0.75", L"0.5" } }, { L"TRAFFIC_DENSITY", { L"0.75", L"0.5" } } };
        // Gimzzy's larp.exe reads LARP_RAY_TRACING; LarpCity's larp.exe does not (nor the densities): no steps.
        if (_wcsicmp(exe.c_str(), L"larp.exe") == 0 && _wcsnicmp(ActiveRuntime().c_str(), L"gimzzy", 6) == 0)
            return { { L"RAY_TRACING", { L"reduced", L"off" } } };
        return {};
    }
    int ExtraStepsOffered()
    {
        const std::vector<ExtraStep> steps = ExtraStepsOfRunner();
        if (steps.empty())
            return 0;
        std::vector<std::wstring> own;
        ReadEnvFile(ConfigFile(L"extra-env.txt"), own);
        for (const ExtraStep& e : steps)
            for (const std::wstring& v : own)
                if (_wcsnicmp(v.c_str(), (std::wstring(L"LARP_") + e.name + L"=").c_str(), wcslen(e.name) + 6) == 0)
                    return 0;
        return autoopt::kMaxExtra;
    }
    // Settings' words for the steps taken.
    std::wstring ExtraStepsText(int level)
    {
        if (level <= 0)
            return {};
        const std::wstring exe = RunnerPath().filename().wstring();
        if (_wcsicmp(exe.c_str(), L"vodka.exe") == 0 && OnMeshEmulation())
            return level == 1 ? T(L"draw distance 80%", L"distance d'affichage 80 %") : T(L"draw distance 60%", L"distance d'affichage 60 %");
        if (_wcsicmp(exe.c_str(), L"vodka.exe") == 0)
            return level == 1 ? T(L"draw distance 80%, crowds and traffic 75%", L"distance d'affichage 80 %, foule et trafic 75 %")
                              : T(L"draw distance 60%, crowds and traffic 50%", L"distance d'affichage 60 %, foule et trafic 50 %");
        if (_wcsicmp(exe.c_str(), L"larp.exe") == 0)
            return level == 1 ? T(L"ray tracing reduced", L"ray tracing réduit") : T(L"ray tracing off", L"ray tracing désactivé");
        return {};
    }

    // What the emulator needs on this card whoever chooses the picture settings: given with Auto-optimize off too.
    // Constant from one start to the next (KeysPipelinesOnVariables).
    void CompatVariables(const std::wstring& P, std::vector<std::wstring>& vars)
    {
        if (P != L"LARP_")
            return;
        if (_wcsicmp(RunnerPath().filename().wstring().c_str(), L"vodka.exe") == 0)
        {
            // Its maintainer's workaround for the decompression-cache crash of 0.6.2 and later; it also cut
            // driving stalls (vodka #820, #853, #1007).
            vars.push_back(L"LARP_INFLATE_CACHE_MB=0");
            // 8 threads or fewer: the shader threads at high priority starve the game's own (vodka #1007, PR #1052).
            if (g_hw.threads > 0 && g_hw.threads <= 8)
                vars.push_back(L"LARP_THIN_PRIORITY=normal");
        }
        if (wchar_t v[16]{}; GetEnvironmentVariableW(L"HLEB_PRETEND_GPU", v, 16))
            vars.push_back(L"LARP_PRETEND_GPU=" + std::wstring(v));
        if (!OnMeshEmulation())
            return;
        // Pretending: the shaders translated for a card without inline ray queries, kept apart from the real card's.
        if (GetEnvironmentVariableW(L"HLEB_PRETEND_GPU", nullptr, 0) > 0)
            vars.push_back(L"LARP_RT_MISS=1");
        // A GTX 10 card on PascalVODKA: what its Run-Pascal.cmd sets, tested on a GTX 1080 Ti by its authors.
        // The indirect-light stand-in (without it interiors go dark: nothing builds the ray-tracing structures
        // the title's indirect light reads); the three indirect-light programs that walk those structures left
        // out (white grain indoors); far shadow cascades without their mesh draws (frames, measured there).
        const fs::path bin = g_content / L"runtimes" / ActiveRuntime();
        vars.push_back(L"LARP_AMBIENT=0.8");
        vars.push_back(L"LARP_AMBIENT_ASIDE=1");
        vars.push_back(L"LARP_AMBIENT_SPECULAR=0.4");   // its own launcher's value; 0 left interiors dark (pascalvodka #2, #3)
        std::error_code ec;
        if (fs::exists(bin / L"ambient-live.txt", ec))
            vars.push_back(L"LARP_AMBIENT_LIVE=" + (bin / L"ambient-live.txt").wstring());
        vars.push_back(L"LARP_SKIP_PIPELINES=f22a76fcb967ee59,b58eb3ca6ee46427,f607780aa8e502d0");
        vars.push_back(L"LARP_SKIP_SHADOW_MESH=far");
        // The list of pipelines already made lets the runner pass over a mesh pipeline its converter then leaves
        // empty: black or missing models on a GTX 1080 Ti (null-pointer-it/vodka-gtx10). Costs about 10 s a start.
        if (GetEnvironmentVariableW(L"HLEB_PRETEND_GPU", nullptr, 0) == 0)
            vars.push_back(L"LARP_WARM_MANIFEST=0");
        // Frame generation, when it is on: the HUD drawn on top, not smeared; a fast turn (8 degrees) shows the real frame.
        vars.push_back(L"LARP_FG_HUDLESS=1");
        vars.push_back(L"LARP_FG_TURN_RESET=8");
    }

    // The runner's variables the auto-optimizer adds, after the launcher's own (later ones win, see
    // KeepLastOfEach).
    void AutoVariables(const std::wstring& P, std::vector<std::wstring>& vars)
    {
        const autoopt::Rung& r = autoopt::kLadder[static_cast<std::size_t>(g_opt.rung)];
        vars.push_back(P + L"UPSCALER=" + Widen(autoopt::Upscaler(g_hw)));
        vars.push_back(P + L"UPSCALER_SCALE=" + Widen(r.scale));
        vars.push_back(P + L"TEXTURE_DETAIL=" + Widen(autoopt::TextureDetail(g_hw.vramMB, g_opt.memStep)));
        // Off unless the player chose it in F10: the rate measured is the game's own frames either way.
        if (const std::string fg = PlayersValue("frame_generation"); fg.empty() || fg == "default")
            vars.push_back(P + L"FRAME_GENERATION=off");
        if (P == L"LARP_" && OnMeshEmulation())
        {
            vars.push_back(L"LARP_SHARPENING=0.5");
            // Frame generation: about 20 real frames a second is what a GTX 1080 Ti makes here, so the layer's own
            // generator (MVFG, runs on any card) fills the screen: 3 shown per real frame on a 60 Hz screen
            // (20 x 3 = 60, even), 4 above. The runner's frame-rate line still counts real frames only (one per
            // title present), so the learning above measures what the card really makes.
            // Once learnt, the real rate is pinned (LARP_FRAME_RATE, AutoBeforeLaunch) so the shown frames land
            // evenly: PlanFrameGeneration.
            const autoopt::FgPlan fg = autoopt::PlanFrameGeneration(g_opt, g_hw.refreshHz);
            if (fg.multiplier >= 2)
            {
                vars.push_back(L"LARP_FRAME_GENERATOR=mvfg");
                vars.push_back(L"LARP_FRAME_GENERATION=" + std::to_wstring(fg.multiplier) + L"x");
            }
            // NVIDIA Reflex off: measured on a GTX 1080 Ti, about 5% more frames at 58% render size and none lost
            // at 40%; boost cost 1.5% (vp-fraps/pascal-gtx10, docs/NOTES.md). Written out: the runner's default is on.
            vars.push_back(L"LARP_REFLEX=off");
        }
        if (P == L"LARP_" && g_opt.extra > 0 && ExtraStepsOffered() > 0)
            for (const ExtraStep& e : ExtraStepsOfRunner())
                vars.push_back(P + e.name + L"=" + e.value[std::min(g_opt.extra, autoopt::kMaxExtra) - 1]);
    }

    // Vodka, PascalVODKA and LarpCity keep a warm pipeline manifest keyed on every LARP_ variable outside a short
    // list: a value that changes between starts (the render scale while the optimizer searches) makes them
    // describe every pipeline again, a minute to an hour (vodka #572, larp #3142, #3707). The same settings read
    // from the game's settings.ini are not part of that key, so for these runners they go there instead.
    bool KeysPipelinesOnVariables()
    {
        const fs::path runner = RunnerPath();
        return _wcsicmp(runner.filename().wstring().c_str(), L"vodka.exe") == 0 || _wcsnicmp(ActiveRuntime().c_str(), L"larpcity", 8) == 0;
    }

    // The NVIDIA shader memory LarpCity's maintainers give: 1024 MiB under 11 GB of video memory, else 2048.
    int NvidiaHeapTargetMB()
    {
        ProbeHardware();
        return g_hw.vramMB > 0 && g_hw.vramMB < 11 * 1024 ? 1024 : 2048;
    }

    // A "key = value" line's value in settings.ini ("" when the key is missing).
    std::string SettingsIniValue(const fs::path& path, const char* key)
    {
        std::ifstream in(path, std::ios::binary);
        std::string value;
        for (std::string line; std::getline(in, line);)
        {
            const std::size_t b = line.find_first_not_of(" \t");
            if (b == std::string::npos || line[b] == ';' || line[b] == '#')
                continue;
            const std::size_t eq = line.find('=', b);
            if (eq == std::string::npos)
                continue;
            std::string k = line.substr(b, eq - b);
            k.erase(k.find_last_not_of(" \t") + 1);
            if (k != key)
                continue;
            value = line.substr(eq + 1);
            for (const char* cut : { ";", "#", "\r" })
                if (const std::size_t c = value.find(cut); c != std::string::npos)
                    value.resize(c);
            value.erase(0, value.find_first_not_of(" \t"));
            value.erase(value.find_last_not_of(" \t") + 1);
        }
        return value;
    }

    // Rewrites that key's line in settings.ini, if the file has it.
    void SetSettingsIniValue(const fs::path& path, const std::string& key, const std::string& value)
    {
        std::ifstream in(path, std::ios::binary);
        std::string text;
        bool found = false;
        for (std::string line; std::getline(in, line);)
        {
            const std::size_t b = line.find_first_not_of(" \t"), eq = line.find('=');
            if (b != std::string::npos && eq != std::string::npos && eq > b && line[b] != ';' && line[b] != '#')
            {
                std::string k = line.substr(b, eq - b);
                k.erase(k.find_last_not_of(" \t") + 1);
                if (k == key)
                {
                    line = key + " = " + value + (line.back() == '\r' ? "\r" : "");
                    found = true;
                }
            }
            text += line + "\n";
        }
        in.close();
        if (found)
            WriteWhole(path, text);
    }

    // What Auto-optimize last wrote into settings.ini (key=value lines, config\auto-wrote.ini): a value there that
    // is still the same is Auto's, anything else is the player's.
    fs::path AutoWroteFile() { return ConfigFile(L"auto-wrote.ini"); }
    std::map<std::string, std::string> AutoWrote()
    {
        std::map<std::string, std::string> kv;
        std::ifstream in(AutoWroteFile(), std::ios::binary);
        for (std::string line; std::getline(in, line);)
            if (const auto eq = line.find('='); eq != std::string::npos)
                kv[line.substr(0, eq)] = line.substr(eq + 1);
        return kv;
    }
    // The player's own choice for that key: "" when there is none, or when Auto put the value there.
    std::string PlayersValue(const char* key)
    {
        const std::string v = SettingsIniValue(SettingsFile(), key);
        const auto wrote = AutoWrote();
        const auto it = wrote.find(key);
        return it != wrote.end() && it->second == v ? std::string() : v;
    }

    // "Controller" on Vodka and PascalVODKA, which do not read LARP_CONTROLS: two lines at the end of the bindings.ini
    // they use (the last Enabled wins), taken away again for the other choices. Not their LARP_MNK variable: a
    // LARP_ variable that changes makes them describe every pipeline again.
    void VodkaKeyboard(const fs::path& bin, const fs::path& data, bool on)
    {
        static const std::string kOff = "# Hleb: Controller chosen in Settings\nEnabled = 0\n";
        std::error_code ec;
        fs::path file = bin / L"bindings.ini";
        if (!fs::exists(file, ec) && fs::exists(data / L"larp" / L"bindings.ini", ec))
            file = data / L"larp" / L"bindings.ini";
        std::string text;
        {
            std::ifstream in(file, std::ios::binary);
            text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        const std::size_t at = text.find(kOff);
        if (on == (at == std::string::npos))
            return;
        if (on)
            text.erase(at, kOff.size());
        else
            text += (text.empty() || text.back() == '\n' ? "" : "\n") + kOff;
        if (text.empty())
        {
            fs::remove(file, ec);   // it held nothing else: the runner writes its own with its default keys
            return;
        }
        WriteWhole(file, text);
    }

    // What every larp-family runner (Gimzzy, Vodka, PascalVODKA, LarpCity) needs from the launcher beside
    // the picture settings; the player's extra-env.txt, read after, still wins.
    void RunnerExtras(const fs::path& runner, const fs::path& bin, std::vector<std::wstring>& vars)
    {
        ProbeHardware();
        // Output size: each of them tells the game the screen is 3840x2160 (a console's 4K set) unless
        // LARP_RESOLUTION says otherwise, so on a 1080p screen the game drew a 4K picture and the upscaler
        // worked from two thirds of 4K, four times the pixels of two thirds of 1080p. The largest of the
        // sizes they all list that fits the screen; left alone when the player chose one in F10 (settings.ini).
        const std::string chosen = SettingsIniValue(SettingsFile(), "resolution");
        if ((chosen.empty() || chosen == "default") && g_hw.screenW > 0 && g_hw.screenH > 0)
        {
            static const int kSizes[][2] = { { 3840, 2160 }, { 2560, 1440 }, { 1920, 1080 }, { 1664, 936 }, { 1280, 720 } };
            for (const auto& s : kSizes)
                if (s[0] <= g_hw.screenW && s[1] <= g_hw.screenH)
                {
                    vars.push_back(L"LARP_RESOLUTION=" + std::to_wstring(s[0]) + L"x" + std::to_wstring(s[1]));
                    break;
                }
        }
        const bool gimzzy = _wcsicmp(runner.filename().c_str(), L"larp.exe") == 0 && _wcsnicmp(ActiveRuntime().c_str(), L"larpcity", 8) != 0;
        if (!gimzzy)
            return;
        // Gimzzy 4.7 (its launch.ps1 does these; Hleb starts larp.exe itself):
        // mouse and keyboard only with LARP_MNK_BINDINGS (the file is written with the shipped keys if missing)
        if (g_controls != 1)
            vars.push_back(L"LARP_MNK_BINDINGS=" + (bin / L"bindings.ini").wstring());
        if (g_controls == 2)
            vars.push_back(L"LARP_KEY_ICONS=keyboard");
        // its window switch (LARP_DISPLAY_MODE is a WxH there, so "windowed" did nothing)
        vars.push_back(std::wstring(L"LARP_FULLSCREEN=") + (g_display == 1 ? L"off" : L"on"));
        // NVIDIA on Windows: textures broke from the second start on without it (GimzzyLarp #40, on by default
        // after 4.7). Part of its pipeline stamp: one rebuild, then never changed. It skips itself on Wine.
        if (!OnWine() && g_hw.vendor == autoopt::kNvidia)
            vars.push_back(L"LARP_SAMPLER_ORDER=1");
        // Intel Core Ultra: fewer recording threads, as its launch.ps1 (freezes otherwise, a tester's report).
        if (CpuName().find(L"Core(TM) Ultra") != std::wstring::npos)
            vars.push_back(L"LARP_SUBRENDER_WORKERS=5");
        // MFG Unlocker (bin\mfg): its menu off Backspace (bound to a game key) and no first-start popup.
        const fs::path ui = bin / L"RTX40MFG-UI.ini";
        std::error_code ec;
        if (fs::exists(bin / L"mfg", ec))
        {
            std::ifstream in(ui, std::ios::binary);
            std::string text, line;
            bool overlay = false;
            while (std::getline(in, line))
            {
                std::string t = line;
                if (!t.empty() && t.back() == '\r')
                    t.pop_back();
                const std::size_t b = t.find_first_not_of(" \t");
                if (b != std::string::npos && (t.compare(b, 9, "ToggleKey") == 0 || t.compare(b, 20, "FirstLaunchMenuShown") == 0))
                    continue;
                text += t + "\r\n";
                if (t == "[Overlay]")
                {
                    text += "ToggleKey=135\r\nFirstLaunchMenuShown=1\r\n";
                    overlay = true;
                }
            }
            in.close();
            if (!overlay)
                text += "[Overlay]\r\nToggleKey=135\r\nFirstLaunchMenuShown=1\r\n";
            std::ofstream(ui, std::ios::binary | std::ios::trunc) << text;
        }
    }

    // The picture settings Auto-optimize gives: its variable and the key in settings.ini.
    static const std::pair<const wchar_t*, const char*> kAutoKeys[] = {
        { L"LARP_UPSCALER", "upscaler" },
        { L"LARP_UPSCALER_SCALE", "upscaler_mode" },
        { L"LARP_TEXTURE_DETAIL", "texture_detail" },
        { L"LARP_FRAME_RATE", "frame_rate" },
        { L"LARP_FRAME_GENERATION", "frame_generation" },
        { L"LARP_FRAME_GENERATOR", "frame_generator" },
        { L"LARP_REFLEX", "reflex" },
        { L"LARP_SHARPENING", "upscaler_sharpening" },
        { L"LARP_DRAW_SCALE", "draw_scale" },
        { L"LARP_CROWD_DENSITY", "crowd_density" },
        { L"LARP_TRAFFIC_DENSITY", "traffic_density" },
        { L"LARP_SHADOW_FAR_EVERY", "far_shadows" },   // the comparison test only
    };

    // Moves the optimizer's picture settings from the variables into settings.ini, for each key the file
    // already has (the runner wrote it, so it reads it); a key it lacks stays a variable.
    // `path`: settings.ini (a copy for --auto-status); `moved`, if given, gets each "key = value" written.
    // A key an earlier start wrote that Auto no longer gives (other emulator, fewer lighter-world steps) goes back
    // to "default", unless the player changed it since.
    // With Auto off only the frame-rate limit of Settings moves; the rest of the file is the player's.
    void MoveAutoToSettingsIni(std::vector<std::wstring>& vars, const fs::path& path, std::vector<std::string>* moved = nullptr)
    {
        const bool keyed = KeysPipelinesOnVariables();
        std::vector<std::string> lines;
        {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                return;   // not written yet: the first start keeps the variables
            for (std::string l; std::getline(in, l);)
                lines.push_back(l + "\n");
        }
        const auto trim = [](std::string t) {
            const auto a = t.find_first_not_of(" \t\r\n"), b = t.find_last_not_of(" \t\r\n");
            return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
        };
        bool changed = false;
        std::map<std::string, std::string> wrote;
        for (auto it = vars.begin(); keyed && it != vars.end();)
        {
            const auto eq = it->find(L'=');
            const std::wstring name = it->substr(0, eq);
            std::string value = eq == std::wstring::npos ? "" : Narrow(it->substr(eq + 1));
            const char* key = nullptr;
            for (const auto& k : kAutoKeys)
                if (_wcsicmp(name.c_str(), k.first) == 0 && (g_auto || name == L"LARP_FRAME_RATE"))
                    key = k.second;
            if (key && std::string(key) == "upscaler_mode")
            {
                // The file takes the mode's name: 0.333 is not a third to its 1e-4 tolerance.
                const char* mode = nullptr;
                for (const autoopt::Rung& r : autoopt::kLadder)
                    if (value == r.scale)
                        mode = r.upscalerMode;
                key = mode ? key : nullptr;
                if (mode)
                    value = mode;
            }
            std::size_t at = lines.size();
            for (std::size_t i = 0; key && i < lines.size(); ++i)
                if (const auto e = lines[i].find('='); e != std::string::npos && lines[i][0] != '#' && lines[i][0] != ';' &&
                                                       _stricmp(trim(lines[i].substr(0, e)).c_str(), key) == 0)
                    at = i;
            if (at == lines.size())
            {
                ++it;
                continue;
            }
            const std::string line = std::string(key) + " = " + value + (lines[at].find('\r') != std::string::npos ? "\r\n" : "\n");
            if (moved)
                moved->push_back(trim(line));
            wrote[key] = value;
            if (lines[at] != line)
            {
                lines[at] = line;
                changed = true;
            }
            it = vars.erase(it);
        }
        const std::map<std::string, std::string> before = AutoWrote();
        for (const auto& [key, value] : before)
        {
            if (wrote.count(key))
                continue;
            if (!g_auto)
            {
                wrote[key] = value;   // still Auto's, for when it is on again
                continue;
            }
            for (std::string& l : lines)
                if (const auto e = l.find('='); e != std::string::npos && l[0] != '#' && l[0] != ';' && trim(l.substr(0, e)) == key && trim(l.substr(e + 1)) == value)
                {
                    l = key + " = default" + (l.find('\r') != std::string::npos ? "\r\n" : "\n");
                    changed = true;
                    if (moved)
                        moved->push_back(trim(l));
                }
        }
        std::string text;
        for (const std::string& l : lines)
            text += l;
        if (changed && !WriteWhole(path, text))
            return;
        if (!moved && wrote != before)   // `moved`: a preview on a copy
        {
            std::string list;
            for (const auto& [key, value] : wrote)
                list += key + "=" + value + "\n";
            WriteWhole(AutoWroteFile(), list);
        }
    }

    // One value per name in an environment block, the last given (names compared without case, as Windows does).
    void KeepLastOfEach(std::vector<std::wstring>& vars)
    {
        std::vector<std::wstring> kept;
        std::set<std::wstring> seen;
        for (auto it = vars.rbegin(); it != vars.rend(); ++it)
        {
            std::wstring name = it->substr(0, it->find(L'='));
            CharUpperBuffW(name.data(), static_cast<DWORD>(name.size()));
            if (seen.insert(name).second)
                kept.push_back(*it);
        }
        vars.assign(kept.rbegin(), kept.rend());
    }

    // Settings > Auto-optimize: what it found and what it chose.
    std::wstring AutoStatus()
    {
        LoadAutoState();
        std::wstring s = Widen(g_hw.gpu.empty() ? std::string("graphics card not read") : g_hw.gpu) + L", " +
                         (g_hw.vramMB ? std::to_wstring((g_hw.vramMB + 512) >> 10) + L" GB, " : std::wstring()) + std::to_wstring(g_hw.cores) + L" cores, " + std::to_wstring((g_hw.ramMB + 512) >> 10) + L" GB RAM, " +
                         std::to_wstring(g_hw.refreshHz) + L" Hz.\n";
        const bool emulated = OnMeshEmulation();
        const std::wstring goal = std::to_wstring(autoopt::GoalOf(g_opt, g_hw));
        s += T(L"Aim on this card: ", L"Objectif sur cette carte : ") + goal + T(L" FPS or more.\n\n", L" FPS ou plus.\n\n");
        const autoopt::FgPlan fg = autoopt::PlanFrameGeneration(g_opt, g_hw.refreshHz);
        if (emulated)
        {
            s += T(L"No mesh shaders on this card: ", L"Pas de mesh shaders sur cette carte : ") + EmuTitle(ActiveRuntime()) +
                 T(L" emulates them. ", L" les émule. ");
            if (fg.multiplier >= 2)
                s += T(L"Frame generation (MVFG) shows each real frame ", L"La génération d'images (MVFG) montre chaque image réelle ") +
                     std::to_wstring(fg.multiplier) + T(L" times", L" fois") +
                     (g_opt.phase == autoopt::Phase::Searching
                          ? T(L" while the real rate is measured", L" pendant la mesure du rythme réel")
                          : T(L", the real rate held at ", L", rythme réel tenu à ") + std::to_wstring(fg.cap) + T(L" so they land evenly", L" pour un affichage régulier")) +
                     L".\n\n";
            if (const std::wstring old = OldDriver(); !old.empty())
                s += T(L"Old NVIDIA driver (", L"Ancien pilote NVIDIA (") + old + T(L"): install 582.78 or newer.\n\n", L") : installez le 582.78 ou plus récent.\n\n");
        }
        else if (!autoopt::GateOf(g_hw.caps).ok)
        {
            if (CanUseMeshEmulation())
                s += T(L"This card needs PascalVODKA, an emulator made for GTX 10 cards. Press Play and Hleb installs it.",
                       L"Cette carte a besoin de PascalVODKA, un émulateur conçu pour les cartes GTX 10. Appuyez sur Jouer et Hleb l'installe.");
            else
                s += T(L"This card lacks features the game needs, so no setting can make it run.",
                       L"Il manque à cette carte des fonctions nécessaires au jeu : aucun réglage ne peut le faire tourner.");
            return s;
        }
        const autoopt::Rung& r = autoopt::kLadder[static_cast<std::size_t>(g_opt.rung)];
        s += T(L"Now: ", L"Actuel : ") + Widen(r.name) + L", " + ShowValue(Widen(autoopt::Upscaler(g_hw))) + L", " + T(L"cap ", L"limite ") + std::to_wstring(emulated ? fg.cap : g_opt.cap) +
             L" FPS";
        if (const std::wstring extra = ExtraStepsText(ExtraStepsOffered() > 0 ? g_opt.extra : 0); !extra.empty())
            s += L", " + extra;
        s += L".\n";
        switch (g_opt.phase)
        {
        case autoopt::Phase::Settled: s += T(L"Settled: holds ", L"Stable : tient ") + goal + T(L" FPS or more.", L" FPS ou plus."); break;
        case autoopt::Phase::CpuLimited:
            s += T(L"Limited by the CPU / emulation: lower graphics would not add frames.", L"Limité par le processeur / l'émulation : baisser les graphismes n'ajouterait pas d'images.");
            break;
        case autoopt::Phase::Unreachable: s += goal + T(L" FPS is out of reach on this card, even at the lightest settings.", L" FPS hors de portée sur cette carte, même au plus léger."); break;
        default: s += T(L"Learning: each session of 2 minutes or more of play moves it a step.", L"Apprentissage : chaque session de 2 minutes de jeu ou plus l'ajuste d'un cran."); break;
        }
        if (!g_opt.lastNote.empty())
            s += std::wstring(L"\n") + T(L"Last: ", L"Dernier : ") + Widen(g_opt.lastNote);
        return s;
    }

    // Settings > Runtime: each runtime and what Auto-optimize measured with it, so the faster one shows.
    std::wstring RuntimesStatus()
    {
        std::wstring s = T(L"The program that runs the game. Each keeps its own shader cache (the first start of one builds it, "
                           L"about 20 GB) and its own learnt settings; the saves are shared.\n",
                           L"Le programme qui fait tourner le jeu. Chacun garde son cache de shaders (le premier lancement le construit, "
                           L"environ 20 Go) et ses réglages appris ; les sauvegardes sont communes.\n");
        for (const std::wstring& rt : Runtimes())
        {
            std::ifstream in(AutoStateFileOf(rt), std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const autoopt::State st = autoopt::Load(text);
            s += L"\n" + EmuTitle(rt) + L": ";
            if (st.sessions == 0 || st.lastMedian <= 0)
                s += T(L"not measured yet", L"pas encore mesuré");
            else
            {
                wchar_t b[160];
                swprintf_s(b, L"%.0f FPS typical, %.0f in slow stretches (%hs)", st.lastMedian, st.lastLow,
                           st.rung >= 0 ? autoopt::kLadder[static_cast<std::size_t>(st.rung)].name : "?");
                s += b;
            }
        }
        return s;
    }
