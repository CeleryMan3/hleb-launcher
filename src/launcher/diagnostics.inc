    // --- Performance diagnosis (diagnose_core.hpp): the game watched while it runs ---------------------
    // A low-priority thread samples the game twice a second, with Windows' own counters (no administrator
    // rights, no other program): how busy the card's engines are, video memory, each game thread, reading, and
    // on NVIDIA cards temperature, clock and slow-downs for heat (nvml.dll, part of the driver). The emulator's
    // own log gives the frame rate and, on PascalVODKA with the detailed timer on, the converter's card time.
    // Content\logs\diagnostics\<date>-<emulator>.csv has every sample, .json the result; the last 10 kept (70 during a comparison test).
    // Nothing is changed while the game runs. A figure not available stays empty (csv) or null (json).
    fs::path LogsDir();   // logs.inc
    fs::path SessionLogFile();
    std::string WithoutUser(std::string text);
    std::string TailOf(const fs::path& p, std::uintmax_t most);

    void HoldConverterBack(bool hold);   // launcher.cpp, beside the cover

    // meshemu\gpuprof.txt, the converter's own switch. Only a file Hleb made is ever taken away.
    void PutConverterTimer()
    {
        const std::wstring rt = ActiveRuntime();
        if (!IsMeshEmulatingRuntime(rt))
            return;
        const fs::path file = g_content / L"runtimes" / rt / L"meshemu" / L"gpuprof.txt";
        const std::string mark = "Made by Hleb Launcher (Settings > Performance > Converter timer).";
        std::error_code ec;
        const bool there = fs::exists(file, ec);
        if (ConverterTimed() && !there)
            std::ofstream(file, std::ios::binary) << mark;
        else if (!ConverterTimed() && there && TailOf(file, 200).rfind(mark, 0) == 0)
            fs::remove(file, ec);
    }

    // --- The memory sticks and the game's drive ---
    const std::vector<pcparts::Stick>& Sticks()
    {
        static const std::vector<pcparts::Stick> sticks = [] {
            const DWORD kRaw = 'RSMB';
            const UINT size = GetSystemFirmwareTable(kRaw, 0, nullptr, 0);
            std::vector<std::uint8_t> raw(size);
            if (size <= 8 || GetSystemFirmwareTable(kRaw, 0, raw.data(), size) != size)
                return std::vector<pcparts::Stick>{};
            return pcparts::SticksOf({ raw.begin() + 8, raw.end() });   // behind RawSMBIOSData's head
        }();
        return sticks;
    }
    pcparts::Drive GameDrive()
    {
        wchar_t volume[MAX_PATH] = {};
        if (!GetVolumePathNameW(GameDir().c_str(), volume, MAX_PATH) || volume[1] != L':')
            return pcparts::Drive::Unknown;
        const HANDLE h = CreateFileW((std::wstring(L"\\\\.\\") + volume[0] + L":").c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);   // no rights asked
        if (h == INVALID_HANDLE_VALUE)
            return pcparts::Drive::Unknown;
        int bus = -1, seeks = -1;
        DWORD got = 0;
        STORAGE_PROPERTY_QUERY q{};
        q.QueryType = PropertyStandardQuery;
        q.PropertyId = StorageDeviceProperty;
        alignas(8) BYTE room[1024] = {};
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), room, sizeof(room), &got, nullptr) && got >= offsetof(STORAGE_DEVICE_DESCRIPTOR, RawPropertiesLength))
            bus = static_cast<int>(reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(room)->BusType);
        q.PropertyId = StorageDeviceSeekPenaltyProperty;
        DEVICE_SEEK_PENALTY_DESCRIPTOR d{};
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), &d, sizeof(d), &got, nullptr) && got >= sizeof(d))
            seeks = d.IncursSeekPenalty ? 1 : 0;
        CloseHandle(h);
        return pcparts::DriveOf(bus, seeks);
    }
    // What the player can put right in the PC itself, one line each.
    std::wstring PartsAdvice()
    {
        std::wstring s;
        if (pcparts::Channels(Sticks()) == 1)
            s += std::wstring(L"\n\n") + T(L"The PC's memory works on one channel, at half its speed. Two equal sticks in the slots the board's manual names fix that.",
                                           L"La mémoire du PC fonctionne sur un seul canal, à moitié de sa vitesse. Deux barrettes égales dans les emplacements indiqués par le manuel de la carte mère règlent cela.");
        if (const auto [now, can] = pcparts::Slower(Sticks()); now)
            s += std::wstring(L"\n\n") + T(L"The PC's memory runs at ", L"La mémoire du PC tourne à ") + std::to_wstring(now) + T(L" and can do ", L" et peut atteindre ") + std::to_wstring(can) +
                 T(L" MT/s. XMP in the BIOS sets it.", L" MT/s. XMP dans le BIOS l'active.");
        if (GameDrive() == pcparts::Drive::Hard)
            s += std::wstring(L"\n\n") + T(L"The game is on a hard disk. On an SSD it stutters less.", L"Le jeu est sur un disque dur. Sur un SSD, il saccade moins.");
        return s;
    }

    namespace diagrun
    {
        constexpr DWORD kEvery = 500;   // ms

        fs::path Dir() { return LogsDir() / L"diagnostics"; }
        fs::path LatestFile(const std::wstring& runtime) { return Dir() / (L"latest-" + runtime + L".ini"); }
        // On a GTX 10 one session is timed by what the card draws (trees, shadows, the converter), without being asked
        // for: the second one measured, when the shaders are made. Its result stays in this file, so it happens once.
        fs::path TimedFile(const std::wstring& runtime) { return Dir() / (L"card-time-" + runtime + L".json"); }
        bool TimeThisOne()
        {
            std::error_code ec;
            return g_auto && OnMeshEmulation() && fs::exists(LatestFile(ActiveRuntime()), ec) && !fs::exists(TimedFile(ActiveRuntime()), ec);
        }

        // --- The card, by Windows' performance counters (Task Manager's) ---
        class GpuCounters
        {
        public:
            GpuCounters()
            {
                if (PdhOpenQueryW(nullptr, 0, &m_query) != ERROR_SUCCESS)
                {
                    m_query = nullptr;
                    return;
                }
                const auto add = [&](const wchar_t* path) {
                    PDH_HCOUNTER c = nullptr;
                    return PdhAddEnglishCounterW(m_query, path, 0, &c) == ERROR_SUCCESS ? c : nullptr;
                };
                m_engine = add(L"\\GPU Engine(*)\\Utilization Percentage");
                m_dedicated = add(L"\\GPU Process Memory(*)\\Dedicated Usage");
                m_shared = add(L"\\GPU Process Memory(*)\\Shared Usage");
                m_card = add(L"\\GPU Adapter Memory(*)\\Dedicated Usage");
                m_readWait = add(L"\\PhysicalDisk(_Total)\\Avg. Disk sec/Read");
                m_queue = add(L"\\PhysicalDisk(_Total)\\Current Disk Queue Length");
                m_fromDisk = add(L"\\Memory\\Pages Input/sec");
                m_speed = add(L"\\Processor Information(_Total)\\% Processor Performance");
                m_base = add(L"\\Processor Information(_Total)\\Processor Frequency");
                if (m_engine || m_dedicated || m_readWait || m_speed)
                    PdhCollectQueryData(m_query);
            }
            ~GpuCounters()
            {
                if (m_query)
                    PdhCloseQuery(m_query);
            }
            GpuCounters(const GpuCounters&) = delete;
            GpuCounters& operator=(const GpuCounters&) = delete;

            struct Now { double card = diag::kNone, game = diag::kNone, vramMB = diag::kNone, sharedMB = diag::kNone, readWaitMs = diag::kNone, diskQueue = diag::kNone, pagesFromDisk = diag::kNone, cpuMHz = diag::kNone; };
            Now Read(DWORD pid)
            {
                Now n;
                if ((!m_engine && !m_dedicated && !m_readWait && !m_speed) || PdhCollectQueryData(m_query) != ERROR_SUCCESS)
                    return n;
                const auto one = [](PDH_HCOUNTER c) {
                    PDH_FMT_COUNTERVALUE v{};
                    return c && PdhGetFormattedCounterValue(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr, &v) == ERROR_SUCCESS && (v.CStatus == PDH_CSTATUS_VALID_DATA || v.CStatus == PDH_CSTATUS_NEW_DATA) ? v.doubleValue
                                                                                                                                                                                                             : diag::kNone;
                };
                if (const double wait = one(m_readWait); wait > 0)
                    n.readWaitMs = 1000 * wait;   // 0: nothing was read
                n.diskQueue = one(m_queue);
                n.pagesFromDisk = one(m_fromDisk);
                if (const double mhz = one(m_base) * one(m_speed) / 100; mhz > 0)
                    n.cpuMHz = mhz;   // with turbo, and with any slowing down for heat
                const std::wstring mine = L"pid_" + std::to_wstring(pid) + L"_";
                const auto luidOf = [](const std::wstring& name) {   // "..luid_0x00000000_0x0000D1A5_phys_0.."
                    const auto a = name.find(L"luid_"), b = name.find(L"_phys_", a == std::wstring::npos ? 0 : a);
                    return a == std::wstring::npos || b == std::wstring::npos ? std::wstring() : name.substr(a, b - a);
                };
                // The card the game draws on: the one holding most of its memory, else the one it works most.
                std::map<std::wstring, double> memory, shared;
                for (const auto& [name, v] : Values(m_dedicated))
                    if (name.rfind(mine, 0) == 0)
                        memory[luidOf(name)] += v / 1048576;
                for (const auto& [name, v] : Values(m_shared))
                    if (name.rfind(mine, 0) == 0)
                        shared[luidOf(name)] += v / 1048576;
                std::map<std::wstring, double> card, game;   // per engine
                std::map<std::wstring, double> worked;       // per card, by the game
                for (const auto& [name, v] : Values(m_engine))
                {
                    const auto a = name.find(L"luid_");
                    if (a == std::wstring::npos)
                        continue;
                    const std::wstring engine = name.substr(a);
                    card[engine] += v;
                    if (name.rfind(mine, 0) == 0)
                    {
                        game[engine] += v;
                        worked[luidOf(name)] += v;
                    }
                }
                std::wstring luid;
                for (const auto* from : { &worked, &memory })   // memory last: it wins
                {
                    double most = 0;
                    for (const auto& [l, v] : *from)
                        if (v > most)
                            most = v, luid = l;
                }
                if (luid.empty())
                    return n;
                const auto busiest = [&](const std::map<std::wstring, double>& engines) {
                    double most = diag::kNone;
                    for (const auto& [e, v] : engines)
                        if (e.rfind(luid, 0) == 0 && !(v <= most))
                            most = std::min(v, 100.0);
                    return most;
                };
                n.card = busiest(card);
                n.game = busiest(game);
                if (memory.count(luid))
                    n.vramMB = memory[luid];
                if (shared.count(luid))
                    n.sharedMB = shared[luid];
                // Full is about the card, whoever filled it.
                for (const auto& [name, v] : Values(m_card))
                    if (luidOf(name) == luid)
                        n.vramMB = std::max(Known0(n.vramMB), v / 1048576);
                return n;
            }

        private:
            static double Known0(double v) { return diag::Known(v) ? v : 0; }
            std::vector<std::pair<std::wstring, double>> Values(PDH_HCOUNTER counter)
            {
                std::vector<std::pair<std::wstring, double>> out;
                if (!counter)
                    return out;
                DWORD bytes = 0, count = 0;
                if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count, nullptr) != static_cast<PDH_STATUS>(PDH_MORE_DATA) || !bytes)
                    return out;
                bytes += 4096;   // a program may start in between
                m_buffer.resize(bytes);
                auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(m_buffer.data());
                if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count, items) != ERROR_SUCCESS)
                    return out;
                for (DWORD i = 0; i < count; ++i)
                    if (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
                        out.emplace_back(items[i].szName, items[i].FmtValue.doubleValue);
                return out;
            }
            PDH_HQUERY m_query = nullptr;
            PDH_HCOUNTER m_engine = nullptr, m_dedicated = nullptr, m_shared = nullptr, m_card = nullptr, m_readWait = nullptr, m_queue = nullptr, m_fromDisk = nullptr, m_speed = nullptr, m_base = nullptr;
            std::vector<BYTE> m_buffer;
        };

        // --- NVIDIA's monitoring library (with the driver, in System32): heat, clock, power ---
        struct CardState
        {
            double busy = diag::kNone, usedMB = diag::kNone, tempC = diag::kNone, clockMHz = diag::kNone, powerW = diag::kNone, hot = diag::kNone, memClockMHz = diag::kNone;
        };
        // Slowed down for heat: software thermal, hardware (heat or power brake), hardware thermal.
        constexpr unsigned long long kHotReasons = 0x20 | 0x8 | 0x40;

        class Nvml
        {
        public:
            Nvml()
            {
                m_dll = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                if (!m_dll)
                    return;
                const auto init = Get<int()>("nvmlInit_v2");
                const auto byIndex = Get<int(unsigned, void**)>("nvmlDeviceGetHandleByIndex_v2");
                const auto count = Get<int(unsigned*)>("nvmlDeviceGetCount_v2");
                const auto name = Get<int(void*, char*, unsigned)>("nvmlDeviceGetName");
                m_temp = Get<int(void*, int, unsigned*)>("nvmlDeviceGetTemperature");
                m_clock = Get<int(void*, int, unsigned*)>("nvmlDeviceGetClockInfo");
                m_power = Get<int(void*, unsigned*)>("nvmlDeviceGetPowerUsage");
                m_why = Get<int(void*, unsigned long long*)>("nvmlDeviceGetCurrentClocksThrottleReasons");
                m_load = Get<int(void*, unsigned*)>("nvmlDeviceGetUtilizationRates");
                if (!init || !byIndex || !count || init() != 0)
                    return;
                m_up = true;
                unsigned n = 0;
                if (count(&n) != 0)
                    return;
                // The card the game uses, by name; one NVIDIA card: that one.
                for (unsigned i = 0; i < n; ++i)
                {
                    void* d = nullptr;
                    char text[96]{};
                    if (byIndex(i, &d) != 0)
                        continue;
                    if (n == 1 || (name && name(d, text, sizeof(text)) == 0 && g_hw.gpu.find(text) != std::string::npos))
                    {
                        m_device = d;
                        break;
                    }
                }
            }
            ~Nvml()
            {
                if (m_up)
                    if (const auto down = Get<int()>("nvmlShutdown"))
                        down();
                if (m_dll)
                    FreeLibrary(m_dll);
            }
            Nvml(const Nvml&) = delete;
            Nvml& operator=(const Nvml&) = delete;

            CardState Read() const
            {
                CardState s;
                if (!m_device)
                    return s;
                unsigned v = 0, load[2]{};
                unsigned long long why = 0;
                if (m_load && m_load(m_device, load) == 0)
                    s.busy = load[0];
                if (m_temp && m_temp(m_device, 0, &v) == 0)
                    s.tempC = v;
                if (m_clock && m_clock(m_device, 0, &v) == 0)
                    s.clockMHz = v;
                if (m_clock && m_clock(m_device, 2, &v) == 0)
                    s.memClockMHz = v;
                if (m_power && m_power(m_device, &v) == 0)
                    s.powerW = v / 1000.0;
                if (m_why && m_why(m_device, &why) == 0)
                    s.hot = (why & kHotReasons) ? 1 : 0;
                return s;
            }

        private:
            template <class F>
            F* Get(const char* name) const { return reinterpret_cast<F*>(reinterpret_cast<void*>(GetProcAddress(m_dll, name))); }
            HMODULE m_dll = nullptr;
            void* m_device = nullptr;
            bool m_up = false;
            int (*m_temp)(void*, int, unsigned*) = nullptr;
            int (*m_clock)(void*, int, unsigned*) = nullptr;
            int (*m_power)(void*, unsigned*) = nullptr;
            int (*m_why)(void*, unsigned long long*) = nullptr;
            int (*m_load)(void*, unsigned*) = nullptr;
        };

        // Wine has neither of the two above. HLEB_GPU_FEED names a file that Linux's nvidia-smi keeps adding to:
        // --query-gpu=utilization.gpu,memory.used,temperature.gpu,clocks.gr,power.draw,clocks_event_reasons.active
        // --format=csv,noheader,nounits -lms 500
        class Feed
        {
        public:
            Feed()
            {
                wchar_t p[1024]{};
                if (GetEnvironmentVariableW(L"HLEB_GPU_FEED", p, 1024))
                    m_file = p;
            }
            CardState Read()
            {
                CardState s;
                if (m_file.empty())
                    return s;
                std::error_code ec;
                const std::uintmax_t size = fs::file_size(m_file, ec);
                if (ec)
                    return s;
                if (size != m_size)
                    m_size = size, m_grew = GetTickCount64();
                if (GetTickCount64() - m_grew > 3000)
                    return s;   // stopped
                std::string text = TailOf(m_file, 400);
                text.resize(text.rfind('\n') + 1);   // whole lines
                if (text.size() < 2)
                    return s;
                const auto from = text.rfind('\n', text.size() - 2);
                unsigned long long why = 0;
                double v[6]{};
                if (std::sscanf(text.c_str() + (from == std::string::npos ? 0 : from + 1), "%lf, %lf, %lf, %lf, %lf, %llx, %lf", &v[0], &v[1], &v[2], &v[3], &v[4], &why, &v[5]) < 6)
                    return s;
                if (v[5] > 0)
                    s.memClockMHz = v[5];
                s.busy = v[0], s.usedMB = v[1], s.tempC = v[2], s.clockMHz = v[3], s.powerW = v[4];
                s.hot = (why & kHotReasons) ? 1 : 0;
                return s;
            }

        private:
            fs::path m_file;
            std::uintmax_t m_size = 0;
            std::uint64_t m_grew = 0;
        };

        // --- The game's threads ---
        std::uint64_t Ticks(const FILETIME& f) { return (static_cast<std::uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; }

        class Threads
        {
        public:
            explicit Threads(DWORD pid) : m_pid(pid) {}
            ~Threads()
            {
                for (auto& [id, t] : m_all)
                    CloseHandle(t.handle);
            }
            Threads(const Threads&) = delete;
            Threads& operator=(const Threads&) = delete;

            // Threads started since the last look. Every few seconds: the list is the whole PC's.
            void Find()
            {
                const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
                if (all == INVALID_HANDLE_VALUE)
                    return;
                THREADENTRY32 e{};
                e.dwSize = sizeof(e);
                for (BOOL more = Thread32First(all, &e); more; more = Thread32Next(all, &e))
                    if (e.th32OwnerProcessID == m_pid && !m_all.count(e.th32ThreadID))
                        if (const HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, e.th32ThreadID))
                        {
                            One t;
                            t.handle = h;
                            t.sample = t.window = Used(h);
                            m_all.emplace(e.th32ThreadID, t);
                        }
                CloseHandle(all);
            }
            // The busiest thread since the last call, % of a core, and all of them together in cores. Windows counts
            // in steps of 15.6 ms. (Summed here: Wine gives another program's GetProcessTimes as next to nothing.)
            double Busiest(double seconds, double* cores)
            {
                double most = diag::kNone;
                *cores = m_all.empty() ? diag::kNone : 0;
                for (auto& [id, t] : m_all)
                {
                    const std::uint64_t now = Used(t.handle);
                    t.now = std::max(now, t.now);
                    const double share = 100 * static_cast<double>(t.now - std::min(t.sample, t.now)) / 1e7 / seconds;
                    t.sample = t.now;
                    *cores += share / 100;
                    if (!(share <= most))
                        most = share;
                }
                return most;
            }
            // The same over a whole window: one thread all along, not whichever was busiest at each moment.
            double WindowBusiest(double seconds, std::string* name)
            {
                double most = diag::kNone;
                HANDLE who = nullptr;
                DWORD id = 0;
                for (auto& [tid, t] : m_all)
                {
                    const double share = 100 * static_cast<double>(t.now - std::min(t.window, t.now)) / 1e7 / seconds;
                    t.window = t.now;
                    if (!(share <= most))
                        most = share, who = t.handle, id = tid;
                }
                if (who)
                    *name = NameOf(who, id);
                return most;
            }

        private:
            struct One
            {
                HANDLE handle = nullptr;
                std::uint64_t now = 0, sample = 0, window = 0;
            };
            static std::uint64_t Used(HANDLE h)
            {
                FILETIME made{}, gone{}, k{}, u{};
                return GetThreadTimes(h, &made, &gone, &k, &u) ? Ticks(k) + Ticks(u) : 0;
            }
            static std::string NameOf(HANDLE h, DWORD id)
            {
                using F = HRESULT(WINAPI*)(HANDLE, PWSTR*);
                static const F get = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetThreadDescription")));
                PWSTR text = nullptr;
                std::string name;
                if (get && SUCCEEDED(get(h, &text)) && text)
                {
                    name = Narrow(text);
                    LocalFree(text);
                }
                return name.empty() ? "thread " + std::to_string(id) : name;
            }
            DWORD m_pid;
            std::map<DWORD, One> m_all;
        };

        // The new whole lines of a log that is being written.
        class Follower
        {
        public:
            explicit Follower(fs::path p) : m_path(std::move(p)) {}
            template <class F>
            void Read(F line)
            {
                std::error_code ec;
                const std::uintmax_t size = fs::file_size(m_path, ec);
                if (ec || size == m_at)
                    return;
                if (size < m_at)
                    m_at = 0;   // started again
                std::ifstream in(m_path, std::ios::binary);
                in.seekg(static_cast<std::streamoff>(m_at));
                std::string text(static_cast<std::size_t>(std::min<std::uintmax_t>(size - m_at, 4 << 20)), '\0');
                in.read(text.data(), static_cast<std::streamsize>(text.size()));
                text.resize(static_cast<std::size_t>(in.gcount()));
                const std::size_t whole = text.rfind('\n') + 1;
                m_at += whole ? whole : text.size() >= (4 << 20) ? text.size() : 0;
                text.resize(whole);
                std::istringstream lines(text);
                for (std::string l; std::getline(lines, l);)
                    line(l);
            }

        private:
            fs::path m_path;
            std::uintmax_t m_at = 0;
        };

        // --- A run ---
        struct Start
        {
            HANDLE game = nullptr;   // its own handle
            DWORD pid = 0;
            fs::path log, converterLog, cache, runner;
            std::wstring runtime, name;   // name: <date>-<emulator>
            bool emulated = false;
            double cap = 0, vramTotalMB = diag::kNone;
            diag::Fields about;
            double shown = 1;                // pictures shown for each real frame: frame generation
            int test = -1;                   // the comparison test (compare.inc), and whether trees can be left out live
            bool live = false, cardTimed = false;
            std::string setup, place;
        };
        std::thread g_thread;
        HANDLE g_stop = nullptr;

        std::string Cell(double v, int digits = 1) { return diag::Known(v) ? diag::JsonNumber(v, digits) : std::string(); }

        // The mean of the samples that had a figure.
        struct Mean
        {
            double sum = 0;
            int n = 0;
            void Add(double v)
            {
                if (diag::Known(v))
                    sum += v, ++n;
            }
            double Take()
            {
                const double m = n ? sum / n : diag::kNone;
                *this = Mean{};
                return m;
            }
        };

        // How much the shader cache holds at the start: a first start and a tenth are not the same test.
        std::string CacheState(const fs::path& dir)
        {
            std::error_code ec;
            std::uintmax_t bytes = 0;
            int files = 0;
            bool whole = true;
            const std::uint64_t from = GetTickCount64();
            for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            {
                std::error_code e2;
                if (it->is_regular_file(e2))
                    bytes += it->file_size(e2), ++files;
                if (GetTickCount64() - from > 3000)
                {
                    whole = false;
                    break;
                }
            }
            return diag::JsonObject({ { "files", std::to_string(files) }, { "mb", std::to_string(bytes >> 20) }, { "counted_whole", whole ? "true" : "false" } }, "  ");
        }

        void SaveLatest(const std::wstring& runtime, const diag::Report& r, const diag::Converter& conv)
        {
            std::ostringstream o;
            o << "date=" << Narrow(DateText(false)) << "\ncause=" << diag::CauseId(r.first) << "\nsecond=" << (r.mixed() ? diag::CauseId(r.second) : "") << "\nconfidence=" << diag::ConfidenceId(r.confidence)
              << "\nwindows=" << r.windows << "\nfps=" << Cell(r.fps) << "\nlow=" << Cell(r.low) << "\ngpu=" << Cell(r.gpu, 0) << "\nthread=" << Cell(r.thread, 0)
              << "\ngpu_ms=" << Cell(r.gpuMs, 0) << "\nthread_ms=" << Cell(r.threadMs, 0) << "\nframe_ms=" << Cell(r.frameMs, 0) << "\nvram=" << Cell(r.vramMB, 0) << "\nvram_total=" << Cell(r.vramTotalMB, 0)
              << "\nconverter=" << Cell(conv.meshShare(), 0) << "\n";
            WriteWhole(LatestFile(runtime), o.str());
        }

        void Run(Start s)
        {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
            std::error_code ec;
            fs::create_directories(Dir(), ec);
            s.about.push_back({ "shader_cache_at_start", CacheState(s.cache) });
            s.about.push_back({ "emulator_sha256", diag::JsonText(Sha256Hex(s.runner)) });
            std::ofstream csv(Dir() / (s.name + L".csv"), std::ios::binary | std::ios::trunc);
            csv << "seconds,gpu_busy,gpu_busy_game,video_memory_mb,shared_memory_mb,busiest_thread,cores_used,game_ram_mb,ram_free_mb,read_mb_s,write_mb_s,gpu_temp_c,gpu_clock_mhz,gpu_power_w,"
                   "slowed_for_heat,gpu_memory_clock_mhz,disk_read_wait_ms,disk_queue,pages_read_from_disk_s,cpu_clock_mhz,committed_percent,minimized,fps,frame_ms,preparing_ms,draws,skipped_draws,pipelines_being_made,frame_ms_p95,frame_ms_p99,window_busiest_thread,copied_mb_per_frame,state,cause,cause_now\r\n";

            GpuCounters counters;
            Nvml nvml;
            Feed feed;
            Threads threads(s.pid);
            Follower log(s.log), converterLog(s.converterLog);
            std::vector<diag::Window> windows;
            diag::Converter converter;
            diag::Tracker tracker;
            Mean gpu, gpuGame, vram, shared, cores, ram, ramFree, read, temp, clock, power, hot, memClock, readWait, queue, fromDisk, cpuClock, committed;
            std::vector<double> playQueue, playFromDisk, playClock, playCommitted;   // one mean for each window of play
            double meterVram = diag::kNone, meterTotal = s.vramTotalMB, meterShared = diag::kNone, p95 = diag::kNone, p99 = diag::kNone, mostMaking = 0;
            bool world = false;
            int minimized = 0, samples = 0;
            HWND window = nullptr;
            IO_COUNTERS io{};
            bool ioKnown = GetProcessIoCounters(s.game, &io) != 0;
            LARGE_INTEGER hz{}, t0{}, last{}, opened{};
            QueryPerformanceFrequency(&hz);
            QueryPerformanceCounter(&t0);
            last = opened = t0;
            const auto since = [&](const LARGE_INTEGER& a, const LARGE_INTEGER& b) { return static_cast<double>(b.QuadPart - a.QuadPart) / static_cast<double>(hz.QuadPart); };
            threads.Find();

            compare::CardTime cardTime;
            compare::CardWork cardWork;
            compare::LayerCalls layerCalls;
            compare::PathCounter paths;
            compare::PathTime pathTime;
            std::set<std::string> oneStep;   // "<mesh>_<pixel>", 16 digits each: what the converter draws in one step
            if (!s.converterLog.empty())
                for (const auto& e : fs::directory_iterator(s.converterLog.parent_path() / L"cache", ec))
                    if (const std::string n = Narrow(e.path().filename().wstring()); n.size() >= 47 && n.compare(n.size() - 10, 10, ".cv11.dxil") == 0)
                        oneStep.insert(n.substr(0, 16) + "_" + n.substr(33, n[33] == 'n' ? 4 : 16));
            // The comparison test: Home starts it, from any window (and starts the stretch under way again).
            compare::Schedule schedule(s.test >= 0 ? compare::PlanOf(s.test, s.live) : std::vector<compare::Block>{});
            // Read, not registered as a hot key: one registered here and pressed in the game's window ends Wine's server
            // (11.23), and every program with it. So the key is looked at twenty times a second while it matters.
            bool measuring = false, held = false;
            const auto homePressed = [&] {
                const bool down = (GetAsyncKeyState(VK_HOME) & 0x8000) != 0, now = down && !held;
                held = down;
                return now;
            };

            const HANDLE ends[2] = { g_stop, s.game };
            bool pressed = false;
            const auto wait = [&] {   // until the next sample; false: the game ended, or Hleb is closing
                if (s.test < 0 || schedule.Done())
                    return WaitForMultipleObjects(2, ends, FALSE, kEvery) == WAIT_TIMEOUT;
                for (DWORD left = kEvery; left > 0; left -= 50)
                {
                    if (WaitForMultipleObjects(2, ends, FALSE, 50) != WAIT_TIMEOUT)
                        return false;
                    pressed = homePressed() || pressed;
                }
                return true;
            };
            for (unsigned turn = 1; wait(); ++turn)
            {
                LARGE_INTEGER now{};
                QueryPerformanceCounter(&now);
                const double dt = std::max(since(last, now), 0.001);
                last = now;
                if (turn % 10 == 0)
                    threads.Find();
                if (std::exchange(pressed, false) && !schedule.Done())
                {
                    if (!measuring && s.live)
                        comparing::LeaveOut(compare::LiveSkip(schedule.Test()));
                    measuring = true;
                    schedule.Again();
                    Beep(880, 200);
                }

                const GpuCounters::Now g = counters.Read(s.pid);
                CardState c = nvml.Read();
                if (!diag::Known(c.busy))
                    c = feed.Read();
                const double busy = diag::Known(g.card) ? g.card : c.busy, used1 = diag::Known(g.vramMB) ? g.vramMB : c.usedMB;
                double coresNow = diag::kNone;
                const double thread = threads.Busiest(dt, &coresNow);
                double readNow = diag::kNone, writeNow = diag::kNone;
                if (IO_COUNTERS io2{}; ioKnown && GetProcessIoCounters(s.game, &io2))
                {
                    readNow = static_cast<double>(io2.ReadTransferCount - io.ReadTransferCount) / 1048576 / dt;
                    writeNow = static_cast<double>(io2.WriteTransferCount - io.WriteTransferCount) / 1048576 / dt;
                    io = io2;
                }
                PROCESS_MEMORY_COUNTERS pm{};
                pm.cb = sizeof(pm);
                const double ramNow = K32GetProcessMemoryInfo(s.game, &pm, sizeof(pm)) ? static_cast<double>(pm.WorkingSetSize) / 1048576 : diag::kNone;
                MEMORYSTATUSEX ms{};
                ms.dwLength = sizeof(ms);
                const double freeNow = GlobalMemoryStatusEx(&ms) ? static_cast<double>(ms.ullAvailPhys) / 1048576 : diag::kNone;
                // Everything programs were promised, against RAM and page file together: near 100 % they begin to fail.
                const double committedNow = ms.ullTotalPageFile ? 100.0 - 100.0 * static_cast<double>(ms.ullAvailPageFile) / static_cast<double>(ms.ullTotalPageFile) : diag::kNone;
                if (!window || !IsWindow(window))
                    window = turn % 4 == 0 ? GameWindow(s.pid) : nullptr;
                const bool away = window && IsIconic(window);

                gpu.Add(busy), gpuGame.Add(g.game), vram.Add(used1), shared.Add(g.sharedMB), cores.Add(coresNow), ram.Add(ramNow), ramFree.Add(freeNow);
                read.Add(readNow), temp.Add(c.tempC), clock.Add(c.clockMHz), power.Add(c.powerW), hot.Add(c.hot), memClock.Add(c.memClockMHz), readWait.Add(g.readWaitMs);
                queue.Add(g.diskQueue), fromDisk.Add(g.pagesFromDisk), cpuClock.Add(g.cpuMHz), committed.Add(committedNow);
                minimized += away ? 1 : 0;
                ++samples;
                csv << Cell(since(t0, now), 2) << ',' << Cell(busy) << ',' << Cell(g.game) << ',' << Cell(used1, 0) << ',' << Cell(g.sharedMB, 0) << ',' << Cell(thread) << ',' << Cell(coresNow, 2) << ','
                    << Cell(ramNow, 0) << ',' << Cell(freeNow, 0) << ',' << Cell(readNow) << ',' << Cell(writeNow) << ',' << Cell(c.tempC, 0) << ',' << Cell(c.clockMHz, 0) << ',' << Cell(c.powerW, 0) << ','
                    << Cell(c.hot, 0) << ',' << Cell(c.memClockMHz, 0) << ',' << Cell(g.readWaitMs, 2) << ',' << Cell(g.diskQueue, 1) << ',' << Cell(g.pagesFromDisk, 0) << ',' << Cell(g.cpuMHz, 0) << ',' << Cell(committedNow, 0) << ',' << (away ? 1 : 0);

                // The emulator's lines since: one frame-rate line closes a window.
                std::optional<autoopt::Interval> line;
                log.Read([&](const std::string& raw) {
                    if (const auto v = autoopt::ParseMeterLine(raw))
                        line = v;
                    else if (s.cardTimed && raw.find("by what ran (LARP_CARD_TIMES)") != std::string::npos)
                    {
                        if (const auto t = compare::ParseCardTime(raw); t && world)
                            compare::AddCardTime(cardTime, *t);
                    }
                    else if (const auto work = s.cardTimed ? compare::ParseCardWork(raw) : std::nullopt)
                    {
                        if (world)
                            compare::AddCardWork(cardWork, *work);
                    }
                    else if (const auto calls = s.cardTimed ? compare::ParseLayerCalls(raw) : std::nullopt)
                    {
                        if (world)
                            compare::AddLayerCalls(layerCalls, *calls);
                    }
                    else if (!diag::ParsePresentLine(raw, &p95, &p99))
                        diag::ParseMemoryLine(raw, &meterVram, &meterTotal, &meterShared);
                });
                if (line)
                {
                    diag::Window w;
                    w.t = since(t0, now);
                    w.m = *line;
                    w.threadTop = threads.WindowBusiest(std::max(since(opened, now), 0.001), &w.threadName);
                    opened = now;
                    w.gpu = gpu.Take(), w.gpuGame = gpuGame.Take(), w.vramMB = vram.Take(), w.sharedMB = shared.Take(), w.cores = cores.Take(), w.ramMB = ram.Take(), w.ramFreeMB = ramFree.Take();
                    w.readMBs = read.Take(), w.tempC = temp.Take(), w.clockMHz = clock.Take(), w.powerW = power.Take(), w.hot = hot.Take(), w.memClockMHz = memClock.Take(), w.readWaitMs = readWait.Take();
                    if (!diag::Known(w.vramMB))
                        w.vramMB = meterVram;
                    if (!diag::Known(w.sharedMB))
                        w.sharedMB = meterShared;
                    w.vramTotalMB = s.vramTotalMB;
                    if (!(w.vramTotalMB > 0))
                        w.vramTotalMB = meterTotal;
                    w.p95 = p95, w.p99 = p99;
                    w.cap = s.cap;
                    w.minimized = samples > 0 && minimized * 2 > samples;
                    samples = minimized = 0;
                    mostMaking = std::max(mostMaking, w.m.making);
                    const diag::Skip skip = diag::SkipOf(w);
                    world = skip == diag::Skip::None || skip == diag::Skip::Capped;
                    if (const double q = queue.Take(), f = fromDisk.Take(), m = cpuClock.Take(), k = committed.Take(); world)
                        playQueue.push_back(q), playFromDisk.push_back(f), playClock.push_back(m), playCommitted.push_back(k);
                    const diag::Cause cause = skip == diag::Skip::None ? diag::FindingsOf(w).front().cause : diag::Cause::Unknown;
                    if (skip == diag::Skip::None)
                        tracker.Add(cause);
                    csv << ',' << Cell(w.m.fps) << ',' << Cell(w.m.frameMs) << ',' << Cell(w.m.prepMs) << ',' << Cell(w.m.draws, 0) << ',' << Cell(w.m.dropped, 0) << ',' << Cell(w.m.making, 0) << ','
                        << Cell(p95) << ',' << Cell(p99) << ',' << Cell(w.threadTop) << ',' << Cell(w.m.copyMB, 2) << ',' << diag::SkipId(skip) << ',' << (skip == diag::Skip::None ? diag::CauseId(cause) : "") << ','
                        << diag::CauseId(tracker.Now());
                    if (measuring && !schedule.Done())
                        if (auto done = schedule.Add(w))
                        {
                            done->setup = s.setup, done->place = s.place, done->session = Narrow(s.name), done->date = Narrow(DateText(false));
                            comparing::Save(s.runtime, *done);
                            const int next = schedule.Test();
                            if (s.live)
                                comparing::LeaveOut(next < 0 ? "" : compare::LiveSkip(next));
                            if (next < 0)
                                for (int i = 0; i < 3; ++i)
                                    Beep(1320, 150);
                        }
                    windows.push_back(std::move(w));
                }
                else
                    csv << ",,,,,,,,,,,,,";
                csv << "\r\n";
                if (!s.converterLog.empty())
                    converterLog.Read([&](const std::string& raw) {
                        if (const auto v = diag::ParseConverterLine(raw); v && world)
                            diag::AddConverter(converter, *v);
                        paths.Add(raw);
                        double ms = 0;
                        std::string pair;
                        if (world && compare::ParsePipelineTime(raw, &ms, &pair))
                            (oneStep.count(pair) ? pathTime.oneStep : pathTime.twoStep) += ms;
                    });
                if (turn % 20 == 0)
                    csv.flush();
            }
            csv.close();
            CloseHandle(s.game);
            if (s.test >= 0)
            {
                comparing::LeaveOut("");
                comparing::WriteReport(s.runtime);
                s.about.push_back({ "comparison_test_measured", schedule.Done() ? "true" : "false" });
            }
            if (s.cardTimed)
                s.about.push_back({ "card_ms_per_frame", compare::CardTimeJson(cardTime, "  ") }), s.about.push_back({ "card_work_per_frame", compare::CardWorkJson(cardWork, "  ") }),
                    s.about.push_back({ "game_calls_inside_the_emulator_ms_per_frame", compare::LayerCallsJson(layerCalls, "  ") });
            if (s.cardTimed && cardTime.frames >= 1200)   // a minute at 20 FPS; less is tried again next time
                WriteWhole(TimedFile(s.runtime), diag::JsonObject({ { "card_ms_per_frame", compare::CardTimeJson(cardTime, "  ") }, { "game_calls_inside_the_emulator_ms_per_frame", compare::LayerCallsJson(layerCalls, "  ") } }, "") + "\n");
            if (!s.converterLog.empty())
                s.about.push_back({ "converter_paths", diag::JsonObject({ { "draws_in_one_step", diag::JsonNumber(paths.now.oneStep, 0) }, { "draws_in_two_steps", diag::JsonNumber(paths.now.twoStep, 0) },
                                                                          { "draws_in_one_step_percent", diag::JsonNumber(paths.now.share()) },
                                                                          { "card_time_in_one_step_percent_of_the_40_heaviest", diag::JsonNumber(pathTime.share()) } }, "  ") });

            const diag::Report r = diag::Diagnose(windows, s.emulated);
            s.about.push_back({ "pc_while_playing", diag::JsonObject({ { "cpu_clock_mhz_typical", diag::JsonNumber(diag::Percentile(playClock, 0.5), 0) }, { "cpu_clock_mhz_slow", diag::JsonNumber(diag::Percentile(playClock, 0.1), 0) },
                                                                       { "disk_queue_busy", diag::JsonNumber(diag::Percentile(playQueue, 0.9)) }, { "pages_read_from_disk_s_busy", diag::JsonNumber(diag::Percentile(playFromDisk, 0.9), 0) },
                                                                       { "committed_percent_most", diag::JsonNumber(diag::Percentile(playCommitted, 1), 0) } }, "  ") });
            s.about.push_back({ "most_pipelines_being_made", diag::JsonNumber(mostMaking, 0) });
            s.about.push_back({ "shown_fps_calculated", diag::JsonNumber(r.fps * s.shown) });   // no counter for it without administrator rights
            WriteWhole(Dir() / (s.name + L".json"), WithoutUser(diag::ToJson(r, converter, s.about)));
            if (r.windows > 0)
                SaveLatest(s.runtime, r, converter);
            LayerLog(L"performance: " + Widen(diag::CauseId(r.first)) + (r.mixed() ? L" and " + Widen(diag::CauseId(r.second)) : std::wstring()) + L", confidence " + Widen(diag::ConfidenceId(r.confidence)) +
                     L", " + std::to_wstring(r.windows * 5) + L" s of play (" + s.name + L".json)");
            // The last 10 runs; a comparison test is some 30 starts, kept whole.
            for (const wchar_t* ext : { L".csv", L".json" })
            {
                std::vector<fs::path> all;
                for (const auto& e : fs::directory_iterator(Dir(), ec))
                    if (e.path().extension() == ext && e.path().filename().wstring().rfind(L"20", 0) == 0)
                        all.push_back(e.path());
                std::sort(all.begin(), all.end());
                for (std::size_t i = 0, keep = s.test >= 0 || g_compare ? 70 : 10; i + keep < all.size(); ++i)
                    fs::remove(all[i], ec);
            }
        }

        // The run ended (or Hleb is closing): the result written before this returns.
        void Stop()
        {
            if (!g_thread.joinable())
                return;
            SetEvent(g_stop);
            g_thread.join();
            CloseHandle(g_stop);
            g_stop = nullptr;
        }

        // From Launch, with what this start was given.
        void Begin(HANDLE game, const fs::path& runner, const std::vector<std::wstring>& vars, const std::wstring& command)
        {
            Stop();
            ProbeHardware();
            Start s;
            if (!DuplicateHandle(GetCurrentProcess(), game, GetCurrentProcess(), &s.game, 0, FALSE, DUPLICATE_SAME_ACCESS))
                return;
            s.pid = GetProcessId(game);
            s.runtime = ActiveRuntime();
            s.name = DateText(true) + L"-" + s.runtime;
            s.runner = runner;
            s.log = SessionLogFile();
            s.emulated = OnMeshEmulation();
            s.test = g_test;
            s.cardTimed = CardTimed();
            if (s.test >= 0)
            {
                s.setup = comparing::Setup();
                s.place = comparing::Place();
                // Once per comparison: three turns each in one sitting.
                s.live = s.test == compare::kNormal && comparing::CanLeaveOut() && compare::RunsOf(comparing::Read(s.runtime), compare::kLiveCutShadows) < compare::kRepeats;
            }
            if (ConverterTimed())
                s.converterLog = g_content / L"runtimes" / s.runtime / L"meshemu" / L"meshemu.log";
            if (g_hw.vramMB && !g_hwDriverPretend)
                s.vramTotalMB = static_cast<double>(g_hw.vramMB);
            const auto text = [](const std::wstring& w) { return diag::JsonText(Narrow(w)); };
            diag::Fields given, file;
            for (const std::wstring& v : vars)
                if (const auto eq = v.find(L'='); v.rfind(L"LARP_", 0) == 0 && eq != std::wstring::npos)
                {
                    given.push_back({ Narrow(v.substr(0, eq)), text(v.substr(eq + 1)) });
                    if (v.rfind(L"LARP_CACHE_DIR=", 0) == 0)
                        s.cache = v.substr(eq + 1);
                    if (v.rfind(L"LARP_FRAME_RATE=", 0) == 0)
                        s.cap = _wtof(v.c_str() + eq + 1);
                }
            {
                std::ifstream in(SettingsFile(), std::ios::binary);
                for (std::string line; std::getline(in, line);)
                    if (const auto eq = line.find('='); eq != std::string::npos && line[0] != ';' && line[0] != '#' && line[0] != '[' && Trim(Widen(line.substr(eq + 1))) != L"default")
                        file.push_back({ Narrow(Trim(Widen(line.substr(0, eq)))), text(Trim(Widen(line.substr(eq + 1)))) });
            }
            // Vodka takes its rate from settings.ini (MoveAutoToSettingsIni).
            if (const std::string rate = SettingsIniValue(SettingsFile(), "frame_rate"); std::atoi(rate.c_str()) > 0 && s.cap <= 0)
                s.cap = std::atoi(rate.c_str());
            {
                std::string fg = SettingsIniValue(SettingsFile(), "frame_generation");
                for (const std::wstring& v : vars)
                    if (v.rfind(L"LARP_FRAME_GENERATION=", 0) == 0)
                        fg = Narrow(v.substr(22));
                if (const int n = std::atoi(fg.c_str()); n >= 2 && n <= 4)
                    s.shown = n;
            }
            s.about = { { "hleb_version", text(kVersion) },
                        { "date", text(DateText(false)) },
                        { "hardware", diag::JsonObject({ { "gpu", diag::JsonText(g_hw.gpu) }, { "video_memory_mb", std::to_string(g_hw.vramMB) }, { "gpu_driver", text(g_hwDriver) },
                                                         { "cpu", text(CpuName()) }, { "cores", std::to_string(g_hw.cores) }, { "threads", std::to_string(g_hw.threads) }, { "ram_mb", std::to_string(g_hw.ramMB) },
                                                         { "ram_sticks", pcparts::SticksJson(Sticks()) }, { "ram_channels", pcparts::Channels(Sticks()) == 1 ? "1" : pcparts::Channels(Sticks()) == 2 ? "2" : "null" },
                                                         { "game_drive", diag::JsonText(pcparts::DriveId(GameDrive())) },
                                                         { "screen", diag::JsonText(std::to_string(g_hw.screenW) + "x" + std::to_string(g_hw.screenH) + " " + std::to_string(g_hw.refreshHz) + " Hz") },
                                                         { "windows", text(WindowsVersion()) }, { "wine", OnWine() ? "true" : "false" } }, "  ") },
                        { "pretending_to_be_another_card", GetEnvironmentVariableW(L"HLEB_PRETEND_GPU", nullptr, 0) ? "true" : "false" },
                        { "emulator", text(s.runtime) },
                        { "emulator_commit", "null" },   // none of them says it; the sha256 tells builds apart
                        { "converter_timer", ConverterTimed() ? "true" : "false" },
                        { "card_timer", s.cardTimed ? "true" : "false" },
                        { "comparison_test", s.test >= 0 ? diag::JsonText(compare::kTests[s.test].id) : "null" },
                        { "comparison_place", s.test >= 0 ? diag::JsonText(s.place) : "null" },
                        { "auto_optimize", g_auto ? "true" : "false" },
                        { "auto_step", g_auto && g_opt.rung >= 0 ? diag::JsonText(autoopt::kLadder[static_cast<std::size_t>(g_opt.rung)].name) : "null" },
                        { "frame_rate_cap", s.cap > 0 ? diag::JsonNumber(s.cap, 0) : "null" },
                        { "command", text(command) },
                        { "variables", diag::JsonObject(given, "  ") },
                        { "game_settings", diag::JsonObject(file, "  ") } };
            g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            g_thread = std::thread(Run, std::move(s));
        }

        // --- Settings > Performance ---
        std::map<std::string, std::string> Latest(const std::wstring& runtime)
        {
            std::map<std::string, std::string> kv;
            std::ifstream in(LatestFile(runtime), std::ios::binary);
            for (std::string line; std::getline(in, line);)
                if (const auto eq = line.find('='); eq != std::string::npos)
                    kv[line.substr(0, eq)] = line.substr(eq + 1);
            return kv;
        }
        const wchar_t* CauseName(diag::Cause c)
        {
            switch (c)
            {
            case diag::Cause::Cpu: return T(L"Processor", L"Processeur");
            case diag::Cause::Gpu: return T(L"Graphics card", L"Carte graphique");
            case diag::Cause::Vram: return T(L"Video memory", L"Mémoire vidéo");
            case diag::Cause::Sync: return T(L"Waiting", L"Attentes");
            case diag::Cause::Shader: return T(L"Shaders being made", L"Création des shaders");
            case diag::Cause::Storage: return T(L"Drive", L"Disque");
            case diag::Cause::Thermal: return T(L"Heat", L"Chaleur");
            default: return T(L"Not clear", L"Pas clair");
            }
        }
        const wchar_t* CauseMeans(diag::Cause c)
        {
            switch (c)
            {
            case diag::Cause::Cpu: return T(L"The card waits for the processor. Close other programs; lower graphics will not help much.",
                                            L"La carte attend le processeur. Fermez les autres programmes ; baisser les graphismes n'aidera guère.");
            case diag::Cause::Gpu: return T(L"The graphics card cannot draw faster. A smaller picture size helps.", L"La carte graphique ne peut pas aller plus vite. Une image plus petite aide.");
            case diag::Cause::Vram: return T(L"The card's memory is full. Lower the texture detail.", L"La mémoire de la carte est pleine. Baissez le détail des textures.");
            case diag::Cause::Sync: return T(L"Neither the card nor the processor is full: they wait for each other.", L"Ni la carte ni le processeur ne sont pleins : ils s'attendent.");
            case diag::Cause::Shader: return T(L"Shaders were still being made. The same places run better next time.", L"Des shaders étaient encore en création. Les mêmes lieux iront mieux la prochaine fois.");
            case diag::Cause::Storage: return T(L"The game waits for the drive. An SSD helps.", L"Le jeu attend le disque. Un SSD aide.");
            case diag::Cause::Thermal: return T(L"The card slows down because it is too hot. Clean or speed up its fans.", L"La carte ralentit car elle est trop chaude. Nettoyez ou accélérez ses ventilateurs.");
            default: return T(L"No single cause stood out.", L"Aucune cause ne ressort.");
            }
        }
        std::wstring Value()
        {
            auto kv = Latest(ActiveRuntime());
            if (kv.empty())
                return T(L"Not measured", L"Pas mesuré");
            const std::wstring a = CauseName(diag::CauseOf(kv["cause"]));
            return kv["second"].empty() ? a : a + L" + " + CauseName(diag::CauseOf(kv["second"]));
        }
        std::wstring About()
        {
            auto kv = Latest(ActiveRuntime());
            if (kv.empty())
                return T(L"What holds the frame rate back with this emulator. Play in the world for 10 minutes and close the game: Hleb measures by itself and says it here.",
                         L"Ce qui limite les images par seconde avec cet émulateur. Jouez 10 minutes dans le monde puis fermez le jeu : Hleb mesure tout seul et l'affiche ici.") + PartsAdvice();
            const auto v = [&](const char* k) { return kv[k].empty() ? std::wstring(L"?") : Widen(kv[k]); };
            std::wstring s = CauseMeans(diag::CauseOf(kv["cause"]));
            if (!kv["second"].empty())
                s += std::wstring(L"\n\n") + CauseMeans(diag::CauseOf(kv["second"]));
            const std::string sure = kv["confidence"];
            s += std::wstring(L"\n\n") + T(L"How sure: ", L"Certitude : ") + (sure == "high" ? T(L"high", L"élevée") : sure == "medium" ? T(L"medium", L"moyenne") : T(L"low", L"faible")) + L", " +
                 std::to_wstring(std::atoi(kv["windows"].c_str()) / 12) + T(L" min of play", L" min de jeu") + L" (" + v("date") + L")";
            s += std::wstring(L"\n\n") + T(L"Real FPS: ", L"FPS réels : ") + v("fps") + L" (" + v("low") + T(L" slow)", L" lent)");
            s += std::wstring(L"\n") + T(L"Graphics card busy: ", L"Carte graphique occupée : ") + v("gpu") + L" %, " + v("gpu_ms") + L" ms";
            s += std::wstring(L"\n") + T(L"Busiest game thread: ", L"Fil du jeu le plus chargé : ") + v("thread") + L" %, " + v("thread_ms") + L" ms";
            s += std::wstring(L"\n") + T(L"One frame: ", L"Une image : ") + v("frame_ms") + T(L" ms (30 FPS needs 33)", L" ms (30 FPS : 33)");
            s += std::wstring(L"\n") + T(L"Video memory: ", L"Mémoire vidéo : ") + v("vram") + L" / " + v("vram_total") + L" MB";
            if (!kv["converter"].empty())
                s += std::wstring(L"\n") + T(L"Converter: ", L"Convertisseur : ") + v("converter") + T(L" % of the card's timed work", L" % du travail mesuré de la carte");
            return s + PartsAdvice() + L"\n\n" + T(L"Click: the folder with every measurement.", L"Clic : le dossier avec toutes les mesures.");
        }
    }
