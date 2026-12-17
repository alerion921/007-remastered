// the host: window, message loop, crash dumps; the game is described by app::kGame
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WINVER
#define WINVER 0x0A00  // the touch screen's WM_POINTER messages (Windows 8.1 and up)
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <windowsx.h>
#include <dbghelp.h>
#include <timeapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>
#include <backends/imgui_impl_win32.h>

#include "app/app.h"
#include "core/netplay.h"
#include "core/diag.h"
#include "core/input.h"
#include "core/log.h"
#include "gpu/backend.h"
#include "image_symbols.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace app {

namespace {

HWND g_hwnd = nullptr;
constexpr UINT kApplyDisplay = WM_APP + 1, kOpenWindow = WM_APP + 2;
bool g_mode_changed = false;
wchar_t g_mode_device[32] = {};  // the display whose mode was changed (MONITORINFOEXW::szDevice), restored by name
bool g_apply_posted = false;  // a display apply is waiting in the queue or running
std::atomic<bool> g_active{true};  // the game window is in front (WM_ACTIVATE)

// crash dump in CrashDumps beside the exe
LONG WINAPI WriteCrashDump(EXCEPTION_POINTERS* e) {
    // the dump holds no guest memory: the guest registers and return addresses go to the log
    if (kernel::Thread* t = kernel::Current(); e && t && t->ctx) {
        auto* r = e->ExceptionRecord;
        LOGE("exception %08lX at %p on guest thread %X", r->ExceptionCode, r->ExceptionAddress, t->id);
        if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2) {
            uint64_t va = r->ExceptionInformation[1], g = uint64_t(reinterpret_cast<uintptr_t>(kernel::g_base));
            LOGE("  %s %llX, guest %08llX", r->ExceptionInformation[0] ? "write" : "read", (unsigned long long)va,
                 (unsigned long long)(va - g));
        }
        kernel::LogGuestStack(*t->ctx, 256);
    }
    auto dir = DataDir() / "CrashDumps";
    CreateDirectoryW(dir.c_str(), nullptr);
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    swprintf(name, 64, L"%ls.%04u.%02u.%02u_%02u.%02u.%02u.dmp", kGame.name, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
             t.wSecond);
    HANDLE f = CreateFileW((dir / name).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return EXCEPTION_CONTINUE_SEARCH;
    MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(), e, FALSE};
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f,
                      MINIDUMP_TYPE(MiniDumpWithDataSegs | MiniDumpWithHandleData | MiniDumpWithThreadInfo |
                                    MiniDumpWithUnloadedModules | MiniDumpWithIndirectlyReferencedMemory),
                      e ? &info : nullptr, nullptr, nullptr);
    CloseHandle(f);
    logx::Flush();
    return EXCEPTION_CONTINUE_SEARCH;
}

// window thread only
void ApplyNow() {
    const Settings& s = Get();
    HMONITOR mon = static_cast<HMONITOR>(Monitor());
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    // the display the mode was changed on, which need not be the monitor setting's now
    if (g_mode_changed) {
        ChangeDisplaySettingsExW(g_mode_device, nullptr, nullptr, 0, nullptr);
        g_mode_changed = false;
    }
    Mode out = Output();
    LONG_PTR visible = IsWindowVisible(g_hwnd) ? WS_VISIBLE : 0;  // a window held back for a splash or handover stays so
    DEVMODEW desktop{};
    desktop.dmSize = sizeof(desktop);
    EnumDisplaySettingsW(mi.szDevice, ENUM_REGISTRY_SETTINGS, &desktop);
    // the desktop's own size is no mode change: switching to it anyway blanks the screen for nothing
    if (s.display_mode == DisplayMode::Fullscreen && s.width && s.height &&
        (s.width != desktop.dmPelsWidth || s.height != desktop.dmPelsHeight)) {
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        dm.dmPelsWidth = s.width;
        dm.dmPelsHeight = s.height;
        dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
        LONG r = ChangeDisplaySettingsExW(mi.szDevice, &dm, nullptr, CDS_FULLSCREEN, nullptr);
        g_mode_changed = r == DISP_CHANGE_SUCCESSFUL;
        if (g_mode_changed) wcsncpy_s(g_mode_device, mi.szDevice, _TRUNCATE);
        else LOGR("display: %ux%u on %ls not set (%ld), the desktop's mode kept", s.width, s.height, mi.szDevice, r);
        GetMonitorInfoW(mon, &mi);
    }
    if (s.display_mode == DisplayMode::Windowed) {
        RECT r{0, 0, LONG(out.width), LONG(out.height)};
        AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
        int w = r.right - r.left, h = r.bottom - r.top;
        const RECT& a = mi.rcWork;
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | visible);
        const int side = TestRole() == LocalRole::Host ? -1 : TestRole() == LocalRole::Client ? 1 : 0;
        const int x = a.left + (a.right - a.left - w) / 2 + side * (a.right - a.left) / 4;
        SetWindowPos(g_hwnd, HWND_NOTOPMOST, x, a.top + (a.bottom - a.top - h) / 2, w, h,
                     SWP_FRAMECHANGED);
    } else {
        const RECT& m = mi.rcMonitor;
        SetWindowLongPtrW(g_hwnd, GWL_STYLE, WS_POPUP | visible);
        SetWindowPos(g_hwnd, HWND_NOTOPMOST, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_FRAMECHANGED);
    }
}

// the title's pointer for its menus (GameInfo::menu_cursor), made again when the window's height asks another size
HCURSOR MenuCursor(HWND hwnd) {
    static HCURSOR made = nullptr;
    static int made_size = 0;
    if (!kGame.menu_cursor) return nullptr;
    RECT r;
    GetClientRect(hwnd, &r);
    // about a normal pointer's size: 27 px at 1080 lines, 36 at 1440, 48 at most (it was a 24th of the height, to 96)
    int size = std::clamp(int(r.bottom - r.top) / 40, 20, 48);
    if (made && size == made_size) return made;
    std::vector<uint32_t> px;
    int hx = 0, hy = 0;
    kGame.menu_cursor(size, px, hx, hy);
    if (px.size() != size_t(size) * size) return made;
    BITMAPV5HEADER bh{};
    bh.bV5Size = sizeof(bh);
    bh.bV5Width = size;
    bh.bV5Height = -size;
    bh.bV5Planes = 1;
    bh.bV5BitCount = 32;
    bh.bV5Compression = BI_BITFIELDS;
    bh.bV5RedMask = 0x00FF0000;
    bh.bV5GreenMask = 0x0000FF00;
    bh.bV5BlueMask = 0x000000FF;
    bh.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&bh), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    if (!color) return made;
    std::memcpy(bits, px.data(), px.size() * 4);
    // the alpha does the masking, the mask all zero (a monochrome bitmap's rows are WORD aligned)
    std::vector<uint8_t> zeros(size_t((size + 15) / 16 * 2) * size);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, zeros.data());
    ICONINFO ii{FALSE, DWORD(hx), DWORD(hy), mask, color};
    HCURSOR c = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    if (!c) return made;
    if (made) DestroyCursor(made);
    made = c;
    made_size = size;
    return made;
}

// the pointer over the game: the title's own in its menus (GameInfo::menu_up: the mouse is a pointer there, as in
// main_sdl.cpp), the arrow where the title has let the mouse go (input::MouseFree), else none (play: mouse look)
HCURSOR GamePointer(HWND hwnd) {
    static const HCURSOR arrow = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    if (kGame.menu_up && kGame.menu_up()) {
        HCURSOR c = MenuCursor(hwnd);
        return c ? c : arrow;
    }
    return input::MouseIsFree() ? arrow : nullptr;
}

// mouse look (Settings::mouse_look): the cursor hidden and held in the window while the mouse plays the right stick, in
// play only: never while a title's menus have the pointer free (input::MouseFree), the settings window is open or the
// window is not in front
bool g_moving = false;  // the window being dragged or sized (WM_ENTERSIZEMOVE to WM_EXITSIZEMOVE, or its title pressed)

void HoldCursor(HWND hwnd) {
    static bool held = false;
    // never while the window is moved or sized, nor with Alt or a Windows key held (to reach the title bar, the taskbar)
    const bool keys = (GetAsyncKeyState(VK_MENU) | GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000;
    bool want = input::MouseLooking() && !input::MouseIsFree() && GetForegroundWindow() == hwnd && !IsIconic(hwnd) &&
                !g_moving && !keys;
    RECT r;
    GetClientRect(hwnd, &r);
    MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
    // taken only from inside the picture: a pointer on the title bar or a border is left there
    POINT c;
    if (want && !held && (!GetCursorPos(&c) || !PtInRect(&r, c))) want = false;
    if (want) {
        ClipCursor(&r);
    } else if (held) {
        ClipCursor(nullptr);
    }
    held = want;
}

constexpr UINT_PTR kCursorTimer = 0x5243;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // mouse look: raw movement, the cursor kept hidden in the window
    if (msg == WM_INPUT && kGame.mouse_look) {
        RAWINPUT ri;
        UINT size = sizeof(ri);
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
            ri.header.dwType == RIM_TYPEMOUSE && (input::MouseLooking() || input::MousePointing())) {
            const RAWMOUSE& m = ri.data.mouse;
            if (!input::MouseLooking()) {
                // the menus' pointer: the cursor's own place is read (FramePoint)
            } else if (!(m.usFlags & MOUSE_MOVE_ABSOLUTE)) {
                input::MouseMoved(m.lLastX, m.lLastY);
            } else {
                // Remote Desktop (and VMs, tablets) send where the pointer is, 0 to 65535 across the screen or the
                // virtual desktop: its moves from the last, in pixels (none from a stale one, a moment old)
                static LONG last_x = 0, last_y = 0;
                static DWORD last_t = 0;
                const bool virt = m.usFlags & MOUSE_VIRTUAL_DESKTOP;
                const int w = GetSystemMetrics(virt ? SM_CXVIRTUALSCREEN : SM_CXSCREEN),
                          h = GetSystemMetrics(virt ? SM_CYVIRTUALSCREEN : SM_CYSCREEN);
                const LONG x = LONG(int64_t(m.lLastX) * w / 65536), y = LONG(int64_t(m.lLastY) * h / 65536);
                const DWORD now = GetTickCount();
                if (last_t && now - last_t < 250) input::MouseMoved(x - last_x, y - last_y);
                last_x = x, last_y = y, last_t = now;
            }
            if (ri.data.mouse.usButtonFlags & RI_MOUSE_WHEEL) input::MouseWheel(short(ri.data.mouse.usButtonData));
        }
        HoldCursor(hwnd);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    // the pointer moved over the window: the mouse is in use, raw input or not (a Remote Desktop session's may be none)
    if (msg == WM_MOUSEMOVE) {
        static LPARAM last = -1;
        if (last != -1 && lp != last)
            input::PointerTravel(std::abs(GET_X_LPARAM(lp) - GET_X_LPARAM(last)) + std::abs(GET_Y_LPARAM(lp) - GET_Y_LPARAM(last)));
        last = lp;
    }
    // no pointer over the game, only over the settings window: the game has none. Windows asks only when the mouse
    // moves, so a timer takes it away from one left standing there
    static bool cursor_timer = false;
    if (!cursor_timer) {
        cursor_timer = true;
        SetTimer(hwnd, kCursorTimer, 500, nullptr);
    }
    // the window dragged or sized: the cursor free until it is let go
    if (msg == WM_ENTERSIZEMOVE || (msg == WM_NCLBUTTONDOWN && wp != HTCLIENT)) {
        g_moving = true;
        ClipCursor(nullptr);
        HoldCursor(hwnd);
    }
    if (msg == WM_EXITSIZEMOVE || msg == WM_NCLBUTTONUP || msg == WM_LBUTTONDOWN) g_moving = false;
    // focus lost (alt-tab, another window clicked): the cursor let go at once
    if ((msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) || (msg == WM_ACTIVATEAPP && !wp) || msg == WM_KILLFOCUS) {
        ClipCursor(nullptr);
        HoldCursor(hwnd);
    }
    if (msg == WM_TIMER && wp == kCursorTimer) {
        if (kGame.mouse_look) HoldCursor(hwnd);  // a menu opened or the focus gone with the mouse standing still
        if (GetForegroundWindow() == hwnd && !OverlayOpen()) {
            POINT p;
            RECT r;
            // the pointer as WM_SETCURSOR picks it (below), also for a mouse standing still as a menu opens or closes
            if (GetCursorPos(&p) && ScreenToClient(hwnd, &p) && GetClientRect(hwnd, &r) && PtInRect(&r, p))
                SetCursor(GamePointer(hwnd));
        }
        return 0;
    }
    if (msg == WM_SETCURSOR && LOWORD(lp) == HTCLIENT) {
        if (kGame.mouse_look) HoldCursor(hwnd);
        // the settings window open: the window class's arrow (DefWindowProc); else the game's choice
        if (!OverlayOpen()) {
            SetCursor(GamePointer(hwnd));
            return TRUE;
        }
    }
    // a touch screen's fingers (WM_POINTER), for the on-screen touch controls when they are on (app/touch.cpp)
    if (msg == WM_POINTERDOWN || msg == WM_POINTERUPDATE || msg == WM_POINTERUP) {
        POINTER_INFO pi{};
        const uint32_t id = GET_POINTERID_WPARAM(wp);
        if (app::Get().touch_controls && GetPointerInfo(id, &pi) && pi.pointerType == PT_TOUCH) {
            POINT pt = pi.ptPixelLocation;
            ScreenToClient(hwnd, &pt);
            app::TouchPoint(id, msg == WM_POINTERDOWN ? 0 : msg == WM_POINTERUPDATE ? 1 : 2, float(pt.x), float(pt.y));
        }
    }
    // a key binding the settings window waits for takes the next mouse button too
    if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN) {
        uint16_t vk = msg == WM_LBUTTONDOWN   ? VK_LBUTTON
                      : msg == WM_RBUTTONDOWN ? VK_RBUTTON
                      : msg == WM_MBUTTONDOWN ? VK_MBUTTON
                      : GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? VK_XBUTTON1
                                                           : VK_XBUTTON2;
        if (CaptureKey(vk)) return 0;  // a title's own key binding
        std::lock_guard lock(UiLock());
        if (OverlayKey(vk)) return 0;
    }
    // the settings window: F1 opens and closes it, and a key binding it waits for takes the next key
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        std::lock_guard lock(UiLock());
        if (!(lp & (1 << 30)) && CaptureKey(uint16_t(wp))) return 0;  // a title's binding: not a held key's repeat
        if (wp == VK_F1 && kGame.settings_window && !(lp & (1 << 30))) {
            ToggleOverlay();
            return 0;
        }
        if (OverlayKey(uint16_t(wp))) return 0;
    }
    {
        std::lock_guard lock(UiLock());
        if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return 1;
    }
    if (intptr_t result = 0; kGame.message && kGame.message(hwnd, msg, wp, lp, &result)) return result;
    switch (msg) {
        case WM_KEYDOWN:
            if (wp == VK_F3) DumpThreads();
            if (wp == VK_F8 && !diag::g_f8_pressed) {
                LOGR("F8: experiments set to start now begin");
                diag::g_f8_pressed = true;
            }
            if (wp == WPARAM(Get().screenshot_key) && !(lp & (1 << 30))) RequestScreenshot();
            if (wp == VK_F4) {
                LOGR("F4: frame log requested");
                diag::g_framelog_request = true;
            }
            return 0;
        case WM_ACTIVATE:
            g_active = LOWORD(wp) != WA_INACTIVE;
            if (LOWORD(wp) == WA_INACTIVE) {
                // a changed display mode steps aside for the desktop, minimized, and comes back on return; not while
                // handing over to the next instance, which runs in the same mode
                if (g_mode_changed && !kernel::g_relaunching) {
                    ChangeDisplaySettingsExW(g_mode_device, nullptr, nullptr, 0, nullptr);
                    g_mode_changed = false;
                    ShowWindow(hwnd, SW_MINIMIZE);
                }
            } else if (Get().display_mode == DisplayMode::Fullscreen && Get().width && Get().height && !g_mode_changed &&
                       IsWindowVisible(hwnd) && !g_apply_posted) {
                // once: restoring the window activates it again from inside the apply, and a second apply switched
                // the mode back and forth, after which presents were not taken for a while (the game stood still
                // until the next alt-tab)
                g_apply_posted = true;
                PostMessageW(hwnd, kApplyDisplay, 0, 0);
            }
            break;
        case kApplyDisplay:
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            ApplyNow();
            g_apply_posted = false;
            return 0;
        case kOpenWindow:
            CloseSplash();
            if (wp) ApplyNow();
            ShowWindow(hwnd, SW_SHOW);
            // to the front only on a first launch, or when the instance handing over was in front: a relaunch (between
            // the front end and a level) with the player in another window leaves that window in front
            if (const wchar_t* arg = std::wcsstr(GetCommandLineW(), L"--handover=")) {
                const DWORD previous = std::wcstoul(arg + 11, nullptr, 10);
                DWORD owner = 0;
                if (HWND fg = GetForegroundWindow()) GetWindowThreadProcessId(fg, &owner);
                if (owner == previous || owner == GetCurrentProcessId()) SetForegroundWindow(hwnd);
            } else {
                SetForegroundWindow(hwnd);
            }
            return 0;
        case WM_CLOSE:
            // who closes it (a relaunched instance once ended at once, before its handover, with no quit asked for)
            LOGR("window: WM_CLOSE (%s, %s)", InSendMessage() ? "sent from another thread or process" : "posted or sent here",
                 app::HandingOver() ? "while handing over" : "after the handover");
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            LOGR("window: WM_DESTROY");
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

std::filesystem::path ExeDir() {
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    return std::filesystem::path(p).parent_path();
}

// Same-PC test switches are preserved across a handover to another image. The first
// host creates its client once. No additional processes are started on a relaunch.
static LocalRole g_test_role = LocalRole::None;
static bool g_test_coop = false;
LocalRole TestRole() { return g_test_role; }

std::filesystem::path DataDir() {
    if (!LocalTest()) return ExeDir();
    return ExeDir() / "local-test" / (g_test_coop ? "coop" : "lan") /
           (TestRole() == LocalRole::Host ? "host" : "client");
}

static bool PrepareTest(const wchar_t* args, bool relaunched) {
    std::wstring mode(args);
    if (auto i = mode.find(L" --relaunched"); i != std::wstring::npos) mode.resize(i);
    if (mode != L"--test-coop" && mode != L"--test-coop --client" &&
        mode != L"--test-lan" && mode != L"--test-lan --client") return true;
    g_test_coop = mode.starts_with(L"--test-coop");
    const bool host = !mode.ends_with(L" --client");
    g_test_role = host ? LocalRole::Host : LocalRole::Client;
    // A second click must not start a second pair against the same files and ports.
    const std::wstring key = std::wstring(L"Local\\") + kGame.name + L"-local-test";
    // Both processes, including their replacements during an image handover, retain a handle until exit.
    HANDLE guard = CreateMutexW(nullptr, FALSE, key.c_str());
    if (!guard || (!relaunched && host && GetLastError() == ERROR_ALREADY_EXISTS)) {
        MessageBoxW(nullptr, L"Close both local test windows before starting another test.", kGame.title, MB_OK);
        return false;
    }
    if (!relaunched) {
        std::error_code ec;
        std::filesystem::create_directories(DataDir(), ec);
        for (const auto* file : {kGame.settings, "graphics.toml"}) {
            if (ec) break;
            if (std::filesystem::exists(ExeDir() / file, ec))
                std::filesystem::copy_file(ExeDir() / file, DataDir() / file, std::filesystem::copy_options::overwrite_existing, ec);
        }
        if (ec) {
            MessageBoxW(nullptr, L"Could not prepare the local test profiles. Check the game folder.", kGame.title, MB_ICONERROR);
            return false;
        }
    }
    _putenv_s("XBE_NETPLAY", g_test_coop ? (host ? "host:37015" : "127.0.0.1:37015") : "off");
    _putenv_s("XBE_NETPLAY_PLAYERS", "2");
    return true;
}

static bool StartTestClient() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(exe) + (g_test_coop ? L"\" --test-coop --client" : L"\" --test-lan --client");
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        MessageBoxW(nullptr, L"The local client could not start.", kGame.title, MB_ICONERROR);
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

int Instance() {
    static const int n = [] {
        const wchar_t* p = std::wcsstr(GetCommandLineW(), L"--instance");
        return p ? std::max(0, std::min(8, _wtoi(p + 10))) : 0;
    }();
    return n;
}

void* Window() { return g_hwnd; }

namespace {
std::atomic<bool> g_point_override{false};
std::atomic<float> g_point_u{0}, g_point_v{0};
}  // namespace
void SetFramePointOverride(float u, float v) {
    g_point_u = u, g_point_v = v;
    g_point_override = true;
}

bool FramePoint(float& u, float& v) {
    if (g_point_override) {
        u = g_point_u, v = g_point_v;
        return true;
    }
    if (!g_hwnd) return false;
    POINT pt;
    GetCursorPos(&pt);
    ScreenToClient(g_hwnd, &pt);
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    float w = float(rc.right - rc.left), h = float(rc.bottom - rc.top);
    if (w <= 0 || h <= 0 || pt.x < 0 || pt.y < 0 || pt.x >= rc.right || pt.y >= rc.bottom) return false;
    // the frame at its shape, centred (the renderers' BlitFrame), then the 2D's own shape in its middle
    float aspect = FrameAspect();
    float vw = std::min(w, h * aspect), vh = vw / aspect;
    u = (pt.x - (w - vw) / 2) / vw;
    v = (pt.y - (h - vh) / 2) / vh;
    if (aspect > kGame.hud_aspect + 1e-3f) u = 0.5f + (u - 0.5f) * aspect / kGame.hud_aspect;
    return true;
}

std::recursive_mutex& UiLock() {
    static std::recursive_mutex m;
    return m;
}

void ApplyDisplay() { PostMessageW(g_hwnd, kApplyDisplay, 0, 0); }
void Quit() {
    LOGR("quit asked for");
    PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
}
void OpenGameWindow(bool apply) { SendMessageW(g_hwnd, kOpenWindow, apply, 0); }

bool Paused() {
    if (kGame.online && kGame.online()) return false;
    return !netplay::Active() && Get().pause_unfocused && !g_active && g_hwnd && IsWindowVisible(g_hwnd);
}

}  // namespace app

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR args, int) {
    SetUnhandledExceptionFilter(app::WriteCrashDump);
    std::signal(SIGABRT, [](int) { app::WriteCrashDump(nullptr); });
    // the C runtime's invalid parameter (a bad printf argument, a closed handle...) ends the process at once, without
    // the filter above: logged and dumped first
    _set_invalid_parameter_handler([](const wchar_t* expr, const wchar_t* fn, const wchar_t* file, unsigned line, uintptr_t) {
        LOGE("the C runtime's invalid parameter handler: %ls in %ls (%ls:%u)", expr ? expr : L"?", fn ? fn : L"?",
             file ? file : L"?", line);
        app::WriteCrashDump(nullptr);
        std::_Exit(3);
    });
    timeBeginPeriod(1);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // one log a session: a relaunch into another image carries on its predecessor's
    bool relaunched = std::wcsstr(GetCommandLineW(), L"--relaunched") != nullptr;
    if (!app::PrepareTest(args, relaunched)) return 1;
    std::string log = app::kGame.log;
    if (app::Instance() > 1) log += "-" + std::to_string(app::Instance());
    logx::Init((app::DataDir() / "logs").string(), log, relaunched);
    app::Load();
    if (app::LocalTest()) {
        auto& s = app::Get();
        s.display_mode = app::DisplayMode::Windowed;
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(static_cast<HMONITOR>(app::Monitor()), &mi);
        s.width = uint32_t(std::clamp((mi.rcWork.right - mi.rcWork.left) / 2 - 24, 400L, 960L));
        s.height = s.width * 9 / 16;
        s.pause_unfocused = s.publish_server = s.discord = false;
        s.master_url.clear();
        s.keyboard = true;
        LOGR("local test: %s %s, loopback only", app::g_test_coop ? "co-op" : "LAN",
             app::TestRole() == app::LocalRole::Host ? "host" : "client");
    }
    if (app::kGame.init) app::kGame.init();
    if (relaunched && !logx::kVerbose) LOGR("Relaunched: %s", IMAGE_XBE);
    else app::LogSystem();

    app::GameFiles game;
    if (!app::FindGame(game)) return 1;
    if (std::wcsstr(GetCommandLineW(), L"--prepare-code")) return app::PrepareGameCodeHeadless(game);
    if (!app::PrepareGameCode(game)) return 1;

    if (!relaunched && app::TestRole() == app::LocalRole::Host && !app::StartTestClient()) return 1;
    bool splash = !app::LocalTest() && app::OpenSplash(), handover = app::StartHandover();

    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = app::WndProc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = app::kGame.name;
    RegisterClassExW(&wc);
    app::g_hwnd = CreateWindowExW(0, wc.lpszClassName, app::kGame.title, WS_POPUP, 0, 0, 1280, 720,
                                  nullptr, nullptr, inst, nullptr);
    // mouse look: the mouse's raw movement (WM_INPUT), not the cursor's, which stops at the screen's edge
    if (app::kGame.mouse_look) {
        RAWINPUTDEVICE rid{0x01, 0x02, 0, app::g_hwnd};  // generic desktop, mouse
        if (!RegisterRawInputDevices(&rid, 1, sizeof(rid))) LOGW("input: raw mouse input not registered (%lu)", GetLastError());
    }
    // behind a splash the window stays hidden until the game's first frame; handed over, it is set up hidden
    if (handover) {
        app::ApplyNow();
    } else if (!splash) {
        app::ApplyNow();
        ShowWindow(app::g_hwnd, SW_SHOW);
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    app::OverlayInit();
    ImGui_ImplWin32_Init(app::g_hwnd);

    input::Init();
    if (app::kGame.window) app::kGame.window(app::g_hwnd);
    std::wstring hdd = app::Instance() > 1 ? L"hdd" + std::to_wstring(app::Instance()) : L"hdd";
    if (app::LocalTest()) {
        std::wstring caption = std::wstring(app::kGame.title) + (app::g_test_coop ? L" - Co-op" : L" - LAN") +
                               (app::TestRole() == app::LocalRole::Host ? L" | Host" : L" | Client");
        SetWindowTextW(app::g_hwnd, caption.c_str());
    } else if (app::Instance())
        SetWindowTextW(app::g_hwnd, (std::wstring(app::kGame.title) + L" [" + std::to_wstring(app::Instance()) + L"]").c_str());
    if (!kernel::Boot(std::move(game.xbe), IMAGE_XBE, game.dir.string(), (app::DataDir() / hdd).string())) {
        MessageBoxW(app::g_hwnd, L"The game failed to start, see the log in the logs folder.", app::kGame.short_title,
                    MB_ICONERROR);
        return 1;
    }

    MSG msg;
    BOOL got;
    while ((got = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (app::g_mode_changed) ChangeDisplaySettingsW(nullptr, 0);
    // why the loop ended: WM_QUIT (got 0, its code) or an error (got -1); and whether the window was destroyed
    LOGR("the window closed (GetMessage %d, quit code %llu, error %lu, window %s, %s)", int(got),
         (unsigned long long)msg.wParam, got < 0 ? GetLastError() : 0ul, IsWindow(app::g_hwnd) ? "still there" : "destroyed",
         app::HandingOver() ? "before its handover" : "after its handover");
    logx::Flush();
    kernel::Shutdown(0);
}
