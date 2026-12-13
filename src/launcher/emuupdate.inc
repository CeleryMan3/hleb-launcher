    // --- Emulator updates (Settings > Emulator) ----------------------------------------------
    // Each emulator's newest release, from its own project page: no git, no build tools. The zip is checked
    // (its size, and its SHA-256 where the page gives one), unpacked into Content\runtimes\<name>-<version>,
    // and the old version's folder removed. Saves, settings, learnt settings and the shader cache stay
    // (the cache is renamed to the new folder; the emulator itself rebuilds what changed).
    std::vector<int> VersionParts(const std::wstring& v);   // launcher.cpp

    struct EmuSource
    {
        const wchar_t* name;     // shown
        const wchar_t* prefix;   // Content\runtimes\<prefix>-<version>
        const wchar_t* host;
        const wchar_t* api;      // the latest release, as JSON
        const wchar_t* page;     // shown in the explanation
        const wchar_t* exe;      // marks the runner's folder inside the zip
    };
    constexpr EmuSource kEmuSources[] = {
        { L"Vodka", L"vodka", L"api.github.com", L"/repos/skuza-oss/vodka/releases/latest",
          L"github.com/skuza-oss/vodka", L"vodka.exe" },
        { L"PascalVODKA", L"pascalvodka", L"api.github.com", L"/repos/CheatoOfficial/pascalvodka/releases/latest",
          L"github.com/CheatoOfficial/pascalvodka", L"vodka.exe" },
        { L"LarpCity", L"larpcity", L"api.github.com", L"/repos/larpcity/larp/releases/latest",
          L"github.com/larpcity/larp", L"larp.exe" },
    };
    constexpr std::size_t kEmuCount = std::size(kEmuSources);
    constexpr UINT kEmuChanged = WM_APP + 41, kEmuInstalled = WM_APP + 42;

    enum class EmuState { Unknown, Checking, Current, Available, Missing, Working, Done, Failed };
    struct EmuInfo
    {
        EmuState state = EmuState::Unknown;
        std::wstring installed;   // folder in Content\runtimes ("" none)
        std::wstring latest;      // version, without the v
        std::string url, sha256;  // the zip
        std::uint64_t size = 0;
        int percent = -1;         // while downloading
        std::wstring step, error;
    };
    std::mutex g_emuLock;
    EmuInfo g_emu[kEmuCount];
    std::atomic<bool> g_emuBusy{ false }, g_emuChecked{ false };
    std::atomic<bool> g_emuInstalling{ false };   // Play waits, and closing asks first
    std::atomic<int> g_emuFailed{ -1 };           // an install that just failed, not said yet
    int g_emuWanted = -1;                         // the one a notice's button asked for, until it is in
    bool g_emuAgain = false;                      // ... installed even when that version is there already

    const wchar_t* BrokenDownload()
    {
        return T(L"The download is damaged, so nothing was installed. Try again.", L"Le fichier téléchargé est abîmé : rien n'a été installé. Réessayez.");
    }
    // "pascalvodka-0.7.8" or "pascalvodka" -> its place in kEmuSources (SIZE_MAX: not one of them).
    std::size_t EmuIndexOf(const std::wstring& folder)
    {
        for (std::size_t i = 0; i < kEmuCount; ++i)
            if (const std::size_t n = wcslen(kEmuSources[i].prefix); _wcsnicmp(folder.c_str(), kEmuSources[i].prefix, n) == 0 && (folder.size() == n || folder[n] == L'-'))
                return i;
        return SIZE_MAX;
    }

    std::wstring EmuSuffix(std::size_t i)
    {
        // LarpCity: one build per vendor; the AMD and Intel Arc ones go in ...-amd / ...-arc.
        if (std::wstring(kEmuSources[i].prefix) != L"larpcity")
            return {};
        ProbeHardware();
        return g_hw.vendor == autoopt::kAmd ? L"-amd" : g_hw.vendor == autoopt::kIntel ? L"-arc" : L"";
    }
    // The installed folder of this emulator (the newest if several), its version in *version.
    std::wstring EmuInstalled(std::size_t i, std::wstring* version)
    {
        const std::wstring head = std::wstring(kEmuSources[i].prefix) + L"-", tail = EmuSuffix(i);
        std::wstring best, bestVersion;
        for (const std::wstring& r : Runtimes())
        {
            if (r.size() <= head.size() || _wcsnicmp(r.c_str(), head.c_str(), head.size()) != 0)
                continue;
            std::wstring v = r.substr(head.size());
            const bool amd = v.size() > 4 && _wcsicmp(v.c_str() + v.size() - 4, L"-amd") == 0;
            const bool arc = v.size() > 4 && _wcsicmp(v.c_str() + v.size() - 4, L"-arc") == 0;
            if ((amd || arc) != !tail.empty() || (!tail.empty() && _wcsicmp(v.c_str() + v.size() - 4, tail.c_str()) != 0))
                continue;
            if (amd || arc)
                v.resize(v.size() - 4);
            if (best.empty() || VersionParts(v) > VersionParts(bestVersion))
                best = r, bestVersion = v;
        }
        if (version)
            *version = bestVersion;
        return best;
    }

    std::wstring EmuTitle(const std::wstring& folder)
    {
        for (const EmuSource& e : kEmuSources)
        {
            const std::wstring head = std::wstring(e.prefix) + L"-";
            if (folder.size() <= head.size() || _wcsnicmp(folder.c_str(), head.c_str(), head.size()) != 0)
                continue;
            std::wstring v = folder.substr(head.size());
            const auto ends = [&](const wchar_t* t) { return v.size() > 4 && _wcsicmp(v.c_str() + v.size() - 4, t) == 0; };
            const wchar_t* card = ends(L"-amd") ? L" (AMD)" : ends(L"-arc") ? L" (Intel Arc)" : L"";
            if (*card)
                v.resize(v.size() - 4);
            return std::wstring(e.name) + L" " + v + card;
        }
        if (_wcsnicmp(folder.c_str(), L"gimzzy-", 7) == 0)   // the player's own copy: used, not downloaded
            return L"Gimzzy " + folder.substr(7);
        return folder;
    }

    // One HTTPS GET. sink gets the body in pieces (false stops); total is Content-Length (0 unknown).
    // Redirects are followed (GitHub sends its downloads to another host).
    bool HttpGet(const std::wstring& url, DWORD* status, const std::function<bool(const char*, DWORD, std::uint64_t)>& sink)
    {
        URL_COMPONENTS uc{ sizeof(uc) };
        wchar_t host[256]{}, path[2048]{};
        uc.lpszHostName = host;
        uc.dwHostNameLength = 256;
        uc.lpszUrlPath = path;
        uc.dwUrlPathLength = 2048;
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS)
            return false;
        bool ok = false;
        *status = 0;
        HINTERNET session = WinHttpOpen(L"Hleb-Launcher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session)
            return false;
        WinHttpSetTimeouts(session, 10000, 10000, 30000, 60000);
        if (HINTERNET connect = WinHttpConnect(session, host, uc.nPort, 0))
        {
            if (HINTERNET request = WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE))
            {
                if (WinHttpSendRequest(request, L"Accept: application/json, application/octet-stream\r\n", static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                    WinHttpReceiveResponse(request, nullptr))
                {
                    DWORD len = sizeof(*status);
                    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, status, &len, WINHTTP_NO_HEADER_INDEX);
                    wchar_t lenText[32]{};
                    DWORD lenSize = sizeof(lenText);
                    std::uint64_t total = 0;
                    if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lenText, &lenSize, WINHTTP_NO_HEADER_INDEX))
                        total = _wcstoui64(lenText, nullptr, 10);
                    std::vector<char> buffer(256 * 1024);
                    ok = true;
                    for (;;)
                    {
                        DWORD read = 0;
                        if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &read))
                        {
                            ok = false;
                            break;
                        }
                        if (read == 0)
                            break;
                        if (!sink(buffer.data(), read, total))
                        {
                            ok = false;
                            break;
                        }
                    }
                }
                WinHttpCloseHandle(request);
            }
            WinHttpCloseHandle(connect);
        }
        WinHttpCloseHandle(session);
        return ok;
    }

    // A string value in JSON text, from position at: "key": "value" (no escapes in the values read here).
    std::string JsonString(const std::string& body, const char* key, std::size_t from = 0, std::size_t* at = nullptr)
    {
        const std::string k = std::string("\"") + key + "\"";
        const std::size_t p = body.find(k, from);
        if (p == std::string::npos)
            return {};
        const std::size_t colon = body.find(':', p + k.size());
        const std::size_t q1 = colon == std::string::npos ? colon : body.find_first_not_of(" \t\r\n", colon + 1);
        if (q1 == std::string::npos || body[q1] != '"')
            return {};
        const std::size_t q2 = body.find('"', q1 + 1);
        if (q2 == std::string::npos)
            return {};
        if (at)
            *at = p;
        return body.substr(q1 + 1, q2 - q1 - 1);
    }

    // The zip to take from a release: the Windows build (LarpCity: this card's vendor), its size and SHA-256.
    bool PickAsset(std::size_t i, const std::string& body, std::string* url, std::uint64_t* size, std::string* sha256)
    {
        const std::wstring suffix = EmuSuffix(i);
        const std::string want = suffix == L"-amd" ? "-amd-windows-amd-FULL.zip" : suffix == L"-arc" ? "-arc-windows-arc-FULL.zip"
                               : std::wstring(kEmuSources[i].prefix) == L"larpcity" ? "-windows-FULL.zip"
                               : std::wstring(kEmuSources[i].exe) == L"vodka.exe" ? "vodka-win64.zip" : ".zip";
        std::size_t from = body.find("\"assets\"");
        std::size_t prevEnd = from;
        while (from != std::string::npos)
        {
            std::size_t at = 0;
            const std::string u = JsonString(body, "browser_download_url", from, &at);
            if (u.empty())
                break;
            const std::string name = u.substr(u.find_last_of('/') + 1);
            const bool otherVendor = suffix.empty() && (name.find("-amd-") != std::string::npos || name.find("-arc-") != std::string::npos);
            if (name.size() >= want.size() && name.compare(name.size() - want.size(), want.size(), want) == 0 && !otherVendor &&
                name.find("linux") == std::string::npos)
            {
                // This asset's own size and digest: between the previous asset's url and this one.
                const std::string object = body.substr(prevEnd, at - prevEnd);
                const std::size_t s = object.rfind("\"size\"");
                *size = s == std::string::npos ? 0 : std::strtoull(object.c_str() + object.find(':', s) + 1, nullptr, 10);
                std::string digest = JsonString(object, "digest");
                *sha256 = digest.rfind("sha256:", 0) == 0 ? digest.substr(7) : std::string();
                *url = u;
                return true;
            }
            from = at + 1;
            prevEnd = at + 1;
        }
        return false;
    }

    void EmuNotify() { PostMessageW(g_main, kEmuChanged, 0, 0); }

    // The newest release of each emulator, compared with the folder installed. On its own thread.
    void CheckEmulators()
    {
        if (g_emuBusy.exchange(true))
            return;
        ProbeHardware();   // here, not first on the thread below: both would fill it in
        {
            std::lock_guard<std::mutex> lock(g_emuLock);
            for (EmuInfo& e : g_emu)
                if (e.state != EmuState::Done)
                    e.state = EmuState::Checking, e.error.clear();
        }
        EmuNotify();
        std::thread([] {
            for (std::size_t i = 0; i < kEmuCount; ++i)
            {
                std::string body;
                DWORD status = 0;
                const bool got = HttpGet(std::wstring(L"https://") + kEmuSources[i].host + kEmuSources[i].api, &status,
                                         [&](const char* p, DWORD n, std::uint64_t) { body.append(p, n); return body.size() < 4 * 1024 * 1024; });
                std::wstring version;
                const std::wstring folder = EmuInstalled(i, &version);
                std::lock_guard<std::mutex> lock(g_emuLock);
                EmuInfo& e = g_emu[i];
                e.installed = folder;
                if (e.state == EmuState::Done)
                    continue;
                std::string tag = JsonString(body, "tag_name");
                if (!got || status != 200 || tag.empty())
                {
                    e.state = EmuState::Failed;
                    e.error = status == 403 || status == 429 ? T(L"Its page is busy. Try again in a few minutes.", L"Sa page est saturée. Réessayez dans quelques minutes.")
                                                             : T(L"Its page didn't answer. Check your internet connection, then try again.", L"Sa page ne répond pas. Vérifiez votre connexion internet, puis réessayez.");
                    continue;
                }
                if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V'))
                    tag.erase(0, 1);
                e.latest = Widen(tag);
                if (!PickAsset(i, body, &e.url, &e.size, &e.sha256))
                {
                    e.state = EmuState::Failed;
                    e.error = T(L"Its newest release has no Windows download. Try again later.", L"Sa dernière sortie n'a pas de version Windows. Réessayez plus tard.");
                    continue;
                }
                e.state = folder.empty() ? EmuState::Missing : VersionParts(e.latest) > VersionParts(version) ? EmuState::Available : EmuState::Current;
            }
            g_emuChecked = true;
            g_emuBusy = false;
            EmuNotify();
        }).detach();
    }

    std::string Sha256Hex(const fs::path& file)
    {
        std::string hex;
        HCRYPTPROV prov = 0;
        HCRYPTHASH hash = 0;
        if (!CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
            return hex;
        if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash))
        {
            std::ifstream in(file, std::ios::binary);
            std::vector<char> buffer(1 << 20);
            bool ok = true;
            while (in)
            {
                in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                if (in.gcount() > 0 && !CryptHashData(hash, reinterpret_cast<const BYTE*>(buffer.data()), static_cast<DWORD>(in.gcount()), 0))
                    ok = false;
            }
            BYTE digest[32];
            DWORD n = sizeof(digest);
            if (ok && CryptGetHashParam(hash, HP_HASHVAL, digest, &n, 0))
                for (DWORD k = 0; k < n; ++k)
                {
                    static const char* d = "0123456789abcdef";
                    hex += d[digest[k] >> 4];
                    hex += d[digest[k] & 15];
                }
            CryptDestroyHash(hash);
        }
        CryptReleaseContext(prov, 0);
        return hex;
    }

    // PascalVODKA's mesh-shader converter works on one thread: the title's 7,000 mesh shaders took it over 40
    // minutes here, and a GTX 10 card draws nothing of what is not converted (no people, an empty world). The same
    // converter on many threads (third_party/meshemu-conv, same output) takes its place, only where the file is the
    // one it was compared with; a newer one is left alone. The proxy looks for finished conversions all the time.
    void QuickenConverter(const fs::path& bin)
    {
        const fs::path exe = bin / L"meshemu" / L"tools" / L"meshemu-conv.exe";
        const std::string have = Sha256Hex(exe);
        // Hleb's own one before 1.3.3: it looked at every old conversion again for each few new ones, seconds of
        // many threads while the game was played.
        // The one of 1.3.3: it took three quarters of the processor while the game was played, and told nobody.
        const bool ownOld = have == "f7b51ed316ba2e118ed65182b12975ef22d4c2c7a362c31cfeea5a8bce84ea27" ||
                            have == "cf91fb85c3753a156fbe0f1c9a49d55e4758a0177f6e3653f88565a6f45bd91e";
        if (!ownOld && have != "fefb2dc4926b7420054deb0ce0ff181de7000d760dacb6026bc2a6273a3aab8d")
            return;
        HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(36), RT_RCDATA);
        HGLOBAL data = res ? LoadResource(nullptr, res) : nullptr;
        if (!data)
            return;
        fs::path fresh = exe, original = exe;
        fresh.replace_filename(L"meshemu-conv.new.exe");
        original.replace_filename(ownOld ? L"meshemu-conv.old.exe" : L"meshemu-conv.original.exe");
        const std::streamsize size = static_cast<std::streamsize>(SizeofResource(nullptr, res));
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out.write(static_cast<const char*>(LockResource(data)), size);
        out.close();
        std::error_code ec;
        bool ok = !out.fail();
        // Renamed, not overwritten: one left running by the last game keeps its file.
        ok = ok && MoveFileExW(exe.c_str(), original.c_str(), MOVEFILE_REPLACE_EXISTING);
        if (ok && !MoveFileExW(fresh.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            MoveFileExW(original.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
            ok = false;
        }
        if (!ok)
            fs::remove(fresh, ec);
        LayerLog(ok ? L"mesh converter: the fast one is in place" : L"mesh converter: could not be replaced, the slow one stays");
    }

    // Unpacks zip into dir. An entry that would land outside dir (".." or a drive) stops it.
    bool Unzip(const fs::path& zip, const fs::path& dir, std::wstring* error)
    {
        HANDLE file = CreateFileW(zip.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return *error = L"zip", false;
        LARGE_INTEGER size{};
        GetFileSizeEx(file, &size);
        mz_zip_archive za{};
        za.m_pIO_opaque = file;
        za.m_pRead = [](void* opaque, mz_uint64 ofs, void* buf, size_t n) -> size_t {
            OVERLAPPED ov{};
            ov.Offset = static_cast<DWORD>(ofs);
            ov.OffsetHigh = static_cast<DWORD>(ofs >> 32);
            DWORD read = 0;
            return ReadFile(static_cast<HANDLE>(opaque), buf, static_cast<DWORD>(n), &read, &ov) ? read : 0;
        };
        bool ok = mz_zip_reader_init(&za, static_cast<mz_uint64>(size.QuadPart), 0) != 0;
        if (!ok)
            *error = T(L"the download is not a valid zip", L"le fichier téléchargé n'est pas un zip valide");
        const mz_uint count = ok ? mz_zip_reader_get_num_files(&za) : 0;
        for (mz_uint k = 0; ok && k < count; ++k)
        {
            mz_zip_archive_file_stat st{};
            if (!mz_zip_reader_file_stat(&za, k, &st))
            {
                ok = false;
                break;
            }
            const fs::path rel = fs::path(Widen(st.m_filename)).lexically_normal();
            if (rel.empty() || rel.has_root_path() || *rel.begin() == L"..")
            {
                ok = false;
                *error = T(L"the zip holds a file outside its folder", L"le zip contient un fichier hors de son dossier");
                break;
            }
            const fs::path out = dir / rel;
            std::error_code ec;
            if (mz_zip_reader_is_file_a_directory(&za, k))
            {
                fs::create_directories(out, ec);
                continue;
            }
            fs::create_directories(out.parent_path(), ec);
            std::ofstream o(out, std::ios::binary | std::ios::trunc);
            ok = o && mz_zip_reader_extract_to_callback(&za, k, [](void* opaque, mz_uint64, const void* buf, size_t n) -> size_t {
                     static_cast<std::ofstream*>(opaque)->write(static_cast<const char*>(buf), static_cast<std::streamsize>(n));
                     return static_cast<std::ofstream*>(opaque)->good() ? n : 0;
                 }, &o, 0);
            o.close();
            ok = ok && o;
            if (!ok)
                *error = T(L"could not unpack ", L"impossible de décompresser ") + rel.wstring();
        }
        mz_zip_reader_end(&za);
        CloseHandle(file);
        return ok;
    }

    // A folder this launcher may delete: a real folder inside Content\runtimes (not a link to elsewhere).
    bool OwnRuntimeFolder(const fs::path& dir)
    {
        const DWORD attr = GetFileAttributesW(dir.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
        std::error_code ec;
        const fs::path real = fs::canonical(dir, ec), root = fs::canonical(g_content / L"runtimes", ec);
        if (ec)
            return false;
        const std::wstring r = real.wstring(), base = root.wstring() + L"\\";
        return r.size() > base.size() && _wcsnicmp(r.c_str(), base.c_str(), base.size()) == 0;
    }

    // The shallowest folder under dir that holds exe.
    fs::path FindRunnerDir(const fs::path& dir, const wchar_t* exe)
    {
        fs::path best;
        std::size_t bestDepth = SIZE_MAX;
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (_wcsicmp(it->path().filename().c_str(), exe) == 0 && static_cast<std::size_t>(it.depth()) < bestDepth)
                best = it->path().parent_path(), bestDepth = static_cast<std::size_t>(it.depth());
        return best;
    }

    // Vodka's zip leaves out the Direct3D 12 runtime, DLSS and SDL3: taken from the version installed before,
    // then its own scripts\get-runtimes.ps1 (pinned, hash-checked downloads) fetches what is still missing.
    void CompleteVodka(const fs::path& dir, const fs::path& old)
    {
        std::error_code ec;
        if (!old.empty())
            for (const wchar_t* item : { L"D3D12", L"dlss", L"fsr", L"SDL3.dll" })
                if (!fs::exists(dir / item, ec) && fs::exists(old / item, ec))
                    fs::copy(old / item, dir / item, fs::copy_options::recursive, ec);
        const fs::path script = dir / L"scripts" / L"get-runtimes.ps1";
        if (fs::exists(script, ec))
        {
            // -Command, not -File: with -File the list arrives as one text and the script refuses it.
            std::wstring quoted;
            for (const wchar_t c : script.wstring())
                quoted += c == L'\'' ? std::wstring(L"''") : std::wstring(1, c);
            std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"& '" + quoted + L"' -Components D3D12,DLSS,SDL3; exit [int](-not $?)\"";
            STARTUPINFOW si{ sizeof(si) };
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi))
            {
                DWORD code = STILL_ACTIVE;
                if (WaitForSingleObject(pi.hProcess, 10 * 60 * 1000) == WAIT_TIMEOUT)
                    TerminateProcess(pi.hProcess, 1);   // it writes into the folder about to be moved
                GetExitCodeProcess(pi.hProcess, &code);
                LayerLog(L"emulator update: get-runtimes.ps1 ended with " + std::to_wstring(code));
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
            }
        }
    }

    struct EmuMove { std::wstring from, to; };
    // On the window's thread: the emulator chosen follows its new version.
    void EmuInstalledHere(LPARAM lp)
    {
        std::unique_ptr<EmuMove> move(reinterpret_cast<EmuMove*>(lp));
        if (move->from.empty())
        {
            // The first of its kind here: the settings are worked out again for the emulator now in use.
            g_optLoaded = false;
            RefreshAutoValues();
            return;
        }
        if (!move->from.empty() && _wcsicmp(g_runtime.c_str(), move->from.c_str()) == 0)
        {
            g_runtime = move->to;
            g_optLoaded = false;
            WritePrefs();
        }
    }

    // Downloads, checks and installs emulator i's newest release. On its own thread.
    void InstallEmulator(std::size_t i)
    {
        if (g_emuBusy.exchange(true))
            return;
        g_emuInstalling = true;
        EmuInfo info;
        {
            std::lock_guard<std::mutex> lock(g_emuLock);
            info = g_emu[i];
            g_emu[i].state = EmuState::Working;
            g_emu[i].percent = 0;
            g_emu[i].step = T(L"Downloading", L"Téléchargement");
        }
        EmuNotify();
        std::thread([i, info] {
            const auto setStep = [i](const wchar_t* step, int percent = -1) {
                std::lock_guard<std::mutex> lock(g_emuLock);
                g_emu[i].step = step;
                g_emu[i].percent = percent;
                EmuNotify();
            };
            const auto fail = [i](const std::wstring& why) {
                std::lock_guard<std::mutex> lock(g_emuLock);
                g_emu[i].state = EmuState::Failed;
                g_emu[i].error = why;
                g_emuFailed = static_cast<int>(i);   // said on the window's thread (EmuFollowUp)
                g_emuInstalling = false;
                g_emuBusy = false;
                EmuNotify();
            };
            std::error_code ec;
            const fs::path runtimes = g_content / L"runtimes", work = runtimes / L".download";
            fs::remove_all(work, ec);
            fs::create_directories(work, ec);
            const fs::path zip = work / L"release.zip";
            {
                std::ofstream out(zip, std::ios::binary | std::ios::trunc);
                std::uint64_t got = 0;
                int shown = -1;
                DWORD status = 0;
                const bool ok = out && HttpGet(Widen(info.url), &status, [&](const char* p, DWORD n, std::uint64_t total) {
                    out.write(p, n);
                    got += n;
                    const std::uint64_t all = total ? total : info.size;
                    const int pc = all ? static_cast<int>(got * 100 / all) : -1;
                    if (pc != shown)
                    {
                        shown = pc;
                        std::lock_guard<std::mutex> lock(g_emuLock);
                        g_emu[i].percent = pc;
                        EmuNotify();
                    }
                    return out.good();
                });
                out.close();
                if (!ok || status != 200)
                    return fail(T(L"The download stopped. Check your internet connection, then try again.", L"Le téléchargement s'est arrêté. Vérifiez votre connexion internet, puis réessayez."));
                if (info.size && got != info.size)
                    return fail(T(L"The download stopped. Check your internet connection, then try again.", L"Le téléchargement s'est arrêté. Vérifiez votre connexion internet, puis réessayez."));
            }
            setStep(T(L"Checking", L"Vérification"));
            if (!info.sha256.empty() && _stricmp(Sha256Hex(zip).c_str(), info.sha256.c_str()) != 0)
            {
                fs::remove_all(work, ec);
                return fail(BrokenDownload());
            }
            setStep(T(L"Unpacking", L"Décompression"));
            const fs::path unpacked = work / L"unpacked";
            std::wstring error;
            if (!Unzip(zip, unpacked, &error))
            {
                LayerLog(L"emulator update: " + error);
                fs::remove_all(work, ec);
                return fail(BrokenDownload());
            }
            fs::remove(zip, ec);
            const fs::path runner = FindRunnerDir(unpacked, kEmuSources[i].exe);
            if (runner.empty())
            {
                fs::remove_all(work, ec);
                return fail(BrokenDownload());
            }
            const fs::path old = info.installed.empty() ? fs::path() : runtimes / info.installed;
            if (std::wstring(kEmuSources[i].exe) == L"vodka.exe" && !fs::exists(runner / L"meshemu", ec))
            {
                setStep(T(L"Getting Direct3D 12 and DLSS", L"Téléchargement de Direct3D 12 et DLSS"));
                CompleteVodka(runner, old);
                if (!fs::exists(runner / L"D3D12" / L"D3D12Core.dll", ec))
                {
                    fs::remove_all(work, ec);
                    return fail(T(L"Its Direct3D 12 files couldn't be downloaded. Check your internet connection, and that PowerShell is allowed on this PC.",
                                  L"Ses fichiers Direct3D 12 n'ont pas pu être téléchargés. Vérifiez votre connexion internet, et que PowerShell est autorisé sur ce PC."));
                }
            }
            setStep(T(L"Installing", L"Installation"));
            const std::wstring name = std::wstring(kEmuSources[i].prefix) + L"-" + info.latest + EmuSuffix(i);
            const fs::path dest = runtimes / name, aside = runtimes / (L".old-" + name);
            // Antivirus still reads the new files for a moment: tried again for 10 seconds.
            const auto moveTo = [&ec](const fs::path& from, const fs::path& to) {
                for (int tries = 0; tries < 20; ++tries)
                {
                    fs::rename(from, to, ec);
                    if (!ec)
                        return true;
                    Sleep(500);
                }
                return false;
            };
            const auto blocked = [&] {
                fs::remove_all(work, ec);
                return fail(T(L"Windows didn't let Hleb put it in the emulators folder. An antivirus may still be checking it: wait a minute, then try again.",
                              L"Windows n'a pas laissé Hleb le placer dans le dossier des émulateurs. Un antivirus le vérifie peut-être encore : attendez une minute, puis réessayez."));
            };
            // Hleb was closed between the two moves below, an earlier time: the old one back first.
            if (!fs::exists(dest, ec) && OwnRuntimeFolder(aside))
                moveTo(aside, dest);
            const bool again = fs::exists(dest, ec);
            if (again)
            {
                if (!OwnRuntimeFolder(dest))
                {
                    fs::remove_all(work, ec);
                    return fail(Fill(T(L"Its folder, {}, is a link to somewhere else, so Hleb left it alone. Remove it from the emulators folder, then try again.",
                                       L"Son dossier, {}, est un lien vers un autre endroit : Hleb n'y a pas touché. Retirez-le du dossier des émulateurs, puis réessayez."), name));
                }
                // The same version again: the player's own keys go along.
                for (const wchar_t* keys : { L"bindings.ini", L"controls.ini" })
                    if (fs::exists(dest / keys, ec))
                        fs::copy_file(dest / keys, runner / keys, fs::copy_options::overwrite_existing, ec);
                // Out of the way, not deleted: it comes back if the new one cannot take its place.
                if (OwnRuntimeFolder(aside))
                    fs::remove_all(aside, ec);
                if (!moveTo(dest, aside))
                    return blocked();
            }
            if (!moveTo(runner, dest))
            {
                if (again)
                    moveTo(aside, dest);
                return blocked();
            }
            if (again && OwnRuntimeFolder(aside))
                fs::remove_all(aside, ec);
            fs::remove_all(work, ec);
            // The old version's shader cache and learnt settings carry over; its folder goes.
            if (!info.installed.empty() && _wcsicmp(info.installed.c_str(), name.c_str()) != 0)
            {
                const fs::path cacheOld = g_content / L"cache" / info.installed, cacheNew = g_content / L"cache" / name;
                if (fs::exists(cacheOld, ec) && !fs::exists(cacheNew, ec))
                    fs::rename(cacheOld, cacheNew, ec);
                if (fs::exists(AutoStateFileOf(info.installed), ec) && !fs::exists(AutoStateFileOf(name), ec))
                    fs::copy_file(AutoStateFileOf(info.installed), AutoStateFileOf(name), ec);
                // The player's own keys too (Gimzzy ships that file: its new one stays beside as bindings.new.ini).
                for (const wchar_t* keys : { L"bindings.ini", L"controls.ini" })
                    if (fs::exists(old / keys, ec))
                    {
                        if (fs::exists(dest / keys, ec))
                            fs::copy_file(dest / keys, dest / (fs::path(keys).stem().wstring() + L".new.ini"), fs::copy_options::overwrite_existing, ec);
                        fs::copy_file(old / keys, dest / keys, fs::copy_options::overwrite_existing, ec);
                    }
                // The new one is chosen before the old one goes: a launcher closed in between still finds it.
                if (g_main)
                    SendMessageW(g_main, kEmuInstalled, 0, reinterpret_cast<LPARAM>(new EmuMove{ info.installed, name }));
                else
                    EmuInstalledHere(reinterpret_cast<LPARAM>(new EmuMove{ info.installed, name }));
                if (!FindGamePid() && OwnRuntimeFolder(old))
                    fs::remove_all(old, ec);
            }
            {
                std::lock_guard<std::mutex> lock(g_emuLock);
                g_emu[i].state = EmuState::Done;
                g_emu[i].installed = name;
                g_emu[i].percent = -1;
            }
            if (info.installed.empty() && g_main)
                SendMessageW(g_main, kEmuInstalled, 0, reinterpret_cast<LPARAM>(new EmuMove{ {}, name }));
            g_emuInstalling = false;
            g_emuBusy = false;
            EmuNotify();
        }).detach();
    }

    std::wstring EmuValue(std::size_t i)
    {
        std::lock_guard<std::mutex> lock(g_emuLock);
        const EmuInfo& e = g_emu[i];
        std::wstring version;
        const std::wstring have = e.installed.empty() ? EmuInstalled(i, &version) : e.installed;
        if (version.empty() && !have.empty())
            version = have.substr(wcslen(kEmuSources[i].prefix) + 1);
        const std::wstring now = have.empty() ? T(L"not installed", L"non installé") : version;
        switch (e.state)
        {
        case EmuState::Checking: return now + T(L"  ·  checking...", L"  ·  vérification...");
        case EmuState::Current: return now + T(L"  ·  up to date", L"  ·  à jour");
        case EmuState::Available: return now + L"  \x2192  " + e.latest + T(L"  ·  Update", L"  ·  Mettre à jour");
        case EmuState::Missing: return e.latest + T(L"  ·  Install", L"  ·  Installer");
        case EmuState::Working:
            return e.step + (e.percent >= 0 ? L" " + std::to_wstring(e.percent) + L" %" : L"...");
        case EmuState::Done: return version + T(L"  ·  installed", L"  ·  installé");
        case EmuState::Failed: return now + T(L"  ·  failed", L"  ·  échec");
        default: return now + T(L"  ·  check for updates", L"  ·  chercher une mise à jour");
        }
    }

    // Clicked: installs when there is something newer (or nothing yet), else checks again.
    void EmuRowAction(std::size_t i)
    {
        EmuState s;
        {
            std::lock_guard<std::mutex> lock(g_emuLock);
            s = g_emu[i].state;
        }
        if (g_emuBusy)
            return;
        if (FindGamePid())
        {
            if (Ask(notices::CloseGameFirst()) == 0)
                ShowGame();
            return;
        }
        if (s == EmuState::Available || s == EmuState::Missing)
            InstallEmulator(i);
        else
            CheckEmulators();
    }

    // A notice's button: emulator i, installed now. Its page is read first, then EmuFollowUp goes on.
    void GetEmulator(std::size_t i, bool again)
    {
        if (i >= kEmuCount)
            return;
        ShowEmulators(i);   // the progress is on its row; without the window, Hleb starts again and comes back here
        if (!g_main)
            return;
        g_emuWanted = static_cast<int>(i);
        g_emuAgain = again;
        if (!g_emuBusy)
        {
            {
                std::lock_guard<std::mutex> lock(g_emuLock);
                if (g_emu[i].state == EmuState::Failed)
                    g_emu[i].state = EmuState::Unknown;
            }
        }
    }

    // On the window's thread, between two frames: goes on with the emulator asked for, and says how it ended.
    void EmuFollowUp(HWND hwnd)
    {
        if (const int bad = g_emuFailed.exchange(-1); bad >= 0)
        {
            std::wstring why;
            {
                std::lock_guard<std::mutex> lock(g_emuLock);
                why = g_emu[bad].error;
            }
            const bool again = g_emuAgain;
            g_emuWanted = -1;
            if (Ask(notices::InstallFailed(kEmuSources[bad].name, why)) == 0)
                GetEmulator(static_cast<std::size_t>(bad), again);
            return;
        }
        if (g_emuWanted < 0 || g_emuBusy)
            return;
        const std::size_t i = static_cast<std::size_t>(g_emuWanted);
        EmuState s;
        bool known;
        {
            std::lock_guard<std::mutex> lock(g_emuLock);
            s = g_emu[i].state;
            known = !g_emu[i].url.empty();
        }
        if (s == EmuState::Failed)
        {
            g_emuFailed = static_cast<int>(i);   // its page could not be read
            return;
        }
        if (s == EmuState::Unknown || (g_emuAgain && !known))
        {
            CheckEmulators();
            return;
        }
        if (s == EmuState::Missing || s == EmuState::Available || g_emuAgain)
        {
            g_emuAgain = false;
            InstallEmulator(i);
            return;
        }
        g_emuWanted = -1;   // in
        if (Ask(notices::Ready(kEmuSources[i].name)) == 0)
            Play(hwnd);
    }

    // What its row says when it failed, then what the row does.
    std::wstring EmuAbout(std::size_t i)
    {
        std::wstring failed;
        {
            std::lock_guard<std::mutex> lock(g_emuLock);
            if (g_emu[i].state == EmuState::Failed)
                failed = g_emu[i].error + L"\n\n";
        }
        return failed + std::wstring(T(L"Gets ", L"Récupère ")) + kEmuSources[i].name +
               T(L"'s newest release from its own page (", L" dans sa dernière version, depuis sa propre page (") + kEmuSources[i].page +
               T(L"). No git or build tools needed: the zip is checked, unpacked into Content\\runtimes, and the old version removed. "
                 L"Saves, settings, learnt settings and the shader cache stay; the first start after an update can take longer while "
                 L"the emulator rebuilds what changed.\n\nClick: update or install when there is a newer version, else check again.",
                 L"). Ni git ni outils de compilation : le zip est vérifié, décompressé dans Content\\runtimes, et l'ancienne version supprimée. "
                 L"Les sauvegardes, réglages, réglages appris et le cache de shaders restent ; le premier lancement après une mise à jour "
                 L"peut être plus long, le temps que l'émulateur reconstruise ce qui a changé.\n\nClic : met à jour ou installe s'il y a "
                 L"une version plus récente, sinon vérifie à nouveau.");
    }
