    // --- Servers: AmericasM multiplayer (its own program) -----------------------------------
    // The public servers from americasm.tech, looked up when this page is opened (at most once a minute) or
    // refreshed, never at start. Join hands the chosen server to the installed AmericasM through the link it
    // registers in Windows. Hleb neither contains nor downloads AmericasM, and gives it no settings.
    constexpr const wchar_t* kServersUrl = L"https://americasm.tech/v1/directory";
    constexpr const wchar_t* kAmericasMPage = L"https://americasm.tech/download";
    constexpr UINT kServersChanged = WM_APP + 43;

    enum class ServersState { Unknown, Loading, Ready, Failed };
    std::mutex g_serversLock;                        // the list, its state and its time: filled in on the lookup's thread
    std::vector<amservers::Server> g_servers;
    ServersState g_serversState = ServersState::Unknown;
    std::uint64_t g_serversAt = 0;                   // when the list came
    std::string g_serverKept;                        // the one chosen before a refresh
    std::size_t g_serverFocus = 0;
    int g_serverScroll = 0;
    bool g_hasAmericasM = false;
    RECT g_serverList{}, g_serverJoin{}, g_serverRefresh{};

    bool FindAmericasM()
    {
        wchar_t command[1024]{};
        DWORD size = sizeof(command);
        if (RegGetValueW(HKEY_CLASSES_ROOT, L"americasm\\shell\\open\\command", nullptr, RRF_RT_REG_SZ, nullptr, command, &size) != ERROR_SUCCESS)
            return false;
        std::error_code ec;
        return fs::is_regular_file(amservers::ProgramOf(command), ec);
    }

    void LoadServers()
    {
        g_hasAmericasM = FindAmericasM();
        {
            std::lock_guard<std::mutex> lock(g_serversLock);
            if (g_serversState == ServersState::Loading)
                return;
            g_serversState = ServersState::Loading;
            if (g_serverFocus < g_servers.size())
                g_serverKept = g_servers[g_serverFocus].id;
        }
        std::thread([] {
            std::string body;
            DWORD status = 0;
            const bool got = HttpGet(kServersUrl, &status, [&](const char* p, DWORD n, std::uint64_t) { body.append(p, n); return body.size() < 4 * 1024 * 1024; });
            std::vector<amservers::Server> list;
            const bool ok = got && status == 200 && amservers::ParseServers(body, &list);
            {
                std::lock_guard<std::mutex> lock(g_serversLock);
                g_servers = std::move(list);
                g_serversState = ok ? ServersState::Ready : ServersState::Failed;
                g_serversAt = GetTickCount64();
            }
            PostMessageW(g_main, kServersChanged, 0, 0);
        }).detach();
    }

    // The page was opened: a list older than a minute, or one that failed, is asked for again.
    void OpenServers()
    {
        bool fresh = false;
        {
            std::lock_guard<std::mutex> lock(g_serversLock);
            fresh = g_serversState == ServersState::Ready && GetTickCount64() - g_serversAt < 60000;
        }
        if (fresh)
            g_hasAmericasM = FindAmericasM();
        else
            LoadServers();
    }

    int ServerRows() { return (g_serverList.bottom - g_serverList.top) / kRowH; }
    int ServerCount()
    {
        std::lock_guard<std::mutex> lock(g_serversLock);
        return static_cast<int>(g_servers.size());
    }
    int ServerMaxScroll() { return std::max(0, ServerCount() - ServerRows()); }
    // Another list, or another row chosen: the row in view.
    void FocusServer(int i)
    {
        g_serverFocus = static_cast<std::size_t>(std::clamp(i, 0, std::max(0, ServerCount() - 1)));
        const int at = static_cast<int>(g_serverFocus);
        g_serverScroll = std::clamp(g_serverScroll, std::max(0, at - ServerRows() + 1), at);
        g_serverScroll = std::clamp(g_serverScroll, 0, ServerMaxScroll());
    }
    // A new list is in: the same server stays chosen, wherever it is now.
    void ServersArrived()
    {
        int at = 0;
        {
            std::lock_guard<std::mutex> lock(g_serversLock);
            for (std::size_t i = 0; i < g_servers.size(); ++i)
                if (g_servers[i].id == g_serverKept)
                    at = static_cast<int>(i);
        }
        FocusServer(at);
    }
    RECT ServerRect(int i)
    {
        return RECT{ g_serverList.left, g_serverList.top + (i - g_serverScroll) * kRowH, g_serverList.right, g_serverList.top + (i - g_serverScroll + 1) * kRowH };
    }
    int ServerAt(POINT pt)
    {
        if (!PtInRect(&g_serverList, pt))
            return -1;
        const int i = g_serverScroll + (pt.y - g_serverList.top) / kRowH;
        return i < ServerCount() ? i : -1;
    }
    RECT ServerThumb()
    {
        const int th = g_track.bottom - g_track.top, h = std::max(30, th * ServerRows() / std::max(1, ServerCount()));
        const int y = g_track.top + (th - h) * g_serverScroll / std::max(1, ServerMaxScroll());
        return RECT{ g_track.left, y, g_track.right, y + h };
    }
    void ScrollServersTo(int y)
    {
        const RECT thumb = ServerThumb();
        const int span = (g_track.bottom - g_track.top) - (thumb.bottom - thumb.top);
        if (span > 0)
            g_serverScroll = std::clamp(static_cast<int>((y - g_track.top - (thumb.bottom - thumb.top) / 2) * ServerMaxScroll() / span), 0, ServerMaxScroll());
    }

    // The gold button: Join, Get AmericasM (not installed) or Try again (no list).
    const wchar_t* ServerActionText(ServersState state)
    {
        return state == ServersState::Failed ? T(L"Try again", L"Réessayer") : g_hasAmericasM ? T(L"Join", L"Rejoindre") : T(L"Get AmericasM", L"Obtenir AmericasM");
    }
    void ServerAction(HWND hwnd)
    {
        amservers::Server s;
        ServersState state;
        {
            std::lock_guard<std::mutex> lock(g_serversLock);
            state = g_serversState;
            if (g_serverFocus < g_servers.size())
                s = g_servers[g_serverFocus];
        }
        g_status.clear();
        if (state == ServersState::Failed)
            LoadServers();
        else if (g_hasAmericasM = FindAmericasM(); !g_hasAmericasM)
            ShellExecuteW(hwnd, L"open", kAmericasMPage, nullptr, nullptr, SW_SHOWNORMAL);
        else if (const std::wstring link = amservers::JoinLink(s.id); !link.empty())
        {
            if (FindGamePid())   // AmericasM starts a game of its own
                g_status = T(L"Close the game first, then join.", L"Fermez d'abord le jeu, puis rejoignez.");
            else
                g_status = reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd, L"open", link.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32
                               ? T(L"Opening AmericasM...", L"Ouverture d'AmericasM...")
                               : T(L"AmericasM couldn't be opened.", L"AmericasM n'a pas pu être ouvert.");
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    // Returns what Enter does now (nullptr: nothing yet), for the hint at the bottom.
    const wchar_t* PaintServers(HDC dc)
    {
        std::vector<amservers::Server> list;
        ServersState state;
        {
            std::lock_guard<std::mutex> lock(g_serversLock);
            list = g_servers;
            state = g_serversState;
        }
        const bool loading = state == ServersState::Loading || state == ServersState::Unknown;
        SelectObject(dc, g_font.play);
        const std::wstring title = T(L"Servers", L"Serveurs");
        PlainText(dc, title, RECT{ kMargin48, 40, g_serverList.right, 88 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, kCream);
        const int titleRight = kMargin48 + TextWidth(dc, g_font.play, title);
        // Refresh and its key, at the end of the title's line.
        const std::wstring refresh = T(L"Refresh", L"Actualiser"), key = g_pad == Pad::Keyboard ? L"F5" : ShoulderLabel(true);
        const int keyW = TextWidth(dc, g_font.tiny, key), refreshW = TextWidth(dc, g_font.normal, refresh);
        g_serverRefresh = RECT{ g_serverList.right - refreshW - keyW - 42, 48, g_serverList.right, 84 };
        FillBox(dc, g_serverRefresh, 12, PtInRect(&g_serverRefresh, g_mouse) && !loading ? kRaised : kSurface, 255);
        SelectObject(dc, g_font.normal);
        PlainText(dc, refresh, RECT{ g_serverRefresh.left + 16, g_serverRefresh.top, g_serverRefresh.right, g_serverRefresh.bottom }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, loading ? kDim : kSoft);
        SelectObject(dc, g_font.tiny);
        PlainText(dc, key, RECT{ g_serverRefresh.left, g_serverRefresh.top, g_serverRefresh.right - 16, g_serverRefresh.bottom }, DT_RIGHT | DT_VCENTER | DT_SINGLELINE, kDim);
        int players = 0;
        for (const amservers::Server& s : list)
            players += s.players;
        std::wstring sub = T(L"AmericasM multiplayer", L"Multijoueur AmericasM");
        if (!list.empty())
            sub += L"  ·  " + std::to_wstring(list.size()) + T(L" servers", L" serveurs") + L"  ·  " + std::to_wstring(players) + T(L" online", L" en ligne");
        SelectObject(dc, g_font.normal);
        PlainText(dc, sub, RECT{ titleRight + 20, 47, g_serverRefresh.left - 12, 87 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, kDim);

        const int count = static_cast<int>(list.size()), rows = ServerRows();
        const int shown = std::clamp(count, 1, rows);
        FillBox(dc, RECT{ g_serverList.left, g_serverList.top - 6, g_serverList.right, g_serverList.top + shown * kRowH + 6 }, 16, kSurface, 255);
        const std::size_t focus = std::min(g_serverFocus, list.empty() ? 0 : list.size() - 1);
        if (list.empty())
        {
            SelectObject(dc, g_font.row);
            PlainText(dc, loading ? T(L"Looking for servers...", L"Recherche des serveurs...") : state == ServersState::Failed ? T(L"No server list", L"Pas de liste de serveurs")
                                                                                             : T(L"No server is online right now", L"Aucun serveur en ligne pour le moment"),
                      RECT{ g_serverList.left + 20, g_serverList.top, g_serverList.right - 20, g_serverList.top + kRowH }, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, kSoft);
        }
        const int last = std::min(count, g_serverScroll + rows);
        for (int i = g_serverScroll; i < last; ++i)
        {
            const amservers::Server& s = list[static_cast<std::size_t>(i)];
            const RECT r = ServerRect(i);
            const bool sel = i == static_cast<int>(focus), hot = !sel && PtInRect(&r, g_mouse);
            if (sel || hot)
                FillBox(dc, RECT{ r.left + 6, r.top, r.right - 6, r.bottom }, 11, sel ? kCream : kRaised, 255);
            if (!sel && !hot && i + 1 != static_cast<int>(focus) && i + 1 < last)
                FillBox(dc, RECT{ r.left + 20, r.bottom - 1, r.right - 20, r.bottom }, 0, kHair, 255);
            // How many play (none: fainter), and before it what a player should know.
            const std::wstring most = L" / " + std::to_wstring(s.max), now = std::to_wstring(s.players);
            SelectObject(dc, g_font.row);
            PlainText(dc, most, RECT{ r.right - 90, r.top, r.right - 20, r.bottom }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, sel ? RGB(122, 98, 76) : kDim);
            PlainText(dc, now, RECT{ r.right - 160, r.top, r.right - 90, r.bottom }, DT_RIGHT | DT_VCENTER | DT_SINGLELINE, sel ? kInk : s.players ? kGold : kDim);
            const std::wstring mark = s.full() ? T(L"Full", L"Complet") : s.whitelisted ? T(L"Whitelist", L"Liste blanche") : L"";
            const int markW = mark.empty() ? 0 : TextWidth(dc, g_font.tiny, mark);
            SelectObject(dc, g_font.tiny);
            PlainText(dc, mark, RECT{ r.right - 160 - markW, r.top, r.right - 158, r.bottom }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, sel ? RGB(122, 98, 76) : kDim);
            SelectObject(dc, g_font.row);
            PlainText(dc, s.name, RECT{ r.left + 20, r.top, r.right - 160 - markW - 16, r.bottom }, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX, sel ? kInk : kCream);
        }
        if (count > rows)
        {
            FillBox(dc, g_track, 2.0f, kSurface, 255);
            FillBox(dc, ServerThumb(), 2.0f, RGB(112, 102, 90), 255);
        }

        // On the right: the chosen server in its own words, then the button.
        const amservers::Server chosen = list.empty() ? amservers::Server{} : list[focus];
        const std::wstring name = !list.empty() ? chosen.name : state == ServersState::Failed ? T(L"americasm.tech didn't answer", L"americasm.tech n'a pas répondu") : L"AmericasM";
        std::wstring about, facts;
        if (state == ServersState::Failed)
            about = T(L"Check your internet connection, then try again.", L"Vérifiez votre connexion internet, puis réessayez.");
        else if (list.empty())
            about = T(L"Play with others: a separate multiplayer program with its own servers.", L"Jouez à plusieurs : un programme multijoueur séparé, avec ses propres serveurs.");
        else
        {
            about = chosen.about;
            facts = chosen.tags;
            if (chosen.whitelisted)
                facts += (facts.empty() ? L"" : L"\n") + std::wstring(T(L"Whitelist: the server decides who may join.", L"Liste blanche : le serveur décide qui peut entrer."));
        }
        const std::wstring note = state == ServersState::Failed ? L""
                                  : g_hasAmericasM ? T(L"Opens AmericasM, which starts the game with its own settings, not Hleb's.", L"Ouvre AmericasM, qui lance le jeu avec ses propres réglages, pas ceux de Hleb.")
                                                   : T(L"AmericasM isn't installed. It is a separate program: this opens its download page. Come back here once it is installed.",
                                                       L"AmericasM n'est pas installé. C'est un programme séparé : ceci ouvre sa page de téléchargement. Revenez ici une fois installé.");
        SelectObject(dc, g_font.tiny);
        RECT noteSize{ g_info.left, 0, g_info.right, 0 };
        DrawTextW(dc, note.c_str(), -1, &noteSize, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
        const int noteTop = g_serverJoin.top - 16 - noteSize.bottom;
        PlainText(dc, note, RECT{ g_info.left, noteTop, g_info.right, g_serverJoin.top - 16 }, DT_LEFT | DT_WORDBREAK, kDim);
        SelectObject(dc, g_font.big);
        RECT head{ g_info.left, g_info.top + 12, g_info.right, g_info.top + 12 }, size = head;
        DrawTextW(dc, name.c_str(), -1, &size, DT_LEFT | DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX | DT_EDITCONTROL);
        head.bottom = std::min(size.bottom, g_info.top + 12 + 3 * 28L);
        PlainText(dc, name, head, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL | DT_END_ELLIPSIS, kCream);
        SelectObject(dc, g_font.tiny);
        RECT factSize{ g_info.left, 0, g_info.right, 0 };
        if (!facts.empty())
            DrawTextW(dc, facts.c_str(), -1, &factSize, DT_LEFT | DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX | DT_EDITCONTROL);
        const int factTop = head.bottom + 8;
        PlainText(dc, facts, RECT{ g_info.left, factTop, g_info.right, std::min<LONG>(factTop + factSize.bottom, noteTop - 12) }, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL, kDim);
        RECT text{ g_info.left, factTop + (facts.empty() ? 0 : factSize.bottom + 12), g_info.right, noteTop - 16 };
        if (text.bottom > text.top + 20)
        {
            SelectObject(dc, g_font.normal);
            PlainText(dc, about, text, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL | DT_END_ELLIPSIS, kSoft);
        }
        const bool can = state == ServersState::Failed || !g_hasAmericasM || !list.empty();
        const wchar_t* action = ServerActionText(state);
        const bool hot = can && PtInRect(&g_serverJoin, g_mouse);
        if (hot)
            BoxOutline(dc, RECT{ g_serverJoin.left - 5, g_serverJoin.top - 5, g_serverJoin.right + 5, g_serverJoin.bottom + 5 }, 21, kCream, 255, 2);
        FillBox(dc, g_serverJoin, 16, can ? kGold : kSurface, 255);
        SelectObject(dc, g_font.big);
        PlainText(dc, action, g_serverJoin, DT_CENTER | DT_VCENTER | DT_SINGLELINE, can ? kInk : kDim);
        return can ? action : nullptr;
    }

    void ServerAct(HWND hwnd, Act act)
    {
        if (act == Act::Up || act == Act::Down)
            FocusServer(static_cast<int>(g_serverFocus) + (act == Act::Up ? -1 : 1));
        else if (act == Act::Ok)
            ServerAction(hwnd);
        else if (act == Act::NextTab)
            LoadServers();
    }

    // The mouse on this page: a click on a row chooses it, a double click joins.
    void ServerClick(HWND hwnd, POINT pt)
    {
        static std::uint64_t lastClick = 0;
        const std::uint64_t now = GetTickCount64();
        const bool twice = now - lastClick <= GetDoubleClickTime();
        lastClick = now;
        if (PtInRect(&g_serverRefresh, pt))
            LoadServers();
        else if (PtInRect(&g_serverJoin, pt))
            ServerAction(hwnd);
        else if (const int i = ServerAt(pt); i >= 0)
        {
            const bool same = i == static_cast<int>(g_serverFocus);
            FocusServer(i);
            if (twice && same)   // the window class sends no double clicks
            {
                lastClick = 0;
                ServerAction(hwnd);
            }
        }
    }
    bool OverServers(POINT pt)
    {
        return PtInRect(&g_serverRefresh, pt) || PtInRect(&g_serverJoin, pt) || ServerAt(pt) >= 0 || (ServerMaxScroll() > 0 && PtInRect(&g_track, pt));
    }
