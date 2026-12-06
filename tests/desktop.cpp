#include "app.hpp"
#include "control_ids.hpp"
#include <dwmapi.h>
#include <psapi.h>
#include <iostream>
#include <stdexcept>
#include <fstream>
#include <mmsystem.h>
#include <numbers>
#include <UIAutomation.h>
#include <roapi.h>
#include <wrl/client.h>
#include <thread>

using namespace piano;
using namespace piano::controls;
namespace piano {
struct RenderProbe {
    static size_t notes(const Renderer &r) { return r.strokes.size(); }
    static bool held(const Renderer &r, unsigned scan) {
        auto it = r.lanes.find(scan);
        return it != r.lanes.end() && it->second.down;
    }
    static BYTE alpha(Renderer &r, int x, int y) { return r.pixels[(size_t(y) * r.width + x) * 4 + 3]; }
    static BYTE red(Renderer &r, int x, int y) { return r.pixels[(size_t(y) * r.width + x) * 4 + 2]; }
    static std::vector<BYTE> frame(const Renderer& r) {
        return {r.pixels, r.pixels + size_t(r.width) * r.height * 4};
    }
    static void snapshot(Renderer &r, const wchar_t *name) {
        wchar_t path[MAX_PATH]{};
        if (!GetEnvironmentVariableW(L"MUSEPIANO_CAPTURE_DIR", path, MAX_PATH))
            return;
        std::filesystem::create_directories(path);
        std::ofstream out(std::filesystem::path(path) / name, std::ios::binary);
        BITMAPFILEHEADER fh{0x4d42, DWORD(54 + 4 * r.width * r.height), 0, 0, 54};
        BITMAPINFOHEADER bh{40, r.width, -r.height, 1, 32, BI_RGB};
        out.write(reinterpret_cast<char *>(&fh), sizeof(fh));
        out.write(reinterpret_cast<char *>(&bh), sizeof(bh));
        out.write(reinterpret_cast<char *>(r.pixels), r.width * r.height * 4);
    }
};
}
static void require(bool ok, const char *label) {
    if (!ok)
        throw std::runtime_error(label);
}
static std::string utf8(std::wstring_view value) {
    int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0, nullptr, nullptr);
    std::string text(size, '\0');
    if (size)
        WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), text.data(), size, nullptr, nullptr);
    return text;
}
static HWND waitWindow(const wchar_t *cls, DWORD pid) {
    for (int i = 0; i < 250; ++i) {
        HWND found{};
        while ((found = FindWindowExW(nullptr, found, cls, nullptr))) {
            DWORD owner = 0;
            if (GetWindowThreadProcessId(found, &owner) && owner == pid)
                return found;
        }
        Sleep(20);
    }
    return nullptr;
}
static bool exposesSettings(HWND window) {
    DWORD cloak = 0;
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloak, sizeof(cloak));
    return IsWindowVisible(window) && !(cloak & DWM_CLOAKED_APP);
}
struct IslandClose {
    HWND host;
    bool exposed = false, destroyed = false;
};
static LRESULT CALLBACK observeIslandClose(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                                          UINT_PTR, DWORD_PTR data) {
    if (message == WM_DESTROY) {
        auto &close = *reinterpret_cast<IslandClose *>(data);
        close.exposed = exposesSettings(close.host);
        close.destroyed = true;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}
template <typename Predicate>
static bool waitUntil(Predicate ready) {
    for (int i = 0; i < 80; ++i) {
        if (ready())
            return true;
        Sleep(25);
    }
    return false;
}
static HWND waitSettings(DWORD pid) {
    auto window = waitWindow(L"MusePiano.Settings", pid);
    require(window && waitUntil([&] { return exposesSettings(window); }), "settings window becomes visible");
    return window;
}
using Microsoft::WRL::ComPtr;
class SettingsAutomation {
    ComPtr<IUIAutomation> automation;

    template <typename Pattern>
    ComPtr<Pattern> pattern(IUIAutomationElement *element, PATTERNID id) const {
        ComPtr<Pattern> result;
        if (FAILED(element->GetCurrentPatternAs(id, IID_PPV_ARGS(&result))) || !result) {
            BSTR elementId{};
            element->get_CurrentAutomationId(&elementId);
            auto label = elementId ? utf8({elementId, SysStringLen(elementId)}) : std::string{};
            SysFreeString(elementId);
            throw std::runtime_error("missing accessibility pattern " + std::to_string(id) + " on " + label);
        }
        return result;
    }
    ComPtr<IUIAutomationElement> find(IUIAutomationElement *parent, PROPERTYID property, const Str &text) const {
        VARIANT value{};
        value.vt = VT_BSTR;
        value.bstrVal = SysAllocString(text.c_str());
        ComPtr<IUIAutomationCondition> condition;
        auto hr = automation->CreatePropertyCondition(property, value, &condition);
        VariantClear(&value);
        require(SUCCEEDED(hr), "WinUI accessibility property");
        for (int attempt = 0; attempt < 80; ++attempt) {
            ComPtr<IUIAutomationElement> result;
            parent->FindFirst(TreeScope_Descendants, condition.Get(), &result);
            if (result)
                return result;
            Sleep(25);
        }
        throw std::runtime_error("WinUI automation element missing: " + utf8(text));
    }

public:
    SettingsAutomation() {
        require(SUCCEEDED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                                            IID_PPV_ARGS(&automation))), "initialize UI Automation");
    }
    ComPtr<IUIAutomationElement> control(HWND window, const Str &id) const {
        ComPtr<IUIAutomationElement> root;
        auto hr = automation->ElementFromHandle(window, &root);
        if (FAILED(hr) || !root) {
            std::cerr << "UI Automation root returned " << std::hex << unsigned(hr) << std::dec << "\n";
            throw std::runtime_error("settings accessibility root");
        }
        return find(root.Get(), UIA_AutomationIdPropertyId, id);
    }
    ComPtr<IUIAutomationElement> control(HWND window, int id) const {
        return control(window, std::to_wstring(id));
    }
    void press(HWND window, int id) const {
        auto element = control(window, id);
        require(SUCCEEDED(pattern<IUIAutomationInvokePattern>(element.Get(), UIA_InvokePatternId)->Invoke()),
                "invoke WinUI button");
    }
    void setText(const ComPtr<IUIAutomationElement> &element, const wchar_t *value) const {
        auto edit = pattern<IUIAutomationValuePattern>(element.Get(), UIA_ValuePatternId);
        BSTR text = SysAllocString(value);
        auto changed = edit->SetValue(text);
        SysFreeString(text);
        require(SUCCEEDED(changed), "edit WinUI text");
    }
    void select(IUIAutomationElement *item) const {
        require(SUCCEEDED(pattern<IUIAutomationSelectionItemPattern>(item, UIA_SelectionItemPatternId)->Select()),
                "select WinUI item");
    }
    void page(HWND window, const wchar_t *name) const {
        auto navigation = control(window, Pages);
        select(find(navigation.Get(), UIA_NamePropertyId, name).Get());
    }
    ComPtr<IUIAutomationElement> field(HWND window, Field field) const {
        return control(window, L"field-" + std::to_wstring(field));
    }
    void searchFor(HWND window, const wchar_t *query) const {
        auto search = control(window, Search);
        auto input = find(search.Get(), UIA_AutomationIdPropertyId, L"TextBox");
        require(SUCCEEDED(input->SetFocus()), "focus the WinUI search input");
        setText(input, query);
        const DWORD thread = GetWindowThreadProcessId(window, nullptr);
        GUITHREADINFO focus{sizeof(focus)};
        require(waitUntil([&] {
            return GetGUIThreadInfo(thread, &focus) && focus.hwndFocus && IsChild(window, focus.hwndFocus);
        }), "locate the focused WinUI island");
        require(PostMessageW(focus.hwndFocus, WM_KEYDOWN, VK_RETURN, 0x001C0001) &&
                    PostMessageW(focus.hwndFocus, WM_KEYUP, VK_RETURN, 0xC01C0001),
                "submit a WinUI settings search with Enter");
    }
    void chooseDirection(HWND window) const {
        auto combo = field(window, NoteSheenDirection);
        require(SUCCEEDED(combo->SetFocus()), "focus the inline direction menu");
        RECT previous{};
        require(waitUntil([&] {
            RECT bounds{};
            BOOL focused = FALSE, offscreen = TRUE;
            if (FAILED(combo->get_CurrentHasKeyboardFocus(&focused)) || !focused ||
                FAILED(combo->get_CurrentIsOffscreen(&offscreen)) || offscreen ||
                FAILED(combo->get_CurrentBoundingRectangle(&bounds)) || bounds.bottom <= bounds.top)
                return false;
            const bool settled = EqualRect(&previous, &bounds);
            previous = bounds;
            return settled;
        }), "direction selector has finished scrolling into view");
        auto expand = pattern<IUIAutomationExpandCollapsePattern>(combo.Get(), UIA_ExpandCollapsePatternId);
        require(SUCCEEDED(expand->Expand()), "open the direction menu");
        auto selection = pattern<IUIAutomationSelectionPattern>(combo.Get(), UIA_SelectionPatternId);
        auto selectedDirection = [&](std::wstring_view expected) {
            ComPtr<IUIAutomationElementArray> items;
            ComPtr<IUIAutomationElement> item;
            if (FAILED(selection->GetCurrentSelection(&items)) || !items ||
                FAILED(items->GetElement(0, &item)) || !item)
                return false;
            BSTR name = nullptr;
            bool matches = SUCCEEDED(item->get_CurrentName(&name)) && name && name == expected;
            SysFreeString(name);
            return matches;
        };
        require(waitUntil([&] { return selectedDirection(L"竖向"); }), "rainbow vertical default");
        GUITHREADINFO focus{sizeof(focus)};
        require(GetGUIThreadInfo(GetWindowThreadProcessId(window, nullptr), &focus) && focus.hwndFocus &&
                    (IsChild(window, focus.hwndFocus) || GetAncestor(focus.hwndFocus, GA_ROOTOWNER) == window),
                "locate the focused direction menu");
        require(PostMessageW(focus.hwndFocus, WM_KEYDOWN, VK_UP, 0x01480001) &&
                    PostMessageW(focus.hwndFocus, WM_KEYUP, VK_UP, 0xC1480001) &&
                    PostMessageW(focus.hwndFocus, WM_KEYDOWN, VK_RETURN, 0x001C0001) &&
                    PostMessageW(focus.hwndFocus, WM_KEYUP, VK_RETURN, 0xC01C0001), "choose the preceding direction");
        require(waitUntil([&] { return selectedDirection(L"横向"); }), "horizontal direction selected");
        expand->Collapse();
    }
    void toggle(const ComPtr<IUIAutomationElement> &element) const {
        require(SUCCEEDED(pattern<IUIAutomationTogglePattern>(element.Get(), UIA_TogglePatternId)->Toggle()),
                "toggle WinUI switch");
    }
    void trayProfile(HWND window, unsigned profile) const {
        ComPtr<IUIAutomationElement> root;
        require(SUCCEEDED(automation->ElementFromHandle(window, &root)) && root, "tray accessibility root");
        auto submenu = find(root.Get(), UIA_AutomationIdPropertyId, L"tray-profiles");
        require(SUCCEEDED(pattern<IUIAutomationExpandCollapsePattern>(submenu.Get(), UIA_ExpandCollapsePatternId)
                              ->Expand()), "expand tray profiles");
        auto item = control(window, ProfileMenu + profile);
        require(SUCCEEDED(pattern<IUIAutomationTogglePattern>(item.Get(), UIA_TogglePatternId)->Toggle()),
                "choose the tray profile");
    }
    void disconnect() { automation.Reset(); }
};
static void checkSettingsWidth(const SettingsAutomation &automation, HWND window) {
    auto heading = automation.control(window, Heading);
    auto editor = automation.control(window, Bind);
    const auto dpi = GetDpiForWindow(window);
    for (int width : {1060, 1286, 1500, 1060}) {
        require(SetWindowPos(window, nullptr, 0, 0, MulDiv(width, dpi, 96), MulDiv(720, dpi, 96),
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE), "resize expanded settings");
        RECT client{}, title{}, button{};
        POINT origin{};
        GetClientRect(window, &client);
        ClientToScreen(window, &origin);
        const LONG paneLeft = origin.x + MulDiv(204, dpi, 96);
        const LONG paneRight = origin.x + client.right;
        bool visible = waitUntil([&] {
            BOOL offscreen = TRUE;
            if (FAILED(heading->get_CurrentBoundingRectangle(&title)) ||
                FAILED(editor->get_CurrentBoundingRectangle(&button)) ||
                FAILED(editor->get_CurrentIsOffscreen(&offscreen)) || offscreen)
                return false;
            auto leftGap = title.left - paneLeft;
            auto rightGap = paneRight - button.right;
            return leftGap >= 0 && rightGap >= 0 && button.right > button.left &&
                   std::abs(leftGap - rightGap) <= MulDiv(36, dpi, 96);
        });
        if (!visible)
            std::cerr << "settings at " << width << " DIP: pane " << paneLeft << ".." << paneRight
                      << ", heading starts at " << title.left << ", edit button " << button.left << ".."
                      << button.right << '\n';
        require(visible, "expanded settings keep the inline controls inside the centered content column");
    }
}
static unsigned long long ticks(HANDLE proc) {
    FILETIME c, e, k, u;
    GetProcessTimes(proc, &c, &e, &k, &u);
    auto value = [](FILETIME t) {
        return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    };
    return value(k) + value(u);
}
static void periodChecks(HWND h, Audio& audio) {
    constexpr std::pair<Field, Field> effects[] = {
        {KeySheen, KeySheenPeriod}, {KeyBreath, KeyBreathPeriod},
        {NoteSheen, NoteSheenPeriod}, {NoteBreath, NoteBreathPeriod}};
    Renderer renderer;
    auto p = preset(Preset::Simple);
    renderer.input(p, p.keys.front().scan, true, 0);
    for (auto [effect, period] : effects) {
        p.values[effect] = 1;
        renderer.draw(h, p, audio, false, .75);
        auto reference = RenderProbe::frame(renderer);
        for (auto [otherEffect, candidate] : effects) {
            p.values[candidate] = 1.25;
            renderer.draw(h, p, audio, false, .75);
            require((reference != RenderProbe::frame(renderer)) == (period == candidate),
                    "each surface animation uses only its own period");
            p.values[candidate] = specs[candidate].initial;
        }
        p.values[effect] = 0;
    }
}
static void waveChecks(HWND h, Audio &audio) {
    Renderer r;
    auto p = preset(Preset::Simple);
    auto &v = p.values;
    v[NoteBg] = 0x080808FF;
    v[NoteRadius] = v[NoteLine] = 0;
    v[NoteSheen] = 1;
    v[SheenPower] = 100;
    v[NoteSheenPeriod] = 1;
    r.input(p, 0x20, true, 0);
    auto crests = [&](int x, int y, int dx, int dy, int n) {
        int peaks = 0;
        bool lit = false;
        for (int i = 0; i < n; ++i) {
            bool next = RenderProbe::red(r, x + i * dx, y + i * dy) > 115;
            if (next && !lit)
                ++peaks;
            lit = next;
        }
        return peaks;
    };
    r.draw(h, p, audio, false, 1);
    require(crests(150, 30, 0, 1, 145) >= 4, "vertical repeating wave crests");
    BYTE samples[32];
    for (int i = 0; i < 32; ++i)
        samples[i] = RenderProbe::red(r, 150, 60 + i);
    r.draw(h, p, audio, false, 1.5);
    int shift = 0;
    for (int i = 0; i < 32; ++i)
        shift += std::abs(int(samples[i]) - RenderProbe::red(r, 150, 60 + i));
    require(shift > 1000, "animated phase shift");
    v[NoteSheenDirection] = 0;
    v[SheenSpacing] = 11;
    r.draw(h, p, audio, false, 1.5);
    require(crests(134, 90, 1, 0, 32) >= 2, "horizontal repeating wave crests");
    r.clear();
    v[NoteSheen] = 0;
    v[NoteHalo] = v[HeadLight] = 1;
    v[HaloRadius] = 10;
    v[HeadColor] = v[HaloColor] = 0xFFFFFFFF;
    r.input(p, 0x20, true, 2);
    r.input(p, 0x20, false, 2.4);
    r.draw(h, p, audio, false, 2.6);
    // 480×260 时接缝位于 207，释放后的头尾分别位于 75、163。
    require(RenderProbe::alpha(r, 129, 115) > 0 && RenderProbe::red(r, 150, 77) > 170 &&
                RenderProbe::red(r, 150, 115) < 120,
            "detached note halo and leading highlight");
    v[Reverse] = 1;
    r.draw(h, p, audio, false, 2.6);
    require(RenderProbe::red(r, 150, 182) > 170 && RenderProbe::red(r, 150, 144) < 120,
            "mirrored leading highlight");
    v[NoteHalo] = v[HeadLight] = 0;
    r.draw(h, p, audio, false, 2.6);
    require(!RenderProbe::alpha(r, 129, 144) && RenderProbe::red(r, 150, 176) < 30, "disabled lights");
    p = preset(Preset::Rainbow);
    r.clear();
    for (size_t i = 0; i < p.keys.size(); ++i)
        r.input(p, p.keys[i].scan, true, 3. + .12 * i);
    r.draw(h, p, audio, false, 3.85);
    RenderProbe::snapshot(r, L"rainbow.bmp");
}
static void renderChecks() {
    WNDCLASSW wc{};
    wc.lpszClassName = L"MusePiano.RenderCheck";
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    RegisterClassW(&wc);
    HWND h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 480,
                             260, nullptr, nullptr, wc.hInstance, nullptr);
    require(h != nullptr, "render window");
    Audio audio;
    periodChecks(h, audio);
    waveChecks(h, audio);
    Renderer renderer;
    auto p = preset(Preset::Simple);
    require(!renderer.draw(h, p, audio, false, 1) && renderer.painted, "static layered surface");
    require(RenderProbe::alpha(renderer, 0, 0) == 0 && RenderProbe::alpha(renderer, 150, 235) > 100,
            "transparent desktop and visible keycaps");
    renderer.input(p, 0x33, true, 1.1);
    require(!renderer.draw(h, p, audio, false, 1.15), "unconfigured input");
    renderer.input(p, 0x20, true, 2);
    renderer.input(p, 0x21, true, 2.01);
    renderer.input(p, 0x20, true, 2.1);
    require(renderer.draw(h, p, audio, false, 2.2), "held notes");
    require(RenderProbe::alpha(renderer, 150, 193) > 100 && RenderProbe::alpha(renderer, 270, 193) == 0,
            "visible notes only in pressed lanes");
    RenderProbe::snapshot(renderer, L"simple.bmp");
    require(!renderer.draw(h, p, audio, false, 20), "idle after full height");
    renderer.input(p, 0x20, false, 20.1);
    renderer.input(p, 0x21, false, 20.2);
    require(renderer.draw(h, p, audio, false, 20.3), "released tails");
    require(!renderer.draw(h, p, audio, false, 30), "retired tails");
    p = preset(Preset::Soft);
    for (Field f : {Bars, Flame, Burst, Glow, Wave, KeyBreath, KeySheen})
        p.values[f] = 1;
    for (auto &k : p.keys)
        renderer.input(p, k.scan, true, 40);
    double start = seconds();
    for (int i = 0; i < 240; ++i) {
        if (i == 120)
            p.values[Reverse] = 1;
        renderer.draw(h, p, audio, false, 40. + i / 120.);
        require(renderer.painted, "effect frame");
        if (i == 35)
            RenderProbe::snapshot(renderer, L"effects.bmp");
        if (i == 150)
            require(RenderProbe::alpha(renderer, 150, 185) > 0 && RenderProbe::alpha(renderer, 0, 185) == 0,
                    "inverted lane");
    }
    std::cout << "480x260, 4 held keys, all effects: " << (seconds() - start) * 1000 / 240
              << " ms/frame (render + layered update)\n";
    DestroyWindow(h);
}
static void audioChecks(const Str &silentProgram) {
    wchar_t current[MAX_PATH]{};
    GetModuleFileNameW(nullptr, current, MAX_PATH);
    // 低电平的短参考音用于确认真实回环链路及进程隔离，仅在显式测试时播放。
    constexpr unsigned frames = 48000;
    std::vector<BYTE> wav(44 + frames * 2);
    auto tag = [&](int pos, const char *v) { memcpy(&wav[pos], v, 4); };
    auto dword = [&](int pos, DWORD v) { memcpy(&wav[pos], &v, 4); };
    auto word = [&](int pos, WORD v) { memcpy(&wav[pos], &v, 2); };
    tag(0, "RIFF");
    dword(4, DWORD(wav.size() - 8));
    tag(8, "WAVE");
    tag(12, "fmt ");
    dword(16, 16);
    word(20, 1);
    word(22, 1);
    dword(24, 48000);
    dword(28, 96000);
    word(32, 2);
    word(34, 16);
    tag(36, "data");
    dword(40, frames * 2);
    for (unsigned i = 0; i < frames; ++i) {
        short x = short(75 * std::sin(i * 2 * std::numbers::pi * 750 / 48000));
        memcpy(wav.data() + 44 + i * 2, &x, 2);
    }
    Audio system, process, other;
    auto silentPath = std::filesystem::canonical(silentProgram).make_preferred().wstring();
    require(
        std::ranges::any_of(runningPrograms(),
                            [&](const Str &item) { return _wcsicmp(silentPath.c_str(), item.c_str()) == 0; }),
        "silent program exists");
    system.configure(true, {});
    process.configure(true, current);
    other.configure(true, silentPath);
    Sleep(950);
    require(PlaySoundW(reinterpret_cast<const wchar_t *>(wav.data()), nullptr,
                       SND_ASYNC | SND_MEMORY | SND_NODEFAULT) != FALSE,
            "reference playback");
    auto peak = [](Audio &audio) {
        Bins bins;
        unsigned rate;
        audio.snapshot(bins, rate);
        size_t band = size_t(std::round(750. * fftSize / rate));
        return *std::max_element(bins.begin() + band - 1, bins.begin() + band + 2);
    };
    float procPeak = 0, sysPeak = 0, otherPeak = 0;
    for (int i = 0; i < 60; ++i) {
        Sleep(16);
        procPeak = std::max(procPeak, peak(process));
        sysPeak = std::max(sysPeak, peak(system));
        otherPeak = std::max(otherPeak, peak(other));
    }
    PlaySoundW(nullptr, nullptr, 0);
    std::cout << "750 Hz peak (device, process, silent program): " << sysPeak << ", " << procPeak << ", "
              << otherPeak << "\n";
    require(procPeak > 0.00002f && sysPeak > 0.000001f && otherPeak < procPeak * .1f,
            "live audio capture or process isolation");
}
static void interactionChecks(const std::filesystem::path &file) {
    app.instance = GetModuleHandleW(nullptr);
    app.file = file;
    app.reset();
    WNDCLASSW wc{};
    wc.lpszClassName = L"MusePiano.InputCheck";
    wc.lpfnWndProc = overlayProc;
    wc.hInstance = app.instance;
    require(RegisterClassW(&wc) != 0, "input window class");
    app.overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
                                  L"MusePiano.InputCheck", L"", WS_POPUP, 0, 0, 480, 260, nullptr, nullptr,
                                  app.instance, nullptr);
    require(app.overlay != nullptr, "input overlay");
    app.place();
    ShowWindow(app.overlay, SW_SHOWNOACTIVATE);
    auto packet = [](unsigned scan, bool down) {
        RAWINPUT input{};
        input.header.dwType = RIM_TYPEKEYBOARD;
        input.data.keyboard.MakeCode = WORD(scan & 255);
        input.data.keyboard.Flags = WORD((scan & 256 ? RI_KEY_E0 : 0) | (down ? 0 : RI_KEY_BREAK));
        keyboardPacket(input, offsetof(RAWINPUT, data) + sizeof(RAWKEYBOARD), app.settings);
    };
    require(SUCCEEDED(RoInitialize(RO_INIT_SINGLETHREADED)), "settings apartment");
    Str openError;
    if (!app.openSettings(openError)) {
        std::cerr << utf8(openError) << "\n";
        shutdownWinui();
        RoUninitialize();
        throw std::runtime_error("open WinUI settings");
    }
    bool exposedAtReturn = exposesSettings(app.settings);
    IslandClose closeObservation{app.settings};
    require(app.openSettings(openError) && app.settings == closeObservation.host && !exposesSettings(app.settings),
            "opening settings again does not reveal a pending window early");
    auto islandHost = GetWindow(app.settings, GW_CHILD);
    require(islandHost && SetWindowSubclass(islandHost, observeIslandClose, 1,
                                           reinterpret_cast<DWORD_PTR>(&closeObservation)),
            "observe settings island destruction");
    auto pump = [] {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (translateWinuiMessage(message))
                continue;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    };
    require(waitUntil([&] {
        pump();
        return exposesSettings(app.settings);
    }), "settings eventually becomes visible");
    focusSettings(SettingsFocus::Preview);
    pump();
    packet(0x20, true);
    require(RenderProbe::held(app.renderer, 0x20), "configured key responds in the preview area");
    require(waitUntil([&] {
        pump();
        focusSettings(SettingsFocus::Name);
        pump();
        return settingsTyping();
    }), "WinUI name field has focus");
    packet(0x20, false);
    require(!RenderProbe::held(app.renderer, 0x20), "key releases after focus moves to text");
    packet(0x20, true);
    require(!RenderProbe::held(app.renderer, 0x20), "typing a name stays quiet");
    packet(0x20, false);
    focusSettings(SettingsFocus::Preview);
    app.recording = 1;
    packet(0x20, true);
    packet(0x20, true);
    require(app.recording == 0 && !RenderProbe::held(app.renderer, 0x20), "binding consumes held key");
    packet(0x20, false);
    packet(0x20, true);
    require(RenderProbe::held(app.renderer, 0x20), "fresh press after recording previews normally");
    app.closeSettings();
    require(closeObservation.destroyed, "settings closes its island");
    std::cout << "settings exposed before render dispatch: " << exposedAtReturn
              << ", exposed while destroying island: " << closeObservation.exposed << '\n';
    require(!exposedAtReturn && !closeObservation.exposed, "settings keeps the host hidden during island startup and teardown");
    require(app.openSettings(openError) && !exposesSettings(app.settings), "reopen starts hidden again");
    HWND pending = app.settings;
    app.closeSettings();
    pump();
    require(!app.settings && !IsWindow(pending), "closing before the first frame cancels the pending show");
    packet(0x33, true);
    packet(0x20, true);
    packet(0x20, true);
    packet(0x21, true);
    packet(0x20, false);
    require(RenderProbe::notes(app.renderer) == 2 && RenderProbe::held(app.renderer, 0x21) &&
                !RenderProbe::held(app.renderer, 0x20),
            "raw repeat and independent releases");
    RECT start;
    GetWindowRect(app.overlay, &start);
    auto drag = [&](int hit, int dx, int dy) {
        packet(0x138, true);
        require(app.editing && !(GetWindowLongPtrW(app.overlay, GWL_EXSTYLE) & WS_EX_TRANSPARENT),
                "hold edit key");
        RECT before;
        GetWindowRect(app.overlay, &before);
        POINT pt{hit == HTBOTTOMRIGHT ? before.right - 2 : before.left + 40,
                 hit == HTBOTTOMRIGHT ? before.bottom - 2 : before.top + 40};
        require(SendMessageW(app.overlay, WM_NCHITTEST, 0, MAKELPARAM(pt.x, pt.y)) == hit, "border hit test");
        SendMessageW(app.overlay, WM_NCLBUTTONDOWN, hit, MAKELPARAM(pt.x, pt.y));
        pt.x += dx;
        pt.y += dy;
        ScreenToClient(app.overlay, &pt);
        SendMessageW(app.overlay, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(pt.x, pt.y));
        packet(0x138, false);
        require(!app.editing && !GetCapture() && IsWindow(app.bar),
                "edit release restores pass-through and toolbar");
        require(IsWindowVisible(app.bar) && (GetWindowLongPtrW(app.bar, GWL_EXSTYLE) & WS_EX_NOACTIVATE) &&
                    SendMessageW(app.bar, WM_MOUSEACTIVATE, 0, 0) == MA_NOACTIVATE,
                "WinUI toolbar stays visible without activating");
    };
    drag(HTCAPTION, 23, 18);
    RECT moved;
    GetWindowRect(app.overlay, &moved);
    require(moved.left == start.left + 23 && moved.top == start.top + 18, "mouse move");
    SendMessageW(app.overlay, WM_COMMAND, QuickUndo, 0);
    GetWindowRect(app.overlay, &moved);
    require(EqualRect(&start, &moved) && !std::filesystem::exists(file), "layout undo");
    drag(HTBOTTOMRIGHT, 56, 32);
    GetWindowRect(app.overlay, &moved);
    require(moved.right == start.right + 56 && moved.bottom == start.bottom + 32, "corner resize");
    SendMessageW(app.overlay, WM_COMMAND, QuickSave, 0);
    Store saved;
    Str err;
    require(readStore(saved, file, err) && saved.active == builtinCount &&
                saved.profiles[builtinCount].values[Width] > 480,
            "save layout as custom preset");
    DestroyWindow(app.overlay);
    app.overlay = nullptr;
    shutdownWinui();
    RoUninitialize();
    std::filesystem::remove(file);
    std::cout << "keyboard packet, concurrent lanes, repeat, edit hold, edge hit test, drag, resize and "
                 "layout save/undo: OK\n";
}
int wmain(int argc, wchar_t **argv) {
    if (argc != 2)
        return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto name = L"MusePiano.Test." + std::to_wstring(GetCurrentProcessId());
    auto desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) {
        std::cerr << "private desktop unavailable " << GetLastError() << "\n";
        return 1;
    }
    auto dir = std::filesystem::temp_directory_path() / name;
    auto file = dir / L"profiles.cfg";
    PROCESS_INFORMATION process{};
    HWND overlay = nullptr;
    int result = 0;
    bool automationApartment = false;
    try {
        std::exception_ptr workerError;
        std::thread worker([&] {
            try {
                require(SetThreadDesktop(desktop) != FALSE, "switch to the isolated desktop");
                renderChecks();
                interactionChecks(dir / L"layout.cfg");
            } catch (...) {
                workerError = std::current_exception();
            }
        });
        worker.join();
        CloseDesktop(desktop);
        if (workerError)
            std::rethrow_exception(workerError);
        // WinUI 的跨进程辅助功能由当前交互桌面的 UI Automation 代理提供。
        require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)), "automation apartment");
        automationApartment = true;
        SettingsAutomation automation;
        STARTUPINFOW si{sizeof(si)};
        Str cmd = L"\"" + Str(argv[1]) + L"\" --config \"" + file.wstring() + L"\"";
        require(CreateProcessW(argv[1], cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si,
                               &process) != FALSE,
                "create application");
        overlay = waitWindow(L"MusePiano.Overlay", process.dwProcessId);
        require(overlay != nullptr, "startup window");
        Sleep(800);
        PROCESS_MEMORY_COUNTERS_EX mem{};
        GetProcessMemoryInfo(process.hProcess, reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&mem),
                             sizeof(mem));
        auto cpu = ticks(process.hProcess);
        Sleep(2000);
        std::cout << "idle over 2 s: " << (ticks(process.hProcess) - cpu) / 10000. << " ms CPU, "
                  << mem.WorkingSetSize / 1048576. << " MiB working set, " << mem.PrivateUsage / 1048576.
                  << " MiB private commit\n";
        require(!std::filesystem::exists(file), "startup wrote config");
        if (GetEnvironmentVariableW(L"MUSEPIANO_AUDIO_CHECK", nullptr, 0))
            audioChecks(argv[1]);
        SendMessageW(overlay, TrayEvent, 1, WM_LBUTTONUP);
        require(!IsWindowVisible(overlay), "tray hide");
        SendMessageW(overlay, TrayEvent, 1, WM_LBUTTONUP);
        require(IsWindowVisible(overlay), "tray show");
        auto openTray = [&] {
            SendMessageW(overlay, TrayEvent, 1, WM_RBUTTONUP);
            auto menu = waitWindow(L"MusePiano.TrayMenu", process.dwProcessId);
            require(menu != nullptr, "WinUI tray menu host");
            return menu;
        };
        automation.press(openTray(), ShowHide);
        require(waitUntil([&] { return !IsWindowVisible(overlay); }), "WinUI tray menu hides overlay");
        automation.press(openTray(), ShowHide);
        require(waitUntil([&] { return IsWindowVisible(overlay); }), "WinUI tray menu shows overlay");
        automation.press(openTray(), OpenSettings);
        HWND settings = waitSettings(process.dwProcessId);
        RECT initial{}, preview{}, restored{};
        GetWindowRect(overlay, &initial);
        auto dpi = GetDpiForWindow(settings);
        require(SetWindowPos(settings, nullptr, 0, 0, MulDiv(700, dpi, 96), MulDiv(560, dpi, 96),
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE), "resize settings to compact width");
        automation.searchFor(settings, L"窗口宽");
        auto width = automation.field(settings, Width);
        RECT editor{}, save{}, window{};
        auto saveButton = automation.control(settings, Save);
        GetWindowRect(settings, &window);
        require(waitUntil([&] {
            BOOL focused = FALSE;
            return SUCCEEDED(width->get_CurrentHasKeyboardFocus(&focused)) && focused &&
                   SUCCEEDED(width->get_CurrentBoundingRectangle(&editor)) &&
                   SUCCEEDED(saveButton->get_CurrentBoundingRectangle(&save)) &&
                   editor.left >= window.left && editor.top >= window.top && editor.right <= window.right &&
                   editor.bottom > editor.top && editor.bottom < save.top && save.bottom <= window.bottom;
        }), "search focuses the visible inline editor above the fixed footer at compact width");
        for (auto [first, second] : {std::pair{X, Y}, std::pair{Width, Height}}) {
            auto left = automation.field(settings, first);
            auto right = automation.field(settings, second);
            require(waitUntil([&] {
                RECT leftBounds{}, rightBounds{};
                return SUCCEEDED(left->get_CurrentBoundingRectangle(&leftBounds)) &&
                       SUCCEEDED(right->get_CurrentBoundingRectangle(&rightBounds)) &&
                       leftBounds.bottom > leftBounds.top && rightBounds.bottom > rightBounds.top &&
                       leftBounds.top == rightBounds.top && leftBounds.right < rightBounds.left &&
                       rightBounds.right <= window.right;
            }), "paired geometry editors share a visible row in the compact window");
        }
        automation.setText(width, L"604");
        require(waitUntil([&] {
            GetWindowRect(overlay, &preview);
            return preview.right - preview.left > initial.right - initial.left;
        }), "live size preview");
        SendMessageW(settings, WM_CLOSE, 0, 0);
        GetWindowRect(overlay, &restored);
        require(EqualRect(&initial, &restored) && !std::filesystem::exists(file), "cancel rollback");
        SendMessageW(overlay, WM_COMMAND, OpenSettings, 0);
        settings = waitSettings(process.dwProcessId);
        automation.setText(automation.control(settings, Name), L"测试方案");
        automation.page(settings, L"布局与窗口");
        checkSettingsWidth(automation, settings);
        automation.setText(automation.field(settings, Width), L"604");
        require(waitUntil([&] {
            RECT changed{};
            GetWindowRect(overlay, &changed);
            return EqualRect(&preview, &changed);
        }), "WinUI preview reached the value to save");
        automation.press(settings, Save);
        Store loaded;
        Str err;
        require(waitUntil([&] { return std::filesystem::exists(file); }) &&
                    readStore(loaded, file, err) && loaded.active == builtinCount &&
                    loaded.profiles[builtinCount].name == L"测试方案" &&
                    loaded.profiles[builtinCount].values[Width] == 604,
                "saved profile");
        automation.setText(automation.field(settings, Width), L"740");
        SendMessageW(settings, WM_CLOSE, 0, 0);
        GetWindowRect(overlay, &restored);
        require(EqualRect(&preview, &restored), "rollback to latest save");
        automation.trayProfile(openTray(), 1);
        require(waitUntil([&] { return readStore(loaded, file, err) && loaded.active == 1; }),
                "WinUI tray preset persistence");
        SendMessageW(overlay, WM_COMMAND, ProfileMenu + static_cast<unsigned>(Preset::Rainbow), 0);
        SendMessageW(overlay, WM_COMMAND, OpenSettings, 0);
        settings = waitSettings(process.dwProcessId);
        automation.searchFor(settings, L"显示文字");
        auto dLabel = automation.control(settings, L"key-label-32");
        auto fLabel = automation.control(settings, L"key-label-33");
        require(waitUntil([&] {
            BOOL focused = FALSE;
            return SUCCEEDED(dLabel->get_CurrentHasKeyboardFocus(&focused)) && focused;
        }), "search focuses the selected key's inline label editor");
        require(SUCCEEDED(fLabel->SetFocus()), "focus a different key's inline label editor");
        automation.setText(fLabel, L"第二键");
        auto moveUp = automation.control(settings, Up);
        require(waitUntil([&] {
            BOOL enabled = FALSE;
            return SUCCEEDED(moveUp->get_CurrentIsEnabled(&enabled)) && enabled;
        }), "focusing a key's label selects its track for reordering");
        automation.press(settings, Up);
        automation.page(settings, L"表面动画");
        automation.chooseDirection(settings);
        automation.page(settings, L"音符样式");
        automation.toggle(automation.field(settings, HeadLight));
        automation.press(settings, Save);
        require(waitUntil([&] { return readStore(loaded, file, err) && loaded.active >= builtinCount; }) &&
                    loaded.profiles[loaded.active].values[NoteSheenDirection] == 0 &&
                    loaded.profiles[loaded.active].values[HeadLight] == 0 &&
                    loaded.profiles[loaded.active].values[NoteHalo] == 1,
                "independent lights and saved wave direction");
        const auto &keys = loaded.profiles[loaded.active].keys;
        require(keys.size() == 4 && keys[0].scan == 0x21 && keys[0].label == L"第二键" &&
                    keys[1].scan == 0x20 && keys[1].label == L"D",
                "editing a key inline and moving it preserves the label on that physical key");
        SendMessageW(settings, WM_CLOSE, 0, 0);
        automation.press(openTray(), Exit);
        automation.disconnect();
        CoUninitialize();
        automationApartment = false;
        require(WaitForSingleObject(process.hProcess, 8000) == WAIT_OBJECT_0, "clean exit");
        DWORD exitCode = 0;
        require(GetExitCodeProcess(process.hProcess, &exitCode) && exitCode == 0, "successful exit status");
        std::cout
            << "WinUI Automation: overlay, visual states, preview, rollback, save and tray actions OK\n";
    } catch (const std::exception &e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        result = 1;
    }
    if (process.hProcess) {
        if (WaitForSingleObject(process.hProcess, 0) == WAIT_TIMEOUT) {
            if (overlay)
                PostMessageW(overlay, WM_CLOSE, 0, 0);
            if (WaitForSingleObject(process.hProcess, 1000) == WAIT_TIMEOUT)
                TerminateProcess(process.hProcess, 1);
        }
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
    }
    std::error_code ec;
    std::filesystem::remove(file, ec);
    std::filesystem::remove(dir, ec);
    if (automationApartment)
        CoUninitialize();
    return result;
}
