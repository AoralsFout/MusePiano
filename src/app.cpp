#include "app.hpp"
#include <windowsx.h>
#include <shellscalingapi.h>
#include <strsafe.h>
#include <set>

namespace piano {
App app;
static constexpr wchar_t OverlayClass[] = L"MusePiano.Overlay";
static UINT taskbarCreated = 0;
struct MouseDrag {
    int hit = HTNOWHERE;
    RECT start{};
    POINT cursor{};
} drag;
void App::notify(const Str &msg) {
    MessageBoxW(settings ? settings : overlay, msg.c_str(), L"MusePiano", MB_OK | MB_ICONINFORMATION);
}
Str App::unique(Str base) const {
    auto exists = [&](const Str &n) {
        return std::any_of(saved.profiles.begin(), saved.profiles.end(),
                           [&](const auto &p) { return p.name == n; });
    };
    if (!exists(base))
        return base;
    for (int i = 2;; ++i) {
        auto n = base + L" " + std::to_wstring(i);
        if (!exists(n))
            return n;
    }
}
void App::reset() {
    selected = saved.active;
    draft = saved.profiles[selected];
    editScan = saved.edit;
    pendingDelete = copy = false;
    recording = 0;
}
bool App::dirty() const {
    return pendingDelete || copy || draft != saved.profiles[selected] || editScan != saved.edit;
}
bool App::save() {
    Store next = saved;
    unsigned id = selected;
    if (pendingDelete && id >= builtinCount) {
        next.profiles.erase(next.profiles.begin() + id);
        id = 0;
    } else if (copy || (id < builtinCount && draft != saved.profiles[id])) {
        if (next.profiles.size() >= builtinCount + 256) {
            notify(L"自定义方案已达 256 个，请先删除不再使用的方案。");
            return false;
        }
        Profile item = draft;
        if (item.name == saved.profiles[id].name)
            item.name = unique(item.name + L" 副本");
        id = unsigned(next.profiles.size());
        next.profiles.push_back(std::move(item));
    } else if (id >= builtinCount)
        next.profiles[id] = draft;
    std::set<Str> names;
    for (auto &p : next.profiles) {
        if (p.name.find_first_not_of(L" \t") == Str::npos || !names.insert(p.name).second) {
            notify(L"请填写唯一且非空的方案名称。");
            return false;
        }
        for (auto &k : p.keys)
            if (k.scan == editScan) {
                notify(L"编辑键与方案「" + p.name + L"」中的监听键重复，请重新录入。");
                return false;
            }
    }
    next.active = id;
    next.edit = editScan;
    Str err;
    if (!writeStore(next, file, err)) {
        notify(err);
        return false;
    }
    saved = std::move(next);
    reset();
    clearBar();
    apply(true, true);
    refreshSettings();
    return true;
}
void App::select(unsigned index, bool persist) {
    if (index >= saved.profiles.size())
        return;
    auto name = saved.profiles[index].name;
    if (dirty()) {
        int answer =
            MessageBoxW(settings ? settings : overlay,
                        L"当前方案有未保存的修改。\n\n是：保存并切换\n否：放弃并切换\n取消：继续编辑",
                        L"切换方案", MB_YESNOCANCEL | MB_ICONQUESTION);
        if (answer == IDCANCEL || (answer == IDYES && !save())) {
            refreshSettings();
            return;
        }
    }
    auto it =
        std::find_if(saved.profiles.begin(), saved.profiles.end(), [&](auto &p) { return p.name == name; });
    if (it == saved.profiles.end())
        return;
    index = unsigned(it - saved.profiles.begin());
    if (persist) {
        Store next = saved;
        next.active = index;
        Str err;
        if (!writeStore(next, file, err)) {
            notify(err);
            refreshSettings();
            return;
        }
        saved = std::move(next);
    }
    selected = index;
    draft = saved.profiles[index];
    editScan = saved.edit;
    copy = pendingDelete = false;
    recording = 0;
    clearBar();
    apply(true, true);
    refreshSettings();
}
static UINT monitorDpi(HMONITOR monitor) {
    UINT x = 96, y = 96;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y);
    return x;
}
void App::place() {
    auto &v = draft.values;
    UINT sys = GetDpiForSystem();
    POINT origin{MulDiv(int(v[X]), sys, 96), MulDiv(int(v[Y]), sys, 96)};
    auto mon = MonitorFromPoint(origin, MONITOR_DEFAULTTONEAREST);
    UINT dpi = monitorDpi(mon);
    int w = MulDiv(int(v[Width]), dpi, 96), h = MulDiv(int(v[Height]), dpi, 96);
    RECT rect{origin.x, origin.y, origin.x + w, origin.y + h};
    if (!MonitorFromRect(&rect, MONITOR_DEFAULTTONULL)) {
        MONITORINFO info{sizeof(info)};
        GetMonitorInfoW(mon, &info);
        origin.x = info.rcWork.left + 16;
        origin.y = info.rcWork.top + 16;
    }
    placing = true;
    SetWindowPos(overlay, HWND_TOPMOST, origin.x, origin.y, w, h, SWP_NOACTIVATE);
    placing = false;
}
void App::apply(bool position, bool clear) {
    if (clear)
        renderer.clear();
    if (position)
        place();
    audio.configure(visible && draft.values[Bars] && !draft.keys.empty(), draft.source);
    draw();
}
void App::draw() { frame = visible && renderer.draw(overlay, draft, audio, editing, seconds()); }
void App::visibility() {
    if (visible && !settings && moved)
        reset();
    visible = !visible;
    editMode(false);
    clearBar();
    renderer.clear();
    ShowWindow(overlay, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
    apply(visible);
}
void App::clearBar() {
    if (bar)
        DestroyWindow(bar);
    bar = nullptr;
    moved = false;
}
void App::quickBar() {
    if (settings || !visible)
        return;
    if (!bar)
        bar = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"MusePiano.Layout", L"布局",
                              WS_POPUP | WS_BORDER, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    RECT r;
    GetWindowRect(overlay, &r);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(overlay, MONITOR_DEFAULTTONEAREST), &mi);
    int w = MulDiv(188, GetDpiForWindow(overlay), 96), h = MulDiv(40, GetDpiForWindow(overlay), 96);
    int x = std::clamp(int(r.right - w), int(mi.rcWork.left),
                       std::max(int(mi.rcWork.left), int(mi.rcWork.right - w)));
    int y = r.bottom + h <= mi.rcWork.bottom ? r.bottom : r.top - h;
    SetWindowPos(bar, HWND_TOPMOST, x, std::max(y, int(mi.rcWork.top)), w, h,
                 SWP_SHOWWINDOW | SWP_NOACTIVATE);
}
void App::editMode(bool on) {
    if (on == editing)
        return;
    editing = on;
    auto ex = GetWindowLongPtrW(overlay, GWL_EXSTYLE);
    SetWindowLongPtrW(overlay, GWL_EXSTYLE, on ? (ex & ~WS_EX_TRANSPARENT) : (ex | WS_EX_TRANSPARENT));
    if (!on && GetCapture() == overlay)
        ReleaseCapture();
    draw();
    if (!on && moved)
        quickBar();
}
void App::popup() {
    HMENU menu = CreatePopupMenu(), profiles = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ShowHide, visible ? L"隐藏覆盖层" : L"显示覆盖层");
    AppendMenuW(menu, MF_STRING, OpenSettings, L"设置…");
    for (size_t i = 0; i < saved.profiles.size(); ++i)
        AppendMenuW(profiles, MF_STRING | (selected == i ? MF_CHECKED : 0), ProfileMenu + i,
                    saved.profiles[i].name.c_str());
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(profiles), L"切换方案");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, Exit, L"退出程序");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(overlay);
    int id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, overlay, nullptr);
    DestroyMenu(menu);
    if (id)
        PostMessageW(overlay, WM_COMMAND, id, 0);
    PostMessageW(overlay, WM_NULL, 0, 0);
}
void keyboardPacket(const RAWINPUT &data, UINT bytes, HWND foreground) {
    if (bytes == UINT(-1) || bytes < offsetof(RAWINPUT, data) + sizeof(RAWKEYBOARD) ||
        data.header.dwType != RIM_TYPEKEYBOARD)
        return;
    auto &k = data.data.keyboard;
    if (k.VKey == 255 || k.MakeCode == KEYBOARD_OVERRUN_MAKE_CODE)
        return;
    unsigned scan = k.MakeCode;
    if (!scan)
        scan = MapVirtualKeyW(k.VKey, MAPVK_VK_TO_VSC) & 255;
    if (k.Flags & RI_KEY_E0)
        scan |= 256;
    if (k.Flags & RI_KEY_E1)
        scan = 0x145;
    if (!scan || scan > 511)
        return;
    bool down = !(k.Flags & RI_KEY_BREAK);
    bool inSettings = app.settings &&
                      (foreground == app.settings || GetAncestor(foreground, GA_ROOTOWNER) == app.settings);
    if (scan == app.recordingKeyHeld) {
        if (down)
            return;
        app.recordingKeyHeld = 0;
    }
    if (app.recording && inSettings && down) {
        app.recordingKeyHeld = scan;
        app.recorded(scan);
        return;
    }
    wchar_t focusClass[48]{};
    bool typing = inSettings && down && GetClassNameW(GetFocus(), focusClass, 48) &&
                  _wcsicmp(focusClass, L"Edit") == 0;
    if (scan == app.editScan) {
        RECT overlayRect{}, settingsRect{};
        POINT cursor{};
        GetWindowRect(app.overlay, &overlayRect);
        if (app.settings)
            GetWindowRect(app.settings, &settingsRect);
        GetCursorPos(&cursor);
        bool overLayout = PtInRect(&overlayRect, cursor) && !PtInRect(&settingsRect, cursor);
        if (!down || (app.visible && (overLayout || !typing)))
            app.editMode(down);
        return;
    }
    if (!app.visible || typing)
        return;
    if (app.renderer.input(app.draft, scan, down, seconds()))
        app.draw();
}
static void raw(HRAWINPUT handle) {
    RAWINPUT data{};
    UINT size = sizeof(data);
    UINT bytes = GetRawInputData(handle, RID_INPUT, &data, &size, sizeof(RAWINPUTHEADER));
    keyboardPacket(data, bytes, GetForegroundWindow());
}
static void geometry() {
    RECT r;
    GetWindowRect(app.overlay, &r);
    UINT sys = GetDpiForSystem(), dpi = GetDpiForWindow(app.overlay);
    auto &v = app.draft.values;
    v[X] = std::clamp(MulDiv(r.left, 96, sys), -100000, 100000);
    v[Y] = std::clamp(MulDiv(r.top, 96, sys), -100000, 100000);
    v[Width] = std::clamp(MulDiv(r.right - r.left, 96, dpi), 120, 4096);
    v[Height] = std::clamp(MulDiv(r.bottom - r.top, 96, dpi), 80, 2160);
    app.moved = true;
    app.updateGeometryFields();
}
static void dragTo(HWND h, POINT cursor) {
    RECT rect = drag.start;
    int dx = cursor.x - drag.cursor.x, dy = cursor.y - drag.cursor.y;
    if (drag.hit == HTCAPTION)
        OffsetRect(&rect, dx, dy);
    else {
        UINT dpi = GetDpiForWindow(h);
        LONG minW = MulDiv(120, dpi, 96), maxW = MulDiv(4096, dpi, 96);
        LONG minH = MulDiv(80, dpi, 96), maxH = MulDiv(2160, dpi, 96);
        bool left = drag.hit == HTLEFT || drag.hit == HTTOPLEFT || drag.hit == HTBOTTOMLEFT;
        bool right = drag.hit == HTRIGHT || drag.hit == HTTOPRIGHT || drag.hit == HTBOTTOMRIGHT;
        bool top = drag.hit == HTTOP || drag.hit == HTTOPLEFT || drag.hit == HTTOPRIGHT;
        bool bottom = drag.hit == HTBOTTOM || drag.hit == HTBOTTOMLEFT || drag.hit == HTBOTTOMRIGHT;
        if (left)
            rect.left = std::clamp(rect.left + dx, rect.right - maxW, rect.right - minW);
        if (right)
            rect.right = std::clamp(rect.right + dx, rect.left + minW, rect.left + maxW);
        if (top)
            rect.top = std::clamp(rect.top + dy, rect.bottom - maxH, rect.bottom - minH);
        if (bottom)
            rect.bottom = std::clamp(rect.bottom + dy, rect.top + minH, rect.top + maxH);
    }
    SetWindowPos(h, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}
LRESULT CALLBACK overlayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == taskbarCreated && taskbarCreated) {
        Shell_NotifyIconW(NIM_ADD, &app.tray);
        return 0;
    }
    switch (m) {
    case WM_INPUT:
        raw(reinterpret_cast<HRAWINPUT>(l));
        break;
    case WM_INPUT_DEVICE_CHANGE:
        app.recordingKeyHeld = 0;
        app.renderer.clear();
        app.editMode(false);
        app.draw();
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCLBUTTONDOWN:
        if (app.editing) {
            drag.hit = int(w);
            drag.cursor = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            GetWindowRect(h, &drag.start);
            SetCapture(h);
            return 0;
        }
        break;
    case WM_MOUSEMOVE:
        if (app.editing && drag.hit != HTNOWHERE && GetCapture() == h) {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ClientToScreen(h, &pt);
            dragTo(h, pt);
            return 0;
        }
        break;
    case WM_LBUTTONUP:
    case WM_CANCELMODE:
        if (GetCapture() == h)
            ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        drag.hit = HTNOWHERE;
        return 0;
    case WM_NCHITTEST: {
        if (!app.editing)
            return HTTRANSPARENT;
        RECT r;
        GetWindowRect(h, &r);
        int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l), n = MulDiv(9, GetDpiForWindow(h), 96);
        bool left = x < r.left + n, right = x >= r.right - n, top = y < r.top + n, bottom = y >= r.bottom - n;
        if (top)
            return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
        if (bottom)
            return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
        return left ? HTLEFT : right ? HTRIGHT : HTCAPTION;
    }
    case WM_GETMINMAXINFO: {
        auto mm = reinterpret_cast<MINMAXINFO *>(l);
        UINT d = GetDpiForWindow(h);
        mm->ptMinTrackSize = {MulDiv(120, d, 96), MulDiv(80, d, 96)};
        mm->ptMaxTrackSize = {MulDiv(4096, d, 96), MulDiv(2160, d, 96)};
        return 0;
    }
    case WM_WINDOWPOSCHANGED:
        if (app.overlay && app.editing && !app.placing) {
            auto pos = reinterpret_cast<WINDOWPOS *>(l);
            if (!(pos->flags & SWP_NOMOVE) || !(pos->flags & SWP_NOSIZE)) {
                geometry();
                app.draw();
            }
        }
        break;
    case WM_DPICHANGED:
        if (app.overlay && !app.placing) {
            if (app.editing) {
                auto r = reinterpret_cast<RECT *>(l);
                SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            } else
                app.apply(true);
        }
        return 0;
    case WM_DISPLAYCHANGE:
        if (app.overlay)
            app.apply(true);
        return 0;
    case WM_POWERBROADCAST:
        app.renderer.clear();
        app.editMode(false);
        app.draw();
        return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(h, &ps);
        EndPaint(h, &ps);
        if (app.overlay)
            app.draw();
        return 0;
    }
    case TrayEvent:
        if (l == WM_LBUTTONUP)
            app.visibility();
        else if (l == WM_RBUTTONUP || l == WM_CONTEXTMENU)
            app.popup();
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(w);
        if (id >= ProfileMenu)
            app.select(id - ProfileMenu, true);
        else if (id == ShowHide)
            app.visibility();
        else if (id == OpenSettings)
            app.openSettings();
        else if (id == Exit)
            DestroyWindow(h);
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &app.tray);
        app.running = false;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
LRESULT CALLBACK barProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_CREATE) {
        for (int i = 0; i < 2; ++i) {
            HWND b = CreateWindowW(L"BUTTON", i ? L"撤销" : L"保存布局", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, h,
                                   reinterpret_cast<HMENU>(INT_PTR(QuickSave + i)), app.instance, nullptr);
            SendMessageW(b, WM_SETFONT, WPARAM(app.font), 0);
        }
        return 0;
    }
    if (m == WM_SIZE) {
        int mid = LOWORD(l) * 3 / 5;
        MoveWindow(GetDlgItem(h, QuickSave), 2, 2, mid - 3, HIWORD(l) - 4, TRUE);
        MoveWindow(GetDlgItem(h, QuickUndo), mid, 2, LOWORD(l) - mid - 2, HIWORD(l) - 4, TRUE);
        return 0;
    }
    if (m == WM_COMMAND) {
        if (LOWORD(w) == QuickSave)
            app.save();
        else {
            app.reset();
            app.clearBar();
            app.apply(true, true);
        }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static bool registerClass(const wchar_t *name, WNDPROC proc, HBRUSH bg) {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = app.instance;
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hIcon = LoadIconW(app.instance, MAKEINTRESOURCEW(1));
    c.hbrBackground = bg;
    c.lpszClassName = name;
    return RegisterClassW(&c) != 0;
}
int run(HINSTANCE instance) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    app.instance = instance;
    app.file = configPath();
    int argc = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (args && argc == 3 && Str(args[1]) == L"--config")
        app.file = std::filesystem::absolute(args[2]);
    if (args)
        LocalFree(args);
    Str mutexName = L"Local\\MusePiano." + std::to_wstring(std::hash<Str>{}(app.file.wstring()));
    HANDLE singleton = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    if (singleton && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(singleton);
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);
    Str error;
    readStore(app.saved, app.file, error);
    app.reset();
    registerClass(OverlayClass, overlayProc, nullptr);
    registerClass(L"MusePiano.Settings", settingsProc, GetSysColorBrush(COLOR_BTNFACE));
    registerClass(L"MusePiano.Layout", barProc, GetSysColorBrush(COLOR_BTNFACE));
    NONCLIENTMETRICSW metrics{sizeof(metrics)};
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
    app.font = CreateFontIndirectW(&metrics.lfMessageFont);
    app.overlay = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT, OverlayClass,
        L"MusePiano", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
    if (!app.overlay)
        return 1;
    RAWINPUTDEVICE keyboard{1, 6, RIDEV_INPUTSINK | RIDEV_DEVNOTIFY, app.overlay};
    if (!RegisterRawInputDevices(&keyboard, 1, sizeof(keyboard))) {
        app.notify(L"无法注册键盘输入。");
        return 2;
    }
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    auto &t = app.tray;
    t.cbSize = sizeof(t);
    t.hWnd = app.overlay;
    t.uID = 1;
    t.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    t.uCallbackMessage = TrayEvent;
    t.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    StringCchCopyW(t.szTip, 128, L"MusePiano · 单击显示或隐藏，右键设置");
    Shell_NotifyIconW(NIM_ADD, &t);
    app.place();
    ShowWindow(app.overlay, SW_SHOWNOACTIVATE);
    app.apply();
    if (!error.empty())
        app.notify(error);
    HANDLE timer =
        CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer)
        timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    double due = seconds();
    MSG msg{};
    while (app.running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                app.running = false;
                break;
            }
            if (app.settings && msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE && !app.recording &&
                GetAncestor(msg.hwnd, GA_ROOT) == app.settings) {
                app.closeSettings();
                continue;
            }
            if (app.settings && IsDialogMessageW(app.settings, &msg))
                continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!app.running)
            break;
        double now = seconds(), interval = 1 / app.draft.values[Fps];
        if (app.frame && now >= due) {
            app.draw();
            due = now + interval;
        }
        DWORD timeout = INFINITE, count = 0;
        if (app.frame) {
            double remain = std::max(.0001, due - seconds());
            LARGE_INTEGER delay{};
            delay.QuadPart = -LONGLONG(remain * 1e7);
            if (timer && SetWaitableTimer(timer, &delay, 0, nullptr, nullptr, FALSE))
                count = 1;
            else
                timeout = DWORD(std::ceil(remain * 1000));
        }
        MsgWaitForMultipleObjectsEx(count, count ? &timer : nullptr, timeout, QS_ALLINPUT,
                                    MWMO_INPUTAVAILABLE);
    }
    app.audio.configure(false, {});
    if (timer)
        CloseHandle(timer);
    if (singleton)
        CloseHandle(singleton);
    DeleteObject(app.font);
    CoUninitialize();
    return 0;
}
}
