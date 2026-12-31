// Hleb Launcher: one button starts the game with settings chosen for this PC.
//
// The menu is two cards: Continue (New game when there is no save yet) and Settings. Settings are the
// launcher's own (emulator, game folder, save game, logs, controls) and every option of the game's
// Content\data\7952987A\settings.ini, written back in place.
// Play starts the chosen emulator (larp.exe or vodka.exe in Content\runtimes\<name>) without a console;
// a cover hides its loading until the game can be played.
//
// The rest is in the .inc files beside this one: optimizer.inc and optimizer_core.hpp (Auto-optimize),
// gamefind.inc, saveslots.inc, emuupdate.inc, logs.inc, debug_overlay.inc.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <intrin.h>
#include <wincodec.h>
#include <mmsystem.h>
#include <Xinput.h>
#include <shellapi.h>
#include <commdlg.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <tlhelp32.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <winioctl.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include "../common/version.h"
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>
#include <cctype>
#include <cwctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include <deque>
#include <functional>
#include <optional>
#include <tuple>
#include <memory>
#include "optimizer_core.hpp"
#include "compare_core.hpp"
#include "diagnose_core.hpp"
#include "pcparts.hpp"
#include "servers_core.hpp"
#include "../../third_party/miniz/miniz.h"

namespace
{
    namespace fs = std::filesystem;
    using Microsoft::WRL::ComPtr;

    constexpr const wchar_t* kAppTitle = L"Hleb Launcher";
    constexpr const wchar_t* kClassName = L"HlebLauncher";
    constexpr const wchar_t* kMutexName = L"Local\\Hleb-Launcher.SingleInstance";
    // The emulator's full log (Settings > Logs) in Content\logs.
    const wchar_t* RunLogName() { return L"game.log"; }

    constexpr int kWidth = 1200, kHeight = 675;
    constexpr COLORREF kPink = RGB(226, 166, 96), kWhite = RGB(255, 255, 255);
    constexpr UINT_PTR kSplashTimer = 1, kSaveTimer = 2, kAnimTimer = 3;
    constexpr const wchar_t* kVersion = HLEB_VERSION_WSTR;
    constexpr const wchar_t* kTitleId = L"7952987A";   // the game's data folder in Content\data

    // --- Language ------------------------------------------------------------------
    int g_lang = 0;   // 0 English, 1 French, 2 Russian, 3 Italian, 4 Spanish, 5 German (launcher.ini lang=en|fr|ru|it|es|de; else Windows' display language)
    constexpr int kLangs = 6;

    // Russian: the English text looked up in lang_ru.inc (not there: English).
    struct RuText { const wchar_t* en; const wchar_t* ru; };
    const RuText kRu[] = {
#include "lang_ru.inc"
    };
    const wchar_t* Russian(const wchar_t* en)
    {
        static const std::map<std::wstring, const wchar_t*> table = [] {
            std::map<std::wstring, const wchar_t*> m;
            for (const RuText& t : kRu)
                m.emplace(t.en, t.ru);
            return m;
        }();
        const auto it = table.find(en);
        return it != table.end() ? it->second : en;
    }
    // Italian, Spanish, German: the English text looked up in lang_eu.inc (not there: English).
    struct EuText { const wchar_t* en; const wchar_t* it; const wchar_t* es; const wchar_t* de; };
    const EuText kEu[] = {
#include "lang_eu.inc"
    };
    const wchar_t* European(const wchar_t* en, int lang)
    {
        static const std::map<std::wstring, const EuText*> table = [] {
            std::map<std::wstring, const EuText*> m;
            for (const EuText& t : kEu)
                m.emplace(t.en, &t);
            return m;
        }();
        const auto it = table.find(en);
        if (it == table.end())
            return en;
        return lang == 3 ? it->second->it : lang == 4 ? it->second->es : it->second->de;
    }
    const wchar_t* T(const wchar_t* en, const wchar_t* fr) { return g_lang == 1 ? fr : g_lang == 2 ? Russian(en) : g_lang >= 3 ? European(en, g_lang) : en; }
    const wchar_t* LangCode() { static const wchar_t* codes[kLangs] = { L"en", L"fr", L"ru", L"it", L"es", L"de" }; return codes[std::clamp(g_lang, 0, kLangs - 1)]; }

    // --- Small helpers -------------------------------------------------------------
    // The folder Hleb Launcher.exe and Content are in.
    fs::path ExeDirectory()
    {
        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        const fs::path dir = fs::path(path).parent_path();
        if ((_wcsicmp(dir.filename().c_str(), L"App") == 0 || _wcsicmp(dir.filename().c_str(), L"bin") == 0) &&
            _wcsicmp(dir.parent_path().filename().c_str(), L"Content") == 0)
            return dir.parent_path().parent_path();
        return dir;
    }

    // The launchers' settings and lists: Content\config (the files once beside the exes move there).
    fs::path ConfigFile(const wchar_t* name)
    {
        const fs::path dir = ExeDirectory() / L"Content" / L"config", file = dir / name, old = ExeDirectory() / name;
        std::error_code ec;
        fs::create_directories(dir, ec);
        if (!fs::exists(file, ec) && fs::exists(old, ec))
        {
            fs::rename(old, file, ec);
            if (ec)
            {
                ec.clear();
                if (fs::copy_file(old, file, ec))
                    fs::remove(old, ec);
            }
        }
        return file;
    }

    std::wstring Trim(const std::wstring& s)
    {
        const auto b = s.find_first_not_of(L" \t\r\n");
        const auto e = s.find_last_not_of(L" \t\r\n");
        return b == std::wstring::npos ? std::wstring() : s.substr(b, e - b + 1);
    }

    std::wstring Widen(const std::string& s)
    {
        if (s.empty())
            return {};
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring w(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
        return w;
    }

    std::string Narrow(const std::wstring& w)
    {
        if (w.empty())
            return {};
        const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        std::string s(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
        return s;
    }

    COLORREF Mix(COLORREF a, COLORREF b, float t)
    {
        t = std::clamp(t, 0.0f, 1.0f);
        return RGB(static_cast<int>(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t), static_cast<int>(GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t),
                   static_cast<int>(GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t));
    }

    // --- Images (WIC → a 32-bit DIB section) -----------------------------------------
    struct Image
    {
        HBITMAP bmp = nullptr;
        int w = 0, h = 0;
        explicit operator bool() const { return bmp != nullptr; }
    };

    Image MakeImage(IWICBitmapSource* source)
    {
        Image img;
        UINT w = 0, h = 0;
        source->GetSize(&w, &h);
        if (!w || !h)
            return img;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = static_cast<LONG>(w);
        bi.bmiHeader.biHeight = -static_cast<LONG>(h);
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp)
            return img;
        if (FAILED(source->CopyPixels(nullptr, w * 4, w * h * 4, static_cast<BYTE*>(bits))))
        {
            DeleteObject(bmp);
            return img;
        }
        img.bmp = bmp;
        img.w = static_cast<int>(w);
        img.h = static_cast<int>(h);
        return img;
    }

    Image DecodeImageBytes(const void* bytes, std::size_t size, UINT maxW, bool premultiplied = false);

    // An image built into the exe (RCDATA id), maxW pixels wide (scaled by WIC).
    Image LoadImageResource(int id, UINT maxW, bool premultiplied = false)
    {
        HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
        HGLOBAL data = res ? LoadResource(nullptr, res) : nullptr;
        if (!data)
            return {};
        return DecodeImageBytes(LockResource(data), SizeofResource(nullptr, res), maxW, premultiplied);
    }

    // An image file's bytes (PNG, JPEG...) decoded, maxW pixels wide (any thread with COM).
    Image DecodeImageBytes(const void* bytes, std::size_t size, UINT maxW, bool premultiplied)
    {
        if (!bytes || !size)
            return {};
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converter;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || FAILED(wic->CreateStream(&stream)) ||
            FAILED(stream->InitializeFromMemory(static_cast<BYTE*>(const_cast<void*>(bytes)), static_cast<DWORD>(size))) ||
            FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) || FAILED(decoder->GetFrame(0, &frame)) ||
            FAILED(wic->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(frame.Get(), premultiplied ? GUID_WICPixelFormat32bppPBGRA : GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
            return {};
        UINT w = 0, h = 0;
        converter->GetSize(&w, &h);
        if (w != maxW && w && h)
        {
            ComPtr<IWICBitmapScaler> scaler;
            if (SUCCEEDED(wic->CreateBitmapScaler(&scaler)) &&
                SUCCEEDED(scaler->Initialize(converter.Get(), maxW, std::max<UINT>(1, h * maxW / w), w > maxW ? WICBitmapInterpolationModeFant : WICBitmapInterpolationModeCubic)))
                return MakeImage(scaler.Get());
        }
        return MakeImage(converter.Get());
    }

    // A premultiplied picture (LoadImageResource(..., true)) drawn into r with its transparency.
    void DrawAlpha(HDC dc, const RECT& r, const Image& img, BYTE alpha = 255)
    {
        if (!img || r.right <= r.left || r.bottom <= r.top)
            return;
        HDC mem = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(mem, img.bmp);
        SetStretchBltMode(dc, HALFTONE);
        const BLENDFUNCTION bf{ AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA };
        AlphaBlend(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, mem, 0, 0, img.w, img.h, bf);
        SelectObject(mem, old);
        DeleteDC(mem);
    }

    // --- The screen's scaling (Windows Settings > Display > Scale) ------------------------------------
    // Everything is laid out in its own units (the window is 1200 x 675 of them); g_scale: pixels per unit.
    float g_scale = 1;
    void ScaleDc(HDC dc, float scale)
    {
        if (scale == 1)
            return;
        SetGraphicsMode(dc, GM_ADVANCED);
        const XFORM x{ scale, 0, 0, scale, 0, 0 };
        SetWorldTransform(dc, &x);
    }
    POINT ToUnits(POINT pixels)
    {
        return { static_cast<LONG>(std::floor(pixels.x / g_scale)), static_cast<LONG>(std::floor(pixels.y / g_scale)) };
    }
    // Sizes a window for w x h units at this DPI, smaller where the screen has not the room (never under 1:1), and
    // centres it, or puts it at `at`.
    void FitWindow(HWND hwnd, int w, int h, UINT dpi, const POINT* at = nullptr)
    {
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(at ? MonitorFromPoint(*at, MONITOR_DEFAULTTONEAREST) : MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
        const RECT& work = mi.rcWork;
        RECT frame{};
        AdjustWindowRectExForDpi(&frame, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)), dpi);
        const int fw = frame.right - frame.left, fh = frame.bottom - frame.top;
        g_scale = std::max(1.0f, std::min({ dpi / 96.0f, static_cast<float>(work.right - work.left - fw) / w, static_cast<float>(work.bottom - work.top - fh) / h }));
        const int cx = static_cast<int>(w * g_scale + 0.5f) + fw, cy = static_cast<int>(h * g_scale + 0.5f) + fh;
        const POINT to = at ? *at : POINT{ (work.left + work.right - cx) / 2, std::max(work.top, (work.top + work.bottom - cy) / 2) };
        SetWindowPos(hwnd, nullptr, to.x, to.y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    // --- Boxes, outlines, shadows and glows (anti-aliased, drawn at the device's resolution) ---------
    // The menus are laid out in their own units.
    // These shapes are made at the device's size and blended without the transform, so their
    // edges stay as sharp as the text at any scale.
    struct DeviceBox { int x = 0, y = 0, w = 0, h = 0; float s = 1; };
    DeviceBox ToDevice(HDC dc, const RECT& r)
    {
        XFORM x{ 1, 0, 0, 1, 0, 0 };
        if (GetGraphicsMode(dc) == GM_ADVANCED)
            GetWorldTransform(dc, &x);
        POINT org{};
        GetViewportOrgEx(dc, &org);
        DeviceBox b;
        b.s = x.eM11 > 0 ? x.eM11 : 1.0f;
        b.x = static_cast<int>(std::floor(r.left * b.s + x.eDx)) + org.x;
        b.y = static_cast<int>(std::floor(r.top * b.s + x.eDy)) + org.y;
        b.w = std::max(0, static_cast<int>(std::ceil((r.right - r.left) * b.s)));
        b.h = std::max(0, static_cast<int>(std::ceil((r.bottom - r.top) * b.s)));
        return b;
    }

    // Blends a premultiplied 32-bit DIB (device pixels) at a device position, ignoring the world transform.
    void BlendDevice(HDC dc, HDC src, const DeviceBox& b, BYTE alpha = 255, bool opaque = false)
    {
        const bool advanced = GetGraphicsMode(dc) == GM_ADVANCED;
        XFORM saved{};
        POINT org{};
        if (advanced)
        {
            GetWorldTransform(dc, &saved);
            ModifyWorldTransform(dc, nullptr, MWT_IDENTITY);
        }
        SetViewportOrgEx(dc, 0, 0, &org);
        if (opaque)
            BitBlt(dc, b.x, b.y, b.w, b.h, src, 0, 0, SRCCOPY);
        else
        {
            BLENDFUNCTION bf{ AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA };
            AlphaBlend(dc, b.x, b.y, b.w, b.h, src, 0, 0, b.w, b.h, bf);
        }
        SetViewportOrgEx(dc, org.x, org.y, nullptr);
        if (advanced)
            SetWorldTransform(dc, &saved);
    }

    // Signed distance from (px, py) to a rounded box of half size (hx, hy) centred at 0 (negative inside).
    float RoundBoxDistance(float px, float py, float hx, float hy, float radius)
    {
        const float qx = std::fabs(px) - (hx - radius), qy = std::fabs(py) - (hy - radius);
        const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
        return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - radius;
    }

    // A box (square corners when radius is 0, as the menus use) filled with a gradient from (c0, a0) to (c1, a1) (left to right, or top to
    // bottom), or only its outline when ring > 0 (thickness). feather > 1 softens the edge over that
    // many units (shadows, glows).
    // A gradient strip (1 x n or n x 1, premultiplied) stretched over a device box: square, sharp
    // boxes cost one AlphaBlend instead of a pass over every pixel.
    void RampDevice(HDC dc, const DeviceBox& b, COLORREF c0, COLORREF c1, BYTE a0, BYTE a1, bool vertical)
    {
        if (b.w <= 0 || b.h <= 0)
            return;
        const int n = c0 == c1 && a0 == a1 ? 1 : vertical ? b.h : b.w;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = vertical ? 1 : n;
        bi.bmiHeader.biHeight = vertical ? -n : 1;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp)
            return;
        auto* px = static_cast<std::uint32_t*>(bits);
        for (int i = 0; i < n; ++i)
        {
            const float t = n > 1 ? static_cast<float>(i) / (n - 1) : 0.0f;
            const COLORREF c = Mix(c0, c1, t);
            const float a = (a0 + (a1 - a0) * t) / 255.0f;
            px[i] = (static_cast<std::uint32_t>(a * 255.0f + 0.5f) << 24) | (static_cast<std::uint32_t>(GetRValue(c) * a) << 16) |
                    (static_cast<std::uint32_t>(GetGValue(c) * a) << 8) | static_cast<std::uint32_t>(GetBValue(c) * a);
        }
        HDC mem = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(mem, bmp);
        const bool advanced = GetGraphicsMode(dc) == GM_ADVANCED;
        XFORM saved{};
        POINT org{};
        if (advanced)
        {
            GetWorldTransform(dc, &saved);
            ModifyWorldTransform(dc, nullptr, MWT_IDENTITY);
        }
        SetViewportOrgEx(dc, 0, 0, &org);
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        AlphaBlend(dc, b.x, b.y, b.w, b.h, mem, 0, 0, vertical ? 1 : n, vertical ? n : 1, bf);
        SetViewportOrgEx(dc, org.x, org.y, nullptr);
        if (advanced)
            SetWorldTransform(dc, &saved);
        SelectObject(mem, old);
        DeleteDC(mem);
        DeleteObject(bmp);
    }

    // Soft shapes (shadows, glows) are kept once made (by size, colours, softness): an animation
    // changes only how strongly they are blended, so they are not made again every frame.
    struct SoftShape
    {
        int w = 0, h = 0;
        COLORREF c0 = 0, c1 = 0;
        BYTE a0 = 0, a1 = 0;
        bool vertical = false;
        float ring = 0, feather = 0, radius = 0;
        HBITMAP bmp = nullptr;
        std::uint64_t used = 0;
    };
    std::vector<SoftShape> g_softShapes;
    std::uint64_t g_softClock = 0;

    void BoxShape(HDC dc, const RECT& r, float radius, COLORREF c0, COLORREF c1, BYTE a0, BYTE a1, bool vertical = false, float ring = 0,
                    float feather = 1)
    {
        c1 = c0;   // Hleb: no gradients
        a1 = a0;
        const DeviceBox b = ToDevice(dc, r);
        if (b.w <= 0 || b.h <= 0)
            return;
        // Square and sharp (nearly everything): gradient strips, no pass over the pixels.
        if (radius * b.s < 0.5f && feather * b.s <= 1.0f)
        {
            if (ring <= 0)
            {
                RampDevice(dc, b, c0, c1, a0, a1, vertical);
                return;
            }
            const int t = std::max(1, static_cast<int>(ring * b.s + 0.5f));
            if (2 * t >= b.w || 2 * t >= b.h)
            {
                RampDevice(dc, b, c0, c1, a0, a1, vertical);
                return;
            }
            const DeviceBox top{ b.x, b.y, b.w, t, b.s }, bottom{ b.x, b.y + b.h - t, b.w, t, b.s };
            const DeviceBox left{ b.x, b.y + t, t, b.h - 2 * t, b.s }, right{ b.x + b.w - t, b.y + t, t, b.h - 2 * t, b.s };
            if (vertical)
            {
                RampDevice(dc, top, c0, c0, a0, a0, false);
                RampDevice(dc, bottom, c1, c1, a1, a1, false);
                RampDevice(dc, left, c0, c1, a0, a1, true);
                RampDevice(dc, right, c0, c1, a0, a1, true);
            }
            else
            {
                RampDevice(dc, top, c0, c1, a0, a1, false);
                RampDevice(dc, bottom, c0, c1, a0, a1, false);
                RampDevice(dc, left, c0, c0, a0, a0, true);
                RampDevice(dc, right, c1, c1, a1, a1, true);
            }
            return;
        }
        // Soft: from the cache, made at full strength; one alpha for the whole shape blends it.
        const bool flat = a0 == a1;
        const BYTE k0 = flat ? 255 : a0, k1 = flat ? 255 : a1;
        SoftShape* hit = nullptr;
        for (SoftShape& sh : g_softShapes)
            if (sh.w == b.w && sh.h == b.h && sh.c0 == c0 && sh.c1 == c1 && sh.a0 == k0 && sh.a1 == k1 && sh.vertical == vertical && sh.ring == ring &&
                sh.feather == feather && sh.radius == radius)
                hit = &sh;
        if (!hit)
        {
            if (g_softShapes.size() >= 48)
            {
                auto oldest = std::min_element(g_softShapes.begin(), g_softShapes.end(), [](const SoftShape& x, const SoftShape& y) { return x.used < y.used; });
                DeleteObject(oldest->bmp);
                g_softShapes.erase(oldest);
            }
            g_softShapes.push_back(SoftShape{ b.w, b.h, c0, c1, k0, k1, vertical, ring, feather, radius, nullptr, 0 });
            hit = &g_softShapes.back();
            BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = b.w;
        bi.bmiHeader.biHeight = -b.h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp)
        {
            g_softShapes.pop_back();
            return;
        }
        auto* px = static_cast<std::uint32_t*>(bits);
        const float hx = b.w * 0.5f, hy = b.h * 0.5f;
        const float rad = std::clamp(radius * b.s, 0.0f, std::min(hx, hy));
        const float th = ring * b.s, fe = std::max(1.0f, feather * b.s);
        const int n = vertical ? b.h : b.w;
        std::vector<std::uint32_t> ramp(n);   // the gradient's colour per column or row, premultiplied later
        std::vector<float> rampA(n);
        for (int i = 0; i < n; ++i)
        {
            const float t = n > 1 ? static_cast<float>(i) / (n - 1) : 0.0f;
            const COLORREF c = Mix(c0, c1, t);
            ramp[i] = RGB(GetBValue(c), GetGValue(c), GetRValue(c));   // BGR order for the DIB
            rampA[i] = (k0 + (k1 - k0) * t) / 255.0f;
        }
        for (int y = 0; y < b.h; ++y)
        {
            const float py = y + 0.5f - hy;
            for (int x = 0; x < b.w; ++x)
            {
                const float d = RoundBoxDistance(x + 0.5f - hx, py, hx, hy, rad);
                // fe > 1: the edge fades from d = -fe to 0, so a shadow's box is where it is fully gone.
                float cover = fe > 1.0f ? std::clamp(-d / fe, 0.0f, 1.0f) : std::clamp(0.5f - d, 0.0f, 1.0f);
                if (th > 0)
                    cover = std::min(cover, std::clamp(0.5f + d + th, 0.0f, 1.0f));
                const int i = vertical ? y : x;
                const float a = cover * rampA[i];
                const std::uint32_t c = ramp[i];
                px[y * b.w + x] = (static_cast<std::uint32_t>(a * 255.0f + 0.5f) << 24) |
                                  (static_cast<std::uint32_t>(((c >> 16) & 255) * a) << 16) |
                                  (static_cast<std::uint32_t>(((c >> 8) & 255) * a) << 8) | static_cast<std::uint32_t>((c & 255) * a);
            }
        }
        hit->bmp = bmp;
        }
        hit->used = ++g_softClock;
        HDC mem = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(mem, hit->bmp);
        BlendDevice(dc, mem, b, flat ? a0 : 255);
        SelectObject(mem, old);
        DeleteDC(mem);
    }

    void FillBox(HDC dc, const RECT& r, float radius, COLORREF c, BYTE alpha) { BoxShape(dc, r, radius, c, c, alpha, alpha); }
    void BoxOutline(HDC dc, const RECT& r, float radius, COLORREF c, BYTE alpha, float t) { BoxShape(dc, r, radius, c, c, alpha, alpha, false, t); }

    void ShadowText(HDC dc, const std::wstring& text, RECT r, UINT format, COLORREF colour = kWhite)
    {
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, colour);
        DrawTextW(dc, text.c_str(), -1, &r, format);
    }

    constexpr COLORREF kText = RGB(245, 238, 228);

    // Hleb: three flat browns, cream, and the crust's gold as the only accent. Everything sits on an 8 px
    // grid inside a 48 px margin, the same on the left and the right.
    constexpr COLORREF kGround = RGB(20, 17, 14), kSurface = RGB(31, 27, 23), kRaised = RGB(45, 39, 33), kHair = RGB(43, 38, 32);
    constexpr COLORREF kCream = RGB(246, 237, 223), kSoft = RGB(206, 196, 182), kDim = RGB(156, 145, 131);
    constexpr COLORREF kGold = RGB(232, 172, 104), kInk = RGB(43, 27, 16);
    constexpr int kMargin48 = 48;

    // Text with no shadow (on the dark panels).
    void PlainText(HDC dc, const std::wstring& text, RECT r, UINT format, COLORREF colour = kText)
    {
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, colour);
        DrawTextW(dc, text.c_str(), -1, &r, format);
    }

    int TextWidth(HDC dc, HFONT font, const std::wstring& text)
    {
        SelectObject(dc, font);
        SIZE size{};
        GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
        return size.cx;
    }

    // --- Fonts, images, state ------------------------------------------------------
    struct Fonts
    {
        HFONT row = nullptr, tab = nullptr, tiny = nullptr, normal = nullptr, bold = nullptr, big = nullptr, tile = nullptr, play = nullptr, glyph = nullptr, logo = nullptr;
    } g_font;

    Image g_loaf, g_loafDark, g_loafBig;   // Hleb: the loaf, gold and espresso (RCDATA 31, 32, 35), each at the size it is drawn
    fs::path g_content;
    // The runner's folder: Content\App (Content\bin before 1.2.0, used while it is still there alone).
    // Runtime (Settings): the runner folder chosen in Content\runtimes (one folder per runner: Gimzzy's bin,
    // Vodka's...), launcher.ini runtime=<folder>. None there: Content\App as before.
    std::wstring g_runtime;
    std::vector<std::wstring> Runtimes()
    {
        std::vector<std::wstring> found;
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(g_content / L"runtimes", ec))
            for (const wchar_t* exe : { L"vodka.exe", L"larp.exe" })
                if (e.path().filename().wstring()[0] != L'.' && fs::exists(e.path() / exe, ec))   // .download, .old-...: Hleb's own, mid-install
                {
                    found.push_back(e.path().filename().wstring());
                    break;
                }
        std::sort(found.begin(), found.end());
        return found;
    }
    bool CanUseMeshEmulation();             // optimizer.inc
    bool IsMeshEmulatingRuntime(const std::wstring& runtime);
    int RuntimeVendorFit(const std::wstring& runtime);   // optimizer.inc: 2 built for this card's vendor, 1 fits, 0 not
    // The runtimes this card can use (a build for another vendor left out).
    std::vector<std::wstring> FittingRuntimes()
    {
        std::vector<std::wstring> fit;
        for (const std::wstring& r : Runtimes())
            if (RuntimeVendorFit(r) > 0)
                fit.push_back(r);
        return fit;
    }
    // The ones Settings > Emulator goes through. A card without mesh shaders (GTX 10): those that emulate them, the
    // others would leave most of the world undrawn. An AMD or Intel Arc card: LarpCity's builds for it (the others
    // are made and tested on NVIDIA). Neither installed, or any other card: all that fit.
    std::vector<std::wstring> ChoosableRuntimes()
    {
        std::vector<std::wstring> all = FittingRuntimes();
        if (all.empty())
            all = Runtimes();
        std::vector<std::wstring> best;
        if (CanUseMeshEmulation())
            std::copy_if(all.begin(), all.end(), std::back_inserter(best), IsMeshEmulatingRuntime);
        if (best.empty())
            std::copy_if(all.begin(), all.end(), std::back_inserter(best), [](const std::wstring& r) { return RuntimeVendorFit(r) == 2; });
        return best.empty() ? all : best;
    }
    // The runtime in use: the one chosen if it can be, else the first (Gimzzy's first: it runs here).
    std::wstring ActiveRuntime()
    {
        const std::vector<std::wstring> all = ChoosableRuntimes();
        if (all.empty())
            return {};
        for (const std::wstring& r : all)
            if (_wcsicmp(r.c_str(), g_runtime.c_str()) == 0)
                return r;
        for (const std::wstring& r : all)
            if (_wcsnicmp(r.c_str(), L"gimzzy", 6) == 0)
                return r;
        return all.front();
    }
    fs::path BinDir()
    {
        std::error_code ec;
        if (const std::wstring rt = ActiveRuntime(); !rt.empty())
            return g_content / L"runtimes" / rt;
        const fs::path app = g_content / L"App";
        return fs::exists(app, ec) || !fs::exists(g_content / L"bin", ec) ? app : g_content / L"bin";
    }
    std::wstring g_status;
#include "notices.inc"
    HWND g_main = nullptr;
    HANDLE g_runner = nullptr;

    // --- Input: keyboard, Xbox pad (XInput), PlayStation pad (HID, Sony) ------------
    enum class Pad { Keyboard, Xbox, PlayStation };
    Pad g_pad = Pad::Keyboard;

    bool IsSony(HANDLE device)
    {
        RID_DEVICE_INFO info{};
        info.cbSize = sizeof(info);
        UINT size = sizeof(info);
        return GetRawInputDeviceInfoW(device, RIDI_DEVICEINFO, &info, &size) != static_cast<UINT>(-1) && info.dwType == RIM_TYPEHID &&
               info.hid.dwVendorId == 0x054C;
    }

    Pad DetectPad()
    {
        UINT count = 0;
        if (GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST)) == 0 && count)
        {
            std::vector<RAWINPUTDEVICELIST> list(count);
            const UINT got = GetRawInputDeviceList(list.data(), &count, sizeof(RAWINPUTDEVICELIST));
            for (UINT i = 0; i < got && got != static_cast<UINT>(-1); ++i)
                if (list[i].dwType == RIM_TYPEHID && IsSony(list[i].hDevice))
                    return Pad::PlayStation;
        }
        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
        {
            XINPUT_STATE s{};
            if (XInputGetState(i, &s) == ERROR_SUCCESS)
                return Pad::Xbox;
        }
        return Pad::Keyboard;
    }

    // Glyph of the "confirm" (ok) or "back" input of the current pad; returns its width.
    // Hleb: the keys or buttons shown are those of what was used last, not of what is plugged in (a pad that
    // only sits there showed A and B to someone on the keyboard).
    bool g_usingPad = false;
    Pad ShownPad() { return g_usingPad ? DetectPad() : Pad::Keyboard; }
    void UsingPad(HWND hwnd, bool pad)
    {
        if (g_usingPad == pad)
            return;
        g_usingPad = pad;
        g_pad = ShownPad();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    // The shoulder buttons' names for the input in use: LB / RB (Xbox), L1 / R1 (PlayStation), the
    // page keys on the keyboard.
    const wchar_t* ShoulderLabel(bool right)
    {
        if (g_pad == Pad::Keyboard)
            return right ? L"PgDn" : L"PgUp";
        if (g_pad == Pad::Xbox)
            return right ? L"RB" : L"LB";
        return right ? L"R1" : L"L1";
    }

    int DrawGlyph(HDC dc, int x, int cy, bool ok, bool draw = true)
    {
        const int d = 26;
        if (g_pad == Pad::Keyboard)
        {
            const std::wstring key = ok ? T(L"Enter", L"Entrée") : T(L"Esc", L"Échap");
            const int w = TextWidth(dc, g_font.glyph, key) + 16;
            if (draw)
            {
                const RECT r{ x, cy - d / 2, x + w, cy + d / 2 };
                FillBox(dc, r, 7, kRaised, 255);
                SetTextColor(dc, kWhite);
                SetBkMode(dc, TRANSPARENT);
                RECT t = r;
                DrawTextW(dc, key.c_str(), -1, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            return w;
        }
        if (draw)
        {
            const RECT r{ x, cy - d / 2, x + d, cy + d / 2 };
            if (g_pad == Pad::Xbox)
            {
                FillBox(dc, r, d / 2.0f, ok ? RGB(16, 124, 16) : RGB(200, 30, 30), 255);
                SelectObject(dc, g_font.glyph);
                SetTextColor(dc, kWhite);
                SetBkMode(dc, TRANSPARENT);
                RECT t = r;
                DrawTextW(dc, ok ? L"A" : L"B", -1, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            else
            {
                HPEN pen = CreatePen(PS_SOLID, 2, kWhite);
                HGDIOBJ op = SelectObject(dc, pen);
                HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
                Ellipse(dc, r.left, r.top, r.right, r.bottom);
                if (ok)
                {
                    // Cross.
                    MoveToEx(dc, r.left + 8, r.top + 8, nullptr);
                    LineTo(dc, r.right - 8, r.bottom - 8);
                    MoveToEx(dc, r.right - 9, r.top + 8, nullptr);
                    LineTo(dc, r.left + 7, r.bottom - 8);
                }
                else
                    Ellipse(dc, r.left + 7, r.top + 7, r.right - 7, r.bottom - 7);   // circle
                SelectObject(dc, ob);
                SelectObject(dc, op);
                DeleteObject(pen);
            }
        }
        return d;
    }

    // --- launcher.ini -------------------------------
    bool g_seriesS = false;                 // Performance Mode (Series S); Quality Mode (Series X) otherwise
    bool g_hasSave = false;                 // Content\data\7952987A\saves holds anything (CONTINUE)
    std::wstring g_saveSlot = L"own";       // Save game (saveslots.inc): own | 100
    bool g_auto = true;                     // Auto-optimize (optimizer.inc): mode, cap, upscaler, budgets chosen and learnt at each Play
    int g_controls = 0;                     // 0 automatic, 1 controller only (no mouse), 2 keyboard and mouse
    int g_display = 0;                      // 0 full screen, 1 windowed, 2 borderless
    int g_music = 50;                       // the music's volume, 0..100 (Settings)
    bool g_fps = false;                     // the FPS counter in the game's top right corner (Settings)
    bool g_mods = true;                     // launcher.ini mods=: off gives the emulator LARP_NO_MODS
    std::wstring g_driverTold;              // the old NVIDIA driver already warned about (optimizer.inc, OldDriverAllowsStart)
    bool g_debug = false;                   // debug mode: the full performance panel (profiler) and the log file
    extern bool g_compare, g_compareCity;   // compare.inc: the comparison test and its place
    extern int g_timer;                     // compare.inc: 1 the card's work is timed, 2 the GTX 10 converter
    bool g_logs = false;                    // Content\logs\game.log written (Settings > Logs; off: only its frame-rate lines and errors)
    void LayerLog(const std::wstring& text);   // Content\logs\Hleb-Launcher.log
    std::wstring g_rate = L"60";            // options.ini frame_rate

    // The whole file written beside it, then put in its place: a full disk or a lost power never leaves half a file.
    bool WriteWhole(const fs::path& path, const std::string& text)
    {
        const fs::path temp = path.wstring() + L".tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            out.write(text.data(), static_cast<std::streamsize>(text.size()));
            out.close();
            if (!out)
            {
                DeleteFileW(temp.c_str());
                return false;
            }
        }
        return MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    }

    fs::path PrefsFile()
    {
        return ConfigFile(L"launcher.ini");
    }

    void ReadPrefs()
    {
        std::ifstream in(PrefsFile());
        std::string line;
        int lang = -1;
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.rfind("mode=", 0) == 0)
                g_seriesS = line.find("performance") != std::string::npos;
            else if (line.rfind("auto=", 0) == 0)
                g_auto = line.find("off") == std::string::npos;
            else if (line.rfind("runtime=", 0) == 0)
                g_runtime = Widen(line.substr(8));
            else if (line.rfind("save_slot=", 0) == 0)
                g_saveSlot = line.find("100") != std::string::npos ? L"100" : L"own";
            else if (line.rfind("lang=", 0) == 0)
                lang = line.find("fr") != std::string::npos ? 1 : line.find("ru") != std::string::npos ? 2 : line.find("it") != std::string::npos ? 3 :
                       line.find("es") != std::string::npos ? 4 : line.find("de") != std::string::npos ? 5 : 0;
            else if (line.rfind("display=", 0) == 0)
                g_display = line.find("windowed") != std::string::npos ? 1 : line.find("borderless") != std::string::npos ? 2 : 0;
            else if (line.rfind("music=", 0) == 0)
                g_music = std::clamp(atoi(line.c_str() + 6), 0, 100);
            else if (line.rfind("fps=", 0) == 0)
                g_fps = line.find("on") != std::string::npos;
            else if (line.rfind("logs=", 0) == 0)
                g_logs = line.find("on") != std::string::npos;
            else if (line.rfind("mods=", 0) == 0)
                g_mods = line.find("off") == std::string::npos;
            else if (line.rfind("converter_timer=", 0) == 0)
                g_timer = line.find("card") != std::string::npos ? 1 : line.find("=on") != std::string::npos ? 2 : 0;
            else if (line.rfind("compare=", 0) == 0)
                g_compare = line.find("on") != std::string::npos;
            else if (line.rfind("compare_place=", 0) == 0)
                g_compareCity = line.find("city") != std::string::npos;
            else if (line.rfind("driver_told=", 0) == 0)
                g_driverTold = Widen(line.substr(12));
            else if (line.rfind("debug=", 0) == 0)
                g_debug = line.find("on") != std::string::npos;
            else if (line.rfind("controls=", 0) == 0)
                g_controls = line.find("pad") != std::string::npos ? 1 : line.find("mnk") != std::string::npos ? 2 : 0;
        }
        const LANGID ui = PRIMARYLANGID(GetUserDefaultUILanguage());
        g_lang = lang >= 0 ? lang : ui == LANG_FRENCH ? 1 : ui == LANG_RUSSIAN ? 2 : ui == LANG_ITALIAN ? 3 : ui == LANG_SPANISH ? 4 : ui == LANG_GERMAN ? 5 : 0;
    }

    void WritePrefs()
    {
        std::ostringstream out;
        out << "mode=" << (g_seriesS ? "performance" : "quality") << "\n";
        out << "auto=" << (g_auto ? "on" : "off") << "\n";
        out << "save_slot=" << (g_saveSlot == L"100" ? "100" : "own") << "\n";
        if (!g_runtime.empty())
            out << "runtime=" << Narrow(g_runtime) << "\n";
        out << "lang=" << Narrow(LangCode()) << "\n";
        out << "controls=" << (g_controls == 1 ? "pad" : g_controls == 2 ? "mnk" : "auto") << "\n";
        out << "display=" << (g_display == 1 ? "windowed" : g_display == 2 ? "borderless" : "fullscreen") << "\n";
        out << "music=" << g_music << "\n";
        out << "fps=" << (g_fps ? "on" : "off") << "\n";
        out << "logs=" << (g_logs ? "on" : "off") << "\n";
        out << "mods=" << (g_mods ? "on" : "off") << "\n";
        out << "debug=" << (g_debug ? "on" : "off") << "\n";
        if (g_timer)
            out << "converter_timer=" << (g_timer == 1 ? "card" : "on") << "\n";
        if (g_compare)
            out << "compare=on\n";
        if (g_compareCity)
            out << "compare_place=city\n";
        if (!g_driverTold.empty())
            out << "driver_told=" << Narrow(g_driverTold) << "\n";
        WriteWhole(PrefsFile(), out.str());
    }

    // --- Content\options.ini: exactly two lines --------------------------------------
    std::wstring AutoBudget();   // optimizer.inc
    // The game's own budget, Series S / Series X; with Auto-optimize, from the card's memory.
    std::wstring Budget() { return g_auto ? AutoBudget() : g_seriesS ? L"3977" : L"6236"; }

    void ReadOptions()
    {
        std::ifstream in(g_content / L"options.ini", std::ios::binary);
        std::string line;
        while (std::getline(in, line))
        {
            std::wstring t = Trim(Widen(line));
            if (t.rfind(L"frame_rate", 0) == 0)
            {
                const auto eq = t.find(L'=');
                const std::wstring v = eq == std::wstring::npos ? L"" : Trim(t.substr(eq + 1));
                if (v == L"30" || v == L"40" || v == L"60")
                    g_rate = v;
            }
        }
    }

    bool WriteOptions()
    {
        const std::string text = "frame_rate=" + Narrow(g_rate) + "\r\nstream_budget=" + Narrow(Budget());
        const fs::path path = g_content / L"options.ini", temp = g_content / L"options.ini.tmp";
        {
            std::ofstream file(temp, std::ios::binary | std::ios::trunc);
            if (!file)
                return false;
            file.write(text.data(), static_cast<std::streamsize>(text.size()));
            if (!file)
                return false;
        }
        return MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    }

    // --- The runner's settings.ini (Content\data\7952987A\settings.ini) -------------
    // Each option is a "key = value" line after its comment: "; Label. Description." then
    // "; Values: a, b, c. Takes effect ...". Only the value of a line is ever rewritten.
    struct Option
    {
        std::wstring key, value, label, about, effect, section;
        std::vector<std::wstring> values;
        std::size_t line = 0;
    };
    struct FrText { const wchar_t* key; const wchar_t* label; const wchar_t* about; };
    const FrText kFr[] = {
#include "settings_fr.inc"
    };

    std::vector<std::string> g_iniLines;   // settings.ini, each line with its own ending
    std::vector<Option> g_options;
    bool g_iniDirty = false;

    // The game's settings (the file the emulators read).
    fs::path SettingsFile()
    {
        const fs::path dir = g_content / L"data" / kTitleId;
        return dir / L"settings.ini";
    }

    struct RuOption { const wchar_t* key; const wchar_t* label; const wchar_t* about; };
    const RuOption kRuOptions[] = {
#include "settings_ru.inc"
    };
    const RuOption* RussianOption(const std::wstring& key)
    {
        for (const RuOption& o : kRuOptions)
            if (key == o.key)
                return &o;
        return nullptr;
    }

    const FrText* French(const std::wstring& key)
    {
        for (const FrText& f : kFr)
            if (key == f.key)
                return &f;
        return nullptr;
    }

    // Our own label and description of each option, in both languages (settings_text.inc).
    struct OurText { const wchar_t* key; const wchar_t* labelEn; const wchar_t* labelFr; const wchar_t* aboutEn; const wchar_t* aboutFr; };
    const OurText kOurs[] = {
#include "settings_text.inc"
    };

    const OurText* Ours(const std::wstring& key)
    {
        for (const OurText& t : kOurs)
            if (key == t.key)
                return &t;
        return nullptr;
    }

    std::wstring CutSentence(std::wstring& s)   // the text up to the first ". ", removed from s
    {
        const auto at = s.find(L". ");
        std::wstring head = at == std::wstring::npos ? s : s.substr(0, at + 1);
        s = at == std::wstring::npos ? L"" : Trim(s.substr(at + 2));
        if (!head.empty() && head.back() == L'.' && (head.size() < 2 || head[head.size() - 2] != L'.'))
            head.pop_back();
        return Trim(head);
    }

    void LoadSettingsIni()
    {
        g_iniLines.clear();
        g_options.clear();
        // No settings.ini yet (never played): the runner's own default file (built in,
        // RCDATA 5), written there at the first change; the emulator reads an existing file as is.
        std::string bytes;
        if (std::ifstream in(SettingsFile(), std::ios::binary); in)
            bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        else if (HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(5), RT_RCDATA))
            if (HGLOBAL data = LoadResource(nullptr, res))
                bytes.assign(static_cast<const char*>(LockResource(data)), SizeofResource(nullptr, res));
        if (bytes.empty())
            return;
        for (std::size_t at = 0; at < bytes.size();)
        {
            auto end = bytes.find('\n', at);
            end = end == std::string::npos ? bytes.size() : end + 1;
            g_iniLines.push_back(bytes.substr(at, end - at));
            at = end;
        }
        std::vector<std::wstring> comments;
        std::wstring section;
        for (std::size_t i = 0; i < g_iniLines.size(); ++i)
        {
            const std::wstring t = Trim(Widen(g_iniLines[i]));
            if (t.empty())
                comments.clear();
            else if (t[0] == L';' || t[0] == L'#')
                comments.push_back(Trim(t.substr(1)));
            else if (t[0] == L'[')
            {
                section = Trim(t.substr(1, t.find(L']') - 1));
                comments.clear();
            }
            else if (const auto eq = t.find(L'='); eq != std::wstring::npos && eq > 0)
            {
                Option o;
                o.key = Trim(t.substr(0, eq));
                o.value = Trim(t.substr(eq + 1));
                o.section = section;
                o.line = i;
                for (const std::wstring& c : comments)
                {
                    if (c.rfind(L"Values:", 0) == 0)
                    {
                        std::wstring rest = Trim(c.substr(7));
                        const std::wstring list = CutSentence(rest);
                        // The effect sentence, without "LARP_X wins over it.".
                        const auto larp = rest.find(L"LARP_");
                        o.effect = Trim(larp == std::wstring::npos ? rest : rest.substr(0, larp));
                        for (std::size_t a = 0; a <= list.size();)
                        {
                            auto b = list.find(L", ", a);
                            if (b == std::wstring::npos)
                                b = list.size();
                            const std::wstring v = Trim(list.substr(a, b - a));
                            const auto to = v.find(L" to ");
                            if (to != std::wstring::npos)
                            {
                                const int lo = _wtoi(v.substr(0, to).c_str()), hi = _wtoi(v.substr(to + 4).c_str());
                                for (int k = lo; k <= hi && hi - lo <= 100; ++k)
                                    o.values.push_back(std::to_wstring(k));
                            }
                            else if (!v.empty() && _wcsnicmp(v.c_str(), L"ditto", 5) != 0)   // DittoSR: not shipped
                                o.values.push_back(v);
                            a = b + 2;
                        }
                    }
                    else if (o.label.empty())
                    {
                        std::wstring rest = c;
                        o.label = CutSentence(rest);
                        o.about = rest;
                    }
                }
                if (o.label.empty())
                    o.label = o.key;
                if (std::find(o.values.begin(), o.values.end(), o.value) == o.values.end())
                    o.values.insert(o.values.begin(), o.value);
                comments.clear();
                if (o.key != L"frame_rate" && o.section != L"layer")   // frame_rate: the launcher's own (LARP_FRAME_RATE wins); [layer]: paths
                    g_options.push_back(std::move(o));
            }
        }
    }

    bool SaveSettingsIni()
    {
        g_iniDirty = false;
        if (g_iniLines.empty())
            return true;
        for (const Option& o : g_options)
        {
            std::string& line = g_iniLines[o.line];
            const auto eq = line.find('=');
            if (eq == std::string::npos)
                continue;
            std::size_t start = eq + 1;
            while (start < line.size() && (line[start] == ' ' || line[start] == '\t'))
                ++start;
            std::size_t end = line.size();
            while (end > start && (line[end - 1] == '\n' || line[end - 1] == '\r'))
                --end;
            line = line.substr(0, start) + Narrow(o.value) + line.substr(end);
        }
        std::string text;
        for (const std::string& l : g_iniLines)
            text += l;
        std::error_code dirError;
        fs::create_directories(SettingsFile().parent_path(), dirError);   // data/7952987A (never the saves folder)
        return WriteWhole(SettingsFile(), text);
    }

    std::wstring ShowValue(const std::wstring& v)
    {
        static const std::pair<const wchar_t*, const wchar_t*> words[] = {
            { L"dlss", L"DLSS" }, { L"fsr", L"FSR" }, { L"mvfg", L"MVFG" }, { L"dittosr", L"DittoSR" }, { L"ditto", L"DittoSR" },
            { L"en", L"English" }, { L"de", L"Deutsch" }, { L"fr", L"Français" }, { L"pl", L"Polski" }, { L"tr", L"Türkçe" },
            { L"zh-CN", L"简体中文" }, { L"zh-TW", L"繁體中文" }, { L"es", L"Español" }, { L"pt-BR", L"Português (Brasil)" }, { L"ru", L"Русский" },
        };
        for (const auto& p : words)
            if (v == p.first)
                return p.second;
        std::wstring out = v;
        if (g_lang == 1)
        {
            static const std::pair<const wchar_t*, const wchar_t*> fr[] = {
                { L"default", L"par défaut" }, { L"off", L"désactivé" }, { L"on", L"activé" }, { L"low", L"bas" }, { L"medium", L"moyen" },
                { L"high", L"élevé" }, { L"ultra", L"ultra" }, { L"full", L"complète" }, { L"1 level down", L"1 niveau en dessous" },
                { L"2 levels down", L"2 niveaux en dessous" }, { L"centered", L"centré" }, { L"screen edges", L"bords de l'écran" },
                { L"native", L"natif" }, { L"ultra quality", L"ultra qualité" }, { L"quality", L"qualité" }, { L"balanced", L"équilibré" },
                { L"performance", L"performance" }, { L"ultra performance", L"ultra performance" }, { L"boost", L"boost" },
            };
            for (const auto& p : fr)
                if (v == p.first)
                    out = p.second;
        }
        else if (g_lang >= 3)
        {
            // Italian, Spanish, German.
            static const wchar_t* const eu[][4] = {
                { L"default", L"predefinito", L"predeterminado", L"Standard" }, { L"off", L"disattivato", L"desactivado", L"aus" },
                { L"on", L"attivato", L"activado", L"an" }, { L"low", L"basso", L"bajo", L"niedrig" }, { L"medium", L"medio", L"medio", L"mittel" },
                { L"high", L"alto", L"alto", L"hoch" }, { L"ultra", L"ultra", L"ultra", L"ultra" }, { L"full", L"completo", L"completo", L"voll" },
                { L"1 level down", L"1 livello in meno", L"1 nivel menos", L"1 Stufe niedriger" },
                { L"2 levels down", L"2 livelli in meno", L"2 niveles menos", L"2 Stufen niedriger" }, { L"centered", L"centrato", L"centrado", L"zentriert" },
                { L"screen edges", L"bordi dello schermo", L"bordes de la pantalla", L"Bildschirmränder" }, { L"native", L"nativa", L"nativa", L"nativ" },
                { L"ultra quality", L"ultra qualità", L"ultra calidad", L"Ultra-Qualität" }, { L"quality", L"qualità", L"calidad", L"Qualität" },
                { L"balanced", L"bilanciato", L"equilibrado", L"ausgewogen" }, { L"performance", L"prestazioni", L"rendimiento", L"Leistung" },
                { L"ultra performance", L"ultra prestazioni", L"ultra rendimiento", L"Ultra-Leistung" }, { L"boost", L"boost", L"boost", L"Boost" },
            };
            for (const auto& p : eu)
                if (v == p[0])
                    out = p[g_lang - 2];
        }
        else if (g_lang == 2)
        {
            static const std::pair<const wchar_t*, const wchar_t*> ru[] = {
                { L"default", L"по умолчанию" }, { L"off", L"выкл." }, { L"on", L"вкл." }, { L"low", L"низкое" }, { L"medium", L"среднее" },
                { L"high", L"высокое" }, { L"ultra", L"ультра" }, { L"full", L"полное" }, { L"1 level down", L"на 1 уровень ниже" },
                { L"2 levels down", L"на 2 уровня ниже" }, { L"centered", L"по центру" }, { L"screen edges", L"края экрана" },
                { L"native", L"нативное" }, { L"ultra quality", L"ультра качество" }, { L"quality", L"качество" }, { L"balanced", L"баланс" },
                { L"performance", L"производительность" }, { L"ultra performance", L"ультра производительность" }, { L"boost", L"boost" },
                { L"Русский", L"Русский" },
            };
            for (const auto& p : ru)
                if (v == p.first)
                    out = p.second;
        }
        if (!out.empty())
            CharUpperBuffW(out.data(), 1);   // "Par défaut", "Élevé", "High" (accents too)
        return out;
    }

    // --- Saves: CONTINUE when Content\data\7952987A\saves holds anything --------------
    bool HasSave()
    {
        std::error_code ec;
        const fs::path saves = g_content / L"data" / kTitleId / L"saves";
        return fs::is_directory(saves, ec) && !fs::is_empty(saves, ec);
    }

    // --- Starting the game ---------------------------------------------------------
    // larp.exe or vodka.exe runs game_scarlett_master.exe:
    //   run "<game>" --execute [--console series-s] --stream-budget N   (the intro video plays)
    // in Content\, with LARP_* variables: cache and data folders in Content\, the frame rate, the DLSS/FSR
    // folders, automatic prompts, and what Auto-optimize chose. Its output goes to Content\logs.
    fs::path RunnerPath()
    {
        const fs::path bin = BinDir();
        std::error_code ec;
        return fs::exists(bin / L"vodka.exe", ec) ? bin / L"vodka.exe" : bin / L"larp.exe";
    }

    bool IsRunnerName(const wchar_t* exe) { return _wcsicmp(exe, L"larp.exe") == 0 || _wcsicmp(exe, L"vodka.exe") == 0; }

    // An emulator of this Content folder, whichever one is chosen now.
    bool IsOurRunner(DWORD pid)
    {
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!proc)
            return false;
        wchar_t path[1024] = {};
        DWORD n = 1024;
        const bool read = QueryFullProcessImageNameW(proc, 0, path, &n) != 0;
        CloseHandle(proc);
        const std::wstring base = g_content.wstring() + L"\\";
        return read && IsRunnerName(fs::path(path).filename().c_str()) && _wcsnicmp(path, base.c_str(), base.size()) == 0;
    }

    // The game: the emulator this launcher started; else one already running: the owner of a visible window,
    // else (still starting, no window yet) any such process.
    DWORD FindGamePid()
    {
        if (g_runner && WaitForSingleObject(g_runner, 0) == WAIT_TIMEOUT)
            return GetProcessId(g_runner);
        DWORD found = 0;
        EnumWindows([](HWND h, LPARAM p) -> BOOL
        {
            if (!IsWindowVisible(h))
                return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (!IsOurRunner(pid))
                return TRUE;
            *reinterpret_cast<DWORD*>(p) = pid;
            return FALSE;
        }, reinterpret_cast<LPARAM>(&found));
        if (found)
            return found;
        const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (all == INVALID_HANDLE_VALUE)
            return 0;
        PROCESSENTRY32W e{ sizeof(e) };
        for (BOOL more = Process32FirstW(all, &e); more && !found; more = Process32NextW(all, &e))
            if (IsRunnerName(e.szExeFile) && IsOurRunner(e.th32ProcessID))
                found = e.th32ProcessID;
        CloseHandle(all);
        return found;
    }

    HWND GameWindow(DWORD pid)
    {
        struct Find { DWORD pid; HWND hwnd; } f{ pid, nullptr };
        EnumWindows([](HWND h, LPARAM p) -> BOOL
        {
            auto* f = reinterpret_cast<Find*>(p);
            DWORD owner = 0;
            GetWindowThreadProcessId(h, &owner);
            RECT r{};
            if (owner == f->pid && IsWindowVisible(h) && GetWindowRect(h, &r) && r.right - r.left >= 320)
            {
                f->hwnd = h;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&f));
        return f.hwnd;
    }

#include "gamefind.inc"

    // Content\game-dir.txt: rewritten before every launch from where this launcher is now
    // (portable folder). A stored .exe path keeps its file name; encoding and line ending kept.
    void UpdateGameDir()
    {
        const fs::path file = g_content / L"game-dir.txt";
        std::string bytes;
        {
            std::ifstream in(file, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        const bool bom = bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF && static_cast<unsigned char>(bytes[1]) == 0xBB &&
                         static_cast<unsigned char>(bytes[2]) == 0xBF;
        std::string text = bom ? bytes.substr(3) : bytes;
        const auto end = text.find_first_of("\r\n");
        const std::string newline = end == std::string::npos ? std::string() : text.substr(end, text.size() > end + 1 && text[end] == '\r' && text[end + 1] == '\n' ? 2 : 1);
        std::wstring stored = Trim(Widen(text.substr(0, end)));
        const bool quoted = stored.size() >= 2 && stored.front() == L'"' && stored.back() == L'"';
        if (quoted)
            stored = stored.substr(1, stored.size() - 2);
        fs::path now = GameDir().empty() ? g_content : GameDir();
        const fs::path old(stored);
        if (_wcsicmp(old.extension().c_str(), L".exe") == 0)
            now /= old.filename();
        std::wstring value = now.wstring();
        if (quoted)
            value = L"\"" + value + L"\"";
        if (value == stored && !quoted)
            return;
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        if (bom)
            out.write("\xEF\xBB\xBF", 3);
        out << Narrow(value) << newline;
    }

    // NVIDIA shader heap (the runner's own "nv-profile" command, from LarpCity): the driver
    // keeps compiled shaders in 512 MiB by default, too small for this game (Device Lost
    // crashes, 0x887A0005). The fix is a driver profile setting of 2048 MiB for the exe
    // names larp.exe and vodka.exe: persistent, needs administrator rights once.
    // Before a launch: "larp.exe nv-profile" (read-only, hidden) tells the current value;
    // not NVIDIA: nothing; not 2048 MiB: the player is asked, then
    // "larp.exe nv-profile --mb 2048" runs with the administrator prompt (UAC).
    std::string RunHidden(const fs::path& exe, const std::wstring& args, DWORD timeoutMs, DWORD& exitCode)
    {
        exitCode = static_cast<DWORD>(-1);
        SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
        HANDLE readPipe = nullptr, writePipe = nullptr;
        if (!CreatePipe(&readPipe, &writePipe, &sa, 0))
            return {};
        SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si{ sizeof(si) };
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = writePipe;
        si.hStdError = writePipe;
        PROCESS_INFORMATION pi{};
        std::wstring cmd = L"\"" + exe.wstring() + L"\" " + args;
        const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, exe.parent_path().c_str(), &si, &pi);
        CloseHandle(writePipe);
        std::string out;
        if (ok)
        {
            char buffer[1024];
            DWORD read = 0;
            const std::uint64_t until = GetTickCount64() + timeoutMs;
            bool ended = false;
            while (GetTickCount64() < until)
            {
                DWORD avail = 0;
                if (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &avail, nullptr) && avail)
                {
                    if (!ReadFile(readPipe, buffer, sizeof(buffer), &read, nullptr) || !read)
                        break;
                    out.append(buffer, read);
                }
                else if (WaitForSingleObject(pi.hProcess, 20) == WAIT_OBJECT_0)
                {
                    while (PeekNamedPipe(readPipe, nullptr, 0, nullptr, &avail, nullptr) && avail && ReadFile(readPipe, buffer, sizeof(buffer), &read, nullptr) && read)
                        out.append(buffer, read);
                    ended = true;
                    break;
                }
            }
            if (!ended && WaitForSingleObject(pi.hProcess, 500) != WAIT_OBJECT_0)
                TerminateProcess(pi.hProcess, static_cast<UINT>(-1));   // hung: not left running behind the launcher
            GetExitCodeProcess(pi.hProcess, &exitCode);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        CloseHandle(readPipe);
        return out;
    }

    // Vodka, PascalVODKA and Gimzzy name the command "nvprofile" (no option; its exit code: 0 set, 2 needs
    // administrator rights, 1 failed, 3 nothing to do here). LarpCity's is "nv-profile [--mb N]". Calling the
    // wrong one only fails with "no such command" (vodka #668).
    bool g_nvModern = false;

    // 1 = already raised, 0 = NVIDIA but not set, -1 = no NVIDIA driver or unknown.
    int NvidiaHeapTargetMB();   // optimizer.inc
    int NvidiaHeapState(const fs::path& runner)
    {
        DWORD code = 0;
        if (const std::string modern = RunHidden(runner, L"nvprofile", 8000, code);
            modern.find("NVIDIA driver profile") != std::string::npos)
        {
            g_nvModern = true;
            return code == 0 ? 1 : code == 2 ? 0 : -1;
        }
        g_nvModern = false;
        const std::string out = RunHidden(runner, L"nv-profile", 8000, code);
        if (code != 0)
            return -1;   // no NVIDIA driver (the command fails), or an older runner
        const std::string own = Narrow(runner.filename().wstring()) + ":";
        const auto at = out.find(own);
        if (at == std::string::npos)
            return -1;
        const std::string line = out.substr(at, out.find('\n', at) - at);
        // LarpCity's maintainers: 1024 MiB on 8 to 10 GB cards, 2048 on 12 GB and more (setup guide, larp #907,
        // #912, #1038); a value at or above that is fine as it is.
        const auto mib = line.find(" MiB");
        std::size_t num = mib;
        while (num > 0 && num != std::string::npos && std::isdigit(static_cast<unsigned char>(line[num - 1])))
            --num;
        const int have = mib == std::string::npos || num == mib ? 0 : std::atoi(line.c_str() + num);
        return have >= NvidiaHeapTargetMB() ? 1 : 0;
    }

    bool g_nvAskedThisRun = false;

    // False: the player went back to the menu instead of answering.
    bool EnsureNvidiaHeap(const fs::path& runner)
    {
        if (g_nvAskedThisRun || NvidiaHeapState(runner) != 0)
            return true;
        g_nvAskedThisRun = true;
        if (const int answer = Ask(notices::ShaderMemory()); answer != 0)
            return answer > 0;
        SHELLEXECUTEINFOW sei{ sizeof(sei) };
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.hwnd = g_main;
        sei.lpVerb = L"runas";
        const std::wstring file = runner.wstring(), dir = runner.parent_path().wstring();
        sei.lpFile = file.c_str();
        const std::wstring params = g_nvModern ? std::wstring(L"nvprofile") : L"nv-profile --mb " + std::to_wstring(NvidiaHeapTargetMB());
        sei.lpParameters = params.c_str();
        sei.lpDirectory = dir.c_str();
        sei.nShow = SW_HIDE;
        if (ShellExecuteExW(&sei) && sei.hProcess)
        {
            WaitForSingleObject(sei.hProcess, 15000);
            CloseHandle(sei.hProcess);
        }
        g_status = NvidiaHeapState(runner) == 1 ? T(L"NVIDIA shader memory raised.", L"Mémoire des shaders NVIDIA augmentée.")
                                                : T(L"NVIDIA setting not applied (administrator rights refused?).",
                                                    L"Réglage NVIDIA non appliqué (droits administrateur refusés ?).");
        return true;
    }

    fs::path ExtractMusic();

    std::wstring DateText(bool forFile)
    {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        wchar_t b[64];
        swprintf_s(b, forFile ? L"%04u-%02u-%02u_%02u-%02u-%02u" : L"%04u-%02u-%02u %02u:%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        return b;
    }

    std::wstring CpuName()
    {
        wchar_t name[256]{};
        DWORD size = sizeof(name);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, name, &size) != ERROR_SUCCESS)
            return L"n/a";
        std::wstring s = name;
        while (!s.empty() && s.back() == L' ')
            s.pop_back();
        return s.substr(s.find_first_not_of(L' ') == std::wstring::npos ? 0 : s.find_first_not_of(L' '));
    }

    // Windows' name, version and build, e.g. "Windows 11 Pro 25H2 (build 26200.7462)" (registry;
    // the product name still says 10 on Windows 11, so the build decides).
    std::wstring WindowsVersion()
    {
        const auto get = [](const wchar_t* value) {
            wchar_t text[256]{};
            DWORD size = sizeof(text);
            return RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", value, RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS
                       ? std::wstring(text)
                       : std::wstring();
        };
        std::wstring product = get(L"ProductName"), build = get(L"CurrentBuild"), display = get(L"DisplayVersion");
        DWORD ubr = 0, size = sizeof(ubr);
        RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR", RRF_RT_REG_DWORD, nullptr, &ubr, &size);
        if (product.empty())
            product = L"Windows";
        if (_wtoi(build.c_str()) >= 22000)
            if (const auto at = product.find(L"Windows 10"); at != std::wstring::npos)
                product.replace(at, 10, L"Windows 11");
        return product + (display.empty() ? L"" : L" " + display) + L" (build " + build + L"." + std::to_wstring(ubr) + L")";
    }

std::wstring EmuTitle(const std::wstring& folder);   // "pascalvodka-0.7.8" -> "PascalVODKA 0.7.8"
    void ShowEmulators(std::size_t row = SIZE_MAX);              // Settings > Emulator, on that emulator's row
    std::size_t EmuIndexOf(const std::wstring& folder);          // emuupdate.inc
    std::wstring EmuInstalled(std::size_t i, std::wstring* version = nullptr);
    void GetEmulator(std::size_t i, bool again = false);
    void ShowGame();
    void Play(HWND hwnd);
    void RefreshAutoValues();
#include "optimizer.inc"
#include "saveslots.inc"
#include "emuupdate.inc"
#include "compare.inc"
#include "diagnostics.inc"
#include "logs.inc"

    void ShowGame()
    {
        if (HWND game = GameWindow(FindGamePid()))
            SetForegroundWindow(game);
    }

    // The folder of the game, chosen by the player. A folder without it: said, and asked again.
    bool AskWhereTheGameIs(const Notice& first)
    {
        if (const int answer = Ask(first); answer != 0)
        {
            if (answer == 1 && SearchGameAgain())
                g_status = T(L"Looking for the game on this PC, one moment...", L"Recherche du jeu sur ce PC, un instant...");
            return false;
        }
        for (;;)
        {
            bool picked = false;
            if (AskForGameDir(g_main, &picked))
                return true;
            if (!picked || Ask(notices::WrongFolder()) != 0)
                return false;
        }
    }

    // On the window's thread: a search the player asked for has ended.
    void SearchFollowUp()
    {
        if (!g_searchAsked || g_gameSearching)
            return;
        g_searchAsked = false;
        if (!GameDir().empty() || AskWhereTheGameIs(notices::GameNotFound()))
            g_status = T(L"Game folder set.", L"Dossier du jeu enregistré.");
        else if (!g_searchAsked)
            g_status.clear();
        InvalidateRect(g_main, nullptr, FALSE);
    }

    bool Launch()
    {
        if (FindGamePid())
        {
            if (Ask(notices::AlreadyRunning()) == 0)
                ShowGame();
            return false;
        }
        if (g_emuInstalling)
        {
            if (Ask(notices::StillInstalling()) == 0)
                ShowEmulators();
            return false;
        }
        if (GameDir().empty())
        {
            if (g_gameSearching)
            {
                g_status = T(L"Looking for the game on this PC, one moment...", L"Recherche du jeu sur ce PC, un instant...");
                return false;
            }
            if (!AskWhereTheGameIs(notices::GameNotFound()))
                return false;
        }
        if (GameDir() != g_content && !LinkTitleDatabase(GameDir()))
        {
            Ask(notices::DataNotLinked());
            return false;
        }
        UpdateGameDir();
        if (!GateAllowsStart())
            return false;
        if (!OldDriverAllowsStart())
        {
            g_status = T(L"Install the NVIDIA driver, then press Play.", L"Installez le pilote NVIDIA, puis appuyez sur Jouer.");
            return false;
        }
        if (!WineAllowsStart() || !DriverCacheAllowsStart())
            return false;
        comparing::PutBack();   // before anything reads settings.ini
        if (g_auto)
            AutoBeforeLaunch();   // learn from the last session, then mode and cap (before options.ini)
        comparing::Choose();
        g_timedOnce = diagrun::TimeThisOne();
        WriteOptions();
        const fs::path content = g_content, bin = BinDir();
        const fs::path runner = RunnerPath(), title = GameDir() / kGameExe;
        std::error_code ec;
        if (!fs::exists(runner, ec))
        {
            // Vodka on an NVIDIA RTX card; LarpCity on AMD and Intel (it has builds for them) and without AVX2.
            const bool larpcity = g_hw.vendor == autoopt::kAmd || g_hw.vendor == autoopt::kIntel || !g_hw.avx2;
            const std::size_t fit = EmuIndexOf(larpcity ? L"larpcity" : L"vodka");
            if (const int answer = Ask(notices::NoEmulator(kEmuSources[fit].name)); answer == 0)
                GetEmulator(fit);
            else if (answer == 1)
                ShowEmulators();
            return false;
        }
        if (!fs::exists(title, ec))
        {
            RememberGameDir({});   // gone
            if (AskWhereTheGameIs(notices::GameMoved()))
                return Launch();
            return false;
        }
        if (!EnsureNvidiaHeap(runner))   // NVIDIA: the shader heap at 2048 MiB (asks once if needed)
            return false;
        fs::create_directories(content / L"cache", ec);
        fs::create_directories(content / L"data", ec);
        fs::create_directories(content / L"logs", ec);

        std::vector<std::wstring> vars;
        if (wchar_t* env = GetEnvironmentStringsW())
        {
            for (const wchar_t* v = env; *v; v += wcslen(v) + 1)
                if (_wcsnicmp(v, L"LARP_", 5) != 0)
                    vars.emplace_back(v);
            FreeEnvironmentStringsW(env);
        }
        const std::wstring P = L"LARP_";
        // Each runtime its own shader and pipeline caches: their formats differ.
        const std::wstring runtime = ActiveRuntime();
        vars.push_back(P + L"CACHE_DIR=" + (runtime.empty() ? content / L"cache" : content / L"cache" / runtime).wstring());
        vars.push_back(P + L"DATA_DIR=" + (content / L"data").wstring());
        vars.push_back(P + L"FRAME_RATE=" + g_rate);
        vars.push_back(P + L"DLSS_PATH=" + (bin / L"dlss").wstring());
        vars.push_back(P + L"FSR_PATH=" + (bin / L"fsr").wstring());
        vars.push_back(P + L"DS_TRIGGERS=1");
        // Vodka and PascalVODKA describe every pipeline again when a variable changes, even one they do not read
        // (KeysPipelinesOnVariables): for them, what they do not read stays the same whatever Settings says.
        const bool vodka = _wcsicmp(runner.filename().c_str(), L"vodka.exe") == 0;
        // Controls (Settings): the runner's own switch; "pad" never captures the mouse. Vodka: VodkaKeyboard below.
        vars.push_back(P + L"CONTROLS=" + (vodka ? L"auto" : g_controls == 1 ? L"pad" : g_controls == 2 ? L"mnk" : L"auto"));
        vars.push_back(P + L"PROMPTS=" + (g_controls == 2 ? L"keys" : L"auto"));
        vars.push_back(P + L"TRAINER=1");
        // Display mode (Settings): windowed, borderless, or full screen (a borderless window over the monitor: the same on Vodka).
        vars.push_back(P + L"DISPLAY_MODE=" + (g_display == 1 ? L"windowed" : g_display == 2 && !vodka ? L"borderless" : L"fullscreen"));
        // Where LarpCity and Gimzzy put their performance line; always given, shown or not. Vodka has it there anyway.
        if (!vodka)
            vars.push_back(P + L"PANEL_CORNER=top-right");
        // Show FPS (Settings): the runner's small performance line (rate, frame time, 1 % low), top right.
        if (g_debug)
        {
            // Debug mode: the full performance panel from the start (F9 changes its size).
            vars.push_back(P + L"PERF_OVERLAY=medium");
        }
        else if (g_fps)
        {
            vars.push_back(P + L"PERF_OVERLAY=mini");
            // Vodka and PascalVODKA write a second rate in brackets after the game's own: what frame generation
            // shows. Two numbers read as a fault, and there is no switch for it: its colour ("ok") is the panel's
            // ground. The F10 menu's small "now" beside a setting has that colour too and goes with it.
            if (vodka)
                vars.push_back(L"LARP_OVERLAY_THEME=bg=#15110e;ok=#15110e;accent=#e8ab67");
        }
        // One count while loading: the cover's (and the game window's title). Not the runner's own bar as well.
        if (vodka)
            vars.push_back(L"LARP_HIDE_PIPELINE_BANNER=1");
        if (!g_mods)
            vars.push_back(P + L"NO_MODS=1");
        // Logs off: only errors are even formatted (a little less work per frame).
        // The runner's frame-rate line too (every 5 s): Auto-optimize and Settings > Logs read it.
        // The card timer: the emulator's own sums by program, ms a frame (up to 1000 of them in one line).
        if (CardTimed())
            vars.push_back(P + L"CARD_TIMES=1000");
        if (!g_logs && !g_debug)
            vars.push_back(P + (CardTimed() ? L"LOG=error,larp_gpu::host=info,larp_gpu::cardzones=info,larp_gpu::framewaits=info" : L"LOG=error,larp_gpu::host=info"));
        // Gimzzy's runner (larp.exe): its package's default switches, as its own play script gives them.
        if (_wcsicmp(runner.filename().c_str(), L"larp.exe") == 0)
            ReadEnvFile(bin / L"extra-env.txt", vars);
        RunnerExtras(runner, bin, vars);
        if (vodka)
            VodkaKeyboard(bin, content / L"data", g_controls != 1);
        CompatVariables(P, vars);   // Auto off too
        if (g_auto)
            AutoVariables(P, vars);
        ReadEnvFile(ConfigFile(L"extra-env.txt"), vars);   // the player's own LARP_* lines, last: they win
        comparing::Variables(vars);                        // but a comparison test changes one thing, whatever they say
        KeepLastOfEach(vars);
        // Series S has no native size: left there (by hand, or Auto's Series X step) the game crashes at the start.
        if (g_seriesS && SettingsIniValue(SettingsFile(), "upscaler_mode") == "native")
            SetSettingsIniValue(SettingsFile(), "upscaler_mode", "quality");
        MoveAutoToSettingsIni(vars, SettingsFile());   // Vodka / LarpCity: changing settings through settings.ini, not variables
        std::sort(vars.begin(), vars.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
        std::wstring block;
        for (const std::wstring& v : vars)
        {
            block += v;
            block += L'\0';
        }
        block += L'\0';

        std::wstring cmd = L"\"" + runner.wstring() + L"\" run \"" + title.wstring() + L"\" --execute";
        if (g_seriesS)
            cmd += L" --console series-s";
        // LarpCity's maintainers: leave its stream budget alone (a third of the card's memory by itself under
        // 10 GB; too low crashes in the prologue, prison and bank missions, too high evicts: larp #5372, #5467).
        if (_wcsnicmp(ActiveRuntime().c_str(), L"larpcity", 8) != 0)
            cmd += L" --stream-budget " + Budget();
        // No -skipToIIS: the intro video plays .

        SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
        // Logs off (Settings > Advanced): the runner's output goes nowhere; its crash reports
        // still go to Content\data\<title>\crashes.log.
        // Whose log it is, for Auto-optimize. Auto off: no name, so it never learns from settings it did not choose.
        if ((g_logs || g_debug) && g_auto && !NotForAuto())
            std::wofstream(RunLogRuntimeFile(), std::ios::trunc) << ActiveRuntime();
        else if (g_logs || g_debug)
            fs::remove(RunLogRuntimeFile(), ec);
        BackupSaves();
        PutConverterTimer();
        HoldConverterBack(false);   // all of it while the game loads; held back when the cover goes
        HANDLE log = CreateFileW(SessionLogFile().c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOW si{ sizeof(si) };
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_SHOWNORMAL;
        si.hStdOutput = log;
        si.hStdError = log;
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, block.data(),
                                       content.c_str(), &si, &pi);
        const DWORD why = GetLastError();
        if (log != INVALID_HANDLE_VALUE)
            CloseHandle(log);
        if (!ok)
        {
            if (Ask(notices::StartFailed(runner.filename().wstring(), why)) == 0)
                ShellExecuteW(g_main, L"explore", bin.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return false;
        }
        AllowSetForegroundWindow(pi.dwProcessId);
        CloseHandle(pi.hThread);
        g_runner = pi.hProcess;
        diagrun::Begin(g_runner, runner, vars, cmd);
        return true;
    }

    // --- Cover while the pipelines load ---------------------------------
    struct Splash
    {
        HWND hwnd = nullptr;
        HANDLE game = nullptr;
        DWORD gamePid = 0;
        double angle = 0.0;
        std::uint64_t lastCompileLine = 0, start = 0;
        std::uintmax_t logRead = 0;
        int alpha = 255;
        bool fading = false, preview = false;
        bool cacheStarted = false, cacheDone = false;
        std::wstring title;                 // what the game window was last named
        double progress = -1.0;        // real share of pipelines made never goes back; < 0 unknown
        double shownProgress = 0.0;    // what the bar shows, easing toward progress
        long long left = -1, most = 0;      // pipelines still to make, from the runner's frame-rate line (-1: it says none)
        int noneLeft = 0;                   // how many of those lines in a row had none
        long long turning = 0, turningOf = 0;        // shaders still to translate for a GTX 10 (its own job, after the pipelines')
        std::uint64_t turnedAt = 0, turnLookAt = 0;  // when that last moved; when it was last looked at
        bool turningNow = false;
        RECT placed{};                      // where the cover is, and when it was last put on top
        std::uint64_t raisedAt = 0, notInFrontAt = 0;
        std::uint64_t autoConfirmAt = 0;   // when the game's profile screen gets its confirm key
        bool autoConfirmed = false;
    } g_splash;

    void ReadPlayLog()
    {
        const fs::path path = SessionLogFile();   // the log this start writes
        std::error_code ec;
        const std::uintmax_t size = fs::file_size(path, ec);
        if (ec || size <= g_splash.logRead)
        {
            if (!ec && size < g_splash.logRead)
                g_splash.logRead = 0;
            return;
        }
        std::ifstream in(path, std::ios::binary);
        in.seekg(static_cast<std::streamoff>(g_splash.logRead));
        // Whole lines only: one still being written is read when its end is there.
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        text.resize(text.rfind('\n') + 1);   // none: npos + 1 = 0
        g_splash.logRead += text.size();
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line);)
        {
            std::string lower = line;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower.find("pipelines:") != std::string::npos && lower.find("are queued") != std::string::npos)
                g_splash.cacheStarted = true;
            if (lower.find("every queued one is made") != std::string::npos)
            {
                g_splash.cacheDone = true;
                g_splash.progress = 1.0;
            }
            // "... 11 draws/frame; dropped per frame: 0 without a host pipeline (42715 being made)", every 5 s.
            if (const std::size_t at = lower.find(" being made"); at != std::string::npos)
            {
                std::size_t from = at;
                while (from > 0 && std::isdigit(static_cast<unsigned char>(lower[from - 1])))
                    --from;
                if (from < at)
                {
                    g_splash.left = std::atoll(lower.c_str() + from);
                    g_splash.most = std::max(g_splash.most, g_splash.left);
                    g_splash.noneLeft = g_splash.left <= 20 ? g_splash.noneLeft + 1 : 0;
                    if (g_splash.most > 20)
                        g_splash.progress = std::max(g_splash.progress, 1.0 - static_cast<double>(g_splash.left) / static_cast<double>(g_splash.most));
                }
            }
            else if (lower.find("compil") != std::string::npos || lower.find("pipeline") != std::string::npos)
                g_splash.lastCompileLine = GetTickCount64();
        }
    }

    // --- The shader converter of a runtime that draws on a GTX 10 (meshemu\tools\meshemu-conv.exe) ---
    // It turns the game's mesh shaders into ones the card has, beside the pipelines and after them, on most of the
    // processor's threads. meshemu\convert-progress.txt says what is left ("<left> <of>", or "reading"), and
    // meshemu\convert-jobs.txt how many threads it may use: all while the cover is up, two once the game is played.
    // third_party/meshemu-conv (ours) reads and writes them; another one leaves no progress file and is not waited for.
    fs::path ConverterDir()
    {
        const std::wstring rt = ActiveRuntime();
        return IsMeshEmulatingRuntime(rt) ? g_content / L"runtimes" / rt / L"meshemu" : fs::path();
    }
    void HoldConverterBack(bool hold)
    {
        const fs::path dir = ConverterDir();
        if (dir.empty())
            return;
        std::error_code ec;
        if (hold)
            std::ofstream(dir / L"convert-jobs.txt", std::ios::binary | std::ios::trunc) << "2";
        else
        {
            fs::remove(dir / L"convert-jobs.txt", ec);
            fs::remove(dir / L"convert-progress.txt", ec);   // the last session's
        }
    }
    // Looked at twice a second while the cover is up.
    void ReadConverter(std::uint64_t now)
    {
        if (now - g_splash.turnLookAt < 500)
            return;
        g_splash.turnLookAt = now;
        const fs::path dir = ConverterDir();
        std::ifstream in;
        if (!dir.empty())
            in.open(dir / L"convert-progress.txt", std::ios::binary);
        std::string text;
        if (!in.is_open() || !std::getline(in, text))
            return;   // none, or being replaced this moment
        const autoopt::ConverterProgress p = autoopt::ReadConverterProgress(text);
        if (p.busy != g_splash.turningNow || p.left != g_splash.turning)
            g_splash.turnedAt = now;
        g_splash.turningNow = p.busy;
        g_splash.turning = p.left;
        g_splash.turningOf = p.of;
    }
    // Done when it has had nothing to do for 3 s (it is started again for what came meanwhile). One that has not
    // moved for 2 minutes is stuck or gone: the game goes on without it.
    bool ConverterDone(std::uint64_t now)
    {
        return now - g_splash.turnedAt > (g_splash.turningNow ? 120000u : 3000u);
    }

    void DrawCover(HDC mem, const RECT& c);
    void PaintSplash(HWND hwnd)
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT c;
        GetClientRect(hwnd, &c);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, c.right, c.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        HBRUSH black = CreateSolidBrush(kGround);
        FillRect(mem, &c, black);
        DeleteObject(black);
        const float scale = std::max(1.0f, GetDpiForWindow(hwnd) / 96.0f);
        const LONG fullW = c.right, fullH = c.bottom;
        ScaleDc(mem, scale);
        c.right = static_cast<LONG>(c.right / scale);
        c.bottom = static_cast<LONG>(c.bottom / scale);
        DrawCover(mem, c);
        if (scale != 1)
            ModifyWorldTransform(mem, nullptr, MWT_IDENTITY);
        BitBlt(dc, 0, 0, fullW, fullH, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
    }
    // The cover's picture and stages (g_splash), on a ground already filled.
    void DrawCover(HDC mem, const RECT& c)
    {
        if (g_loafBig)
        {
            const int w = 480, h = g_loafBig.h * w / g_loafBig.w;
            const int x = (c.right - w) / 2, y = (c.bottom - h) / 2 - 24;
            DrawAlpha(mem, RECT{ x, y, x + w, y + h }, g_loafBig);
        }
        const int cy = c.bottom - 60;
        {
            // Bottom left: a small spinning pink arc and the message.
            const int cx = 68, rad = 11;
            HPEN pen = CreatePen(PS_SOLID, 4, kPink);
            HGDIOBJ oldPen = SelectObject(mem, pen);
            const double a0 = g_splash.angle * 3.14159265 / 180.0, a1 = a0 + 4.2;
            SetArcDirection(mem, AD_CLOCKWISE);
            Arc(mem, cx - rad, cy - rad, cx + rad, cy + rad, cx + static_cast<int>(rad * std::cos(a0)), cy + static_cast<int>(rad * std::sin(a0)),
                cx + static_cast<int>(rad * std::cos(a1)), cy + static_cast<int>(rad * std::sin(a1)));
            SelectObject(mem, oldPen);
            DeleteObject(pen);
            SelectObject(mem, g_font.normal);
            // Each stage with its own state and count, the one being worked on beside the spinning arc.
            const bool pipelinesDone = g_splash.cacheDone || g_splash.noneLeft >= 2;
            const bool turning = g_splash.turningNow && g_splash.turning > 0;
            const bool converts = !ConverterDir().empty();
            const bool translated = !converts || (pipelinesDone && !g_splash.turningNow);
            const std::wstring waiting = T(L"waiting", L"en attente"), done = T(L"done", L"terminé"), left = T(L"left", L"restants");
            auto counted = [&](long long n) { return std::to_wstring(n) + L" " + left; };
            struct Stage { std::wstring name, state; bool now, over; };
            std::vector<Stage> stages;
            stages.push_back({ T(L"Compiling shaders", L"Compilation des shaders"),
                               pipelinesDone ? done : g_splash.left > 0 ? counted(g_splash.left) : L"...", !pipelinesDone, pipelinesDone });
            if (converts)
                stages.push_back({ T(L"Translating shaders for your graphics card", L"Conversion des shaders pour votre carte graphique"),
                                   translated ? done : turning ? counted(g_splash.turning) : pipelinesDone ? L"..." : waiting,
                                   pipelinesDone && !translated, translated });
            stages.push_back({ T(L"Starting the game", L"Démarrage du jeu"), pipelinesDone && translated ? L"..." : waiting, pipelinesDone && translated, false });
            int y = cy - 30 * static_cast<int>(stages.size() - 1);
            for (const Stage& st : stages)
            {
                SelectObject(mem, st.now ? g_font.bold : g_font.normal);
                ShadowText(mem, st.name + L":  " + st.state, RECT{ cx + rad + 14, y - 15, c.right - 460, y + 15 },
                           DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                y += 30;
            }
            // Bottom right: the share of the stage being worked on, from its own count.
            if (g_splash.progress >= 0.0)
            {
                const double p = pipelinesDone && turning ? std::clamp(1.0 - static_cast<double>(g_splash.turning) / static_cast<double>(std::max(1LL, g_splash.turningOf)), 0.0, 1.0)
                                         : std::clamp(g_splash.cacheDone ? 1.0 : g_splash.shownProgress, 0.0, 1.0);
                const RECT bar{ c.right - 70 - 360, cy - 4, c.right - 70, cy + 4 };
                const int w = static_cast<int>((bar.right - bar.left) * p);
                FillBox(mem, bar, 4, kRaised, 255);
                if (w > 7)
                    FillBox(mem, RECT{ bar.left, bar.top, bar.left + w, bar.bottom }, 4, kGold, 255);
                SelectObject(mem, g_font.bold);
                ShadowText(mem, std::to_wstring(static_cast<int>(p * 100.0)) + L" %", RECT{ bar.left, cy - 40, bar.right, cy - 10 },
                           DT_RIGHT | DT_BOTTOM | DT_SINGLELINE);
            }
        }
    }

    std::wstring SplashTitle()
    {
        const std::wstring left = L" " + std::wstring(T(L"left", L"restants"));
        if (!g_splash.cacheDone && g_splash.noneLeft < 2 && g_splash.left > 0)
            return L"Hleb - " + std::wstring(T(L"Compiling shaders", L"Compilation des shaders")) + L": " + std::to_wstring(g_splash.left) + left;
        if (g_splash.turningNow && g_splash.turning > 0)
            return L"Hleb - " + std::wstring(T(L"Translating shaders for your graphics card", L"Conversion des shaders pour votre carte graphique")) + L": " + std::to_wstring(g_splash.turning) + left;
        return L"Hleb";
    }

    void SplashTick(HWND hwnd)
    {
        g_splash.angle = std::fmod(g_splash.angle + 12.0, 360.0);
        if (!g_splash.preview)
        {
            if (!g_splash.game)
                if (const DWORD pid = FindGamePid())
                {
                    g_splash.gamePid = pid;
                    g_splash.game = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                }
            const bool gameGone = g_splash.game && WaitForSingleObject(g_splash.game, 0) == WAIT_OBJECT_0;
            const bool runnerGone = !g_splash.game && g_runner && WaitForSingleObject(g_runner, 0) == WAIT_OBJECT_0 && GetTickCount64() - g_splash.start > 15000;
            if (gameGone || runnerGone)
            {
                DestroyWindow(hwnd);
                return;
            }
            ReadPlayLog();
            HWND game = g_splash.gamePid ? GameWindow(g_splash.gamePid) : nullptr;
            // The game window's title carries the count: the cover is hidden while another program is in front.
            // The runner writes its own there every few seconds, so what it says now is looked at.
            wchar_t named[128] = L"";
            if (game)
                GetWindowTextW(game, named, 128);
            if (const std::wstring title = SplashTitle(); game && title != named)
            {
                DWORD_PTR r = 0;
                SendMessageTimeoutW(game, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(title.c_str()), SMTO_ABORTIFHUNG, 200, &r);
                g_splash.title = title;
            }
            const std::uint64_t since = GetTickCount64() - (g_splash.lastCompileLine ? g_splash.lastCompileLine : g_splash.start);
            // A runner that counts them: until none is left (two lines in a row; the first may come before the
            // game has asked for any). The game takes no key before that either.
            ReadConverter(GetTickCount64());
            const bool done = (g_splash.cacheDone || g_splash.noneLeft >= 2 || (g_splash.left < 0 && !g_splash.cacheStarted && since > (ConverterDir().empty() ? 8000u : 60000u))) &&   // PascalVODKA counts them, its first count can come later than 8 s
                              ConverterDone(GetTickCount64());
            if (g_splash.progress >= 0.0)
                g_splash.shownProgress += (g_splash.progress - g_splash.shownProgress) * 0.25;   // smooth, never back
            const std::uint64_t now = GetTickCount64();
            if (!g_splash.autoConfirmAt && game && done)
            {
                // Pipelines done: the game's profile screen ("PLAYER") is passed by itself, with
                // the confirm key (Enter) a moment later, while the cover still hides it.
                SetForegroundWindow(game);
                g_splash.autoConfirmAt = now + 1500;
            }
            else if (g_splash.autoConfirmAt && !g_splash.autoConfirmed && now >= g_splash.autoConfirmAt)
            {
                DWORD frontPid = 0;
                const HWND front = GetForegroundWindow();
                GetWindowThreadProcessId(front, &frontPid);
                if (front == game)
                {
                    INPUT keys[2] = {};
                    keys[0].type = keys[1].type = INPUT_KEYBOARD;
                    keys[0].ki.wVk = keys[1].ki.wVk = VK_RETURN;
                    keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
                    SendInput(2, keys, sizeof(INPUT));
                    g_splash.autoConfirmed = true;
                    g_splash.autoConfirmAt = now + 1200;   // then the cover fades
                }
                else if (!front || frontPid == GetCurrentProcessId() || frontPid == g_splash.gamePid)
                {
                    // Nobody is doing anything else: the game is brought to the front again. After 10 s of
                    // that the cover goes, and the game's own screen asks for its key.
                    SetForegroundWindow(game);
                    if (now - g_splash.autoConfirmAt > 10000)
                        g_splash.fading = true;
                }
                // Another program is in front: the cover is hidden meanwhile (below) and this goes on when the
                // player comes back to the game. Play is pressed once, in Hleb.
            }
            else if (g_splash.autoConfirmed && now >= g_splash.autoConfirmAt)
                g_splash.fading = true;
            if (!g_splash.fading)
            {
                // Over the game only: its window's inside when it is a window (else its screen), and only
                // while the game is in front: another program brought in front (or the game minimised)
                // hides the cover, so the player can do something else while the shaders compile.
                HWND front = GetForegroundWindow();
                DWORD frontPid = 0;
                GetWindowThreadProcessId(front, &frontPid);
                // The game loses the front for a moment while it goes to full screen: only a longer loss counts.
                const bool gameInFront = !game || frontPid == g_splash.gamePid || front == hwnd;
                if (gameInFront)
                    g_splash.notInFrontAt = 0;
                else if (!g_splash.notInFrontAt)
                    g_splash.notInFrontAt = now;
                if ((!gameInFront && now - g_splash.notInFrontAt > 1000) || (game && IsIconic(game)))
                {
                    if (IsWindowVisible(hwnd))
                        ShowWindow(hwnd, SW_HIDE);
                }
                else
                {
                    RECT target{};
                    // Full screen and borderless start as a framed window and grow: the whole screen from the
                    // start, or the cover would jump with it.
                    if (game && g_display == 1 && (GetWindowLongPtrW(game, GWL_STYLE) & WS_CAPTION))
                    {
                        GetClientRect(game, &target);
                        MapWindowPoints(game, nullptr, reinterpret_cast<POINT*>(&target), 2);
                    }
                    else
                    {
                        MONITORINFO mi{ sizeof(mi) };
                        GetMonitorInfoW(MonitorFromWindow(game ? game : hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
                        target = mi.rcMonitor;
                    }
                    const bool hidden = !IsWindowVisible(hwnd);
                    if (hidden)
                        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
                    // Moved only when the place changed; on top again twice a second (the game raises itself).
                    if (hidden || !EqualRect(&target, &g_splash.placed) || now - g_splash.raisedAt > 500)
                    {
                        SetWindowPos(hwnd, HWND_TOPMOST, target.left, target.top, target.right - target.left, target.bottom - target.top, SWP_NOACTIVATE);
                        g_splash.placed = target;
                        g_splash.raisedAt = now;
                    }
                }
            }
        }
        if (g_splash.fading)
        {
            g_splash.alpha = std::max(0, g_splash.alpha - 45);   // about 300 ms
            SetLayeredWindowAttributes(hwnd, 0, static_cast<BYTE>(g_splash.alpha), LWA_ALPHA);
            const std::wstring volume = L"setaudio hlebmusic volume to " + std::to_wstring(g_splash.alpha * g_music / 255);
            mciSendStringW(volume.c_str(), nullptr, 0, nullptr);
            if (g_splash.alpha == 0)
            {
                if (HWND game = g_splash.gamePid ? GameWindow(g_splash.gamePid) : nullptr)
                    SetForegroundWindow(game);
                DestroyWindow(hwnd);
                return;
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    fs::path MusicFile()
    {
        wchar_t temp[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, temp);
        return fs::path(temp) / (std::wstring(kAppTitle) + L" splash.mp3");
    }

    // The splash music (RCDATA 2) written to MusicFile(); empty when there is none.
    fs::path ExtractMusic()
    {
        HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(2), RT_RCDATA);
        HGLOBAL data = res ? LoadResource(nullptr, res) : nullptr;
        if (!data)
            return {};
        const fs::path music = MusicFile();
        std::error_code ec;
        if (fs::file_size(music, ec) == SizeofResource(nullptr, res))
            return music;   // already written (it may be playing)
        std::ofstream out(music, std::ios::binary | std::ios::trunc);
        out.write(static_cast<const char*>(LockResource(data)), SizeofResource(nullptr, res));
        out.close();
        return out ? music : fs::path();
    }

    LRESULT CALLBACK SplashProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        switch (msg)
        {
        case WM_PAINT:
            PaintSplash(hwnd);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_TIMER:
            SplashTick(hwnd);
            return 0;
        case WM_DESTROY:
        {
            KillTimer(hwnd, kSplashTimer);
            if (!g_splash.preview)
            {
                HoldConverterBack(true);   // the game is played from here on
                if (HWND game = g_splash.gamePid && g_splash.title != L"Hleb" ? GameWindow(g_splash.gamePid) : nullptr)
                {
                    DWORD_PTR r = 0;
                    SendMessageTimeoutW(game, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"Hleb"), SMTO_ABORTIFHUNG, 200, &r);
                }
            }
            mciSendStringW(L"close hlebmusic", nullptr, 0, nullptr);
            std::error_code ec;
            fs::remove(MusicFile(), ec);
            PostQuitMessage(0);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
    }

    void ShowSplash(bool preview = false)
    {
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = SplashProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
        wc.lpszClassName = L"HlebLoadingCover";
        RegisterClassExW(&wc);
        MONITORINFO mi{ sizeof(mi) };
        GetMonitorInfoW(MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY), &mi);
        const RECT m = mi.rcMonitor;
        g_splash.start = GetTickCount64();
        g_splash.logRead = 0;
        g_splash.preview = preview;
        // Never active, mouse passes through: the game keeps the keyboard and the pad.
        g_splash.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT, wc.lpszClassName, kAppTitle,
                                        WS_POPUP, m.left, m.top, m.right - m.left, m.bottom - m.top, nullptr, nullptr, wc.hInstance, nullptr);
        SetLayeredWindowAttributes(g_splash.hwnd, 0, 255, LWA_ALPHA);
        ShowWindow(g_splash.hwnd, SW_SHOWNOACTIVATE);
        SetTimer(g_splash.hwnd, kSplashTimer, 50, nullptr);
        // Music (assets/SplashAudio.mp3, RCDATA 2) looped at the volume of Settings until the cover fades.
        if (const fs::path music = g_music > 0 ? ExtractMusic() : fs::path(); !music.empty())
        {
            const std::wstring open = L"open \"" + music.wstring() + L"\" type mpegvideo alias hlebmusic";
            if (mciSendStringW(open.c_str(), nullptr, 0, nullptr) == 0)
            {
                mciSendStringW((L"setaudio hlebmusic volume to " + std::to_wstring(g_music)).c_str(), nullptr, 0, nullptr);
                mciSendStringW(L"play hlebmusic repeat", nullptr, 0, nullptr);
            }
        }
    }

    // --- Animations ----------------------------------------------------------------
    struct Anim
    {
        float hover = 0.0f, press = 0.0f;
        bool hot = false, down = false;
    };

    bool StepAnim(Anim& a, float dt)
    {
        const float speed = dt / 0.15f;
        const float h = a.hot ? 1.0f : 0.0f, p = a.down ? 1.0f : 0.0f;
        const float oh = a.hover, op = a.press;
        a.hover += std::clamp(h - a.hover, -speed, speed);
        a.press += std::clamp(p - a.press, -speed * 2.0f, speed * 2.0f);
        return oh != a.hover || op != a.press;
    }

    // --- Pad navigation in the menus (XInput) ------------------------------------------
    enum class Act { None, Up, Down, Left, Right, Ok, Back, PrevTab, NextTab };
    WORD g_padPrev = 0;
    std::uint64_t g_padRepeat = 0;

    Act PollPad()
    {
        // Polling an empty slot is slow: the connected slot only, the others every 2 s.
        static int slot = -1;
        static std::uint64_t lastScan = 0;
        XINPUT_STATE s{};
        WORD b = 0;
        if (slot >= 0 && XInputGetState(static_cast<DWORD>(slot), &s) != ERROR_SUCCESS)
            slot = -1;
        if (slot < 0 && GetTickCount64() - lastScan > 2000)
        {
            lastScan = GetTickCount64();
            for (DWORD i = 0; i < XUSER_MAX_COUNT && slot < 0; ++i)
                if (XInputGetState(i, &s) == ERROR_SUCCESS)
                    slot = static_cast<int>(i);
        }
        if (slot >= 0)
            {
                b = s.Gamepad.wButtons;
                const SHORT x = s.Gamepad.sThumbLX, y = s.Gamepad.sThumbLY;
                if (y > 16000) b |= XINPUT_GAMEPAD_DPAD_UP;
                if (y < -16000) b |= XINPUT_GAMEPAD_DPAD_DOWN;
                if (x > 16000) b |= XINPUT_GAMEPAD_DPAD_RIGHT;
                if (x < -16000) b |= XINPUT_GAMEPAD_DPAD_LEFT;
            }
        const WORD pressed = b & ~g_padPrev;
        const WORD dirs = XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN | XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT;
        const std::uint64_t now = GetTickCount64();
        WORD fire = pressed;
        if (pressed & dirs)
            g_padRepeat = now + 380;
        else if ((b & dirs) && now >= g_padRepeat)
        {
            fire |= b & dirs;
            g_padRepeat = now + 110;
        }
        g_padPrev = b;
        if (fire & XINPUT_GAMEPAD_DPAD_UP) return Act::Up;
        if (fire & XINPUT_GAMEPAD_DPAD_DOWN) return Act::Down;
        if (fire & XINPUT_GAMEPAD_DPAD_LEFT) return Act::Left;
        if (fire & XINPUT_GAMEPAD_DPAD_RIGHT) return Act::Right;
        if (fire & XINPUT_GAMEPAD_A) return Act::Ok;
        if (fire & XINPUT_GAMEPAD_B) return Act::Back;
        if (fire & XINPUT_GAMEPAD_LEFT_SHOULDER) return Act::PrevTab;
        if (fire & XINPUT_GAMEPAD_RIGHT_SHOULDER) return Act::NextTab;
        return Act::None;
    }

    Act KeyAct(WPARAM vk)
    {
        switch (vk)
        {
        case VK_UP: return Act::Up;
        case VK_DOWN: return Act::Down;
        case VK_LEFT: return Act::Left;
        case VK_RIGHT: return Act::Right;
        case VK_RETURN: return Act::Ok;
        case VK_ESCAPE: return Act::Back;
        case VK_PRIOR: return Act::PrevTab;
        case VK_NEXT: return Act::NextTab;
        default: return Act::None;
        }
    }

    // --- Common drawing: title, bottom hints, status -----------------------------------

    // Bottom-right hint pills: "<label> [glyph]" for ok, then back; both clickable.
    RECT g_hint[2]{};       // 0 back, 1 ok (empty when not shown)
    POINT g_mouse{ -1, -1 };

    void DrawHints(HDC dc, const RECT& client, const wchar_t* okLabel, const wchar_t* backLabel)
    {
        const int h = 40, y = client.bottom - 24 - h;
        int x = client.right - kMargin48;
        const wchar_t* labels[2] = { backLabel, okLabel };
        // Hleb: the button, then what it does; no box around them.
        for (int i = 0; i < 2; ++i)
        {
            g_hint[i] = RECT{};
            if (!labels[i])
                continue;
            SelectObject(dc, g_font.glyph);
            const int gw = DrawGlyph(dc, 0, 0, i == 1, false), tw = TextWidth(dc, g_font.normal, labels[i]);
            const RECT r{ x - tw - 10 - gw, y, x, y + h };
            g_hint[i] = RECT{ r.left - 12, r.top, r.right + 12, r.bottom };
            const bool hot = PtInRect(&g_hint[i], g_mouse) != 0;
            if (hot)
                FillBox(dc, g_hint[i], 12, kSurface, 255);
            SelectObject(dc, g_font.glyph);
            DrawGlyph(dc, r.left, (r.top + r.bottom) / 2, i == 1);
            SelectObject(dc, g_font.normal);
            PlainText(dc, labels[i], RECT{ r.left + gw + 10, r.top, r.right + 4, r.bottom }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, hot ? kCream : kSoft);
            x = r.left - 32;
        }
        if (!g_status.empty())
        {
            SelectObject(dc, g_font.normal);
            PlainText(dc, g_status, RECT{ kMargin48, y, x, y + h }, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, kSoft);
        }
    }

    void DrawBackground(HDC dc, const RECT& client)
    {
        HBRUSH ground = CreateSolidBrush(kGround);
        FillRect(dc, &client, ground);
        DeleteObject(ground);
    }

    // --- Settings list ---------------------------------------------------
    enum class RowKind { Header, Auto, Runtime, SaveSlot, Mode, Rate, Controls, Display, Lang, Option, Fps, Logs, Music, Debug, GameFolder, GameSearch, SavesFolder, RuntimesFolder, EmuUpdate, LogCopy, LogReport, LogSessions, LogsFolder, Diagnosis, ConvTimer, Compare, ComparePlace };
    struct Row
    {
        RowKind kind;
        std::size_t option = 0;     // index in g_options
        std::wstring header;
    };
    std::vector<Row> g_rows;
    std::vector<Anim> g_rowAnim;
    int g_rowFocus = 1, g_scroll = 0;
    constexpr int kRowH = 46;
    RECT g_list{}, g_track{}, g_info{};
    bool g_dragThumb = false;

    // The game's options sorted into tabs (the settings file's own sections mix them): display, frame
    // generation, gameplay, graphics, advanced (last). "" hides it: an empty one, the per-kind texture
    // distances ("all distances" sets them), the pipeline cache path.
    std::wstring TabOfOption(const Option& o)
    {
        const std::wstring& k = o.key;
        const auto has = [&](const wchar_t* part) { return k.find(part) != std::wstring::npos; };
        if (k == L"start_reason" || k == L"pipeline_cache_dir" || (k.rfind(L"texture_distance_", 0) == 0 && k != L"texture_distance_all"))
            return L"";
        if (k == L"frame_generation" || k == L"frame_generator" || k == L"reflex")
            return L"framegen";
        if (k == L"language")
            return L"";   // the launcher's Language sets the game's too
        if (k == L"first_person" || k == L"damage_models_enabled")
            return L"gameplay";
        if (k == L"resolution" || k == L"frame_rate" || k == L"desired_fps" || k == L"sync_interval" || has(L"upscaler") ||
            k == L"scaling_mode" || k == L"taa" || k == L"sharpen_intensity" || has(L"motion_blur") || k == L"exposure" ||
            k == L"gamma" || k == L"hud_placement" || k == L"hud_scale")
            return L"display";
        if (k == L"async_compute_enabled" || k == L"transfer_queues_enabled" || k == L"nvapi_cvv" || k == L"keep_graphics_pipelines" ||
            k == L"texture_level_bias" || k == L"small_cull_threshold" || k == L"vrs_enabled" || k == L"hair_gpu_memory_budget" ||
            k == L"texture_upgrades_a_frame" || has(L"lens_flares") || k == L"ssro_sample_count" || has(L"water_reflection_res") ||
            has(L"raymarch") || k == L"map_msaa" || k == L"decoration_texture_shift" || k == L"texture_detail")
            return L"advanced";
        if (o.section == L"layer")
            return L"advanced";
        return L"graphics";
    }

    // What Auto-optimize gives the next start, by settings.ini key: shown in place of the file's value.
    std::map<std::wstring, std::wstring> g_autoValues;
    void RefreshAutoValues()
    {
        g_autoValues.clear();
        if (!g_auto)
            return;
        LoadAutoState();
        std::vector<std::wstring> vars;
        AutoVariables(L"LARP_", vars);
        KeepLastOfEach(vars);
        for (const std::wstring& v : vars)
            for (const auto& k : kAutoKeys)
                if (const std::wstring head = std::wstring(k.first) + L"="; v.rfind(head, 0) == 0)
                    g_autoValues[Widen(k.second)] = v.substr(head.size());
        if (g_autoValues.count(L"upscaler_mode"))
            g_autoValues[L"upscaler_mode"] = Widen(autoopt::kLadder[static_cast<std::size_t>(g_opt.rung)].upscalerMode);
        if (!OnMeshEmulation())
            g_autoValues.erase(L"frame_generation");   // the player's own choice is kept there
        else if (const int cap = autoopt::PlanFrameGeneration(g_opt, g_hw.refreshHz).cap; cap > 0)
            g_autoValues[L"frame_rate"] = std::to_wstring(cap);
        if (!OnMeshEmulation())
            g_autoValues[L"frame_rate"] = std::to_wstring(g_opt.cap);
    }
    // Auto's value for this option, nullptr when the player's counts.
    const std::wstring* AutoValue(const std::wstring& key)
    {
        const auto it = g_autoValues.find(key);
        return it == g_autoValues.end() ? nullptr : &it->second;
    }
    const wchar_t* AutoOffText()
    {
        return T(L"Auto-optimize is off: you chose a setting yourself. Turn it back on in Launcher.",
                 L"Optimisation auto désactivée : vous avez choisi un réglage. Réactivez-la dans Launcher.");
    }
    void AutoOffByHand()
    {
        if (g_auto)
            g_status = AutoOffText();
        g_auto = false;
        RefreshAutoValues();
    }

    std::vector<Row> g_allRows;   // every tab's rows (each tab starts with its header); g_rows: the tab shown
    int g_tab = 0;

    void ShowTab(int tab)
    {
        std::vector<int> heads;
        for (int i = 0; i < static_cast<int>(g_allRows.size()); ++i)
            if (g_allRows[i].kind == RowKind::Header)
                heads.push_back(i);
        if (heads.empty())
            return;
        g_tab = (tab % static_cast<int>(heads.size()) + static_cast<int>(heads.size())) % static_cast<int>(heads.size());
        const int from = heads[g_tab], to = g_tab + 1 < static_cast<int>(heads.size()) ? heads[g_tab + 1] : static_cast<int>(g_allRows.size());
        // The tab already says its name.
        g_rows.assign(g_allRows.begin() + from + 1, g_allRows.begin() + to);
        g_rowAnim.assign(g_rows.size(), Anim{});
        g_rowFocus = 0;
        g_scroll = 0;
        // Emulator tab: each emulator's newest version, looked up once per launcher start.
        if (g_allRows[from].header == L"emulator" && !g_emuChecked && !g_emuBusy)
            CheckEmulators();
    }

    int TabCount()
    {
        int n = 0;
        for (const Row& r : g_allRows)
            n += r.kind == RowKind::Header ? 1 : 0;
        return n;
    }

    std::wstring TabName(int tab)
    {
        int n = 0;
        for (const Row& r : g_allRows)
            if (r.kind == RowKind::Header && n++ == tab)
                return r.header;
        return L"";
    }

    void BuildRows()
    {
        std::vector<Row>& rows = g_allRows;
        rows.clear();
        rows.push_back({ RowKind::Header, 0, L"launcher" });
        rows.push_back({ RowKind::Auto });
        rows.push_back({ RowKind::Mode });
        rows.push_back({ RowKind::Controls });
        if (FindResourceW(nullptr, MAKEINTRESOURCEW(2), RT_RCDATA))   // built with music (assets/SplashAudio.mp3)
            rows.push_back({ RowKind::Music });
        rows.push_back({ RowKind::Lang });
        // Where the game is: found by itself, changed here.
        rows.push_back({ RowKind::Header, 0, L"emulator" });
        rows.push_back({ RowKind::Runtime });
        rows.push_back({ RowKind::RuntimesFolder });
        for (std::size_t e = 0; e < kEmuCount; ++e)
            rows.push_back({ RowKind::EmuUpdate, e });
        rows.push_back({ RowKind::Header, 0, L"game" });
        rows.push_back({ RowKind::GameFolder });
        rows.push_back({ RowKind::GameSearch });
        rows.push_back({ RowKind::Header, 0, L"saves" });
        rows.push_back({ RowKind::SaveSlot });
        rows.push_back({ RowKind::SavesFolder });
        rows.push_back({ RowKind::Header, 0, L"logs" });
        rows.push_back({ RowKind::LogCopy });
        rows.push_back({ RowKind::LogReport });
        rows.push_back({ RowKind::LogSessions });
        rows.push_back({ RowKind::LogsFolder });
        rows.push_back({ RowKind::Logs });
        rows.push_back({ RowKind::Debug });
        rows.push_back({ RowKind::Header, 0, L"performance" });
        rows.push_back({ RowKind::Diagnosis });
        rows.push_back({ RowKind::ConvTimer });
        if (g_compare)   // launcher.ini compare=on, for whoever works on Hleb: thirty starts are nothing to ask of a player
        {
            rows.push_back({ RowKind::Compare });
            rows.push_back({ RowKind::ComparePlace });
        }
        for (const wchar_t* tab : { L"display", L"framegen", L"gameplay", L"graphics", L"advanced" })
        {
            rows.push_back({ RowKind::Header, 0, tab });
            if (std::wstring(tab) == L"display")
            {
                rows.push_back({ RowKind::Rate });
                rows.push_back({ RowKind::Display });
                rows.push_back({ RowKind::Fps });
            }
            if (std::wstring(tab) == L"advanced")
            {
            }
            for (std::size_t i = 0; i < g_options.size(); ++i)
                if (TabOfOption(g_options[i]) == tab && (g_options[i].values.size() != 1))   // one value: nothing to choose
                    rows.push_back({ RowKind::Option, i });
            // No settings file yet: no empty tab.
            if (rows.back().kind == RowKind::Header)
                rows.pop_back();
        }
        RefreshAutoValues();
        ShowTab(g_tab);
    }

    std::wstring HeaderTextRaw(const std::wstring& h);
    // Hleb: "FRAME GENERATION" -> "Frame generation".
    std::wstring HeaderText(const std::wstring& h)
    {
        std::wstring t = HeaderTextRaw(h);
        bool first = true;
        for (wchar_t& c : t)
        {
            if (IsCharAlphaW(c))   // (towlower leaves Cyrillic as it is)
            {
                first ? CharUpperBuffW(&c, 1) : CharLowerBuffW(&c, 1);
                first = false;
            }
        }
        return t;
    }

    std::wstring HeaderTextRaw(const std::wstring& h)
    {
        if (h == L"game")
            return T(L"GAME", L"JEU");
        if (h == L"launcher")
            return T(L"LAUNCHER", L"LAUNCHER");
        if (h == L"emulator")
            return T(L"EMULATOR", L"ÉMULATEUR");
        if (h == L"logs")
            return T(L"LOGS", L"JOURNAUX");
        if (h == L"performance")
            return T(L"PERFORMANCE", L"PERFORMANCES");
        if (h == L"saves")
            return T(L"SAVE GAME", L"SAUVEGARDE");
        if (h == L"picture")
            return T(L"PICTURE", L"IMAGE");
        if (h == L"advanced")
            return T(L"ADVANCED", L"AVANCÉ");
        if (h == L"untested")
            return T(L"ADVANCED SETTINGS", L"PARAMÈTRES AVANCÉS");
        if (h == L"display")
            return T(L"DISPLAY", L"AFFICHAGE");
        if (h == L"framegen")
            return T(L"FRAME GENERATION", L"GÉNÉRATION D'IMAGES");
        if (h == L"gameplay")
            return T(L"GAMEPLAY", L"JEU");
        if (h == L"graphics")
            return T(L"GRAPHICS", L"GRAPHISMES");
        std::wstring u = h;
        CharUpperBuffW(u.data(), static_cast<DWORD>(u.size()));
        return u;
    }

    std::wstring RowLabel(const Row& r)
    {
        switch (r.kind)
        {
        case RowKind::Header: return HeaderText(r.header);
        case RowKind::Auto: return T(L"Auto-optimize", L"Optimisation auto");
        case RowKind::SaveSlot: return T(L"Save game", L"Sauvegarde");
        case RowKind::Runtime: return T(L"Emulator", L"Émulateur");
        case RowKind::Mode: return T(L"Mode", L"Mode");
        case RowKind::Rate: return T(L"Frame rate limit", L"Limite d'images par seconde");
        case RowKind::Controls: return T(L"Controls", L"Contrôles");
        case RowKind::Display: return T(L"Display", L"Affichage");
        case RowKind::Lang: return T(L"Language", L"Langue");
        case RowKind::Fps: return T(L"Show FPS", L"Afficher les FPS");
        case RowKind::Music: return T(L"Music volume", L"Volume de la musique");
        case RowKind::Logs: return T(L"Full log", L"Journal complet");
        case RowKind::LogCopy: return T(L"Copy logs", L"Copier les journaux");
        case RowKind::LogReport: return T(L"Save a report", L"Enregistrer un rapport");
        case RowKind::LogSessions: return T(L"Last sessions", L"Dernières parties");
        case RowKind::LogsFolder: return T(L"Open the logs folder", L"Ouvrir le dossier des journaux");
        case RowKind::Diagnosis: return T(L"What limits the FPS", L"Ce qui limite les FPS");
        case RowKind::ConvTimer: return T(L"Detailed timer", L"Chrono détaillé");
        case RowKind::Compare: return T(L"Comparison test", L"Test comparatif");
        case RowKind::ComparePlace: return T(L"Test place", L"Lieu du test");
        case RowKind::GameFolder: return T(L"Game folder", L"Dossier du jeu");
        case RowKind::GameSearch: return T(L"Search this PC again", L"Chercher à nouveau sur ce PC");
        case RowKind::SavesFolder: return T(L"Open the saves folder", L"Ouvrir le dossier des sauvegardes");
        case RowKind::RuntimesFolder: return T(L"Open the emulators folder", L"Ouvrir le dossier des émulateurs");
        case RowKind::EmuUpdate: return kEmuSources[r.option].name;
        case RowKind::Debug: return T(L"Debug mode (profiler)", L"Mode debug (profileur)");
        case RowKind::Option:
        {
            const Option& o = g_options[r.option];
            if (g_lang == 2)
                if (const RuOption* ru = RussianOption(o.key))
                    return ru->label;
            if (const OurText* t = Ours(o.key))
                return T(t->labelEn, t->labelFr);
            if (g_lang == 1)
                if (const FrText* f = French(o.key); f && *f->label)
                    return f->label;
            return o.label;
        }
        }
        return {};
    }

    std::wstring RowAbout(const Row& r);
    std::wstring RowDescription(const Row& r)
    {
        const bool autos = r.kind == RowKind::Option ? AutoValue(g_options[r.option].key) != nullptr
                                                     : g_auto && (r.kind == RowKind::Mode || r.kind == RowKind::Rate);
        return (autos ? std::wstring(T(L"Set by Auto-optimize. Changing it turns Auto-optimize off.\n\n",
                                       L"Choisi par l'optimisation auto. Le changer la désactive.\n\n")) : std::wstring()) + RowAbout(r);
    }
    std::wstring RowAbout(const Row& r)
    {
        switch (r.kind)
        {
        case RowKind::Runtime: return RuntimesStatus();
        case RowKind::Diagnosis: return diagrun::About();
        case RowKind::ConvTimer:
            return T(L"Graphics card: how many milliseconds of each frame go into trees, shadows, people, buildings and the rest.\n\nConverter: for GTX 10 cards with PascalVODKA, the cost of replacing mesh shaders.\n\nThe game runs slower while either is on: one session, then off again. Auto-optimize does not learn from it. Not used during a comparison test.",
                     L"Carte graphique : combien de millisecondes de chaque image vont aux arbres, aux ombres, aux gens, aux bâtiments et au reste.\n\nConvertisseur : pour les cartes GTX 10 avec PascalVODKA, le coût du remplacement des mesh shaders.\n\nLe jeu est plus lent avec l'un ou l'autre : une partie, puis désactivez. L'optimisation auto n'en apprend rien. Pas utilisé pendant un test comparatif.");
        case RowKind::Compare: return comparing::About();
        case RowKind::ComparePlace:
            return T(L"Where you stand for the comparison test. Results are kept apart: do it once among many trees and once in the city.",
                     L"Où vous vous tenez pour le test comparatif. Les résultats sont séparés : une fois parmi les arbres, une fois en ville.");
        case RowKind::SaveSlot:
            return std::wstring(T(L"Your own: your story as you played it.\n\n100% save: a finished game (every mission, all of the map). "
                                  L"Each keeps its own progress; switching never deletes either.\n\n",
                                  L"La vôtre : votre histoire telle que vous l'avez jouée.\n\nSauvegarde 100 % : une partie terminée (toutes les missions, "
                                  L"toute la carte). Chacune garde sa progression ; changer n'efface jamais l'une ou l'autre.\n\n")) +
                   (HasFullSave() ? T(L"100% save found in Content\\saves-100.", L"Sauvegarde 100 % trouvée dans Content\\saves-100.")
                                  : T(L"To use one, put the 100% save's folder in Content\\saves-100.", L"Pour en utiliser une, placez son dossier dans Content\\saves-100."));
        case RowKind::Auto:
            return std::wstring(T(L"Hleb picks the graphics settings for this PC and adjusts them after each session. "
                                  L"Changing a setting marked (Auto) turns this off.\n\n",
                                  L"Hleb choisit les réglages graphiques pour ce PC et les ajuste après chaque session. "
                                  L"Changer un réglage marqué (Auto) la désactive.\n\n")) +
                   AutoStatus();
        case RowKind::Mode:
            return T(L"Quality: Xbox Series X settings, the best image.\n\nPerformance: Xbox Series S settings, lighter and more stable.",
                     L"Qualité : réglages Xbox Series X, la meilleure image.\n\nPerformance : réglages Xbox Series S, plus léger et plus stable.");
        case RowKind::Rate: return T(L"The most frames per second the game draws: 30, 40 or 60.", L"Limite d'images par seconde : 30, 40 ou 60.");
        case RowKind::Controls:
            return T(L"Automatic: both work, and the game shows the keys or buttons of the one you use.\n\nKeyboard and mouse: keys always shown.\n\nController: keyboard and mouse off in the game.\n\nIn the game: WASD move, mouse look, right button aim, left button fire, Shift run, Space jump, Ctrl crouch, Tab weapons, F enter a car, Esc pause.\n\nF10 in the game changes the keys.",
                     L"Automatique : les deux fonctionnent, et le jeu montre les touches ou les boutons de ce que vous utilisez.\n\nClavier et souris : touches toujours affichées.\n\nManette : clavier et souris désactivés dans le jeu.\n\nDans le jeu : WASD se déplacer, souris regarder, bouton droit viser, bouton gauche tirer, Maj courir, Espace sauter, Ctrl s'accroupir, Tab armes, F monter en voiture, Échap pause.\n\nF10 dans le jeu change les touches.");
        case RowKind::Display:
            return T(L"How the game is shown: full screen (a borderless window over the whole screen), in a window, or borderless in its window size.",
                     L"Comment le jeu s'affiche : plein écran (une fenêtre sans bordure sur tout l'écran), en fenêtre, ou sans bordure à la taille de sa fenêtre.");
        case RowKind::Lang: return T(L"Language of the launcher and of the game (menus, subtitles, interface).",
                                     L"Langue du launcher et du jeu (menus, sous-titres, interface).");
        case RowKind::Music:
            return T(L"Volume of the music played while the game loads (0: no music).", L"Volume de la musique jouée pendant le chargement du jeu (0 : pas de musique).");
        case RowKind::Fps:
            return T(L"Shows the frame rate in the top right corner of the game: FPS, frame time (ms) and 1 % low.",
                     L"Affiche les images par seconde en haut à droite du jeu : FPS, temps par image (ms) et 1 % low.");
        case RowKind::GameFolder:
            return T(L"The folder that holds game_scarlett_master.exe. Hleb finds it by itself; choose another one here if it found the wrong copy "
                     L"or none.\n\nNow: ", L"Le dossier qui contient game_scarlett_master.exe. Hleb le trouve tout seul ; choisissez-en un autre ici "
                     L"s'il a trouvé la mauvaise copie ou aucune.\n\nActuel : ") + GameFolderText();
        case RowKind::GameSearch:
            return T(L"Looks through this PC's drives for the game again, and uses the first copy found.",
                     L"Cherche à nouveau le jeu sur les disques de ce PC et utilise la première copie trouvée.");
        case RowKind::EmuUpdate:
            return EmuAbout(r.option);
        case RowKind::RuntimesFolder:
            return T(L"Opens Content\\runtimes: one folder per emulator (Gimzzy, Vodka, PascalVODKA, LarpCity). Unzip another one there and it "
                     L"appears in Emulator. LarpCity's AMD and Intel Arc builds go in a folder whose name ends in -amd or -arc.",
                     L"Ouvre Content\\runtimes : un dossier par émulateur (Gimzzy, Vodka, PascalVODKA, LarpCity). Décompressez-en un autre ici et il "
                     L"apparaît dans Émulateur. Les versions AMD et Intel Arc de LarpCity vont dans un dossier dont le nom finit par -amd ou -arc.");
        case RowKind::SavesFolder:
            return T(L"Opens the folder of the save in use (Content\\data\\7952987A\\saves), to back it up or copy one in.",
                     L"Ouvre le dossier de la sauvegarde utilisée (Content\\data\\7952987A\\saves), pour la copier ou en ajouter une.");
        case RowKind::Debug:
            return T(L"For troubleshooting. In the game: a log window at the bottom left (each line with its time and level) and the full performance panel at the top right (F9 changes its size). The log files are written too.",
                     L"Pour le dépannage. En jeu : une fenêtre de journal en bas à gauche (chaque ligne avec son heure et son niveau) et le panneau de performances complet en haut à droite (F9 change sa taille). Les fichiers journaux sont aussi écrits.");
        case RowKind::Logs:
            return T(L"Everything the emulator writes, for troubleshooting. Off: only the frame rate and errors (a little faster).",
                     L"Tout ce que l'émulateur écrit, pour le dépannage. Désactivé : seulement les FPS et les erreurs (un peu plus rapide).");
        case RowKind::LogCopy:
            return T(L"Copies this PC's details, the settings and the latest game log, ready to paste (Ctrl+V) in a private message. Your user name is taken out. Nothing is sent by itself.",
                     L"Copie les infos de ce PC, les réglages et le dernier journal du jeu, à coller (Ctrl+V) dans un message privé. Votre nom d'utilisateur est retiré. Rien n'est envoyé tout seul.");
        case RowKind::LogReport:
            return T(L"Puts everything a bug report needs into one zip in Content\\reports: this PC, the emulator and its version, settings, "
                     L"the last sessions (FPS, exit code), logs and crashes. No saves and no game files. It stays on this PC until you send it.",
                     L"Réunit dans un zip (Content\\reports) tout ce qu'il faut pour un rapport de bug : ce PC, l'émulateur et sa version, les réglages, "
                     L"les dernières parties (FPS, code de sortie), les journaux et les plantages. Ni sauvegardes ni fichiers du jeu. Rien n'est envoyé.");
        case RowKind::LogSessions:
            return RecentSessions() + T(L"\nClick: the full list (sessions.csv).", L"\nClic : la liste complète (sessions.csv).");
        case RowKind::LogsFolder:
            return T(L"Opens Content\\logs: the last log of each emulator, the last 10 crashes, and sessions.csv.",
                     L"Ouvre Content\\logs : le dernier journal de chaque émulateur, les 10 derniers plantages et sessions.csv.");
        case RowKind::Option:
        {
            const Option& o = g_options[r.option];
            if (g_lang == 2)
                if (const RuOption* ru = RussianOption(o.key))
                    return ru->about;
            if (const OurText* t = Ours(o.key))
                return T(t->aboutEn, t->aboutFr);
            if (g_lang == 1)
                if (const FrText* f = French(o.key); f && *f->about)
                    return f->about;
            return o.about + (o.effect.empty() ? L"" : L"\n\n" + o.effect);
        }
        default: return {};
        }
    }

    bool RowHasValue(const Row& r) { return r.kind == RowKind::Auto || r.kind == RowKind::Runtime || r.kind == RowKind::SaveSlot || r.kind == RowKind::Mode || r.kind == RowKind::Rate || r.kind == RowKind::Lang || r.kind == RowKind::Controls || r.kind == RowKind::Display || r.kind == RowKind::Fps || r.kind == RowKind::Music || r.kind == RowKind::Logs || r.kind == RowKind::Option || r.kind == RowKind::Debug || r.kind == RowKind::Diagnosis || r.kind == RowKind::ConvTimer || r.kind == RowKind::Compare || r.kind == RowKind::ComparePlace; }

    std::wstring RowValue(const Row& r)
    {
        switch (r.kind)
        {
        case RowKind::Auto: return g_auto ? T(L"On", L"Activé") : T(L"Off", L"Désactivé");
        case RowKind::Runtime: return EmuTitle(ActiveRuntime());
        case RowKind::SaveSlot: return g_saveSlot == L"100" ? T(L"100% save", L"Sauvegarde 100 %") : T(L"Your own", L"La vôtre");
        case RowKind::Mode:
            if (g_auto)
                LoadAutoState();   // what Auto gives the next start, not the last choice by hand
            return std::wstring((g_auto && g_opt.rung >= 0 ? autoopt::kLadder[static_cast<std::size_t>(g_opt.rung)].seriesS : g_seriesS) ? L"Performance" : T(L"Quality", L"Qualité")) +
                   (g_auto ? L" (Auto)" : L"");
        case RowKind::Rate:
            if (const std::wstring* a = AutoValue(L"frame_rate"))
                return *a + L" (Auto)";
            return g_rate;
        case RowKind::Display: return g_display == 1 ? T(L"Windowed", L"Fenêtre") : g_display == 2 ? T(L"Borderless", L"Sans bordure") : T(L"Full screen", L"Plein écran");
        case RowKind::Controls: return g_controls == 1 ? T(L"Controller", L"Manette") : g_controls == 2 ? T(L"Keyboard and mouse", L"Clavier et souris") : T(L"Automatic", L"Automatique");
        case RowKind::Lang:
        {
            static const wchar_t* names[kLangs] = { L"English", L"Français", L"Русский", L"Italiano", L"Español", L"Deutsch" };
            return names[std::clamp(g_lang, 0, kLangs - 1)];
        }
        case RowKind::Fps: return g_fps ? T(L"On", L"Activé") : T(L"Off", L"Désactivé");
        case RowKind::Music: return g_music == 0 ? T(L"Off", L"Coupée") : std::to_wstring(g_music) + L" %";
        case RowKind::Logs: return g_logs ? T(L"On", L"Activé") : T(L"Off", L"Désactivé");
        case RowKind::Debug: return g_debug ? T(L"On", L"Activé") : T(L"Off", L"Désactivé");
        case RowKind::Diagnosis: return diagrun::Value();
        case RowKind::ConvTimer: return g_timer == 1 ? T(L"Graphics card", L"Carte graphique") : g_timer == 2 ? T(L"Converter", L"Convertisseur") : T(L"Off", L"Désactivé");
        case RowKind::Compare: return comparing::Value();
        case RowKind::ComparePlace: return g_compareCity ? T(L"City, few trees", L"Ville, peu d'arbres") : T(L"Many trees", L"Beaucoup d'arbres");
        case RowKind::Option:
            if (const std::wstring* a = AutoValue(g_options[r.option].key))
                return ShowValue(*a) + L" (Auto)";
            return ShowValue(g_options[r.option].value);
        default: return {};
        }
    }

    void ChangeRow(HWND hwnd, const Row& r, int dir)
    {
        switch (r.kind)
        {
        case RowKind::Runtime:
        {
            const std::vector<std::wstring> all = ChoosableRuntimes();
            const std::wstring now = ActiveRuntime();
            std::size_t k = 0;
            for (std::size_t i = 0; i < all.size(); ++i)
                if (all[i] == now)
                    k = i;
            if (!all.empty())
                g_runtime = all[(k + all.size() + static_cast<std::size_t>(dir + static_cast<int>(all.size()))) % all.size()];
            g_optLoaded = false;   // that runtime's own learnt settings
            WritePrefs();
            WriteOptions();
            RefreshAutoValues();
            break;
        }
        case RowKind::SaveSlot:
            SwitchSaveSlot(g_saveSlot == L"100" ? L"own" : L"100");
            break;
        case RowKind::Auto:
            g_auto = !g_auto;
            g_status.clear();
            WritePrefs();
            WriteOptions();
            RefreshAutoValues();
            break;
        case RowKind::Mode:
            if (g_auto && g_opt.rung >= 0)
                g_seriesS = autoopt::kLadder[static_cast<std::size_t>(g_opt.rung)].seriesS;   // from the value shown
            AutoOffByHand();
            g_seriesS = !g_seriesS;
            WritePrefs();
            WriteOptions();
            break;
        case RowKind::Rate:
        {
            static const wchar_t* rates[3] = { L"30", L"40", L"60" };
            if (const std::wstring* a = AutoValue(L"frame_rate"))
                g_rate = *a == L"20" ? L"30" : *a;   // from the value shown
            int k = 2;
            for (int i = 0; i < 3; ++i)
                if (g_rate == rates[i])
                    k = i;
            g_rate = rates[(k + dir + 3) % 3];
            AutoOffByHand();
            WritePrefs();
            WriteOptions();
            break;
        }
        case RowKind::Display:
            g_display = (g_display + dir + 3) % 3;
            WritePrefs();
            break;
        case RowKind::Fps:
            g_fps = !g_fps;
            WritePrefs();
            break;
        case RowKind::Music:
            g_music = std::clamp(g_music + 5 * dir, 0, 100);
            WritePrefs();
            break;
        case RowKind::Logs:
            g_logs = !g_logs;
            WritePrefs();
            break;
        case RowKind::Debug:
            g_debug = !g_debug;
            WritePrefs();
            break;
        case RowKind::ConvTimer:
            // The converter's only where there is one (PascalVODKA).
            do
                g_timer = (g_timer + dir + 3) % 3;
            while (g_timer == 2 && !IsMeshEmulatingRuntime(ActiveRuntime()));
            WritePrefs();
            break;
        case RowKind::Compare:
            g_compare = !g_compare && g_auto;
            WritePrefs();
            break;
        case RowKind::ComparePlace:
            g_compareCity = !g_compareCity;
            WritePrefs();
            break;
        case RowKind::Controls:
            g_controls = (g_controls + dir + 3) % 3;
            WritePrefs();
            break;
        case RowKind::Lang:
            g_lang = (g_lang + dir + kLangs) % kLangs;   // English, French, Russian, Italian, Spanish, German
            WritePrefs();
            g_status.clear();
            // The game in the same language .
            for (Option& o : g_options)
                if (o.key == L"language")
                {
                    static const wchar_t* codes[kLangs] = { L"en", L"fr", L"ru", L"it", L"es", L"de" };
                    o.value = codes[std::clamp(g_lang, 0, kLangs - 1)];
                    SaveSettingsIni();
                }
            break;
        case RowKind::Option:
        {
            Option& o = g_options[r.option];
            if (o.values.empty())
                break;
            if (const std::wstring* a = AutoValue(o.key))
            {
                o.value = *a;   // from the value shown
                AutoOffByHand();
                WritePrefs();
            }
            auto at = std::find(o.values.begin(), o.values.end(), o.value);
            const int n = static_cast<int>(o.values.size());
            const int k = at == o.values.end() ? 0 : static_cast<int>(at - o.values.begin());
            o.value = o.values[(k + dir + n) % n];
            g_iniDirty = true;
            SetTimer(hwnd, kSaveTimer, 400, nullptr);
            break;
        }
        default:
            break;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    int VisibleRows() { return (g_list.bottom - g_list.top) / kRowH; }
    RECT g_settingsTabs{};
    constexpr int kTabBefore = -1, kTabAfter = -2;   // LB and RB in g_tabRects
    std::vector<std::pair<int, RECT>> g_tabRects;   // a section's header row, its tab

    int MaxScroll() { return std::max(0, static_cast<int>(g_rows.size()) - VisibleRows()); }

    void EnsureVisible()
    {
        if (g_rowFocus < g_scroll + 1)
            g_scroll = std::max(0, g_rowFocus - 1);
        if (g_rowFocus >= g_scroll + VisibleRows() - 1)
            g_scroll = g_rowFocus - VisibleRows() + 2;
        g_scroll = std::clamp(g_scroll, 0, MaxScroll());
    }

    void MoveRowFocus(int dir)
    {
        int i = g_rowFocus;
        do
            i = (i + dir + static_cast<int>(g_rows.size())) % static_cast<int>(g_rows.size());
        while (g_rows[i].kind == RowKind::Header);
        g_rowFocus = i;
        EnsureVisible();
    }

    void GoToSection(int header);
    // Settings: the section before / after the chosen row's, its first row chosen, its title at the top.
    void JumpSection(int dir)
    {
        ShowTab(g_tab + dir);   // one tab shown at a time: its rows only, its own scroll bar
    }
    void GoToSection(int tab)
    {
        if (tab == kTabBefore || tab == kTabAfter)
            return JumpSection(tab == kTabBefore ? -1 : 1);
        ShowTab(tab);
    }

    RECT RowRect(int i) { return RECT{ g_list.left, g_list.top + (i - g_scroll) * kRowH, g_list.right, g_list.top + (i - g_scroll + 1) * kRowH }; }
    RECT ValueRect(const RECT& row) { return RECT{ row.right - 300, row.top, row.right - 20, row.bottom }; }

    // Hleb's volume bar in its row (painted and dragged).
    bool g_dragMusic = false;
    RECT MusicBar(const RECT& row)
    {
        const RECT v = ValueRect(row);
        const int cy = (row.top + row.bottom) / 2;
        return RECT{ v.right - 216, cy - 3, v.right - 56, cy + 3 };
    }
    void SetMusicAt(int x)
    {
        const RECT b = MusicBar(RowRect(g_rowFocus));
        g_music = std::clamp(((x - static_cast<int>(b.left)) * 100 / static_cast<int>(b.right - b.left) + 2) / 5 * 5, 0, 100);
    }

    int RowAt(POINT pt)
    {
        if (!PtInRect(&g_list, pt))
            return -1;
        const int i = g_scroll + (pt.y - g_list.top) / kRowH;
        return i >= 0 && i < static_cast<int>(g_rows.size()) && g_rows[i].kind != RowKind::Header ? i : -1;
    }

    RECT ThumbRect()
    {
        const int total = static_cast<int>(g_rows.size()), vis = VisibleRows();
        const int th = g_track.bottom - g_track.top;
        if (total <= vis)
            return g_track;
        const int h = std::max(30, th * vis / total);
        const int y = g_track.top + (th - h) * g_scroll / std::max(1, MaxScroll());
        return RECT{ g_track.left, y, g_track.right, y + h };
    }

    // The value of an on / off row: a pill, pink with the knob on the right when on.
    bool IsToggle(const Row& r)
    {
        if (!RowHasValue(r) || r.kind == RowKind::ConvTimer || r.kind == RowKind::Compare)
            return false;
        const std::wstring v = RowValue(r);
        if (v != T(L"On", L"Activé") && v != T(L"Off", L"Désactivé"))
            return false;
        // A game option is a switch only when its two values are off and on (frame generation: off, 2x,
        // 3x, 4x stays a list, "Off" included).
        if (r.kind == RowKind::Option)
            return g_options[r.option].values.size() == 2;
        return true;
    }
    void DrawToggle(HDC dc, int right, int cy, bool on, bool dark)
    {
        const RECT track{ right - 48, cy - 14, right, cy + 14 };
        FillBox(dc, track, 14, on ? (dark ? RGB(184, 118, 52) : kGold) : dark ? RGB(190, 176, 156) : RGB(74, 65, 55), 255);
        const int x = on ? track.right - 14 : track.left + 14;
        FillBox(dc, RECT{ x - 10, cy - 10, x + 10, cy + 10 }, 10, on || dark ? RGB(255, 250, 242) : kSoft, 255);
        return;
    }
    void PaintSettings(HDC dc)
    {
        SelectObject(dc, g_font.play);
        PlainText(dc, T(L"Settings", L"Paramètres"), RECT{ kMargin48, 40, g_list.right, 88 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, kCream);
        g_tabRects.clear();
        // Every section in a column, the launcher's own above, the picture's under a gap;
        // LB and RB at the foot of it, always at the same place.
        int y = g_settingsTabs.top;
        const int tabH = std::min(40, static_cast<int>(g_settingsTabs.bottom - g_settingsTabs.top - 36 - 16) / std::max(1, TabCount()));
        for (int t = 0; t < TabCount(); ++t)
        {
            if (TabName(t) == L"display")
                y += 16;
            const RECT r{ g_settingsTabs.left, y, g_settingsTabs.right, y + tabH };
            const bool on = t == g_tab, hot = PtInRect(&r, g_mouse) != 0;
            if (on || hot)
                FillBox(dc, r, 12, on ? kRaised : kSurface, 255);
            SelectObject(dc, on ? g_font.tab : g_font.row);
            PlainText(dc, HeaderText(TabName(t)), RECT{ r.left + 16, r.top, r.right - 8, r.bottom }, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS,
                      on ? kCream : hot ? kCream : kSoft);
            g_tabRects.push_back({ t, r });
            y += tabH;
        }
        const int half = (g_settingsTabs.right - g_settingsTabs.left - 8) / 2;
        for (const bool after : { false, true })
        {
            const int x = after ? g_settingsTabs.right - half : g_settingsTabs.left;
            const RECT r{ x, g_settingsTabs.bottom - 36, x + half, g_settingsTabs.bottom };
            FillBox(dc, r, 12, PtInRect(&r, g_mouse) ? kRaised : kSurface, 255);
            SelectObject(dc, g_font.tiny);
            PlainText(dc, ShoulderLabel(after), r, DT_CENTER | DT_VCENTER | DT_SINGLELINE, kSoft);
            g_tabRects.push_back({ after ? kTabAfter : kTabBefore, r });
        }
        // The rows' card, as tall as they are.
        const int shown = std::min(static_cast<int>(g_rows.size()), VisibleRows());
        FillBox(dc, RECT{ g_list.left, g_list.top - 6, g_list.right, g_list.top + shown * kRowH + 6 }, 16, kSurface, 255);
        const int saved = SaveDC(dc);
        IntersectClipRect(dc, g_list.left, g_list.top, g_list.right, g_list.bottom);
        const int last = std::min(static_cast<int>(g_rows.size()), g_scroll + VisibleRows() + 1);
        for (int i = g_scroll; i < last; ++i)
        {
            const Row& row = g_rows[i];
            const RECT r = RowRect(i);
            if (row.kind == RowKind::Header)
            {
                SelectObject(dc, g_font.tab);
                ShadowText(dc, RowLabel(row), RECT{ r.left + 2, r.top + 6, r.right, r.bottom }, DT_LEFT | DT_BOTTOM | DT_SINGLELINE, kWhite);
                continue;
            }
            const bool sel = i == g_rowFocus;
            if (sel)
                FillBox(dc, RECT{ r.left + 6, r.top, r.right - 6, r.bottom }, 11, kCream, 255);
            if (!sel && i + 1 != g_rowFocus && i + 1 < last && r.bottom < g_list.bottom)
                FillBox(dc, RECT{ r.left + 20, r.bottom - 1, r.right - 20, r.bottom }, 0, kHair, 255);
            const COLORREF text = sel ? kInk : kCream;
            const COLORREF faint = sel ? RGB(122, 98, 76) : RGB(112, 102, 90);   // the arrows
            SelectObject(dc, g_font.row);
            const RECT v = ValueRect(r);
            RECT lr{ r.left + 20, r.top, v.left - 10, r.bottom };
            if (!IsToggle(row) && row.kind != RowKind::EmuUpdate && row.kind != RowKind::GameFolder && row.kind != RowKind::Music)
                lr.right = std::max<LONG>(lr.right, v.right - 48 - 24 - TextWidth(dc, g_font.row, RowValue(row)));   // a long name takes the room its value leaves
            if (IsToggle(row))
                lr.right = v.right - 64;   // the switch is small
            SelectObject(dc, g_font.row);
            if (sel)
                PlainText(dc, RowLabel(row), lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, text);
            else
                ShadowText(dc, RowLabel(row), lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, text);
            const int cy = (r.top + r.bottom) / 2;
            // Where a value may start: never over the label, whatever its language.
            const LONG valueLeft = std::clamp<LONG>(lr.left + TextWidth(dc, g_font.row, RowLabel(row)) + 16, r.left + 150, v.right - 150);
            const auto Chevron = [&](const RECT& at, bool next, COLORREF c)
            {
                SelectObject(dc, g_font.row);
                const RECT box = RECT{ at.right - 16, at.top, at.right, at.bottom };
                PlainText(dc, next ? L"\x203A" : L"\x2039", box, DT_RIGHT | DT_VCENTER | DT_SINGLELINE, c);
            };
            if (row.kind == RowKind::Music)
            {
                // A slider: the bar, then the number.
                const RECT b = MusicBar(r);
                const int at = b.left + (b.right - b.left) * g_music / 100;
                FillBox(dc, b, 3, sel ? RGB(204, 190, 170) : RGB(74, 65, 55), 255);
                if (at > b.left + 6)
                    FillBox(dc, RECT{ b.left, b.top, at, b.bottom }, 3, sel ? RGB(184, 118, 52) : kGold, 255);
                FillBox(dc, RECT{ at - 8, cy - 8, at + 8, cy + 8 }, 8, sel ? kInk : kCream, 255);
                SelectObject(dc, g_font.row);
                PlainText(dc, std::to_wstring(g_music), RECT{ v.right - 48, r.top, v.right, r.bottom }, DT_RIGHT | DT_VCENTER | DT_SINGLELINE, text);
            }
            else if (IsToggle(row))
            {
                const bool on = RowValue(row) == T(L"On", L"Activé");
                SelectObject(dc, g_font.row);
                DrawToggle(dc, v.right, cy, on, sel);
            }
            else if (row.kind == RowKind::EmuUpdate || row.kind == RowKind::Diagnosis)
            {
                SelectObject(dc, g_font.row);
                PlainText(dc, row.kind == RowKind::Diagnosis ? diagrun::Value() : EmuValue(row.option), RECT{ valueLeft, r.top, v.right - 24, r.bottom },
                          DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, sel ? text : kSoft);
                Chevron(v, true, faint);
            }
            else if (row.kind == RowKind::GameFolder)
            {
                SelectObject(dc, g_font.row);
                PlainText(dc, GameFolderText(), RECT{ valueLeft, r.top, v.right - 24, r.bottom },
                          DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS, sel ? text : kSoft);
                Chevron(v, true, faint);
            }
            else if (RowHasValue(row))
            {
                // The value and the two arrows.
                SelectObject(dc, g_font.row);
                Chevron(RECT{ v.left, v.top, v.right - 24, v.bottom }, false, faint);
                Chevron(v, true, faint);
                PlainText(dc, RowValue(row), RECT{ valueLeft, r.top, v.right - 48, r.bottom }, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS,
                          sel ? kInk : kSoft);
            }
            else
                Chevron(v, true, faint);
        }
        RestoreDC(dc, saved);
        // Vertical scroll bar: only when the tab's rows do not all fit, as tall as the rows shown.
        if (static_cast<int>(g_rows.size()) > VisibleRows())
        {
            FillBox(dc, g_track, 2.0f, kSurface, 255);
            FillBox(dc, ThumbRect(), 2.0f, RGB(112, 102, 90), 255);
        }
        // Description on the right: its name, then the text.
        const Row& focus = g_rows[g_rowFocus];
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, g_font.big);
        RECT title{ g_info.left, g_info.top + 12, g_info.right, g_info.top + 80 }, size = title;
        DrawTextW(dc, RowLabel(focus).c_str(), -1, &size, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
        SetTextColor(dc, kCream);
        DrawTextW(dc, RowLabel(focus).c_str(), -1, &title, DT_LEFT | DT_WORDBREAK);
        std::wstring about = RowDescription(focus);
        if (focus.kind == RowKind::Option)
        {
            std::wstring values;
            for (const std::wstring& one : g_options[focus.option].values)
                values += (values.empty() ? L"" : L", ") + ShowValue(one);
            about += (about.empty() ? L"" : L"\n\n") + std::wstring(T(L"Choices: ", L"Choix : ")) + values + L".";
        }
        RECT text{ g_info.left, size.bottom + 12, g_info.right, g_info.bottom };
        // A long text in smaller letters, then cut with "..." rather than run out of its column.
        for (HFONT f : { g_font.normal, g_font.tiny })
        {
            SelectObject(dc, f);
            RECT need{ text.left, 0, text.right, 0 };
            DrawTextW(dc, about.c_str(), -1, &need, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
            if (need.bottom <= text.bottom - text.top)
                break;
        }
        SetTextColor(dc, kSoft);
        DrawTextW(dc, about.c_str(), -1, &text, DT_LEFT | DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS);
    }

    // What the launcher does, a line each.
    void LayerLog(const std::wstring& text)
    {
        std::error_code ec;
        fs::create_directories(g_content / L"logs", ec);
        std::ofstream out(g_content / L"logs" / L"Hleb-Launcher.log", std::ios::app);
        SYSTEMTIME t;
        GetLocalTime(&t);
        char stamp[32];
        sprintf_s(stamp, "%02u:%02u:%02u ", t.wHour, t.wMinute, t.wSecond);
        out << stamp << Narrow(text) << "\n";
    }

    // "v1.2.10" -> 1, 2, 10: versions compared as numbers.
    std::vector<int> VersionParts(const std::wstring& v)
    {
        std::vector<int> parts;
        int n = -1;
        for (wchar_t c : v)
            if (iswdigit(c))
                n = (n < 0 ? 0 : n * 10) + (c - L'0');
            else if (n >= 0)
            {
                parts.push_back(n);
                n = -1;
            }
        if (n >= 0)
            parts.push_back(n);
        return parts;
    }

    // --- Main menu ----------------------------------------------------------
    enum class Screen { Menu, Settings, Servers };

    Screen g_screen = Screen::Menu;
    RECT g_tiles[4]{};   // 0 Play, 2 Servers, 3 Settings (1 unused)
    Anim g_tileAnim[4];
    int g_tileFocus = 0, g_rightFocus = 3;

#include "notice_view.inc"


    std::wstring TileLabel(int i)
    {
        switch (i)
        {
        case 0: return g_hasSave ? T(L"Continue", L"Continuer") : T(L"New game", L"Nouvelle partie");
        case 2: return T(L"Servers", L"Serveurs");
        default: return T(L"Settings", L"Paramètres");
        }
    }

    std::wstring TileSub(int i)
    {
        return i == 2 ? T(L"Play with others on AmericasM", L"Jouez à plusieurs sur AmericasM")
             : i == 3 ? T(L"Graphics, controls, saves", L"Graphismes, contrôles, sauvegardes") : L"";
    }

    // The menu: the big gold card (play) and two quiet ones (Servers; Settings, with what is set now).
    // The one chosen has a cream ring around it; nothing is lit, blurred or shaded.
    void PaintMenu(HDC dc)
    {
        const auto card = [&](int i, COLORREF fill, COLORREF label, COLORREF under, HFONT font, const std::wstring& sub)
        {
            const Anim& a = g_tileAnim[i];
            const int in = static_cast<int>(a.press * 3.0f + 0.5f);
            const RECT r{ g_tiles[i].left + in, g_tiles[i].top + in, g_tiles[i].right - in, g_tiles[i].bottom - in };
            if (a.hover > 0.01f)
                BoxOutline(dc, RECT{ r.left - 7, r.top - 7, r.right + 7, r.bottom + 7 }, 27, kCream, static_cast<BYTE>(255 * a.hover), 3);
            FillBox(dc, r, 20, fill, 255);
            SelectObject(dc, g_font.normal);
            PlainText(dc, sub, RECT{ r.left + 32, r.bottom - 56, r.right - 32, r.bottom - 28 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, under);
            SelectObject(dc, font);
            PlainText(dc, TileLabel(i), RECT{ r.left + 32, r.top, r.right - 32, r.bottom - 60 }, DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_END_ELLIPSIS, label);
            return r;
        };
        const RECT big = card(0, kGold, kInk, RGB(96, 62, 34), g_font.tile,
                              g_hasSave ? T(L"Pick up where you left off.", L"Reprenez là où vous vous êtes arrêté.")
                                        : T(L"Start a new story.", L"Commence une nouvelle histoire."));
        if (g_loafDark)
        {
            const int w = 432, h = g_loafDark.h * w / g_loafDark.w;
            const int x = (big.left + big.right - w) / 2, y = big.top + 56;
            DrawAlpha(dc, RECT{ x, y, x + w, y + h }, g_loafDark);
        }
        card(2, kSurface, kCream, kDim, g_font.play, TileSub(2));
        const RECT set = card(3, kSurface, kCream, kDim, g_font.play, TileSub(3));
        // What Play uses now.
        const std::pair<const wchar_t*, std::wstring> facts[] = {
            { T(L"Emulator", L"Émulateur"), RowValue(Row{ RowKind::Runtime }) },
            { T(L"Graphics", L"Graphismes"), g_auto ? std::wstring(T(L"Set by Hleb", L"Choisis par Hleb")) : std::wstring(T(L"Set by you", L"Choisis par vous")) },
            { T(L"Save game", L"Sauvegarde"), RowValue(Row{ RowKind::SaveSlot }) },
        };
        int y = set.top + 24;
        for (const auto& [name, value] : facts)
        {
            SelectObject(dc, g_font.tiny);
            PlainText(dc, name, RECT{ set.left + 32, y, set.right - 32, y + 20 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, kDim);
            SelectObject(dc, g_font.row);
            PlainText(dc, value.empty() ? T(L"None found", L"Aucun trouvé") : value, RECT{ set.left + 32, y + 20, set.right - 32, y + 48 },
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, kCream);
            y += 64;
        }
    }

#include "servers.inc"

    // --- Layout (the window is a fixed 1200 x 675, scaled as the screen is) -----------------------------------------
    void Layout()
    {
        g_tiles[0] = { kMargin48, 112, 776, 584 };
        g_tiles[2] = { 800, 112, kWidth - kMargin48, 236 };
        g_tiles[3] = { 800, 260, kWidth - kMargin48, 584 };
        // Settings, three columns between the margins: the sections, their rows, what the chosen row does.
        g_settingsTabs = { kMargin48, 112, 248, 584 };
        g_list = { 272, 118, 800, 118 + 10 * kRowH };
        g_track = { 806, 118, 810, 118 + 10 * kRowH };
        g_info = { 840, 112, kWidth - kMargin48, 584 };
        // Servers: the same, with the list where the sections are too.
        g_serverList = { kMargin48, g_list.top, g_list.right, g_list.bottom };
        g_serverJoin = { g_info.left, g_info.bottom - 56, g_info.right, g_info.bottom };
    }

    void ShowScreen(HWND hwnd, Screen s);

    void AfterLaunch(HWND hwnd);

    // The whole window drawn into target (the window's DC, or a bitmap for --snapshot).
    void Render(HWND, HDC target, const RECT& window)
    {
        HDC dc = CreateCompatibleDC(target);
        HBITMAP frame = CreateCompatibleBitmap(target, window.right, window.bottom);
        HGDIOBJ oldFrame = SelectObject(dc, frame);
        DrawBackground(dc, window);
        ScaleDc(dc, g_scale);
        const RECT client{ 0, 0, kWidth, kHeight };
        SetBkMode(dc, TRANSPARENT);
        // Hleb's mark: on the left over the menu, on the right facing a page's title.
        const int tw = TextWidth(dc, g_font.logo, L"hleb"), iw = 52, ih = g_loaf ? g_loaf.h * iw / g_loaf.w : 0;
        const int x = g_screen == Screen::Menu ? kMargin48 : client.right - kMargin48 - tw - 12 - iw;
        if (g_loaf)
            DrawAlpha(dc, RECT{ x, 64 - ih / 2, x + iw, 64 - ih / 2 + ih }, g_loaf);
        SelectObject(dc, g_font.logo);
        PlainText(dc, L"hleb", RECT{ x + iw + 12, 36, x + iw + 16 + tw, 88 }, DT_LEFT | DT_VCENTER | DT_SINGLELINE, kCream);
        switch (g_screen)
        {
        case Screen::Menu:
            PaintMenu(dc);
            if (!NoticeOpen())
                DrawHints(dc, client, T(L"Select", L"Choisir"), T(L"Quit", L"Quitter"));
            break;
        case Screen::Settings:
            PaintSettings(dc);
            if (!NoticeOpen())
                DrawHints(dc, client, nullptr, T(L"Back", L"Retour"));
            break;
        case Screen::Servers:
            if (const wchar_t* ok = PaintServers(dc); !NoticeOpen())
                DrawHints(dc, client, ok, T(L"Back", L"Retour"));
            break;
        }
        if (NoticeOpen())
            PaintNotice(dc, client);
        if (g_scale != 1)
            ModifyWorldTransform(dc, nullptr, MWT_IDENTITY);
        BitBlt(target, 0, 0, window.right, window.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, oldFrame);
        DeleteObject(frame);
        DeleteDC(dc);
    }

    void Paint(HWND hwnd)
    {
        PAINTSTRUCT ps;
        HDC target = BeginPaint(hwnd, &ps);
        RECT window;
        GetClientRect(hwnd, &window);
        Render(hwnd, target, window);
        EndPaint(hwnd, &ps);
    }

    // --snapshot <folder>: each screen drawn to <folder>\<name>.png, then the program ends (no window
    // shown). For checking the look without clicking through the menus (DEV-INSTALL.bat runs it).
    bool SavePng(HBITMAP bmp, int w, int h, const fs::path& file)
    {
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IWICBitmap> bitmap;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
            FAILED(wic->CreateBitmapFromHBITMAP(bmp, nullptr, WICBitmapIgnoreAlpha, &bitmap)) || FAILED(wic->CreateStream(&stream)) ||
            FAILED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) ||
            FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) || FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
            FAILED(encoder->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) || FAILED(frame->SetSize(w, h)))
            return false;
        WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
        frame->SetPixelFormat(&format);
        return SUCCEEDED(frame->WriteSource(bitmap.Get(), nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    }

    void Snap(HWND hwnd, const fs::path& dir, const wchar_t* name)
    {
        RECT window{};
        GetClientRect(hwnd, &window);
        Layout();
        HDC screen = GetDC(nullptr);
        HDC mem = CreateCompatibleDC(screen);
        HBITMAP bmp = CreateCompatibleBitmap(screen, window.right, window.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        Render(hwnd, mem, window);
        SelectObject(mem, old);
        SavePng(bmp, window.right, window.bottom, dir / (std::wstring(name) + L".png"));
        DeleteObject(bmp);
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
    }

    void ShowScreen(HWND hwnd, Screen s);

    void Snapshots(HWND hwnd, const fs::path& dir)
    {
        std::error_code ec;
        fs::create_directories(dir, ec);
        auto settle = [](Anim* a, int n, int hot) {
            for (int i = 0; i < n; ++i)
            {
                a[i] = Anim{};
                a[i].hover = i == hot ? 1.0f : 0.0f;
            }
        };
        g_screen = Screen::Menu;
        for (int focus : { 0, 2, 3 })
        {
            g_tileFocus = focus;
            settle(g_tileAnim, 4, focus);
            Snap(hwnd, dir, focus == 0 ? L"menu" : focus == 2 ? L"menu-servers" : L"menu-settings");
        }
        ShowScreen(hwnd, Screen::Settings);
        if (g_rows.size() > 3)
        {
            g_rowFocus = 0;
            for (std::size_t i = 0; i < g_rowAnim.size(); ++i)
                g_rowAnim[i].hover = static_cast<int>(i) == g_rowFocus ? 1.0f : 0.0f;
        }
        Snap(hwnd, dir, L"settings");
        for (int t = 0; t < TabCount(); ++t)
                {
                    ShowTab(t);
                    for (std::size_t i = 0; i < g_rowAnim.size(); ++i)
                        g_rowAnim[i].hover = static_cast<int>(i) == g_rowFocus ? 1.0f : 0.0f;
                    Snap(hwnd, dir, (L"settings-" + TabName(t)).c_str());
                }
        // Servers on a made-up list: AmericasM installed, not installed, and no answer.
        g_screen = Screen::Servers;
        {
            const std::string id = "cta:00000000000000000000000000000000";
            g_servers = { { id, L"A busy server", L"What the people who run it wrote about it.", L"freeroam, en", 64, 64, false },
                          { id, L"A server with a whitelist and a name that is a good deal longer than its row has room for, as some are", L"", L"rp, de", 12, 32, true },
                          { id, L"An empty server", L"", L"", 0, 16, false } };
        }
        g_serversState = ServersState::Ready;
        for (const auto& [name, installed, focus] : { std::tuple{ L"servers", true, 0 }, std::tuple{ L"servers-get", false, 1 } })
        {
            g_hasAmericasM = installed;
            FocusServer(focus);
            Snap(hwnd, dir, name);
        }
        g_servers.clear();
        g_serversState = ServersState::Failed;
        FocusServer(0);
        Snap(hwnd, dir, L"servers-failed");
        g_serversState = ServersState::Unknown;
        g_screen = Screen::Menu;
        for (const auto& [name, notice] : notices::All())
        {
            g_notice = NoticeView{};
            g_notice.n = &notice;
            Snap(hwnd, dir, (std::wstring(L"notice-") + name).c_str());
            g_notice.n = nullptr;
        }
        // The loading cover in each stage.
        struct Cover { const wchar_t* name; long long left, turning; bool pipelines, busy; double share; };
        for (const Cover& v : { Cover{ L"cover-1-compiling", 40101, 0, false, false, 0.18 }, Cover{ L"cover-2-translating", 0, 1204, true, true, 1.0 },
                                Cover{ L"cover-3-starting", 0, 0, true, false, 1.0 } })
        {
            g_splash = {};
            g_splash.left = v.left;
            g_splash.cacheDone = v.pipelines;
            g_splash.progress = g_splash.shownProgress = v.share;
            g_splash.turningNow = v.busy;
            g_splash.turning = v.turning;
            g_splash.turningOf = 5000;
            const RECT c{ 0, 0, 1280, 720 };
            HDC screen = GetDC(nullptr);
            HDC mem = CreateCompatibleDC(screen);
            HBITMAP bmp = CreateCompatibleBitmap(screen, c.right, c.bottom);
            HGDIOBJ old = SelectObject(mem, bmp);
            HBRUSH ground = CreateSolidBrush(kGround);
            FillRect(mem, &c, ground);
            DeleteObject(ground);
            SetBkMode(mem, TRANSPARENT);
            DrawCover(mem, c);
            SelectObject(mem, old);
            SavePng(bmp, c.right, c.bottom, dir / (std::wstring(v.name) + L".png"));
            DeleteObject(bmp);
            DeleteDC(mem);
            ReleaseDC(nullptr, screen);
        }
        g_splash = {};
    }

    // --- Actions ---------------------------------------------------------------------------
    // Settings > Advanced: Content\mods in the Explorer (made when missing).
    // Settings > Game and Save game: the rows that do something when chosen.
    bool IsGameRow(RowKind k) { return k == RowKind::GameFolder || k == RowKind::GameSearch || k == RowKind::SavesFolder || k == RowKind::RuntimesFolder || k == RowKind::LogCopy || k == RowKind::LogReport || k == RowKind::LogSessions || k == RowKind::LogsFolder || k == RowKind::Diagnosis; }
    void GameRowAction(HWND hwnd, RowKind k)
    {
        if (k == RowKind::GameFolder)
        {
            bool picked = false;
            if (AskForGameDir(hwnd, &picked))
                g_status = T(L"Game folder set.", L"Dossier du jeu enregistré.");
            else if (picked && Ask(notices::WrongFolder()) == 0)
                return GameRowAction(hwnd, k);
        }
        else if (k == RowKind::GameSearch)
            g_status = SearchGameAgain() ? T(L"Looking for the game on this PC...", L"Recherche du jeu sur ce PC...")
                                         : T(L"Already looking for the game, one moment...", L"Recherche du jeu déjà en cours, un instant...");
        else if (k == RowKind::LogCopy)
            g_status = CopyLogs() ? T(L"Logs copied. Paste them in a chat or a message (Ctrl+V).", L"Journaux copiés. Collez-les dans une discussion ou un message (Ctrl+V).")
                                  : T(L"The logs couldn't be copied. Try again, or save a report.", L"Les journaux n'ont pas pu être copiés. Réessayez, ou enregistrez un rapport.");
        else if (k == RowKind::LogReport)
        {
            const fs::path zip = SaveReport();
            if (zip.empty())
                Ask(notices::ReportNotSaved());
            else
                g_status = T(L"Saved: ", L"Enregistré : ") + zip.filename().wstring();
            if (!zip.empty())
                ShellExecuteW(hwnd, nullptr, L"explorer.exe", (L"/select,\"" + zip.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
        }
        else if (k == RowKind::LogSessions)
            ShellExecuteW(hwnd, L"open", SessionsFile().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        else if (k == RowKind::SavesFolder || k == RowKind::RuntimesFolder || k == RowKind::LogsFolder || k == RowKind::Diagnosis)
        {
            const fs::path dir = k == RowKind::SavesFolder ? SavesDir() : k == RowKind::LogsFolder ? LogsDir() : k == RowKind::Diagnosis ? diagrun::Dir() : g_content / L"runtimes";
            std::error_code ec;
            fs::create_directories(dir, ec);
            ShellExecuteW(hwnd, L"explore", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    // After a launch: the window goes, a cover hides the emulator's loading.
    void AfterLaunch(HWND hwnd)
    {
        ShowWindow(hwnd, SW_HIDE);
        ShowSplash();
    }

    void Play(HWND hwnd)
    {
        if (g_iniDirty)
            SaveSettingsIni();
        AllowSetForegroundWindow(ASFW_ANY);
        if (Launch())
        {
            AfterLaunch(hwnd);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void ShowScreen(HWND hwnd, Screen s)
    {
        g_screen = s;
        g_status.clear();
        if (s == Screen::Settings)
        {
            ReadPrefs();
            LoadSettingsIni();
            BuildRows();
        }
        else if (s == Screen::Servers)
            OpenServers();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void ActivateTile(HWND hwnd, int i)
    {
        switch (i)
        {
        case 0: Play(hwnd); break;
        case 2: ShowScreen(hwnd, Screen::Servers); break;
        default: ShowScreen(hwnd, Screen::Settings); break;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void OnAct(HWND hwnd, Act act)
    {
        if (act == Act::None)
            return;
        if (NoticeOpen())
        {
            NoticeAct(act);
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        // Settings: LB / RB (PgUp / PgDn) go from one section's tab to the next.
        if (g_screen == Screen::Settings && (act == Act::PrevTab || act == Act::NextTab))
        {
            JumpSection(act == Act::PrevTab ? -1 : 1);
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        if (g_screen != Screen::Servers && (act == Act::PrevTab || act == Act::NextTab))
        {
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        switch (g_screen)
        {
        case Screen::Menu:
            if (act == Act::Left && g_tileFocus != 0)
                g_tileFocus = 0;
            else if (act == Act::Right && g_tileFocus == 0)
                g_tileFocus = g_rightFocus;
            else if ((act == Act::Up || act == Act::Down) && g_tileFocus != 0)
                g_tileFocus = g_rightFocus = act == Act::Up ? 2 : 3;
            else if (act == Act::Ok)
                ActivateTile(hwnd, g_tileFocus);
            else if (act == Act::Back)
                PostMessageW(hwnd, WM_CLOSE, 0, 0);   // as the window's X: it asks first while an emulator installs
            break;
        case Screen::Settings:
            if (act == Act::Up || act == Act::Down)
                MoveRowFocus(act == Act::Up ? -1 : 1);
            else if ((act == Act::Left || act == Act::Right) && RowHasValue(g_rows[g_rowFocus]))
                ChangeRow(hwnd, g_rows[g_rowFocus], act == Act::Left ? -1 : 1);
            else if (act == Act::Ok && g_rows[g_rowFocus].kind == RowKind::EmuUpdate)
            {
                EmuRowAction(g_rows[g_rowFocus].option);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            else if (act == Act::Ok && IsGameRow(g_rows[g_rowFocus].kind))
                GameRowAction(hwnd, g_rows[g_rowFocus].kind);
            else if (act == Act::Ok && RowHasValue(g_rows[g_rowFocus]))
                ChangeRow(hwnd, g_rows[g_rowFocus], 1);
            if (act == Act::Back)
            {
                if (g_iniDirty)
                    SaveSettingsIni();
                g_screen = Screen::Menu;
                g_tileFocus = 3;
            }
            break;
        case Screen::Servers:
            if (act == Act::Back)
            {
                g_status.clear();
                g_screen = Screen::Menu;
                g_tileFocus = 2;
            }
            else
                ServerAct(hwnd, act);
            break;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    // Mouse: what is under the point, as a focus.
    void HoverAt(POINT pt)
    {
        switch (g_screen)
        {
        case Screen::Menu:
            for (int i = 0; i < 4; ++i)
                if (PtInRect(&g_tiles[i], pt))
                {
                    g_tileFocus = i;
                    if (i)
                        g_rightFocus = i;
                }
            break;
        case Screen::Settings:
            if (const int i = RowAt(pt); i >= 0)
                g_rowFocus = i;
            break;
        default:
            break;
        }
    }

    bool OverSomething(POINT pt)
    {
        if (PtInRect(&g_hint[0], pt) || PtInRect(&g_hint[1], pt))
            return true;
        switch (g_screen)
        {
        case Screen::Menu:
            for (const RECT& r : g_tiles)
                if (PtInRect(&r, pt))
                    return true;
            return false;
        case Screen::Settings:
            for (const auto& [header, r] : g_tabRects)
                if (PtInRect(&r, pt))
                    return true;
            return RowAt(pt) >= 0 || PtInRect(&g_track, pt);
        case Screen::Servers:
            return OverServers(pt);
        default:
            return false;
        }
    }

    void ScrollTo(int y)
    {
        const RECT thumb = ThumbRect();
        const int span = (g_track.bottom - g_track.top) - (thumb.bottom - thumb.top);
        if (span > 0)
            g_scroll = std::clamp(static_cast<int>((y - g_track.top - (thumb.bottom - thumb.top) / 2) * MaxScroll() / span), 0, MaxScroll());
    }

#include "debug_overlay.inc"

    // Waits for the game to end. Debug mode's log window, the only one left then, stays alive meanwhile.
    void FollowGame(HANDLE game)
    {
        for (;;)
        {
            const DWORD woke = MsgWaitForMultipleObjects(1, &game, FALSE, g_debug ? 250 : INFINITE, QS_ALLINPUT);
            if (woke == WAIT_FAILED)
                WaitForSingleObject(game, INFINITE);
            if (woke == WAIT_FAILED || woke == WAIT_OBJECT_0)
                break;
            for (MSG msg; PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE);)
                DispatchMessageW(&msg);
            if (g_debug)
                debugview::Tick();
        }
        debugview::Hide();
    }

    // Settings > Emulator, on one emulator's own row (its update row) when given. Without the window: Hleb is
    // started again, on that page.
    void ShowEmulators(std::size_t row)
    {
        if (!g_main)
        {
            wchar_t exe[MAX_PATH]{};
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            const std::wstring args = row < kEmuCount ? std::wstring(L"--get-emulator ") + kEmuSources[row].prefix : L"--screen settings";
            ShellExecuteW(nullptr, L"open", exe, args.c_str(), nullptr, SW_SHOWNORMAL);
            return;
        }
        ShowScreen(g_main, Screen::Settings);
        for (int t = 0; t < TabCount(); ++t)
            if (TabName(t) == L"emulator")
                ShowTab(t);
        for (int i = 0; i < static_cast<int>(g_rows.size()); ++i)
            if (g_rows[i].kind == RowKind::EmuUpdate && g_rows[i].option == row)
                g_rowFocus = i;
        InvalidateRect(g_main, nullptr, FALSE);
    }

    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (NoticeOpen() && NoticeMessage(hwnd, msg, wp, lp))
            return msg == WM_SETCURSOR ? TRUE : 0;
        switch (msg)
        {
        case WM_DPICHANGED:
        {
            // Another scale chosen in Windows, or the window dragged to a screen with another one.
            const auto* to = reinterpret_cast<const RECT*>(lp);
            const POINT at{ to->left, to->top };
            FitWindow(hwnd, kWidth, kHeight, HIWORD(wp), &at);
            return 0;
        }
        case WM_CREATE:
        {
            g_main = hwnd;
            Layout();
            SetTimer(hwnd, kAnimTimer, 16, nullptr);
            SetTimer(hwnd, debugview::kTimer, 250, nullptr);   // debug mode: the log window over the game
            return 0;
        }
        case WM_SETCURSOR:
        {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            pt = ToUnits(pt);
            if (LOWORD(lp) == HTCLIENT && OverSomething(pt))
            {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;
        }
        case WM_MOUSEMOVE:
        {
            const POINT pt = ToUnits({ static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) });
            // Windows also sends this with the mouse still; only a real move counts as using it.
            static POINT lastMouse{ -1, -1 };
            if (lastMouse.x >= 0 && std::abs(pt.x - lastMouse.x) + std::abs(pt.y - lastMouse.y) > 2)
                UsingPad(hwnd, false);
            lastMouse = pt;
            g_mouse = pt;
            if (g_dragMusic)
            {
                SetMusicAt(pt.x);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            if (g_dragThumb)
                g_screen == Screen::Servers ? ScrollServersTo(pt.y) : ScrollTo(pt.y);
            else
                HoverAt(pt);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEWHEEL:
            if (g_screen == Screen::Settings)
            {
                g_scroll = std::clamp(g_scroll - GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA * 3, 0, MaxScroll());
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            else if (g_screen == Screen::Servers)
            {
                g_serverScroll = std::clamp(g_serverScroll - GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA * 3, 0, ServerMaxScroll());
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN:
        {
            const POINT pt = ToUnits({ static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) });
            SetCapture(hwnd);
            UsingPad(hwnd, false);
            if (g_screen == Screen::Settings)
                if (const int i = RowAt(pt); i >= 0 && g_rows[i].kind == RowKind::Music && pt.x >= MusicBar(RowRect(i)).left - 12)
                {
                    // The volume: press on the bar, drag.
                    g_rowFocus = i;
                    g_dragMusic = true;
                    SetMusicAt(pt.x);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            if (g_screen == Screen::Settings && PtInRect(&g_track, pt))
            {
                g_dragThumb = true;
                ScrollTo(pt.y);
                return 0;
            }
            if (g_screen == Screen::Servers && ServerMaxScroll() > 0 && PtInRect(&g_track, pt))
            {
                g_dragThumb = true;
                ScrollServersTo(pt.y);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            HoverAt(pt);
            if (g_screen == Screen::Menu)
                for (int i = 0; i < 4; ++i)
                    g_tileAnim[i].down = PtInRect(&g_tiles[i], pt) != 0;
            return 0;
        }
        case WM_LBUTTONUP:
        {
            const POINT pt = ToUnits({ static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp)) });
            ReleaseCapture();
            if (g_dragMusic)
            {
                g_dragMusic = false;
                WritePrefs();
                return 0;
            }
            if (g_dragThumb)
            {
                g_dragThumb = false;
                return 0;
            }
            // The hint pills: Back / Select.
            if (PtInRect(&g_hint[0], pt) || PtInRect(&g_hint[1], pt))
            {
                for (Anim& a : g_tileAnim)
                    a.down = false;
                OnAct(hwnd, PtInRect(&g_hint[0], pt) ? Act::Back : Act::Ok);
                return 0;
            }
            switch (g_screen)
            {
            case Screen::Menu:
                for (int i = 0; i < 4; ++i)
                    if (g_tileAnim[i].down)
                    {
                        g_tileAnim[i].down = false;
                        if (PtInRect(&g_tiles[i], pt))
                            ActivateTile(hwnd, i);
                    }
                break;
            case Screen::Settings:
                for (const auto& [header, r] : g_tabRects)
                    if (PtInRect(&r, pt))
                    {
                        GoToSection(header);
                        break;
                    }
                if (const int i = RowAt(pt); i >= 0)
                {
                    g_rowFocus = i;
                    const Row row = g_rows[i];   // a copy: a notice may open and the rows change under it
                    const RECT v = ValueRect(RowRect(i));
                    if (row.kind == RowKind::EmuUpdate)
                    {
                        EmuRowAction(row.option);
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                    else if (IsGameRow(row.kind))
                        GameRowAction(hwnd, row.kind);
                    else if (RowHasValue(row))
                        ChangeRow(hwnd, row, pt.x >= v.right - 46 && pt.x < v.right - 20 ? -1 : 1);   // on the left arrow: back
                }
                break;
            case Screen::Servers:
                ServerClick(hwnd, pt);
                break;
            default:
                break;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_RBUTTONUP:   // right click: back (not on the main menu, where back quits)
            if (g_screen != Screen::Menu)
                OnAct(hwnd, Act::Back);
            return 0;
        case WM_XBUTTONUP:   // the mouse's back button
            if (GET_XBUTTON_WPARAM(wp) == XBUTTON1 && g_screen != Screen::Menu)
                OnAct(hwnd, Act::Back);
            return TRUE;
        case WM_MOUSELEAVE:
            g_mouse = { -1, -1 };
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_KEYDOWN:
            UsingPad(hwnd, false);
            if (g_screen == Screen::Servers && !NoticeOpen() && (wp == VK_F5 || wp == VK_PRIOR || wp == VK_NEXT || wp == VK_HOME || wp == VK_END))
            {
                if (wp == VK_F5)
                    LoadServers();
                else
                    FocusServer(wp == VK_HOME ? 0 : wp == VK_END ? ServerCount() : static_cast<int>(g_serverFocus) + (wp == VK_PRIOR ? -ServerRows() : ServerRows()));
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (wp == VK_TAB)
                wp = (GetKeyState(VK_SHIFT) & 0x8000) ? VK_UP : VK_DOWN;
            else if (wp == VK_SPACE)
                wp = VK_RETURN;
            else if (wp == VK_BACK && g_screen != Screen::Menu)
                wp = VK_ESCAPE;
            OnAct(hwnd, KeyAct(wp));
            return 0;
        case kServersChanged:
            ServersArrived();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case kEmuChanged:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case kEmuInstalled:
            EmuInstalledHere(lp);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_TIMER:
            if (wp == kAnimTimer)
            {
                if (IsWindowVisible(hwnd))
                {
                    const Act padAct = PollPad();
                    if (padAct != Act::None)
                        UsingPad(hwnd, true);
                    OnAct(hwnd, padAct);
                    static std::uint64_t lastDetect = 0;
                    if (GetTickCount64() - lastDetect > 2000)
                    {
                        lastDetect = GetTickCount64();
                        const Pad p = ShownPad();
                        if (p != g_pad)
                        {
                            g_pad = p;
                            InvalidateRect(hwnd, nullptr, FALSE);
                        }
                    }
                }
                bool moved = false;
                for (int i = 0; i < 4; ++i)
                {
                    g_tileAnim[i].hot = g_screen == Screen::Menu && g_tileFocus == i;
                    moved = StepAnim(g_tileAnim[i], 0.016f) || moved;
                }
                for (std::size_t i = 0; i < g_rowAnim.size(); ++i)
                {
                    g_rowAnim[i].hot = g_screen == Screen::Settings && g_rowFocus == static_cast<int>(i);
                    moved = StepAnim(g_rowAnim[i], 0.016f) || moved;
                }
                if (moved)
                    InvalidateRect(hwnd, nullptr, FALSE);
                if (!NoticeOpen() && IsWindowVisible(hwnd))
                {
                    EmuFollowUp(hwnd);
                    SearchFollowUp();
                }
                return 0;
            }
            if (wp == debugview::kTimer)
            {
                debugview::Tick();
                return 0;
            }
            if (wp == kSaveTimer)
            {
                KillTimer(hwnd, kSaveTimer);
                if (g_iniDirty)
                {
                    bool saved = SaveSettingsIni();
                    while (!saved && Ask(notices::SettingsNotSaved()) == 0)
                        saved = SaveSettingsIni();
                    if (saved && g_status != AutoOffText())   // that message stays
                        g_status = T(L"Saved automatically.", L"Enregistré automatiquement.");
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_PAINT:
            Paint(hwnd);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_CLOSE:
            if (g_emuInstalling && Ask(notices::CloseWhileInstalling()) != 1)
                return 0;
            break;
        case WM_DESTROY:
            if (g_iniDirty)
                SaveSettingsIni();
            if (!g_splash.hwnd || !IsWindow(g_splash.hwnd))
                PostQuitMessage(0);
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show)
{
    // --snapshot <folder>: the screens drawn to PNG files, no window shown (any number of copies).
    std::wstring snapshotDir;
    if (const wchar_t* t = wcsstr(GetCommandLineW(), L"--snapshot "))
    {
        snapshotDir = Trim(t + 11);
        if (!snapshotDir.empty() && snapshotDir.front() == L'"')
            snapshotDir = snapshotDir.substr(1, snapshotDir.find(L'"', 1) - 1);
    }
    // One instance: a second start brings the first one's window forward.
    // --snapshot and --auto-status only report: they run beside an open launcher.
    const bool reportOnly = !snapshotDir.empty() || wcsstr(GetCommandLineW(), L"--auto-status") || wcsstr(GetCommandLineW(), L"--emu-update") || wcsstr(GetCommandLineW(), L"--save-report") || wcsstr(GetCommandLineW(), L"--copy-logs");
    HANDLE mutex = reportOnly ? nullptr : CreateMutexW(nullptr, TRUE, kMutexName);
    if (!reportOnly && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (HWND other = FindWindowW(kClassName, nullptr); other && IsWindowVisible(other))
        {
            if (IsIconic(other))
                ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        return 0;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g_content = ExeDirectory() / L"Content";
    ReadPrefs();
    LocateGame();   // Content, the remembered folder, else a search of the drives in the background
    ReadOptions();
    WriteOptions();   // options.ini: the two lines, nothing else
    // --save-slot own|100: the Save game switch of Settings, without the window (exit code 0 when done).
    if (const wchar_t* t = wcsstr(GetCommandLineW(), L"--save-slot "))
        return SwitchSaveSlot(wcsstr(t, L"100") ? L"100" : L"own") ? 0 : 1;
    // --save-report: Settings > Logs > Save a report, without the window.
    if (wcsstr(GetCommandLineW(), L"--save-report"))
        return SaveReport().empty() ? 1 : 0;
    // --copy-logs: Settings > Logs > Copy logs, without the window.
    if (wcsstr(GetCommandLineW(), L"--copy-logs"))
        return CopyLogs() ? 0 : 1;
    // --emu-update <vodka|pascalvodka|larpcity|all>: Settings > Emulator's update rows without the window:
    // checks each, installs what is newer, writes Content\logs\emu-update.txt (exit code 0 when nothing failed).
    if (const wchar_t* t = wcsstr(GetCommandLineW(), L"--emu-update"))
    {
        const std::wstring which = Trim(t + 12);
        const auto wait = [] { while (g_emuBusy) Sleep(200); };
        CheckEmulators();
        wait();
        bool failed = false;
        for (std::size_t i = 0; i < kEmuCount; ++i)
        {
            if (which != L"all" && _wcsicmp(which.c_str(), kEmuSources[i].prefix) != 0)
                continue;
            EmuState s;
            {
                std::lock_guard<std::mutex> lock(g_emuLock);
                s = g_emu[i].state;
            }
            if (s == EmuState::Available || s == EmuState::Missing)
            {
                if (FindGamePid())
                {
                    std::lock_guard<std::mutex> lock(g_emuLock);
                    g_emu[i].state = EmuState::Failed;
                    g_emu[i].error = L"Close the game first.";
                    continue;
                }
                InstallEmulator(i);
                wait();
            }
        }
        std::error_code ec;
        fs::create_directories(g_content / L"logs", ec);
        std::ofstream out(g_content / L"logs" / L"emu-update.txt", std::ios::trunc);
        for (std::size_t i = 0; i < kEmuCount; ++i)
        {
            out << Narrow(kEmuSources[i].name) << ": " << Narrow(EmuValue(i));
            std::lock_guard<std::mutex> lock(g_emuLock);
            out << (g_emu[i].error.empty() ? "" : " (" + Narrow(g_emu[i].error) + ")") << "\n";
            failed = failed || g_emu[i].state == EmuState::Failed;
        }
        return failed ? 1 : 0;
    }
    // --auto-status: what Auto-optimize finds and would give the next start, into Content\logs\auto-status.txt
    // (the same as Settings > Auto-optimize, plus the runner's variables), then out. Changes nothing.
    if (wcsstr(GetCommandLineW(), L"--auto-status"))
    {
        while (g_gameSearching)
            Sleep(100);
        LoadAutoState();
        std::vector<std::wstring> vars;
        CompatVariables(L"LARP_", vars);
        if (g_auto)
            AutoVariables(L"LARP_", vars);
        KeepLastOfEach(vars);
        // What the start would move into settings.ini (Vodka / LarpCity), shown on a copy: the real file is left alone.
        std::vector<std::string> moved;
        {
            std::error_code ec;
            const fs::path copy = g_content / L"logs" / L"settings-preview.ini";
            fs::create_directories(copy.parent_path(), ec);
            if (fs::copy_file(SettingsFile(), copy, fs::copy_options::overwrite_existing, ec))
                MoveAutoToSettingsIni(vars, copy, &moved);
            fs::remove(copy, ec);
        }
        std::wstring text = AutoStatus() + L"\n\nfingerprint: " + Widen(g_opt.fingerprint) + L"\nrunner: " + RunnerPath().wstring() +
                            L"\nconsole: " + (autoopt::kLadder[static_cast<std::size_t>(g_opt.rung)].seriesS ? L"series-s" : L"series-x") +
                            L"\nstream budget: " + std::to_wstring(autoopt::StreamBudget(autoopt::kLadder[static_cast<std::size_t>(g_opt.rung)].seriesS, g_hw.vramMB, g_opt.memStep)) +
                            L"\nframe-rate cap: " + std::to_wstring(OnMeshEmulation() ? autoopt::PlanFrameGeneration(g_opt, g_hw.refreshHz).cap : g_opt.cap) + L"\ngate: " + (autoopt::GateOf(g_hw.caps).ok ? L"ok" : OnMeshEmulation() ? L"emulated by " + ActiveRuntime() : std::wstring(L"refused"));
        for (const std::string& m : autoopt::GateOf(g_hw.caps).missing)
            text += L" [" + Widen(m) + L"]";
        for (const std::wstring& v : vars)
            text += L"\n" + v;
        for (const std::string& m : moved)
            text += L"\nsettings.ini: " + Widen(m);
        std::error_code ec;
        fs::create_directories(g_content / L"logs", ec);
        std::ofstream out(g_content / L"logs" / L"auto-status.txt", std::ios::binary | std::ios::trunc);
        const std::string utf8 = Narrow(text) + "\n";
        out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        return 0;
    }
    g_hasSave = HasSave();
    g_usingPad = g_controls == 1;   // "Controller" chosen: its buttons from the start
    g_pad = ShownPad();
    g_loaf = LoadImageResource(31, 52, true);
    g_loafBig = LoadImageResource(35, 480, true);
    g_loafDark = LoadImageResource(32, 432, true);
    // Hleb Sans (Onest, OFL) from this exe: the same letters on Windows and Wine.
    for (const int id : { 33, 34 })
        if (HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA))
            if (HGLOBAL data = LoadResource(nullptr, res))
            {
                DWORD added = 0;
                AddFontMemResourceEx(LockResource(data), SizeofResource(nullptr, res), nullptr, &added);
            }
    // Two weights, five sizes.
    const auto face = [](int px, int weight) {
        return CreateFontW(-px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, static_cast<DWORD>(px > 20 ? ANTIALIASED_QUALITY : CLEARTYPE_QUALITY), 0, L"Hleb Sans");
    };
    g_font.tiny = face(14, FW_NORMAL);
    g_font.normal = face(16, FW_NORMAL);
    g_font.row = face(17, FW_NORMAL);
    g_font.tab = face(17, FW_BOLD);
    g_font.bold = face(16, FW_BOLD);
    g_font.glyph = face(13, FW_BOLD);
    g_font.big = face(22, FW_BOLD);
    g_font.logo = face(32, FW_BOLD);
    g_font.play = face(34, FW_BOLD);
    g_font.tile = face(60, FW_BOLD);

    const wchar_t* previewProgress = wcsstr(GetCommandLineW(), L"--preview-progress=");
    if (previewProgress)
    {
        // test: the loading cover with its progress bar at a given share (0..1)
        ShowSplash(true);
        g_splash.progress = g_splash.shownProgress = std::clamp(_wtof(previewProgress + 19), 0.0, 1.0);
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return 0;
    }

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    // The exe's icon at the sizes Windows shows: large (Alt-Tab, taskbar) and small (title bar), each picked from
    // the .ico's own sizes rather than scaled from one.
    wc.hIcon = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
    wc.hIconSm = static_cast<HICON>(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowW(kClassName, kAppTitle, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, 0, 0, kWidth, kHeight,
                              nullptr, nullptr, inst, nullptr);
    if (!hwnd)
        return 1;
    FitWindow(hwnd, kWidth, kHeight, GetDpiForWindow(hwnd));
    if (g_scale > 1)   // the drawings again, smooth at this scale (the mark from the large one)
    {
        g_loaf = LoadImageResource(35, static_cast<UINT>(52 * g_scale), true);
        g_loafBig = LoadImageResource(35, static_cast<UINT>(480 * g_scale), true);
        g_loafDark = LoadImageResource(32, static_cast<UINT>(432 * g_scale), true);
    }
    const wchar_t* cmd = GetCommandLineW();
    if (!snapshotDir.empty())
    {
        Snapshots(hwnd, snapshotDir);
        DestroyWindow(hwnd);
        CoUninitialize();
        return 0;
    }
    if (wcsstr(cmd, L"--screen settings"))
        ShowScreen(hwnd, Screen::Settings);
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    g_noticesOn = true;
    // --get-emulator <name>: Settings > Emulator, and that one installed (after a notice without this window).
    if (const wchar_t* t = wcsstr(cmd, L"--get-emulator "))
        if (const std::size_t i = EmuIndexOf(Trim(t + 15)); i < kEmuCount)
            GetEmulator(i);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (mutex)
        CloseHandle(mutex);   // Hleb can be opened again while the game runs
    if (g_runner)
        WatchGame();
    CoUninitialize();
    return 0;
}
