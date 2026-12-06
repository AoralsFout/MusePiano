#include "app.hpp"
#include "winui_host.hpp"
#include <dwmapi.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <utility>

namespace piano {
namespace {
namespace xaml = winui::xaml;
namespace ux = xaml::Controls;
using Island = xaml::Hosting::DesktopWindowXamlSource;
using xaml::Automation::AutomationProperties;
using winrt::box_value;
using winrt::hstring;

constexpr wchar_t layoutClass[] = L"MusePiano.Layout";
constexpr wchar_t trayMenuClass[] = L"MusePiano.TrayMenu";
constexpr UINT ShowTrayFlyout = WM_APP + 2;
Island layoutIsland{nullptr};
struct TrayMenu {
    HWND window{}, previousForeground{};
    Island island{nullptr};
    ux::Grid anchor{nullptr};
    ux::MenuFlyout flyout{nullptr};
} trayMenu;

HWND createHost(const wchar_t *name, const wchar_t *title, WNDPROC proc, DWORD style, const RECT &bounds) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = app.instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = name;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        winrt::throw_last_error();
    HWND host = CreateWindowExW(style | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, name, title, WS_POPUP | WS_CLIPCHILDREN,
                                bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                                nullptr, nullptr, app.instance, nullptr);
    winrt::check_bool(host != nullptr);
    return host;
}

void postCommand(unsigned command) {
    PostMessageW(app.overlay, WM_COMMAND, command, 0);
}

void automationId(const xaml::DependencyObject &element, unsigned command) {
    AutomationProperties::SetAutomationId(element, winrt::to_hstring(command));
}

ux::Button layoutButton(unsigned command, const wchar_t *title) {
    ux::Button button;
    automationId(button, command);
    button.Content(box_value(hstring{title}));
    button.IsTabStop(false);
    button.HorizontalAlignment(xaml::HorizontalAlignment::Stretch);
    button.VerticalAlignment(xaml::VerticalAlignment::Stretch);
    button.Click([command](const auto &, const auto &) { postCommand(command); });
    return button;
}

ux::Border layoutContent() {
    ux::Grid actions;
    actions.ColumnSpacing(8);
    ux::ColumnDefinition saveColumn, undoColumn;
    saveColumn.Width({3, xaml::GridUnitType::Star});
    undoColumn.Width({2, xaml::GridUnitType::Star});
    actions.ColumnDefinitions().Append(saveColumn);
    actions.ColumnDefinitions().Append(undoColumn);
    auto save = layoutButton(QuickSave, L"保存布局");
    save.Style(winui::style(L"AccentButtonStyle"));
    auto undo = layoutButton(QuickUndo, L"撤销");
    ux::Grid::SetColumn(undo, 1);
    actions.Children().Append(save);
    actions.Children().Append(undo);

    ux::Border panel;
    panel.Padding({8, 7, 8, 7});
    panel.BorderThickness({1, 1, 1, 1});
    panel.CornerRadius({8, 8, 8, 8});
    panel.Background(winui::brush(L"SolidBackgroundFillColorBaseBrush"));
    panel.BorderBrush(winui::brush(L"CardStrokeColorDefaultBrush"));
    panel.Child(actions);
    return panel;
}

RECT layoutBounds() {
    RECT overlay{};
    GetWindowRect(app.overlay, &overlay);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(app.overlay, MONITOR_DEFAULTTONEAREST), &monitor);
    const auto &work = monitor.rcWork;
    UINT dpi = GetDpiForWindow(app.overlay);
    int width = MulDiv(218, dpi, 96);
    int height = MulDiv(52, dpi, 96);
    int x = std::clamp(int(overlay.right - width), int(work.left),
                       std::max(int(work.left), int(work.right - width)));
    int y = overlay.bottom + height <= work.bottom ? overlay.bottom : overlay.top - height;
    y = std::clamp(y, int(work.top), std::max(int(work.top), int(work.bottom - height)));
    return {x, y, x + width, y + height};
}

LRESULT CALLBACK layoutProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SIZE:
        if (h == app.bar)
            winui::resize(layoutIsland, h);
        return 0;
    case WM_DPICHANGED:
        if (h == app.bar) {
            const auto bounds = reinterpret_cast<RECT *>(l);
            SetWindowPos(h, nullptr, bounds->left, bounds->top, bounds->right - bounds->left,
                         bounds->bottom - bounds->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    case WM_CLOSE:
        app.clearBar();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

ux::MenuFlyoutItem menuItem(unsigned command, const wchar_t *title, ux::Symbol symbol) {
    ux::MenuFlyoutItem item;
    item.Text(title);
    item.Icon(ux::SymbolIcon(symbol));
    automationId(item, command);
    item.Click([command](const auto &, const auto &) { postCommand(command); });
    return item;
}

ux::MenuFlyout trayContent() {
    ux::MenuFlyout flyout;
    flyout.Items().Append(menuItem(ShowHide, app.visible ? L"隐藏覆盖层" : L"显示覆盖层",
                                   app.visible ? ux::Symbol::View : ux::Symbol::Preview));
    flyout.Items().Append(menuItem(OpenSettings, L"设置…", ux::Symbol::Setting));
    ux::MenuFlyoutSubItem profiles;
    AutomationProperties::SetAutomationId(profiles, L"tray-profiles");
    profiles.Text(L"切换方案");
    profiles.Icon(ux::SymbolIcon(ux::Symbol::List));
    for (unsigned i = 0; i < app.saved.profiles.size(); ++i) {
        ux::RadioMenuFlyoutItem profile;
        profile.GroupName(L"profiles");
        profile.Text(hstring{app.saved.profiles[i].name});
        profile.IsChecked(app.selected == i);
        automationId(profile, ProfileMenu + i);
        // 单选项的辅助功能 Toggle 会更新选中态，但不会触发 Click。
        profile.RegisterPropertyChangedCallback(ux::RadioMenuFlyoutItem::IsCheckedProperty(),
            [i](const xaml::DependencyObject &sender, const auto &) {
                if (trayMenu.window && i != app.selected && sender.as<ux::RadioMenuFlyoutItem>().IsChecked())
                    postCommand(ProfileMenu + i);
            });
        profile.Click([i](const auto &, const auto &) {
            if (trayMenu.window && i == app.selected)
                postCommand(ProfileMenu + i);
        });
        profiles.Items().Append(profile);
    }
    flyout.Items().Append(profiles);
    flyout.Items().Append(ux::MenuFlyoutSeparator());
    flyout.Items().Append(menuItem(Exit, L"退出程序", ux::Symbol::Cancel));
    return flyout;
}

POINT menuAnchor(bool keyboard) {
    POINT cursor{};
    GetCursorPos(&cursor);
    if (keyboard) {
        NOTIFYICONIDENTIFIER icon{sizeof(icon), app.tray.hWnd, app.tray.uID};
        RECT bounds{};
        if (SUCCEEDED(Shell_NotifyIconGetRect(&icon, &bounds)))
            return {(bounds.left + bounds.right) / 2, (bounds.top + bounds.bottom) / 2};
    }
    return cursor;
}

LRESULT CALLBACK trayMenuProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case ShowTrayFlyout:
        if (h == trayMenu.window && trayMenu.anchor.XamlRoot()) {
            try {
                trayMenu.flyout.ShowAt(trayMenu.anchor);
            } catch (const winrt::hresult_error &failure) {
                app.dismissTrayMenu();
                app.notify(L"无法打开托盘菜单。 " + Str(failure.message()));
            }
        }
        return 0;
    case WM_SIZE:
        if (h == trayMenu.window)
            winui::resize(trayMenu.island, h);
        return 0;
    case WM_ACTIVATEAPP:
        if (!w && h == trayMenu.window)
            PostMessageW(h, WM_CLOSE, 0, 0);
        break;
    case WM_CLOSE:
        if (h == trayMenu.window)
            app.dismissTrayMenu();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
}

void App::clearBar() {
    auto host = std::exchange(bar, nullptr);
    if (layoutIsland) {
        layoutIsland.Close();
        layoutIsland = nullptr;
    }
    if (host)
        DestroyWindow(host);
    moved = false;
}

void App::quickBar() {
    if (settings || !visible)
        return;
    const auto bounds = layoutBounds();
    try {
        if (!bar) {
            const wchar_t *stage = L"初始化 WinUI";
            winui::start(stage);
            bar = createHost(layoutClass, L"布局", layoutProc, WS_EX_NOACTIVATE, bounds);
            const auto corners = DWMWCP_ROUNDSMALL;
            DwmSetWindowAttribute(bar, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
            winui::attach(layoutIsland, bar, layoutContent());
        }
        SetWindowPos(bar, HWND_TOPMOST, bounds.left, bounds.top, bounds.right - bounds.left,
                     bounds.bottom - bounds.top, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    } catch (const winrt::hresult_error &failure) {
        bool changed = moved;
        clearBar();
        moved = changed;
        notify(L"无法打开布局浮条。 " + Str(failure.message()));
    }
}

void App::popup(bool keyboard) {
    if (trayMenu.window)
        return;
    try {
        const wchar_t *stage = L"初始化 WinUI";
        winui::start(stage);
        auto cursor = menuAnchor(keyboard);
        trayMenu.previousForeground = GetForegroundWindow();
        HWND host = createHost(trayMenuClass, L"MusePiano 托盘菜单", trayMenuProc, 0,
                               {cursor.x, cursor.y, cursor.x + 1, cursor.y + 1});
        trayMenu.window = host;
        trayMenu.anchor = ux::Grid();
        trayMenu.flyout = trayContent();
        trayMenu.anchor.Loaded([host](const auto &, const auto &) {
            if (host == trayMenu.window)
                PostMessageW(host, ShowTrayFlyout, 0, 0);
        });
        trayMenu.flyout.Closed([host](const auto &sender, const auto &) {
            if (host == trayMenu.window && sender == trayMenu.flyout)
                PostMessageW(host, WM_CLOSE, 0, 0);
        });
        winui::attach(trayMenu.island, host, trayMenu.anchor);
        ShowWindow(host, SW_SHOW);
        SetForegroundWindow(host);
        trayMenu.anchor.UpdateLayout();
    } catch (const winrt::hresult_error &failure) {
        dismissTrayMenu();
        notify(L"无法打开托盘菜单。 " + Str(failure.message()));
    }
}

void App::dismissTrayMenu() {
    auto menu = std::exchange(trayMenu, {});
    if (!menu.window)
        return;
    HWND foreground = GetForegroundWindow();
    const bool restoreFocus = foreground == menu.window || GetAncestor(foreground, GA_ROOTOWNER) == menu.window;
    if (menu.flyout && menu.flyout.IsOpen())
        menu.flyout.Hide();
    if (menu.island)
        menu.island.Close();
    DestroyWindow(menu.window);
    if (restoreFocus && IsWindow(menu.previousForeground))
        SetForegroundWindow(menu.previousForeground);
}
}
