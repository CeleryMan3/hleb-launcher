    // --- Finding the game (Hleb) -------------------------------------------------------------
    // The game is the folder holding game_scarlett_master.exe. In order:
    //   1. Content itself (the game's files in Content);
    //   2. the folder remembered in Content\config\game-path.txt, while it still holds the game;
    //   3. a search of the fixed drives, shallow folders first, in the background at start.
    // If the search finds nothing, Play asks for the folder once (and remembers it).
    // Launcher files (config, logs, cache, saves) always stay in Content.

    constexpr const wchar_t* kGameExe = L"game_scarlett_master.exe";

    std::mutex g_gameMutex;
    fs::path g_gameDir;                       // empty until found
    std::atomic<bool> g_gameSearching{ false };

    fs::path GamePathFile() { return g_content / L"config" / L"game-path.txt"; }

    bool HoldsGame(const fs::path& dir)
    {
        std::error_code ec;
        return !dir.empty() && fs::is_regular_file(dir / kGameExe, ec);
    }

    fs::path GameDir()
    {
        std::lock_guard<std::mutex> lock(g_gameMutex);
        return g_gameDir;
    }

    void RememberGameDir(const fs::path& dir)
    {
        {
            std::lock_guard<std::mutex> lock(g_gameMutex);
            g_gameDir = dir;
        }
        if (dir == g_content)
            return;
        std::error_code ec;
        fs::create_directories(GamePathFile().parent_path(), ec);
        std::ofstream out(GamePathFile(), std::ios::binary | std::ios::trunc);
        out << Narrow(dir.wstring()) << "\n";
    }

    fs::path RememberedGameDir()
    {
        std::ifstream in(GamePathFile(), std::ios::binary);
        std::string line;
        std::getline(in, line);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        return line.empty() ? fs::path() : fs::path(Widen(line));
    }

    // A breadth-first walk of one drive, at most kMaxDepth folders deep, skipping the system's own
    // folders; stops at the first folder that holds the game, or after visiting `budget` folders.
    fs::path SearchDrive(const fs::path& root, int& budget)
    {
        constexpr int kMaxDepth = 5;
        static const wchar_t* const kSkip[] = { L"Windows", L"ProgramData", L"AppData", L"System Volume Information", L"Recovery",
                                                L"PerfLogs", L"WindowsApps", L"node_modules", L"$Recycle.Bin", L"Config.Msi",
                                                L"Microsoft", L"drive_c" /* Wine: other prefixes */ };
        std::vector<fs::path> level{ root }, next;
        for (int depth = 0; depth <= kMaxDepth && !level.empty() && budget > 0; ++depth)
        {
            next.clear();
            for (const fs::path& dir : level)
            {
                if (--budget <= 0)
                    break;
                if (HoldsGame(dir))
                    return dir;
                if (depth == kMaxDepth)
                    continue;
                std::error_code ec;
                fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
                for (; !ec && it != fs::directory_iterator(); it.increment(ec))
                {
                    std::error_code te;
                    if (!it->is_directory(te) || it->is_symlink(te))
                        continue;
                    const std::wstring name = it->path().filename().wstring();
                    if (name.empty() || name[0] == L'.' || name[0] == L'$')
                        continue;
                    bool skip = false;
                    for (const wchar_t* s : kSkip)
                        skip = skip || _wcsicmp(name.c_str(), s) == 0;
                    // Our own Content (checked first anyway) and the launchers' saved copies.
                    if (!skip && fs::equivalent(it->path(), g_content, te))
                        skip = true;
                    if (!skip)
                        next.push_back(it->path());
                }
            }
            level.swap(next);
        }
        return {};
    }

    fs::path SearchForGame()
    {
        const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
        int budget = 200000;
        // The drive this launcher is on first: the game is most often next to it.
        std::vector<wchar_t> letters;
        const std::wstring exe = ExeDirectory().wstring();
        if (exe.size() > 1 && exe[1] == L':')
            letters.push_back(static_cast<wchar_t>(towupper(exe[0])));
        const DWORD mask = GetLogicalDrives();
        for (wchar_t l = L'C'; l <= L'Z'; ++l)
            if ((mask & (1u << (l - L'A'))) && std::find(letters.begin(), letters.end(), l) == letters.end())
                letters.push_back(l);
        for (wchar_t l : letters)
        {
            const std::wstring root = std::wstring(1, l) + L":\\";
            if (GetDriveTypeW(root.c_str()) != DRIVE_FIXED)
                continue;
            if (wine && l == L'Z')   // Wine: Z: is the whole Linux file system
                continue;
            if (fs::path found = SearchDrive(root, budget); !found.empty())
                return found;
        }
        return {};
    }

    // At start: Content, then the remembered folder, else a background search (repaints when done).
    void LocateGame()
    {
        if (HoldsGame(g_content))
            return RememberGameDir(g_content);
        if (const fs::path dir = RememberedGameDir(); HoldsGame(dir))
            return RememberGameDir(dir);
        g_gameSearching = true;
        std::thread([] {
            const fs::path found = SearchForGame();
            if (!found.empty())
                RememberGameDir(found);
            g_gameSearching = false;
            if (g_main)
                InvalidateRect(g_main, nullptr, FALSE);
        }).detach();
    }

    // Settings > Game: search the drives again (the folder found replaces the one in use). False while a
    // search is already running.
    bool g_searchAsked = false;   // the player waits for its answer (SearchFollowUp)
    bool SearchGameAgain()
    {
        g_searchAsked = true;
        if (g_gameSearching.exchange(true))
            return false;
        std::thread([] {
            const fs::path found = SearchForGame();
            if (!found.empty())
                RememberGameDir(found);
            g_gameSearching = false;
            if (g_main)
                InvalidateRect(g_main, nullptr, FALSE);
        }).detach();
        return true;
    }

    // What Settings > Game shows: the folder, or why there is none yet.
    std::wstring GameFolderText()
    {
        const fs::path dir = GameDir();
        if (g_gameSearching)
            return T(L"Searching this PC...", L"Recherche sur ce PC...");
        if (dir.empty())
            return T(L"Not found: choose it", L"Introuvable : choisissez-le");
        return dir.wstring();
    }

    // Asked once when the search found nothing: the folder that holds game_scarlett_master.exe
    // (or the folder above it, with the game in "game").
    bool AskForGameDir(HWND hwnd, bool* picked = nullptr)
    {
        IFileOpenDialog* dlg = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))))
            return false;
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dlg->SetTitle(T(L"Where is the game? (the folder with game_scarlett_master.exe)", L"Où est le jeu ? (le dossier avec game_scarlett_master.exe)"));
        bool ok = false;
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->Show(hwnd)) && SUCCEEDED(dlg->GetResult(&item)))
        {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            {
                const fs::path dir(path);
                CoTaskMemFree(path);
                if (picked)
                    *picked = true;
                for (const fs::path& d : { dir, dir / L"game" })
                    if (!ok && HoldsGame(d))
                    {
                        RememberGameDir(d);
                        ok = true;
                    }
            }
            item->Release();
        }
        dlg->Release();
        return ok;
    }

    // Content\data is the runner's data folder (saves); the game's title database (data\ttdb) is
    // reached from there. A game outside Content: a directory junction Content\data\ttdb -> the
    // game's data\ttdb (no administrator rights needed, nothing copied).
    bool LinkTitleDatabase(const fs::path& game)
    {
        std::error_code ec;
        const fs::path from = g_content / L"data" / L"ttdb", to = game / L"data" / L"ttdb";
        if (fs::exists(from, ec) || !fs::exists(to, ec))
            return true;
        fs::create_directories(from, ec);
        HANDLE h = CreateFileW(from.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return false;
        const std::wstring target = L"\\??\\" + fs::absolute(to, ec).wstring();
        const USHORT subLen = static_cast<USHORT>(target.size() * sizeof(wchar_t));
        // REPARSE_DATA_BUFFER (mount point): substitute name, its NUL, an empty print name and its NUL.
        std::vector<BYTE> buf(8 + 8 + subLen + 2 * sizeof(wchar_t));
        auto u32 = [&](size_t at, DWORD v) { memcpy(&buf[at], &v, 4); };
        auto u16 = [&](size_t at, USHORT v) { memcpy(&buf[at], &v, 2); };
        u32(0, IO_REPARSE_TAG_MOUNT_POINT);
        u16(4, static_cast<USHORT>(buf.size() - 8));
        u16(8, 0);                                                 // substitute name offset
        u16(10, subLen);                                           // substitute name length
        u16(12, static_cast<USHORT>(subLen + sizeof(wchar_t)));    // print name offset
        u16(14, 0);                                                // print name length
        memcpy(&buf[16], target.c_str(), subLen);
        DWORD got = 0;
        const bool ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buf.data(), static_cast<DWORD>(buf.size()), nullptr, 0, &got, nullptr) != 0;
        CloseHandle(h);
        if (!ok)
            fs::remove(from, ec);
        return ok;
    }
