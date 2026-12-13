    // A notice (notices.inc) on the screen: a card over Hleb's own window, dimmed behind it, or a small
    // window of its own once Hleb's is closed (the game crashed). Mouse, keyboard and controller.
    struct NoticeView
    {
        const Notice* n = nullptr;   // nullptr: none open
        std::vector<RECT> buttons;
        int focus = 0, down = -1, result = -1;
        bool closeAfter = false;     // the window's X was pressed meanwhile
        std::uint64_t since = 0;
    } g_notice;
    bool NoticeOpen() { return g_notice.n != nullptr; }

    constexpr int kNoticeW = 600, kNoticePad = 40, kNoticeButtonH = 48;

    int TextHeight(HDC dc, HFONT font, const std::wstring& text, int width, UINT extra = 0)
    {
        if (text.empty())
            return 0;
        SelectObject(dc, font);
        RECT r{ 0, 0, width, 0 };
        DrawTextW(dc, text.c_str(), -1, &r, DT_LEFT | DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX | extra);
        return r.bottom;
    }

    // Where its parts go from the card's top left corner; returns the card's height.
    struct NoticeLayout
    {
        RECT title{}, body{}, detail{};
        std::vector<RECT> buttons;
        int height = 0;
    };
    NoticeLayout LayoutNotice(HDC dc, const Notice& n)
    {
        NoticeLayout l;
        const int x = kNoticePad, w = kNoticeW - 2 * kNoticePad;
        int y = kNoticePad - 4;
        l.title = { x, y, x + w, y + TextHeight(dc, g_font.logo, n.title, w) };
        y = l.title.bottom + 12;
        l.body = { x, y, x + w, y + TextHeight(dc, g_font.row, n.body, w) };
        y = l.body.bottom;
        if (!n.detail.empty())
        {
            // At most six lines of small print.
            y += 16;
            l.detail = { x, y, x + w, y + std::min(TextHeight(dc, g_font.tiny, n.detail, w, DT_EDITCONTROL), 6 * TextHeight(dc, g_font.tiny, L"X", w)) };
            y = l.detail.bottom;
        }
        y += 32;
        // Side by side, or one under the other when a language needs the room.
        std::vector<int> widths;
        int total = 0;
        for (const bool tight : { false, true })   // four buttons fit in one row with less air in them
        {
            widths.clear();
            total = 0;
            for (const std::wstring& b : n.buttons)
            {
                widths.push_back(std::max(tight ? 88 : 120, TextWidth(dc, g_font.bold, b) + (tight ? 28 : 48)));
                total += widths.back() + 12;
            }
            if (total - 12 <= w)
                break;
        }
        const bool row = total - 12 <= w;
        int bx = x;
        for (const int bw : widths)
        {
            l.buttons.push_back(row ? RECT{ bx, y, bx + bw, y + kNoticeButtonH } : RECT{ x, y, x + w, y + kNoticeButtonH });
            if (row)
                bx += bw + 12;
            else
                y += kNoticeButtonH + 12;
        }
        l.height = (row ? y + kNoticeButtonH : y - 12) + kNoticePad;
        return l;
    }

    // At left, top; its buttons' places are kept for the mouse.
    void DrawNotice(HDC dc, const NoticeLayout& l, int left, int top)
    {
        const Notice& n = *g_notice.n;
        const auto at = [&](RECT r) { return RECT{ r.left + left, r.top + top, r.right + left, r.bottom + top }; };
        SelectObject(dc, g_font.logo);
        PlainText(dc, n.title, at(l.title), DT_LEFT | DT_WORDBREAK | DT_NOPREFIX, kCream);
        SelectObject(dc, g_font.row);
        PlainText(dc, n.body, at(l.body), DT_LEFT | DT_WORDBREAK | DT_NOPREFIX, kSoft);
        if (!n.detail.empty())
        {
            SelectObject(dc, g_font.tiny);
            PlainText(dc, n.detail, at(l.detail), DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL | DT_END_ELLIPSIS, kDim);
        }
        g_notice.buttons.clear();
        for (std::size_t i = 0; i < l.buttons.size(); ++i)
        {
            RECT r = at(l.buttons[i]);
            g_notice.buttons.push_back(r);
            if (g_notice.down == static_cast<int>(i))
                InflateRect(&r, -1, -1);
            if (g_notice.focus == static_cast<int>(i))
                BoxOutline(dc, RECT{ r.left - 5, r.top - 5, r.right + 5, r.bottom + 5 }, 17, kCream, 255, 2);
            FillBox(dc, r, 12, i == 0 ? kGold : kRaised, 255);
            SelectObject(dc, g_font.bold);
            PlainText(dc, n.buttons[i], r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS, i == 0 ? kInk : kCream);
        }
    }

    // Over Hleb's window (Render).
    void PaintNotice(HDC dc, const RECT& client)
    {
        FillBox(dc, client, 0, RGB(0, 0, 0), 170);
        const NoticeLayout l = LayoutNotice(dc, *g_notice.n);
        const int left = (client.right - kNoticeW) / 2, top = std::max(16, static_cast<int>(client.bottom - 40 - l.height) / 2);
        FillBox(dc, RECT{ left, top, left + kNoticeW, top + l.height }, 24, kSurface, 255);
        DrawNotice(dc, l, left, top);
    }

    void NoticeAnswer(int result)
    {
        g_notice.result = result;
        g_notice.n = nullptr;
    }

    // Keys and controller. The press that opened the notice does not also answer it.
    void NoticeAct(Act act)
    {
        const int n = static_cast<int>(g_notice.n->buttons.size());
        if (act == Act::None || GetTickCount64() - g_notice.since < 250)
            return;
        if (act == Act::Left || act == Act::Up)
            g_notice.focus = (g_notice.focus + n - 1) % n;
        else if (act == Act::Right || act == Act::Down)
            g_notice.focus = (g_notice.focus + 1) % n;
        else if (act == Act::Ok)
            NoticeAnswer(g_notice.focus);
        else if (act == Act::Back)
            NoticeAnswer(-1);
    }
    int NoticeButtonAt(POINT pt)
    {
        for (std::size_t i = 0; i < g_notice.buttons.size(); ++i)
            if (PtInRect(&g_notice.buttons[i], pt))
                return static_cast<int>(i);
        return -1;
    }

    // What both windows do with their input while a notice is open. False: not a message for it.
    bool NoticeMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        const POINT pt = ToUnits({ static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) });
        switch (msg)
        {
        case WM_SETCURSOR:
        {
            POINT at;
            GetCursorPos(&at);
            ScreenToClient(hwnd, &at);
            at = ToUnits(at);
            if (LOWORD(lp) != HTCLIENT)
                return false;
            SetCursor(LoadCursorW(nullptr, NoticeButtonAt(at) >= 0 ? IDC_HAND : IDC_ARROW));
            return true;
        }
        case WM_MOUSEMOVE:
        {
            static POINT last{ -1, -1 };
            if (last.x != pt.x || last.y != pt.y)
                if (const int i = NoticeButtonAt(pt); i >= 0)
                    g_notice.focus = i;
            last = pt;
            break;
        }
        case WM_LBUTTONDOWN:
            UsingPad(hwnd, false);
            SetCapture(hwnd);
            g_notice.down = GetTickCount64() - g_notice.since < 250 ? -1 : NoticeButtonAt(pt);
            break;
        case WM_LBUTTONUP:
        {
            ReleaseCapture();
            const int pressed = g_notice.down;
            g_notice.down = -1;
            if (pressed >= 0 && pressed == NoticeButtonAt(pt))
                NoticeAnswer(pressed);
            break;
        }
        case WM_RBUTTONUP:
        case WM_MOUSEWHEEL:
        case WM_XBUTTONUP:
            return true;
        case WM_KEYDOWN:
            UsingPad(hwnd, false);
            if (lp & (1 << 30))
                return true;   // held down, not pressed
            if (wp == VK_TAB)
                wp = (GetKeyState(VK_SHIFT) & 0x8000) ? VK_LEFT : VK_RIGHT;
            NoticeAct(KeyAct(wp == VK_SPACE ? VK_RETURN : wp));
            break;
        case WM_CLOSE:
            g_notice.closeAfter = true;
            NoticeAnswer(-1);
            return true;
        default:
            return false;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return true;
    }

    void FitNotice(HWND hwnd, const Notice& n, UINT dpi, const POINT* at = nullptr);

    // The window of its own.
    LRESULT CALLBACK NoticeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (NoticeOpen() && NoticeMessage(hwnd, msg, wp, lp))
            return msg == WM_SETCURSOR ? TRUE : 0;
        switch (msg)
        {
        case WM_TIMER:
            if (NoticeOpen() && GetForegroundWindow() == hwnd)
                if (const Act act = PollPad(); act != Act::None)
                {
                    UsingPad(hwnd, true);
                    NoticeAct(act);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            return 0;
        case WM_DPICHANGED:
            if (NoticeOpen())
            {
                const auto* to = reinterpret_cast<const RECT*>(lp);
                const POINT at{ to->left, to->top };
                FitNotice(hwnd, *g_notice.n, HIWORD(wp), &at);
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC target = BeginPaint(hwnd, &ps);
            RECT c;
            GetClientRect(hwnd, &c);
            HDC dc = CreateCompatibleDC(target);
            HBITMAP bmp = CreateCompatibleBitmap(target, c.right, c.bottom);
            HGDIOBJ old = SelectObject(dc, bmp);
            HBRUSH brush = CreateSolidBrush(kSurface);
            FillRect(dc, &c, brush);
            DeleteObject(brush);
            ScaleDc(dc, g_scale);
            if (NoticeOpen())
                DrawNotice(dc, LayoutNotice(dc, *g_notice.n), 0, 0);
            if (g_scale != 1)
                ModifyWorldTransform(dc, nullptr, MWT_IDENTITY);
            BitBlt(target, 0, 0, c.right, c.bottom, dc, 0, 0, SRCCOPY);
            SelectObject(dc, old);
            DeleteObject(bmp);
            DeleteDC(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
    }

    // The notice's height depends on the scale a little (where its lines break), and the scale on the room it needs.
    void FitNotice(HWND hwnd, const Notice& n, UINT dpi, const POINT* at)
    {
        for (int pass = 0; pass < 2; ++pass)
        {
            HDC dc = CreateCompatibleDC(nullptr);
            ScaleDc(dc, g_scale);
            const int height = LayoutNotice(dc, n).height;
            DeleteDC(dc);
            FitWindow(hwnd, kNoticeW, height, dpi, at);
        }
    }

    HWND OpenNoticeWindow(const Notice& n)
    {
        const HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = NoticeProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
        wc.lpszClassName = L"HlebNotice";
        RegisterClassExW(&wc);   // again: refused, the first one stays
        HWND hwnd = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, kAppTitle, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, 0, kNoticeW, kNoticeW,
                                    nullptr, nullptr, inst, nullptr);
        if (hwnd)
        {
            FitNotice(hwnd, n, GetDpiForWindow(hwnd));
            SetTimer(hwnd, 1, 16, nullptr);
            ShowWindow(hwnd, SW_SHOWNORMAL);
            SetForegroundWindow(hwnd);
        }
        return hwnd;
    }

    int Ask(const Notice& n)
    {
        if (!g_noticesOn || NoticeOpen())
            return -1;
        LayerLog(L"told: " + n.title + (n.detail.empty() ? L"" : L" [" + n.detail.substr(0, n.detail.find(L'\n')) + L"]"));
        g_notice = NoticeView{};
        g_notice.n = &n;
        g_notice.since = GetTickCount64();
        for (Anim& a : g_tileAnim)
            a.down = false;
        const HWND own = g_main ? nullptr : OpenNoticeWindow(n);
        if (!g_main && !own)
        {
            g_notice.n = nullptr;
            return -1;
        }
        if (g_main)
        {
            if (IsIconic(g_main))
                ShowWindow(g_main, SW_RESTORE);
            InvalidateRect(g_main, nullptr, FALSE);
        }
        bool quit = false;
        for (MSG msg; NoticeOpen();)
        {
            if (GetMessageW(&msg, nullptr, 0, 0) <= 0)
            {
                quit = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const int result = quit ? -1 : g_notice.result;
        g_notice.n = nullptr;
        if (own)
            DestroyWindow(own);
        if (quit)
            PostQuitMessage(0);
        else if (g_main)
        {
            InvalidateRect(g_main, nullptr, FALSE);
            if (g_notice.closeAfter)
                PostMessageW(g_main, WM_CLOSE, 0, 0);   // what the X was pressed for
        }
        return result;
    }
