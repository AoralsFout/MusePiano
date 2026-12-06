#include "app.hpp"
#include "control_ids.hpp"
#undef GetCurrentTime // WinUser 宏与 WinUI 的 Storyboard 方法同名。
#include "winui_host.hpp"
#include <Microsoft.UI.Dispatching.Interop.h>
#include <winrt/Microsoft.UI.Interop.h>
#include <dwmapi.h>
#include <winrt/Microsoft.UI.Composition.h>
#include <winrt/Microsoft.UI.Content.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Hosting.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Markup.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Animation.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.XamlTypeInfo.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <chrono>
#include <cwctype>
#include <functional>
#include <sstream>
#include <iomanip>

STDAPI WindowsAppRuntime_EnsureIsLoaded();
namespace piano {
using namespace controls;
namespace {
namespace xaml = winrt::Microsoft::UI::Xaml;
namespace ux = xaml::Controls;
namespace uiInput = xaml::Input;
using winrt::box_value;
using winrt::hstring;
using winrt::unbox_value;
using winrt::Microsoft::UI::Dispatching::DispatcherQueueController;
using xaml::Automation::AutomationProperties;
using winui::brush;
using winui::style;

enum class Event { Action, Selection, Text, LostFocus, DropDown };
constexpr wchar_t settingsClass[] = L"MusePiano.Settings";
constexpr UINT_PTR settingsRevealTimer = 1;
constexpr UINT settingsRevealTimeoutMs = 400;
enum Page {
    HomePage,
    WindowPage,
    BindingsPage,
    KeysPage,
    NotesPage,
    SurfacePage,
    JunctionPage,
    SpectrumPage,
    StrikePage,
    PageCount
};
constexpr struct PageInfo {
    const wchar_t *title, *glyph, *description;
    std::optional<Group> group;
} pages[PageCount] = {
    {L"首页", L"\uE80F", L"", {}},
    {L"布局与窗口", L"\uE740", L"调整覆盖层的位置、尺寸和音符流动方式。", Layout},
    {L"监听按键", L"\uE765", L"设置触发音符的物理按键及轨道顺序。", {}},
    {L"键帽样式", L"\uE8D2", L"设置键帽、文字和按下时的外观。", Keys},
    {L"音符样式", L"\uE8D6", L"设置音符的形状、颜色和发光。", Notes},
    {L"表面动画", L"\uE7B8", L"调节键帽与音符的流光和呼吸。", Surface},
    {L"接缝特效", L"\uE8F1", L"调整键帽和音符交界处的光效。", Junction},
    {L"音频频谱", L"\uE767", L"从播放设备或指定应用采集声音，显示为柱形频谱。", Spectrum},
    {L"按下特效", L"\uE945", L"调节按键触发的粒子与波浪。", Strike},
};
struct FieldView {
    ux::Control input{nullptr};
    ux::TextBlock description{nullptr};
    ux::Button inherit{nullptr};
};
struct PageView {
    ux::StackPanel body{nullptr};
    ux::NavigationViewItem nav{nullptr};
};
struct SearchResult {
    Str label;
    Page page;
    std::optional<Field> field;
    int controlId = 0;
};
struct View {
    Page page = HomePage;
    int index = 0, scope = -1;
    bool sync = false, restoreHidden = false, opening = false;
    COLORREF hostBackground = RGB(243, 243, 243);
    std::vector<Str> sources;
    std::array<winrt::Windows::Foundation::IInspectable, ControlCount - Profiles> elements;
    std::array<FieldView, FieldCount> fields;
    std::array<PageView, PageCount> pages;
    xaml::Hosting::DesktopWindowXamlSource island{nullptr};
    ux::ContentDialog dialog{nullptr};
    ux::Grid root{nullptr};
    ux::ScrollViewer scroll{nullptr};
    ux::Grid scrollContent{nullptr};
    winrt::Microsoft::UI::Composition::Vector3KeyFrameAnimation pageSlide{nullptr};
    winrt::Windows::Foundation::IAsyncAction startupRender{nullptr};
    ux::StackPanel previewKeys{nullptr};
    ux::TextBlock description{nullptr};
} ui;
struct Runtime {
    DispatcherQueueController queue{nullptr};
    xaml::Application application{nullptr};
    xaml::Hosting::WindowsXamlManager manager{nullptr};
} runtime;
struct SettingsApplication : xaml::ApplicationT<SettingsApplication, xaml::Markup::IXamlMetadataProvider> {
    xaml::XamlTypeInfo::XamlControlsXamlMetaDataProvider controls{nullptr};

    auto provider() {
        if (!controls)
            controls = xaml::XamlTypeInfo::XamlControlsXamlMetaDataProvider();
        return controls;
    }
    auto GetXamlType(const winrt::Windows::UI::Xaml::Interop::TypeName &type) {
        return provider().GetXamlType(type);
    }
    auto GetXamlType(const hstring &name) { return provider().GetXamlType(name); }
    auto GetXmlnsDefinitions() { return provider().GetXmlnsDefinitions(); }
};
struct Sync {
    bool before = ui.sync;
    Sync() { ui.sync = true; }
    ~Sync() { ui.sync = before; }
};
template <typename T = xaml::FrameworkElement>
T control(int id) {
    return ui.elements[id - Profiles].as<T>();
}
void caption(int id, const Str &s) {
    auto element = control(id);
    if (auto text = element.try_as<ux::TextBlock>())
        text.Text(hstring{s});
    else if (auto edit = element.try_as<ux::TextBox>()) {
        if (edit.Text() != hstring{s})
            edit.Text(hstring{s});
    } else
        element.as<ux::ContentControl>().Content(box_value(hstring{s}));
}
Str content(int id) { return Str(control<ux::TextBox>(id).Text()); }
void show(int id, bool yes) {
    control(id).Visibility(yes ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
}
void enable(int id, bool yes) { control<ux::Control>(id).IsEnabled(yes); }

ux::Primitives::Selector selector(int id) { return control<ux::Primitives::Selector>(id); }
int selection(int id) { return selector(id).SelectedIndex(); }
void choose(int id, int index) { selector(id).SelectedIndex(index); }
void item(int id, const Str &label) {
    selector(id).Items().Append(box_value(hstring{label}));
}
void empty(int id) { selector(id).Items().Clear(); }
Str format(Field f, double x) {
    if (specs[f].kind == Direction)
        return x == 0 ? L"横向" : L"竖向";
    if (specs[f].kind == Color) {
        wchar_t buf[12];
        swprintf_s(buf, L"#%08X", unsigned(x));
        return buf;
    }
    if (specs[f].kind == Toggle)
        return x ? L"开启" : L"关闭";
    std::wostringstream os;
    os << std::setprecision(8) << x;
    return os.str();
}
bool parse(Field f, const Str &text, double &result) {
    if (text.empty())
        return false;
    wchar_t *end = nullptr;
    if (specs[f].kind == Color) {
        if (text.size() != 9 || text[0] != L'#' ||
            !std::all_of(text.begin() + 1, text.end(), [](wchar_t c) { return iswxdigit(c) != 0; }))
            return false;
        result = wcstoul(text.c_str() + 1, &end, 16);
    } else
        result = wcstod(text.c_str(), &end);
    return end && *end == 0 && accepts(f, result);
}
Key *selectedKey(int i) { return i >= 0 && i < int(app.draft.keys.size()) ? &app.draft.keys[i] : nullptr; }
Key *overrideKey() { return (ui.page == KeysPage || ui.page == NotesPage) ? selectedKey(ui.scope) : nullptr; }
int scopeControl() { return ui.page == NotesPage ? NoteScope : Scope; }
double value(Field f) {
    auto k = overrideKey();
    return k ? app.draft.get(f, *k) : app.draft.values[f];
}
void setValue(Field f, double v) {
    auto k = overrideKey();
    if (k)
        k->overrides[f] = v;
    else
        app.draft.values[f] = v;
}
void hint(const Str &s) {
    caption(Hint, s);
    show(Hint, !s.empty());
}
void status() {
    if (app.pendingDelete)
        caption(Status, L"待删除 · 保存后移除此方案");
    else if (app.dirty() || app.selected != app.saved.active)
        caption(Status, L"实时预览 · 有未保存的更改");
    else
        caption(Status, L"当前方案已载入");
}
Str fieldDescription(Field f) {
    const auto &spec = specs[f];
    if (spec.kind == Color)
        return L"#RRGGBBAA，最后两位是透明度";
    if (spec.kind == Number)
        return L"范围 " + format(f, spec.lo) + L" – " + format(f, spec.hi);
    return {};
}
bool activeField(Field f) {
    return pages[ui.page].group == specs[f].group;
}
void describeField(Field f, bool valid = true) {
    auto &row = ui.fields[f];
    auto description = fieldDescription(f);
    if (!valid)
        description = L"值无效 · " + description;
    auto key = overrideKey();
    if (key) {
        if (!description.empty())
            description += L" · ";
        description += key->overrides.contains(f) ? L"单键设置" : L"继承全局";
    }
    row.description.Text(hstring{description});
    row.description.Visibility(description.empty() ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
    if (row.inherit) {
        row.inherit.Visibility(key ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        row.inherit.IsEnabled(key && key->overrides.contains(f));
    }
}
void refreshField(Field f) {
    Sync lock;
    auto input = ui.fields[f].input;
    double v = value(f);
    switch (specs[f].kind) {
    case Number:
    case Color: {
        auto edit = input.as<ux::TextBox>();
        hstring formatted{format(f, v)};
        if (edit.Text() != formatted)
            edit.Text(formatted);
        break;
    }
    case Toggle:
        input.as<ux::ToggleSwitch>().IsOn(v != 0);
        break;
    case FrameRate:
    case Direction:
        input.as<ux::ComboBox>().SelectedIndex(v == (specs[f].kind == FrameRate ? 120 : 1) ? 1 : 0);
        break;
    }
    describeField(f);
}
void refreshFields() {
    for (int i = 0; i < FieldCount; ++i)
        if (activeField(Field(i)))
            refreshField(Field(i));
}
void changed(Field f, double v) {
    setValue(f, v);
    app.apply(f == X || f == Y || f == Width || f == Height);
    describeField(f);
    status();
}
ux::ListViewItem keyRow(const Key &key);
void updateKeyActions() {
    auto key = selectedKey(ui.index);
    enable(Remove, key);
    enable(Up, ui.index > 0);
    enable(Down, key && ui.index + 1 < int(app.draft.keys.size()));
}
void selectKey() {
    ui.index = std::min(ui.index, int(app.draft.keys.size()) - 1);
    if (ui.index < 0 && !app.draft.keys.empty())
        ui.index = 0;
    choose(KeyList, ui.index);
    updateKeyActions();
}
void listKeys() {
    Sync lock;
    auto items = selector(KeyList).Items();
    items.Clear();
    for (const auto &key : app.draft.keys)
        items.Append(keyRow(key));
    selectKey();
}
void populateSources() {
    Sync lock;
    ui.sources = runningPrograms();
    auto &path = app.draft.source;
    if (!path.empty() && std::find(ui.sources.begin(), ui.sources.end(), path) == ui.sources.end())
        ui.sources.push_back(path);
    std::sort(ui.sources.begin(), ui.sources.end(), [](auto &a, auto &b) {
        return std::filesystem::path(a).filename() < std::filesystem::path(b).filename();
    });
    empty(Source);
    item(Source, L"默认播放设备（扬声器）");
    int idx = 0;
    for (size_t i = 0; i < ui.sources.size(); ++i) {
        auto &exe = ui.sources[i];
        item(Source, std::filesystem::path(exe).filename().wstring() + L"  ·  " + exe);
        if (exe == path)
            idx = int(i + 1);
    }
    choose(Source, idx);
}
void refreshPage() {
    Sync lock;
    if (ui.page == WindowPage)
        caption(Bind, L"录入 · " + keyName(app.editScan));
    if (ui.page == KeysPage || ui.page == NotesPage) {
        int id = scopeControl();
        empty(id);
        item(id, L"全局样式 · 所有按键");
        for (auto &k : app.draft.keys)
            item(id, L"仅此键 · " + keyName(k.scan) + L"  " + k.label);
        if (!selectedKey(ui.scope))
            ui.scope = -1;
        choose(id, ui.scope + 1);
    }
    if (ui.page == SpectrumPage)
        populateSources();
    if (ui.page == BindingsPage)
        listKeys();
    refreshFields();
    status();
}
void moveKey(int from, int to) {
    auto &keys = app.draft.keys;
    if (from < 0 || to < 0 || to >= int(keys.size()) || from == to)
        return;
    Sync lock;
    auto list = control<ux::ListView>(KeyList);
    auto items = list.Items();
    auto item = items.GetAt(from);
    auto k = std::move(keys[from]);
    keys.erase(keys.begin() + from);
    keys.insert(keys.begin() + to, std::move(k));
    items.RemoveAt(from);
    items.InsertAt(to, item);
    ui.index = to;
    ui.scope = -1;
    selectKey();
    list.ScrollIntoView(item);
    app.apply();
    status();
}
void finishDrag() {
    Sync lock;
    auto list = selector(KeyList);
    auto &keys = app.draft.keys;
    if (list.Items().Size() != keys.size()) {
        listKeys();
        return;
    }
    auto prior = selectedKey(ui.index);
    unsigned selectedScan = prior ? prior->scan : 0;
    std::vector<Key> ordered;
    ordered.reserve(keys.size());
    for (const auto &entry : list.Items()) {
        auto scan = unbox_value<unsigned>(entry.as<ux::ListViewItem>().Tag());
        auto match = std::find_if(keys.begin(), keys.end(), [scan](const Key &key) { return key.scan == scan; });
        if (match == keys.end()) {
            listKeys();
            return;
        }
        if (scan == selectedScan)
            ui.index = int(ordered.size());
        ordered.push_back(*match);
    }
    keys = std::move(ordered);
    ui.scope = -1;
    selectKey();
    app.apply();
    status();
}
void colorPick(unsigned rgb, std::function<void(unsigned)> apply) {
    if (ui.dialog)
        return;
    ux::ColorPicker picker;
    picker.IsAlphaEnabled(false);
    picker.Color({255, uint8_t(rgb >> 16), uint8_t(rgb >> 8), uint8_t(rgb)});
    ux::ContentDialog dialog;
    dialog.XamlRoot(ui.root.XamlRoot());
    dialog.Title(box_value(hstring{L"选择颜色"}));
    dialog.Content(picker);
    dialog.PrimaryButtonText(L"应用");
    dialog.CloseButtonText(L"取消");
    dialog.DefaultButton(ux::ContentDialogButton::Primary);
    dialog.PrimaryButtonClick([picker, apply = std::move(apply)](auto &, auto &) {
        auto c = picker.Color();
        apply(unsigned(c.R) << 16 | unsigned(c.G) << 8 | unsigned(c.B));
    });
    dialog.Closed([](const auto &sender, const auto &) {
        if (ui.dialog == sender)
            ui.dialog = nullptr;
    });
    ui.dialog = dialog;
    dialog.ShowAsync();
}
void themeCaption() {
    wchar_t text[32];
    swprintf_s(text, L"主题色  #%06X", app.draft.themeRgb);
    caption(ThemePick, text);
}
void command(int id, Event event);
void dispatch(int id, Event event, const winrt::Windows::Foundation::IInspectable &sender) {
    // WinUI 可能在旧窗口关闭后才发送失焦通知。
    if (ui.root && ui.elements[id - Profiles] == sender)
        command(id, event);
}

template <typename T>
T make(int id, const wchar_t *label = L"") {
    T element;
    ui.elements[id - Profiles] = element;
    AutomationProperties::SetAutomationId(element, winrt::to_hstring(id));
    if (*label)
        AutomationProperties::SetName(element, label);
    return element;
}
ux::TextBlock text(int id, const wchar_t *label = L"") {
    auto element = make<ux::TextBlock>(id);
    element.Text(label);
    element.TextWrapping(xaml::TextWrapping::Wrap);
    return element;
}
ux::TextBlock label(const Str &value, const wchar_t *styleKey = L"BodyTextBlockStyle") {
    ux::TextBlock element;
    element.Style(style(styleKey));
    element.Text(hstring{value});
    element.TextWrapping(xaml::TextWrapping::Wrap);
    return element;
}
ux::Button button(int id, const wchar_t *label) {
    auto element = make<ux::Button>(id);
    element.Content(box_value(hstring{label}));
    element.Click([id](const auto &sender, const auto &) { dispatch(id, Event::Action, sender); });
    return element;
}
ux::TextBox edit(int id, const wchar_t *label, int maxLength = 0) {
    auto element = make<ux::TextBox>(id, label);
    element.MaxLength(maxLength);
    element.TextChanged([id](const auto &sender, const auto &) { dispatch(id, Event::Text, sender); });
    return element;
}
ux::ComboBox combo(int id, const wchar_t *label) {
    auto element = make<ux::ComboBox>(id, label);
    element.HorizontalAlignment(xaml::HorizontalAlignment::Stretch);
    element.SelectionChanged([id](const auto &sender, const auto &) { dispatch(id, Event::Selection, sender); });
    if (id == Source)
        element.DropDownOpened([id](const auto &sender, const auto &) { dispatch(id, Event::DropDown, sender); });
    return element;
}
ux::ListView list(int id, const wchar_t *label) {
    auto element = make<ux::ListView>(id, label);
    element.SelectionChanged([id](const auto &sender, const auto &) { dispatch(id, Event::Selection, sender); });
    return element;
}
ux::StackPanel stack(double spacing, bool horizontal = false) {
    ux::StackPanel panel;
    panel.Spacing(spacing);
    if (horizontal)
        panel.Orientation(ux::Orientation::Horizontal);
    return panel;
}
void children(const ux::Panel &panel, std::initializer_list<xaml::UIElement> items) {
    for (const auto &item : items)
        panel.Children().Append(item);
}
ux::Border card(const xaml::UIElement &child, bool fullRow = true) {
    ux::Border border;
    border.Background(brush(L"CardBackgroundFillColorDefaultBrush"));
    border.BorderBrush(brush(L"CardStrokeColorDefaultBrush"));
    border.BorderThickness({1, 1, 1, 1});
    const double radius = fullRow ? 6 : 4;
    border.CornerRadius({radius, radius, radius, radius});
    if (fullRow) {
        border.Padding({16, 12, 16, 12});
        border.MinHeight(64);
    } else
        border.Padding({8, 4, 8, 4});
    border.Child(child);
    return border;
}
void column(const ux::Grid &grid, double width, xaml::GridUnitType unit) {
    ux::ColumnDefinition definition;
    definition.Width({width, unit});
    grid.ColumnDefinitions().Append(definition);
}
void row(const ux::Grid &grid, xaml::GridUnitType unit) {
    ux::RowDefinition definition;
    definition.Height({1, unit});
    grid.RowDefinitions().Append(definition);
}
void place(const ux::Grid &grid, const xaml::FrameworkElement &element, int r, int c = 0) {
    ux::Grid::SetRow(element, r);
    ux::Grid::SetColumn(element, c);
    grid.Children().Append(element);
}
ux::FontIcon icon(const wchar_t *glyph, double size = 16) {
    ux::FontIcon element;
    element.FontFamily(xaml::Media::FontFamily(L"Segoe Fluent Icons"));
    element.Glyph(glyph);
    element.FontSize(size);
    AutomationProperties::SetAccessibilityView(element, xaml::Automation::Peers::AccessibilityView::Raw);
    return element;
}
ux::TextBlock secondary(const Str &value) {
    auto element = label(value, L"CaptionTextBlockStyle");
    element.Foreground(brush(L"TextFillColorSecondaryBrush"));
    return element;
}
ux::TextBlock sectionTitle(const wchar_t *title) {
    auto element = label(title, L"BodyStrongTextBlockStyle");
    AutomationProperties::SetHeadingLevel(element, xaml::Automation::Peers::AutomationHeadingLevel::Level2);
    return element;
}
ux::StackPanel section(const ux::StackPanel &page, const wchar_t *title) {
    auto group = stack(4);
    auto heading = sectionTitle(title);
    heading.Margin({0, 0, 0, 4});
    children(group, {heading});
    children(page, {group});
    return group;
}
ux::Border settingRow(const wchar_t *title, const ux::TextBlock &description,
                      const xaml::FrameworkElement &action, const wchar_t *glyph = nullptr) {
    using enum xaml::GridUnitType;
    ux::Grid layout;
    layout.ColumnSpacing(12);
    column(layout, 1, Star);
    column(layout, 1, Auto);
    auto summary = stack(2);
    summary.VerticalAlignment(xaml::VerticalAlignment::Center);
    children(summary, {label(title)});
    if (description)
        children(summary, {description});
    if (glyph) {
        ux::Grid withIcon;
        withIcon.ColumnSpacing(12);
        column(withIcon, 24, Pixel);
        column(withIcon, 1, Star);
        place(withIcon, icon(glyph), 0, 0);
        place(withIcon, summary, 0, 1);
        place(layout, withIcon, 0, 0);
    } else
        place(layout, summary, 0, 0);
    action.VerticalAlignment(xaml::VerticalAlignment::Center);
    place(layout, action, 0, 1);
    return card(layout);
}
ux::Border settingRow(const wchar_t *title, const wchar_t *description,
                      const xaml::FrameworkElement &action, const wchar_t *glyph) {
    return settingRow(title, secondary(description), action, glyph);
}
void fieldEvent(Field f, Event event, const winrt::Windows::Foundation::IInspectable &sender) {
    if (!ui.root || ui.sync || !activeField(f) || ui.fields[f].input != sender)
        return;
    if (event == Event::Text) {
        double parsed;
        if (parse(f, Str(sender.as<ux::TextBox>().Text()), parsed))
            changed(f, parsed);
        else
            describeField(f, false);
    } else if (event == Event::LostFocus)
        refreshField(f);
    else if (event == Event::Action)
        changed(f, sender.as<ux::ToggleSwitch>().IsOn());
    else if (event == Event::Selection) {
        int index = sender.as<ux::ComboBox>().SelectedIndex();
        if (index >= 0)
            changed(f, specs[f].kind == FrameRate ? 60 * (index + 1) : index);
    }
}
ux::TextBox fieldEdit(Field field) {
    ux::TextBox input;
    input.TextChanged([field](const auto &sender, const auto &) { fieldEvent(field, Event::Text, sender); });
    input.LostFocus([field](const auto &sender, const auto &) { fieldEvent(field, Event::LostFocus, sender); });
    return input;
}
void setFieldInput(Field field, const ux::Control &input) {
    ui.fields[field].input = input;
    AutomationProperties::SetName(input, specs[field].label);
    AutomationProperties::SetAutomationId(input, L"field-" + winrt::to_hstring(int(field)));
    input.VerticalAlignment(xaml::VerticalAlignment::Center);
}
ux::Border fieldCard(Field f) {
    const auto &spec = specs[f];
    auto &field = ui.fields[f];
    auto actions = stack(8, true);
    field.description = secondary(fieldDescription(f));
    const wchar_t *glyph = L"\uE9E9";
    switch (spec.kind) {
    case Number:
    case Color: {
        auto input = fieldEdit(f);
        input.Width(spec.kind == Color ? 114 : 108);
        if (spec.kind == Color)
            input.MaxLength(9);
        setFieldInput(f, input);
        if (spec.kind == Color)
            glyph = L"\uE790";
        break;
    }
    case Toggle: {
        ux::ToggleSwitch input;
        input.MinWidth(0);
        input.OnContent(box_value(hstring{L"开"}));
        input.OffContent(box_value(hstring{L"关"}));
        input.Toggled([f](const auto &sender, const auto &) { fieldEvent(f, Event::Action, sender); });
        setFieldInput(f, input);
        glyph = L"\uE95D";
        break;
    }
    case FrameRate:
    case Direction: {
        ux::ComboBox input;
        input.MinWidth(108);
        bool fps = spec.kind == FrameRate;
        input.Items().Append(box_value(hstring{fps ? L"60 FPS" : L"横向"}));
        input.Items().Append(box_value(hstring{fps ? L"120 FPS" : L"竖向"}));
        input.SelectionChanged(
            [f](const auto &sender, const auto &) { fieldEvent(f, Event::Selection, sender); });
        setFieldInput(f, input);
        glyph = fps ? L"\uE916" : L"\uE8AB";
        break;
    }
    }
    children(actions, {field.input});
    if (spec.kind == Color) {
        ux::Button pick;
        pick.Content(icon(L"\uE790"));
        auto name = Str(L"选择") + spec.label;
        AutomationProperties::SetName(pick, hstring{name});
        ux::ToolTipService::SetToolTip(pick, box_value(hstring{name}));
        pick.Click([f, input = winrt::make_weak(field.input)](const auto &, const auto &) {
            auto rgba = unsigned(value(f));
            auto scope = ui.scope;
            auto profile = app.selected;
            colorPick(rgba >> 8, [f, input, scope, profile, rgba](unsigned rgb) {
                if (ui.root && input.get() == ui.fields[f].input && activeField(f) &&
                    scope == ui.scope && profile == app.selected) {
                    changed(f, double(rgb << 8 | (rgba & 255)));
                    refreshField(f);
                }
            });
        });
        children(actions, {pick});
    }
    if (localStyle(f)) {
        ux::Button inherit;
        inherit.Content(box_value(hstring{L"恢复继承"}));
        AutomationProperties::SetName(inherit, hstring{Str(spec.label) + L"：恢复继承"});
        inherit.Click([f](const auto &sender, const auto &) {
            if (!ui.root || !activeField(f) || ui.fields[f].inherit != sender)
                return;
            if (auto key = overrideKey()) {
                key->overrides.erase(f);
                app.apply();
                refreshField(f);
                status();
            }
        });
        field.inherit = inherit;
        children(actions, {inherit});
    }
    return settingRow(spec.label, field.description, actions, glyph);
}
ux::Border geometryRow(const wchar_t *title, const wchar_t *glyph, Field first, Field second) {
    auto inputs = stack(16, true);
    for (Field field : {first, second}) {
        auto edit = fieldEdit(field);
        edit.Header(box_value(hstring{specs[field].label}));
        setFieldInput(field, edit);
        auto entry = stack(4);
        entry.Width(128);
        auto &description = ui.fields[field].description;
        description = secondary(fieldDescription(field));
        children(entry, {edit, description});
        children(inputs, {entry});
    }
    return settingRow(title, ux::TextBlock{nullptr}, inputs, glyph);
}
void fieldSection(Page page, const wchar_t *title, std::initializer_list<Field> fields) {
    auto group = section(ui.pages[page].body, title);
    for (Field field : fields)
        children(group, {fieldCard(field)});
}
void refreshPreviewKeys() {
    ui.previewKeys.Children().Clear();
    const auto &keys = app.draft.keys;
    for (size_t i = 0; i < std::min<size_t>(keys.size(), 6); ++i) {
        auto key = label(keyName(keys[i].scan), L"BodyStrongTextBlockStyle");
        key.MaxWidth(60);
        key.TextTrimming(xaml::TextTrimming::CharacterEllipsis);
        key.TextWrapping(xaml::TextWrapping::NoWrap);
        auto cap = card(key, false);
        children(ui.previewKeys, {cap});
    }
    if (keys.empty())
        children(ui.previewKeys, {secondary(L"尚未配置监听按键")});
    else if (keys.size() > 6)
        children(ui.previewKeys, {secondary(L"+" + std::to_wstring(keys.size() - 6))});
}
void slidePage() {
    if (ui.pageSlide)
        ui.scrollContent.StopAnimation(ui.pageSlide);
    if (!winrt::Windows::UI::ViewManagement::UISettings().AnimationsEnabled())
        return;
    if (!ui.pageSlide) {
        using namespace winrt::Microsoft::UI::Composition;
        auto visual = xaml::Hosting::ElementCompositionPreview::GetElementVisual(ui.scrollContent);
        auto compositor = visual.Compositor();
        ui.pageSlide = compositor.CreateVector3KeyFrameAnimation();
        ui.pageSlide.Target(L"Translation");
        ui.pageSlide.Duration(std::chrono::milliseconds(200));
        ui.pageSlide.StopBehavior(AnimationStopBehavior::SetToFinalValue);
        ui.pageSlide.InsertKeyFrame(0.0f, {0.0f, 24.0f, 0.0f});
        ui.pageSlide.InsertKeyFrame(1.0f, {}, compositor.CreateCubicBezierEasingFunction({0.16f, 1.0f}, {0.3f, 1.0f}));
    }
    ui.scrollContent.StartAnimation(ui.pageSlide);
}
void visit(Page next) {
    if (next == ui.page)
        return;
    Sync lock;
    ui.pages[ui.page].body.Visibility(xaml::Visibility::Collapsed);
    ui.page = next;
    app.recording = 0;
    hint(L"");
    caption(Heading, pages[next].title);
    ui.description.Text(pages[next].description);
    bool home = next == HomePage;
    ui.description.Visibility(home ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
    ui.previewKeys.Visibility(home ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
    if (home)
        refreshPreviewKeys();
    ui.pages[next].body.Visibility(xaml::Visibility::Visible);
    control<ux::NavigationView>(Pages).SelectedItem(ui.pages[next].nav);
    refreshPage();
    ui.scroll.ChangeView(nullptr, 0.0, nullptr, true);
    slidePage();
}
void homePage() {
    using enum xaml::GridUnitType;
    auto body = ui.pages[HomePage].body;
    auto profile = section(body, L"当前方案");
    auto profiles = combo(Profiles, L"已保存的方案");
    profiles.Width(200);
    children(profile, {settingRow(L"已保存的方案", L"切换后立即预览该方案。", profiles, L"\uE8B7")});
    auto name = edit(Name, L"方案名称", 64);
    name.Width(200);
    children(profile, {settingRow(L"方案名称", L"编辑内置方案时，保存为自定义方案。", name, L"\uE70F")});
    auto profileActions = stack(8, true);
    children(profileActions, {button(Duplicate, L"复制方案"), button(Delete, L"删除方案")});
    children(profile, {settingRow(L"管理方案", L"复制或删除在保存后生效。", profileActions, L"\uE8C8")});

    auto shortcuts = section(body, L"快速入口");
    ux::Grid tiles;
    for (int i = 0; i < 4; ++i)
        row(tiles, Auto);
    column(tiles, 1, Star);
    column(tiles, 1, Star);
    for (int i = 0; i < 4; ++i) {
        Page target = static_cast<Page>(WindowPage + i);
        ux::Button tile;
        tile.HorizontalAlignment(xaml::HorizontalAlignment::Stretch);
        tile.HorizontalContentAlignment(xaml::HorizontalAlignment::Stretch);
        tile.MinHeight(60);
        tile.Padding({12, 8, 12, 8});
        AutomationProperties::SetName(tile, pages[target].title);
        ux::Grid content;
        content.ColumnSpacing(12);
        column(content, 24, Pixel);
        column(content, 1, Star);
        column(content, 12, Pixel);
        place(content, icon(pages[target].glyph), 0, 0);
        place(content, label(pages[target].title), 0, 1);
        place(content, icon(L"\uE76C", 12), 0, 2);
        tile.Content(content);
        tile.Click([target](const auto &, const auto &) {
            visit(target);
            ui.pages[target].nav.Focus(xaml::FocusState::Programmatic);
        });
        place(tiles, tile, i);
    }
    tiles.SizeChanged([](const winrt::Windows::Foundation::IInspectable &sender, const xaml::SizeChangedEventArgs &args) {
        auto grid = sender.as<ux::Grid>();
        bool two = args.NewSize().Width >= 620;
        grid.ColumnDefinitions().GetAt(1).Width({two ? 1.0 : 0.0, two ? Star : Pixel});
        grid.ColumnSpacing(two ? 8 : 0);
        for (unsigned i = 0; i < grid.Children().Size(); ++i) {
            auto tile = grid.Children().GetAt(i).as<ux::Button>();
            ux::Grid::SetColumn(tile, two ? i % 2 : 0);
            ux::Grid::SetRow(tile, two ? i / 2 : i);
            tile.Margin({0, 0, 0, 4});
        }
    });
    children(shortcuts, {tiles});

    auto theme = section(body, L"配色");
    auto themeActions = stack(8, true);
    children(themeActions, {button(ThemePick, L"主题色"), button(ThemeApply, L"应用到全部颜色")});
    children(theme, {settingRow(L"方案主题色", L"统一方案配色并保留每项透明度。", themeActions, L"\uE790")});
}
std::optional<int> keyRowIndex(const ux::ListViewItem &item) {
    if (!item || !ui.root || ui.sync || ui.page != BindingsPage)
        return {};
    unsigned index;
    if (!selector(KeyList).Items().IndexOf(item, index))
        return {};
    auto key = selectedKey(int(index));
    if (!key || key->scan != unbox_value<unsigned>(item.Tag()))
        return {};
    return int(index);
}
ux::ListViewItem keyRow(const Key &key) {
    using enum xaml::GridUnitType;
    auto name = keyName(key.scan);
    ux::ListViewItem item;
    item.Tag(box_value(key.scan));
    item.Style(style(L"ListViewItemExpanded"));
    item.HorizontalContentAlignment(xaml::HorizontalAlignment::Stretch);
    item.ContentTransitions(xaml::Media::Animation::TransitionCollection());
    AutomationProperties::SetName(item, hstring{name});
    AutomationProperties::SetAutomationId(item, L"key-" + winrt::to_hstring(key.scan));
    ux::Grid row;
    row.ColumnSpacing(12);
    column(row, 124, Pixel);
    column(row, 1, Star);
    auto grip = icon(L"\u283F");
    grip.FontFamily(xaml::Media::FontFamily(L"Segoe UI Symbol"));
    grip.Foreground(brush(L"TextFillColorSecondaryBrush"));
    grip.Width(20);
    grip.VerticalAlignment(xaml::VerticalAlignment::Center);
    ux::ToolTipService::SetToolTip(grip, box_value(hstring{L"拖动调整顺序"}));
    auto physicalKey = label(name, L"BodyStrongTextBlockStyle");
    physicalKey.HorizontalAlignment(xaml::HorizontalAlignment::Center);
    physicalKey.VerticalAlignment(xaml::VerticalAlignment::Center);
    physicalKey.TextWrapping(xaml::TextWrapping::NoWrap);
    physicalKey.TextTrimming(xaml::TextTrimming::CharacterEllipsis);
    auto keycap = card(physicalKey, false);
    keycap.Background(brush(L"ControlFillColorDefaultBrush"));
    keycap.BorderBrush(brush(L"ControlStrokeColorDefaultBrush"));
    keycap.BorderThickness({1, 1, 1, 3});
    keycap.CornerRadius({6, 6, 6, 6});
    keycap.Padding({8, 2, 8, 2});
    keycap.MinWidth(36);
    keycap.MaxWidth(96);
    keycap.MinHeight(32);
    keycap.VerticalAlignment(xaml::VerticalAlignment::Center);
    ux::ToolTipService::SetToolTip(keycap, box_value(hstring{name}));
    auto handle = stack(8, true);
    children(handle, {grip, keycap});
    place(row, handle, 0, 0);
    ux::TextBox editor;
    editor.Width(216);
    editor.HorizontalAlignment(xaml::HorizontalAlignment::Left);
    editor.Text(hstring{key.label});
    editor.MaxLength(48);
    editor.PlaceholderText(L"显示文字");
    AutomationProperties::SetName(editor, hstring{name + L" 的显示文字"});
    AutomationProperties::SetAutomationId(editor, L"key-label-" + winrt::to_hstring(key.scan));
    editor.GotFocus([weak = winrt::make_weak(item)](const auto &, const auto &) {
        if (auto index = keyRowIndex(weak.get()))
            choose(KeyList, *index);
    });
    editor.TextChanged([weak = winrt::make_weak(item)](const winrt::Windows::Foundation::IInspectable &sender,
                                                     const ux::TextChangedEventArgs &) {
        if (auto index = keyRowIndex(weak.get())) {
            auto &key = app.draft.keys[*index];
            const auto text = sender.as<ux::TextBox>().Text();
            if (key.label != std::wstring_view{text}) {
                key.label = std::wstring_view{text};
                app.apply(false, true);
                status();
            }
        }
    });
    place(row, editor, 0, 1);
    item.Content(row);
    return item;
}
void bindingsPage() {
    auto body = ui.pages[BindingsPage].body;
    auto add = button(Add, L"添加按键");
    children(body, {settingRow(L"录入物理按键", L"点击添加后，按一次要监听的键。", add, L"\uE765")});
    auto keys = list(KeyList, L"按键顺序");
    keys.MinHeight(84);
    keys.MaxHeight(232);
    // 展开式项模板通过这两个主题资源绘制拖动过程中未被抓起的轨道。
    auto resources = keys.Resources();
    resources.Insert(box_value(hstring{L"ListViewItemReorderTargetThemeOpacity"}), box_value(1.0));
    resources.Insert(box_value(hstring{L"ListViewItemReorderTargetThemeScale"}), box_value(1.0));
    xaml::Media::Animation::TransitionCollection transitions;
    transitions.Append(xaml::Media::Animation::ReorderThemeTransition());
    keys.ItemContainerTransitions(transitions);
    keys.CanDragItems(true);
    keys.CanReorderItems(true);
    keys.AllowDrop(true);
    keys.DragItemsStarting([](const auto &sender, const auto &) {
        if (ui.root && ui.elements[KeyList - Profiles] == sender)
            ui.sync = true;
    });
    keys.DragItemsCompleted([](const auto &sender, const auto &) {
        if (ui.root && ui.elements[KeyList - Profiles] == sender) {
            ui.sync = false;
            finishDrag();
        }
    });
    auto tracks = section(body, L"轨道顺序");
    auto order = stack(8);
    auto actions = stack(8, true);
    actions.HorizontalAlignment(xaml::HorizontalAlignment::Right);
    children(actions, {button(Up, L"上移"), button(Down, L"下移"), button(Remove, L"移除按键")});
    children(order, {secondary(L"拖动键帽左侧的手柄调整顺序，或使用上移和下移。"), keys, actions});
    children(tracks, {card(order)});
}
void createPages() {
    homePage();
    auto window = section(ui.pages[WindowPage].body, L"覆盖层");
    children(window, {settingRow(L"窗口编辑键", L"按住此键可以移动或缩放覆盖层。", button(Bind, L"录入"), L"\uE765")});
    children(window, {geometryRow(L"窗口位置", L"\uE7C2", X, Y),
                      geometryRow(L"窗口尺寸", L"\uE740", Width, Height)});
    fieldSection(WindowPage, L"音符与动画", {Reverse, Gap, Speed, Fps});

    bindingsPage();
    for (Page p : {KeysPage, NotesPage}) {
        auto scope = combo(p == KeysPage ? Scope : NoteScope, L"编辑范围");
        scope.Width(200);
        ux::ToolTipService::SetToolTip(scope, box_value(hstring{L"切换全局样式或单键样式"}));
        children(ui.pages[p].body, {settingRow(L"编辑范围", L"选择全局样式或单独设置一个键。", scope, L"\uE765")});
    }
    fieldSection(KeysPage, L"键帽外观", {KeyW, KeyH, KeyBg, KeyEdge, KeyLine, KeyRadius, TextColor, TextSize});
    fieldSection(KeysPage, L"按下状态", {ActiveBg, ActiveEdge, ActiveText, Transition});
    fieldSection(NotesPage, L"音符外观", {NoteW, NoteBg, NoteEdge, NoteLine, NoteRadius});
    fieldSection(NotesPage, L"外发光", {NoteHalo, HaloRadius, HaloColor});
    fieldSection(NotesPage, L"头部亮光", {HeadLight, HeadColor});
    fieldSection(SurfacePage, L"流光", {KeySheen, KeySheenDirection, KeySheenPeriod, NoteSheen,
                                       NoteSheenDirection, NoteSheenPeriod, SheenPower, SheenSpacing});
    fieldSection(SurfacePage, L"呼吸", {KeyBreath, KeyBreathPeriod, NoteBreath, NoteBreathPeriod, BreathPower});
    fieldSection(JunctionPage, L"粒子火焰", {Flame, FlameColor, FlameLife, FlameCount});
    fieldSection(JunctionPage, L"流动光", {Glow, GlowColor});
    auto spectrum = section(ui.pages[SpectrumPage].body, L"信号来源");
    auto source = combo(Source, L"采集来源");
    source.Width(232);
    children(spectrum, {fieldCard(Bars),
                        settingRow(L"采集来源", L"选择默认播放设备或指定应用。", source, L"\uE767")});
    fieldSection(SpectrumPage, L"频谱外观", {BarColor, BarDim, BarLit, BarW, BarActiveW, BarGap});
    fieldSection(StrikePage, L"粒子喷射", {Burst, BurstColor, BurstCount, BurstRange});
    fieldSection(StrikePage, L"波浪", {Wave, WaveColor, WaveRange});
    fieldSection(StrikePage, L"共享参数", {StrikeLife});
}
std::vector<SearchResult> findSettings(Str query) {
    auto first = query.find_first_not_of(L" \t\r\n");
    if (first == Str::npos)
        return {};
    query = query.substr(first, query.find_last_not_of(L" \t\r\n") - first + 1);
    for (auto &ch : query)
        ch = wchar_t(towlower(ch));
    std::vector<SearchResult> results;
    auto add = [&](const wchar_t *title, Page page, std::optional<Field> field = {}, int id = 0) {
        Str name = title;
        Str path = name == pages[page].title ? name : name + L"  ·  " + pages[page].title;
        Str searchable = path;
        for (auto &ch : searchable)
            ch = wchar_t(towlower(ch));
        if (searchable.find(query) != Str::npos)
            results.push_back({std::move(path), page, field, id});
    };
    for (int i = 0; i < PageCount; ++i)
        add(pages[i].title, static_cast<Page>(i));
    add(L"已保存的方案", HomePage, {}, Profiles);
    add(L"方案名称", HomePage, {}, Name);
    add(L"方案主题色", HomePage, {}, ThemePick);
    add(L"窗口编辑键", WindowPage, {}, Bind);
    add(L"窗口位置", WindowPage, X);
    add(L"窗口尺寸", WindowPage, Width);
    add(L"添加按键", BindingsPage, {}, Add);
    add(L"显示文字", BindingsPage, {}, KeyList);
    add(L"采集来源", SpectrumPage, {}, Source);
    for (int p = WindowPage; p < PageCount; ++p)
        for (int i = 0; i < FieldCount; ++i)
            if (pages[p].group == specs[i].group)
                add(specs[i].label, static_cast<Page>(p), Field(i));
    return results;
}
ux::AutoSuggestBox searchBox() {
    auto search = make<ux::AutoSuggestBox>(Search, L"搜索设置");
    search.PlaceholderText(L"搜索设置");
    search.QueryIcon(icon(L"\uE721"));
    search.MaxWidth(432);
    search.HorizontalAlignment(xaml::HorizontalAlignment::Left);
    search.MinWidth(240);
    search.TextChanged([](const ux::AutoSuggestBox &sender, const ux::AutoSuggestBoxTextChangedEventArgs &args) {
        if (args.Reason() != ux::AutoSuggestionBoxTextChangeReason::UserInput)
            return;
        auto input = Str(sender.Text());
        auto results = findSettings(input);
        auto suggestions = winrt::single_threaded_vector<winrt::Windows::Foundation::IInspectable>();
        for (auto &result : results)
            suggestions.Append(box_value(hstring{result.label}));
        bool hasQuery = input.find_first_not_of(L" \t\r\n") != Str::npos;
        if (hasQuery && results.empty())
            suggestions.Append(box_value(hstring{L"未找到匹配的设置"}));
        sender.ItemsSource(suggestions);
        sender.IsSuggestionListOpen(hasQuery);
    });
    search.UpdateTextOnSelect(false);
    search.QuerySubmitted([](const ux::AutoSuggestBox &sender, const ux::AutoSuggestBoxQuerySubmittedEventArgs &args) {
        auto results = findSettings(Str(args.QueryText()));
        if (results.empty())
            return;
        auto result = results.begin();
        if (auto suggestion = args.ChosenSuggestion()) {
            auto selected = unbox_value<hstring>(suggestion);
            result = std::find_if(results.begin(), results.end(),
                                  [&selected](const auto &r) { return r.label == selected; });
        }
        if (result == results.end())
            return;
        auto target = *result;
        sender.Text(L"");
        visit(target.page);
        ui.root.UpdateLayout();
        xaml::FrameworkElement element = target.field ? ui.fields[*target.field].input :
            target.controlId ? control(target.controlId) : control(Heading);
        if (target.controlId == KeyList) {
            auto list = element.as<ux::ListView>();
            if (auto item = list.SelectedItem().try_as<ux::ListViewItem>()) {
                list.ScrollIntoView(item);
                ui.root.UpdateLayout();
                element = item.Content().as<ux::Grid>().Children().GetAt(1).as<ux::TextBox>();
            } else
                element = control(Add);
        }
        element.StartBringIntoView();
        if (auto action = element.try_as<ux::Control>())
            action.Focus(xaml::FocusState::Programmatic);
        else
            ui.pages[target.page].nav.Focus(xaml::FocusState::Programmatic);
    });
    search.KeyDown([](const winrt::Windows::Foundation::IInspectable &sender, const uiInput::KeyRoutedEventArgs &args) {
        auto search = sender.as<ux::AutoSuggestBox>();
        if (args.Key() == winrt::Windows::System::VirtualKey::Escape && !search.Text().empty()) {
            args.Handled(true);
            search.Text(L"");
            search.IsSuggestionListOpen(false);
        }
    });
    return search;
}
void createControls() {
    using enum xaml::GridUnitType;
    ui.root = ux::Grid();
    ui.root.TabFocusNavigation(uiInput::KeyboardNavigationMode::Cycle);
    ui.root.Background(brush(L"SolidBackgroundFillColorBaseBrush"));

    auto navigation = make<ux::NavigationView>(Pages, L"设置分类");
    navigation.IsSettingsVisible(false);
    navigation.IsBackButtonVisible(ux::NavigationViewBackButtonVisible::Collapsed);
    navigation.PaneDisplayMode(ux::NavigationViewPaneDisplayMode::Auto);
    navigation.CompactModeThresholdWidth(0);
    navigation.ExpandedModeThresholdWidth(832);
    navigation.CompactPaneLength(48);
    navigation.OpenPaneLength(204);

    auto body = stack(16);
    body.MaxWidth(1000);
    body.Padding({24, 8, 24, 24});
    ux::Grid pageHeader;
    pageHeader.ColumnSpacing(12);
    column(pageHeader, 1, Star);
    column(pageHeader, 1, Auto);
    auto heading = text(Heading, pages[ui.page].title);
    heading.Style(style(L"TitleTextBlockStyle"));
    AutomationProperties::SetHeadingLevel(heading, xaml::Automation::Peers::AutomationHeadingLevel::Level1);
    ui.description = secondary(pages[ui.page].description);
    ui.description.Visibility(xaml::Visibility::Collapsed);
    auto title = stack(4);
    children(title, {heading, ui.description});
    place(pageHeader, title, 0, 0);
    ui.previewKeys = stack(4, true);
    ui.previewKeys.VerticalAlignment(xaml::VerticalAlignment::Center);
    place(pageHeader, ui.previewKeys, 0, 1);
    children(body, {pageHeader});

    for (int i = 0; i < PageCount; ++i) {
        if (i == KeysPage) {
            ux::NavigationViewItemHeader group;
            group.Content(box_value(hstring{L"外观与特效"}));
            navigation.MenuItems().Append(group);
        }
        auto &page = ui.pages[i];
        page.nav = ux::NavigationViewItem();
        page.nav.Icon(icon(pages[i].glyph));
        page.nav.Tag(box_value(i));
        page.nav.Content(box_value(hstring{pages[i].title}));
        navigation.MenuItems().Append(page.nav);
        page.body = stack(20);
        page.body.Visibility(i == ui.page ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        children(body, {page.body});
    }
    navigation.SelectedItem(ui.pages[ui.page].nav);
    navigation.SelectionChanged([](const ux::NavigationView &sender, const ux::NavigationViewSelectionChangedEventArgs &args) {
        if (!ui.root || ui.sync || ui.elements[Pages - Profiles] != sender)
            return;
        if (auto item = args.SelectedItem().try_as<ux::NavigationViewItem>())
            visit(static_cast<Page>(unbox_value<int>(item.Tag())));
    });

    ux::Grid pane;
    row(pane, Auto);
    row(pane, Star);
    row(pane, Auto);
    ux::Grid toolbar;
    toolbar.MaxWidth(1000);
    toolbar.Margin({24, 12, 24, 12});
    toolbar.ColumnSpacing(12);
    column(toolbar, 1, Star);
    column(toolbar, 1, Auto);
    auto search = searchBox();
    search.HorizontalAlignment(xaml::HorizontalAlignment::Stretch);
    place(toolbar, search, 0, 0);
    auto trial = button(Trial, L"试按");
    AutomationProperties::SetName(trial, L"试按区，点击后按已配置的键");
    ux::ToolTipService::SetToolTip(trial, box_value(hstring{L"点击后，按下已配置的键预览效果"}));
    place(toolbar, trial, 0, 1);
    place(pane, toolbar, 0);

    ui.scroll = ux::ScrollViewer();
    ui.scroll.HorizontalScrollMode(ux::ScrollMode::Disabled);
    ui.scroll.HorizontalScrollBarVisibility(ux::ScrollBarVisibility::Disabled);
    ui.scroll.VerticalScrollBarVisibility(ux::ScrollBarVisibility::Auto);
    ui.scroll.HorizontalContentAlignment(xaml::HorizontalAlignment::Stretch);
    // 滚动区占满视口，由内部网格将限宽正文居中。
    ui.scrollContent = ux::Grid();
    children(ui.scrollContent, {body});
    ui.scroll.Content(ui.scrollContent);
    place(pane, ui.scroll, 1);
    createPages();

    ux::Grid footer;
    footer.MaxWidth(1000);
    footer.Margin({24, 8, 24, 12});
    footer.ColumnSpacing(16);
    column(footer, 1, Star);
    column(footer, 1, Auto);
    auto activity = stack(2);
    activity.VerticalAlignment(xaml::VerticalAlignment::Center);
    auto state = text(Status);
    state.Style(style(L"CaptionTextBlockStyle"));
    state.Foreground(brush(L"TextFillColorSecondaryBrush"));
    auto message = text(Hint);
    message.Style(style(L"CaptionTextBlockStyle"));
    AutomationProperties::SetLiveSetting(message, xaml::Automation::Peers::AutomationLiveSetting::Polite);
    children(activity, {state, message});
    place(footer, activity, 0, 0);
    auto actions = stack(8, true);
    actions.VerticalAlignment(xaml::VerticalAlignment::Center);
    auto save = button(Save, L"保存");
    save.Style(style(L"AccentButtonStyle"));
    children(actions, {button(Defaults, L"恢复默认"), button(Close, L"关闭"), save});
    place(footer, actions, 0, 1);
    ux::Border footerSurface;
    footerSurface.Background(brush(L"CardBackgroundFillColorDefaultBrush"));
    footerSurface.BorderBrush(brush(L"CardStrokeColorDefaultBrush"));
    footerSurface.BorderThickness({0, 1, 0, 0});
    footerSurface.Child(footer);
    place(pane, footerSurface, 2);
    hint(L"");

    navigation.Content(pane);
    children(ui.root, {navigation});
    ui.root.KeyDown([](auto &, const uiInput::KeyRoutedEventArgs &args) {
        if (args.Key() == winrt::Windows::System::VirtualKey::Escape && !app.recording && !ui.dialog) {
            args.Handled(true);
            PostMessageW(app.settings, WM_CLOSE, 0, 0);
        }
    });
}
void command(int id, Event event) {
    if (ui.sync)
        return;
    if (id == Profiles && event == Event::Selection) {
        app.select(unsigned(selection(Profiles)), false);
        return;
    }
    if (id == Name && event == Event::Text) {
        app.draft.name = content(Name);
        status();
        return;
    }
    if ((id == Scope || id == NoteScope) && event == Event::Selection) {
        ui.scope = selection(id) - 1;
        refreshFields();
        return;
    }
    if (id == Source && event == Event::Selection) {
        int i = selection(Source);
        app.draft.source = i > 0 ? ui.sources[i - 1] : L"";
        app.apply();
        status();
        return;
    }
    if (id == Source && event == Event::DropDown) {
        populateSources();
        return;
    }
    if (id == KeyList && event == Event::Selection) {
        ui.index = selection(KeyList);
        updateKeyActions();
        return;
    }
    if (event != Event::Action)
        return;
    switch (id) {
    case ThemePick:
        colorPick(app.draft.themeRgb, [](unsigned rgb) {
            app.draft.themeRgb = rgb;
            themeCaption();
            status();
        });
        break;
    case ThemeApply:
        theme(app.draft, app.draft.themeRgb);
        app.apply();
        status();
        break;
    case Trial:
        focusSettings(SettingsFocus::Preview);
        break;
    case Add:
    case Bind:
        app.recording = id == Add ? 1 : 2;
        hint(L"请按一次目标键，切换分类可取消。");
        break;
    case Up:
        moveKey(ui.index, ui.index - 1);
        break;
    case Down:
        moveKey(ui.index, ui.index + 1);
        break;
    case Remove:
        if (selectedKey(ui.index)) {
            app.draft.keys.erase(app.draft.keys.begin() + ui.index);
            ui.scope = -1;
            listKeys();
            app.apply(false, true);
            status();
        }
        break;
    case Duplicate:
        app.copy = true;
        app.pendingDelete = false;
        app.draft.name = app.unique(app.draft.name + L" 副本");
        app.refreshSettings();
        focusSettings(SettingsFocus::Name);
        break;
    case Delete:
        app.pendingDelete = !app.pendingDelete;
        app.refreshSettings();
        break;
    case Defaults: {
        auto name = app.draft.name;
        app.draft = preset(app.selected < builtinCount ? static_cast<Preset>(app.selected) : Preset::Simple);
        app.draft.name = name;
        app.editScan = 0x138;
        app.pendingDelete = false;
        ui.scope = -1;
        app.apply(true, true);
        app.refreshSettings();
        break;
    }
    case Save:
        app.save();
        break;
    case Close:
        PostMessageW(app.settings, WM_CLOSE, 0, 0);
        break;
    }
}
}
void App::recorded(unsigned scan) {
    int mode = recording;
    recording = 0;
    if (mode == 2) {
        auto conflict = [&](const Profile &p) {
            return std::any_of(p.keys.begin(), p.keys.end(), [&](auto &k) { return k.scan == scan; });
        };
        if (conflict(draft)) {
            hint(L"此键已用于当前方案，请重新录入。");
            return;
        }
        for (size_t i = 0; i < saved.profiles.size(); ++i)
            if ((i != selected || i < builtinCount || copy) && conflict(saved.profiles[i])) {
                hint(L"此键已用于「" + saved.profiles[i].name + L"」。");
                return;
            }
        editScan = scan;
        refreshPage();
        hint(L"已更新编辑键。");
        return;
    }
    if (scan == editScan) {
        hint(L"此键是窗口编辑键，请换一个键。");
        return;
    }
    for (size_t i = 0; i < draft.keys.size(); ++i)
        if (draft.keys[i].scan == scan) {
            ui.index = int(i);
            listKeys();
            hint(L"此键已在列表中，已定位。");
            return;
        }
    draft.keys.push_back({scan, keyName(scan), {}});
    ui.index = int(draft.keys.size() - 1);
    listKeys();
    apply();
    status();
    hint(L"已添加，可修改显示文字。");
}
void App::refreshSettings() {
    if (!settings || !ui.root)
        return;
    Sync lock;
    empty(Profiles);
    for (auto &p : saved.profiles)
        item(Profiles, p.name);
    choose(Profiles, selected);
    caption(Name, draft.name);
    enable(Delete, selected >= builtinCount && !copy);
    caption(Delete, pendingDelete ? L"撤销删除" : L"删除方案");
    themeCaption();
    if (ui.page == HomePage)
        refreshPreviewKeys();
    if (!recording)
        hint(L"");
    refreshPage();
}
void App::updateGeometryFields() {
    if (!settings || !ui.root)
        return;
    if (ui.page == WindowPage)
        for (Field f : {X, Y, Width, Height})
            refreshField(f);
    status();
}
namespace winui {
xaml::Style style(const wchar_t *key) {
    return runtime.application.Resources().Lookup(box_value(hstring{key})).as<xaml::Style>();
}
xaml::Media::Brush brush(const wchar_t *key) {
    return runtime.application.Resources().Lookup(box_value(hstring{key})).as<xaml::Media::Brush>();
}
void start(const wchar_t *&stage) {
    if (runtime.manager && runtime.application.Resources())
        return;
    winrt::check_hresult(WindowsAppRuntime_EnsureIsLoaded());
    stage = L"创建 WinUI 调度队列";
    if (!runtime.queue)
        runtime.queue = DispatcherQueueController::CreateOnCurrentThread();
    stage = L"创建 WinUI 应用对象";
    if (!runtime.application)
        runtime.application = winrt::make<SettingsApplication>();
    stage = L"初始化 XAML Islands";
    if (!runtime.manager)
        runtime.manager = xaml::Hosting::WindowsXamlManager::InitializeForCurrentThread();
    stage = L"加载 WinUI 主题资源";
    xaml::ResourceDictionary resources;
    resources.MergedDictionaries().Append(ux::XamlControlsResources());
    runtime.application.Resources(resources);
}
void resize(const xaml::Hosting::DesktopWindowXamlSource &island, HWND host) {
    if (!island)
        return;
    RECT bounds{};
    GetClientRect(host, &bounds);
    island.SiteBridge().MoveAndResize({0, 0, bounds.right, bounds.bottom});
}
void attach(xaml::Hosting::DesktopWindowXamlSource &island, HWND host, const xaml::UIElement &content) {
    island = xaml::Hosting::DesktopWindowXamlSource();
    island.Initialize(winrt::Microsoft::UI::GetWindowIdFromWindow(host));
    island.Content(content);
    resize(island, host);
    island.SiteBridge().Show();
}
}

namespace {
bool cloakSettings(HWND window, BOOL cloak) {
    return SUCCEEDED(DwmSetWindowAttribute(window, DWMWA_CLOAK, &cloak, sizeof(cloak)));
}
void stopSettingsReveal() {
    ui.opening = false;
    if (auto render = std::exchange(ui.startupRender, nullptr)) {
        if (render.Status() == winrt::Windows::Foundation::AsyncStatus::Started)
            render.Cancel();
    }
    if (app.settings)
        KillTimer(app.settings, settingsRevealTimer);
}
void revealSettings(bool frameRendered) {
    if (!ui.opening || !app.settings)
        return;
    stopSettingsReveal();
    if (frameRendered)
        DwmFlush();
    cloakSettings(app.settings, FALSE);
    ShowWindow(app.settings, SW_SHOW);
    SetForegroundWindow(app.settings);
    ui.pages[ui.page].nav.Focus(xaml::FocusState::Programmatic);
}
void prepareSettingsFrame() {
    auto root = winrt::make_weak(ui.root);
    ui.root.DispatcherQueue().TryEnqueue([root] {
        auto current = root.get();
        if (!current || current != ui.root || !ui.opening)
            return;
        try {
            ui.island.SystemBackdrop(xaml::Media::MicaBackdrop());
            current.Background(xaml::Media::SolidColorBrush(winrt::Windows::UI::Color{}));
        } catch (const winrt::hresult_error &) {
        }
        current.UpdateLayout();
        try {
            // 遮蔽的岛不一定收到屏幕绘制回调，主动请求一次离屏绘制并等待结果。
            xaml::Media::Imaging::RenderTargetBitmap frame;
            ui.startupRender = frame.RenderAsync(current, 1, 1);
            ui.startupRender.Completed([root, frame, queue = current.DispatcherQueue()](const auto &, auto status) {
                if (status != winrt::Windows::Foundation::AsyncStatus::Completed)
                    return;
                queue.TryEnqueue([root, frame] {
                    if (auto current = root.get(); current && current == ui.root && frame.PixelWidth() > 0)
                        revealSettings(true);
                });
            });
        } catch (const winrt::hresult_error &) {
        }
    });
}
void hideSettings(HWND window) {
    if (!IsWindowVisible(window))
        return;
    cloakSettings(window, TRUE);
    ShowWindow(window, SW_HIDE);
    DwmFlush();
}
void releaseSettingsView() {
    stopSettingsReveal();
    if (app.settings)
        hideSettings(app.settings);
    if (ui.dialog) {
        ui.dialog.Hide();
        ui.dialog = nullptr;
    }
    if (ui.island) {
        ui.island.Close();
        ui.island = nullptr;
    }
    ui.root = nullptr;
    ui.scroll = nullptr;
    ui.scrollContent = nullptr;
    ui.pageSlide = nullptr;
    ui.description = nullptr;
    ui.previewKeys = nullptr;
    ui.fields = {};
    ui.pages = {};
    ui.elements.fill(nullptr);
}
LRESULT CALLBACK settingsProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(h, &paint);
        SetDCBrushColor(dc, ui.hostBackground);
        FillRect(dc, &paint.rcPaint, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        EndPaint(h, &paint);
        return 0;
    }
    case WM_TIMER:
        if (w == settingsRevealTimer && h == app.settings) {
            revealSettings(false);
            return 0;
        }
        break;
    case WM_SIZE:
        if (w != SIZE_MINIMIZED)
            winui::resize(ui.island, h);
        return 0;
    case WM_SETFOCUS:
        if (ui.island) {
            ui.island.NavigateFocus(xaml::Hosting::XamlSourceFocusNavigationRequest(
                xaml::Hosting::XamlSourceFocusNavigationReason::Restore));
        }
        return 0;
    case WM_GETMINMAXINFO: {
        auto mm = reinterpret_cast<MINMAXINFO *>(l);
        UINT dpi = GetDpiForWindow(h);
        mm->ptMinTrackSize = {MulDiv(676, dpi, 96), MulDiv(540, dpi, 96)};
        return 0;
    }
    case WM_DPICHANGED: {
        auto bounds = reinterpret_cast<RECT *>(l);
        SetWindowPos(h, nullptr, bounds->left, bounds->top, bounds->right - bounds->left, bounds->bottom - bounds->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_CLOSE:
        app.closeSettings();
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
}
bool settingsTyping() {
    if (!ui.root || !ui.root.XamlRoot())
        return false;
    return uiInput::FocusManager::GetFocusedElement(ui.root.XamlRoot()).try_as<ux::TextBox>() != nullptr;
}
void focusSettings(SettingsFocus target) {
    const auto child = winrt::Microsoft::UI::GetWindowFromWindowId(ui.island.SiteBridge().WindowId());
    if (GetFocus() != child && !IsChild(child, GetFocus()))
        SetFocus(child);
    if (target == SettingsFocus::Name) {
        visit(HomePage);
        auto name = control<ux::TextBox>(Name);
        name.Focus(xaml::FocusState::Programmatic);
        name.SelectAll();
    } else
        control<ux::Button>(Trial).Focus(xaml::FocusState::Programmatic);
}
bool translateWinuiMessage(MSG &message) {
    return runtime.queue && ContentPreTranslateMessage(&message);
}
void shutdownWinui() {
    releaseSettingsView();
    if (runtime.manager) {
        runtime.manager.Close();
        runtime.manager = nullptr;
    }
    if (runtime.queue) {
        runtime.queue.ShutdownQueue();
        runtime.queue = nullptr;
    }
    runtime.application = nullptr;
}
bool App::openSettings(Str &error) {
    if (settings) {
        if (!ui.opening) {
            ShowWindow(settings, SW_RESTORE);
            SetForegroundWindow(settings);
        }
        return true;
    }
    const wchar_t *stage = L"初始化 WinUI";
    try {
        winui::start(stage);
        stage = L"创建设置窗口";
        WNDCLASSW wc{};
        wc.lpfnWndProc = settingsProc;
        wc.hInstance = instance;
        wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = settingsClass;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            winrt::throw_last_error();
        ui.page = HomePage;
        ui.scope = -1;
        ui.index = 0;
        constexpr DWORD styles = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        constexpr DWORD extended = WS_EX_APPWINDOW;
        settings = CreateWindowExW(extended, settingsClass, L"MusePiano 设置", styles, CW_USEDEFAULT, CW_USEDEFAULT,
                                   900, 700, nullptr, nullptr, instance, nullptr);
        winrt::check_bool(settings != nullptr);
        const auto dpi = GetDpiForWindow(settings);
        RECT client{0, 0, MulDiv(994, dpi, 96), MulDiv(692, dpi, 96)};
        AdjustWindowRectExForDpi(&client, styles, FALSE, extended, dpi);
        SetWindowPos(settings, nullptr, 0, 0, client.right - client.left, client.bottom - client.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

        Sync lock;
        stage = L"创建设置界面";
        createControls();
        stage = L"加载设置界面";
        winui::attach(ui.island, settings, ui.root);
        refreshSettings();

        constexpr auto backdrop = DWMSBT_MAINWINDOW;
        DwmSetWindowAttribute(settings, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
        auto titleTheme = [](const xaml::FrameworkElement &sender, const auto &) {
            if (!app.settings || sender != ui.root)
                return;
            BOOL dark = sender.ActualTheme() == xaml::ElementTheme::Dark;
            ui.hostBackground = dark ? RGB(32, 32, 32) : RGB(243, 243, 243);
            DwmSetWindowAttribute(app.settings, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
            InvalidateRect(app.settings, nullptr, FALSE);
        };
        ui.root.ActualThemeChanged(titleTheme);
        titleTheme(ui.root, nullptr);
        ui.opening = true;
        winrt::check_bool(SetTimer(settings, settingsRevealTimer, settingsRevealTimeoutMs, nullptr) != 0);
        // 保持窗口可参与合成，同时在首帧就绪前不让它出现在桌面上。
        if (cloakSettings(settings, TRUE))
            ShowWindow(settings, SW_SHOWNOACTIVATE);
        prepareSettingsFrame();
        ui.restoreHidden = !visible;
        clearBar();
        if (!visible)
            visibility();
        return true;
    } catch (const winrt::hresult_error &failure) {
        releaseSettingsView();
        if (settings) {
            DestroyWindow(settings);
            settings = nullptr;
        }
        error = Str(stage) + L"失败。 " + Str(failure.message());
        return false;
    }
}
void App::closeSettings() {
    if (!settings)
        return;
    Sync lock;
    releaseSettingsView();
    DestroyWindow(settings);
    settings = nullptr;
    reset();
    clearBar();
    if (ui.restoreHidden && visible)
        visibility();
    apply(true, true);
}
}
