#include "app.hpp"
#include "control_ids.hpp"
#include "winui_host.hpp"
#include <Microsoft.UI.Dispatching.Interop.h>
#include <winrt/Microsoft.UI.Interop.h>
#include <dwmapi.h>
#include <winrt/Microsoft.UI.Content.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Hosting.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Markup.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.XamlTypeInfo.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.System.h>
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
enum Page {
    WindowPage,
    BindingsPage,
    KeysPage,
    NotesPage,
    SurfacePage,
    JunctionPage,
    SpectrumPage,
    StrikePage
};
const wchar_t *pages[] = {L"布局与窗口", L"监听按键", L"键帽样式", L"音符样式",
                          L"表面动画",   L"接缝特效", L"音频频谱", L"按下特效"};
const Group groups[] = {Layout, Keys, Keys, Notes, Surface, Junction, Spectrum, Strike};
struct View {
    int page = WindowPage, index = 0, scope = -1;
    Field field = X;
    bool sync = false, restoreHidden = false;
    std::vector<Field> rows;
    std::vector<Str> sources;
    std::array<winrt::Windows::Foundation::IInspectable, ControlCount - Profiles> elements;
    xaml::Hosting::DesktopWindowXamlSource island{nullptr};
    ux::ContentDialog dialog{nullptr};
    ux::Grid root{nullptr};
    ux::Border fieldsCard{nullptr}, keysCard{nullptr};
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
    if (id == Fields || id == KeyList) {
        ux::ListViewItem row;
        row.Content(box_value(hstring{label}));
        selector(id).Items().Append(row);
    } else
        selector(id).Items().Append(box_value(hstring{label}));
}
void renameItem(int id, int index, const Str &label) {
    selector(id).Items().GetAt(index).as<ux::ListViewItem>().Content(box_value(hstring{label}));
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
void hint(const Str &s) { caption(Hint, s); }
void status() {
    if (app.pendingDelete)
        caption(Status, L"待删除 · 保存后移除此方案");
    else if (app.dirty() || app.selected != app.saved.active)
        caption(Status, L"实时预览 · 有未保存的更改");
    else
        caption(Status, L"当前方案已载入");
}
Str rowText(Field f) {
    auto k = overrideKey();
    Str s = specs[f].label;
    s += L"     ";
    s += format(f, value(f));
    if (k && k->overrides.contains(f))
        s += L"   · 单键";
    return s;
}
void rows() {
    Sync lock;
    empty(Fields);
    ui.rows.clear();
    for (int i = 0; i < FieldCount; ++i)
        if (specs[i].group == groups[ui.page]) {
            ui.rows.push_back(Field(i));
            item(Fields, rowText(Field(i)));
            auto items = selector(Fields).Items();
            AutomationProperties::SetAutomationId(items.GetAt(items.Size() - 1).as<ux::ListViewItem>(),
                                                  L"field-" + winrt::to_hstring(i));
        }
    auto it = std::find(ui.rows.begin(), ui.rows.end(), ui.field);
    int index = it == ui.rows.end() ? 0 : int(it - ui.rows.begin());
    ui.field = ui.rows[index];
    choose(Fields, index);
}
void refreshRow() {
    Sync lock;
    int index = selection(Fields);
    if (index < 0 || index >= int(ui.rows.size()))
        return;
    renameItem(Fields, index, rowText(ui.field));
}void editor() {
    Sync lock;
    bool visible = ui.page != BindingsPage;
    const auto &s = specs[ui.field];
    double v = value(ui.field);
    show(ValueTitle, visible);
    show(Value, visible && (s.kind == Number || s.kind == Color));
    show(Choice, visible && (s.kind == FrameRate || s.kind == Direction));
    show(ToggleValue, visible && s.kind == Toggle);
    show(Pick, visible && s.kind == Color);
    show(Inherit, visible && overrideKey());
    enable(Inherit, overrideKey() && overrideKey()->overrides.contains(ui.field));
    caption(ValueTitle, s.label);
    caption(Value, format(ui.field, v));
    if (s.kind == FrameRate || s.kind == Direction) {
        empty(Choice);
        bool fps = s.kind == FrameRate;
        item(Choice, fps ? L"60 FPS" : L"横向");
        item(Choice, fps ? L"120 FPS" : L"竖向");
        choose(Choice, v == (fps ? 120 : 1) ? 1 : 0);
    }
    control<ux::ToggleSwitch>(ToggleValue).IsOn(v != 0);
    if (!visible)
        hint(L"拖动调整顺序，或使用上移、下移。");
    else if (s.kind == Color)
        hint(L"#RRGGBBAA，最后两位是透明度。");
    else if (s.kind == Number)
        hint(L"范围 " + format(ui.field, s.lo) + L" – " + format(ui.field, s.hi));
    else
        hint(L"修改即时预览。");
}
void listKeys() {
    Sync lock;
    empty(KeyList);
    for (const auto &k : app.draft.keys) {
        item(KeyList, keyName(k.scan) + L"    " + k.label);
        selector(KeyList).Items().GetAt(selector(KeyList).Items().Size() - 1)
            .as<ux::ListViewItem>().Tag(box_value(k.scan));
    }
    ui.index = std::min(ui.index, int(app.draft.keys.size()) - 1);
    if (ui.index < 0 && !app.draft.keys.empty())
        ui.index = 0;
    choose(KeyList, ui.index);
    auto k = selectedKey(ui.index);
    caption(Label, k ? k->label : L"");
    enable(Label, k);
    enable(Remove, k);
    enable(Up, ui.index > 0);
    enable(Down, k && ui.index + 1 < int(app.draft.keys.size()));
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
void page() {
    Sync lock;
    bool keys = ui.page == BindingsPage, scope = ui.page == KeysPage || ui.page == NotesPage;
    caption(Heading, pages[ui.page]);
    show(Scope, scope);
    show(Bind, ui.page == WindowPage);
    show(Source, ui.page == SpectrumPage);
    for (int id : {KeyList, Add, Remove, Up, Down, Label, LabelTitle})
        show(id, keys);
    ui.fieldsCard.Visibility(keys ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
    ui.keysCard.Visibility(keys ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
    caption(Bind, L"录入窗口编辑键    " + keyName(app.editScan));
    if (scope) {
        empty(Scope);
        item(Scope, L"全局样式 · 所有按键");
        for (auto &k : app.draft.keys)
            item(Scope, L"仅此键 · " + keyName(k.scan) + L"  " + k.label);
        if (!selectedKey(ui.scope))
            ui.scope = -1;
        choose(Scope, ui.scope + 1);
    }
    if (ui.page == SpectrumPage)
        populateSources();
    if (keys)
        listKeys();
    else
        rows();
    editor();
    status();
}
void moveKey(int from, int to) {
    auto &keys = app.draft.keys;
    if (from < 0 || to < 0 || to >= int(keys.size()) || from == to)
        return;
    auto k = std::move(keys[from]);
    keys.erase(keys.begin() + from);
    keys.insert(keys.begin() + to, std::move(k));
    ui.index = to;
    ui.scope = -1;
    listKeys();
    app.apply();
    status();
}
void finishDrag() {
    auto list = selector(KeyList);
    auto &keys = app.draft.keys;
    if (list.Items().Size() != keys.size())
        return;
    auto prior = selectedKey(ui.index);
    unsigned selectedScan = prior ? prior->scan : 0;
    std::vector<Key> ordered;
    ordered.reserve(keys.size());
    for (const auto &entry : list.Items()) {
        auto scan = unbox_value<unsigned>(entry.as<ux::ListViewItem>().Tag());
        auto match = std::find_if(keys.begin(), keys.end(), [scan](const Key &key) { return key.scan == scan; });
        if (match == keys.end())
            return;
        if (scan == selectedScan)
            ui.index = int(ordered.size());
        ordered.push_back(*match);
    }
    keys = std::move(ordered);
    ui.scope = -1;
    listKeys();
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
}void themeCaption() {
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
    if (id == Value)
        element.LostFocus([id](const auto &sender, const auto &) { dispatch(id, Event::LostFocus, sender); });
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
ux::Border card(const xaml::UIElement &child) {
    ux::Border border;
    border.Background(brush(L"CardBackgroundFillColorDefaultBrush"));
    border.BorderBrush(brush(L"CardStrokeColorDefaultBrush"));
    border.BorderThickness({1, 1, 1, 1});
    border.CornerRadius({8, 8, 8, 8});
    border.Padding({16, 12, 16, 12});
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
void createControls() {
    using enum xaml::GridUnitType;
    ui.root = ux::Grid();
    ui.root.TabFocusNavigation(uiInput::KeyboardNavigationMode::Cycle);
    ui.root.Background(brush(L"SolidBackgroundFillColorBaseBrush"));
    row(ui.root, Auto);
    row(ui.root, Star);
    row(ui.root, Auto);

    auto profiles = combo(Profiles, L"当前方案");
    profiles.MinWidth(145);
    auto profile = stack(4);
    children(profile, {text(ProfileTitle, L"当前方案"), profiles});
    auto name = stack(4);
    children(name, {text(NameTitle, L"方案名称"), edit(Name, L"方案名称", 64)});
    ux::Grid header;
    header.ColumnSpacing(12);
    column(header, 1, Auto);
    column(header, 1, Star);
    column(header, 1, Auto);
    place(header, profile, 0, 0);
    place(header, name, 0, 1);
    auto profileActions = stack(8, true);
    profileActions.VerticalAlignment(xaml::VerticalAlignment::Bottom);
    children(profileActions, {button(Duplicate, L"复制方案"), button(Delete, L"删除方案")});
    place(header, profileActions, 0, 2);
    auto headerCard = card(header);
    headerCard.Margin({20, 16, 20, 12});
    place(ui.root, headerCard, 0);

    auto navigation = make<ux::NavigationView>(Pages, L"设置分类");
    navigation.IsSettingsVisible(false);
    navigation.IsBackButtonVisible(ux::NavigationViewBackButtonVisible::Collapsed);
    navigation.IsPaneToggleButtonVisible(false);
    navigation.PaneDisplayMode(ux::NavigationViewPaneDisplayMode::Left);
    navigation.OpenPaneLength(156);
    navigation.IsPaneOpen(true);
    const wchar_t *glyphs[] = {L"\uE740", L"\uE765", L"\uE8D2", L"\uE8D6",
                              L"\uE7B8", L"\uE8F1", L"\uE767", L"\uE945"};
    for (int i = 0; i < int(std::size(pages)); ++i) {
        ux::NavigationViewItem navItem;
        ux::FontIcon icon;
        icon.FontFamily(xaml::Media::FontFamily(L"Segoe Fluent Icons"));
        icon.Glyph(glyphs[i]);
        navItem.Icon(icon);
        navItem.Tag(box_value(i));
        navItem.Content(box_value(hstring{pages[i]}));
        navigation.MenuItems().Append(navItem);
    }
    navigation.SelectedItem(navigation.MenuItems().GetAt(ui.page));
    navigation.SelectionChanged([](const ux::NavigationView &sender, const ux::NavigationViewSelectionChangedEventArgs &args) {
        if (!ui.root || ui.sync || ui.elements[Pages - Profiles] != sender)
            return;
        if (auto item = args.SelectedItem().try_as<ux::NavigationViewItem>()) {
            ui.page = unbox_value<int>(item.Tag());
            app.recording = 0;
            page();
        }
    });

    ux::Grid pane;
    pane.Margin({16, 2, 20, 12});
    pane.RowSpacing(8);
    row(pane, Auto);
    row(pane, Auto);
    row(pane, Star);
    row(pane, Auto);
    auto heading = text(Heading);
    heading.Style(style(L"TitleTextBlockStyle"));
    place(pane, heading, 0);

    auto options = stack(8);
    children(options, {combo(Scope, L"编辑范围"), button(Bind, L"录入窗口编辑键"),
                       combo(Source, L"采集来源")});
    place(pane, options, 1);

    auto fields = list(Fields, L"属性");
    auto keys = list(KeyList, L"按键");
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
    ui.fieldsCard = card(fields);
    place(pane, ui.fieldsCard, 2);

    ux::Grid bindings;
    bindings.ColumnSpacing(12);
    column(bindings, 1, Star);
    column(bindings, 1, Auto);
    auto keyActions = stack(8);
    children(keyActions, {button(Add, L"添加按键"), button(Remove, L"移除按键"),
                          button(Up, L"上移"), button(Down, L"下移")});
    place(bindings, keys, 0, 0);
    place(bindings, keyActions, 0, 1);
    ui.keysCard = card(bindings);
    place(pane, ui.keysCard, 2);

    auto property = stack(6);
    children(property, {text(ValueTitle), edit(Value, L"属性值"), combo(Choice, L"属性选项")});
    auto toggle = make<ux::ToggleSwitch>(ToggleValue, L"启用属性");
    toggle.OnContent(box_value(hstring{L"开启"}));
    toggle.OffContent(box_value(hstring{L"关闭"}));
    toggle.Toggled([](const auto &sender, const auto &) { dispatch(ToggleValue, Event::Action, sender); });
    children(property, {toggle, text(LabelTitle, L"显示文字"), edit(Label, L"显示文字", 48)});
    auto propertyActions = stack(8, true);
    children(propertyActions, {button(Pick, L"选择颜色…"), button(Inherit, L"恢复此项继承")});
    auto hint = text(Hint);
    hint.Style(style(L"CaptionTextBlockStyle"));
    children(property, {propertyActions, hint});
    place(pane, card(property), 3);
    navigation.Content(pane);
    auto themeActions = stack(4);
    themeActions.Margin({12, 0, 8, 0});
    children(themeActions, {button(ThemePick, L"主题色"), button(ThemeApply, L"应用到全部颜色")});
    navigation.PaneFooter(themeActions);
    place(ui.root, navigation, 1);

    ux::Grid footer;
    footer.ColumnSpacing(12);
    column(footer, 1, Star);
    column(footer, 1, Auto);
    auto activity = stack(4);
    auto trial = button(Trial, L"试按区 · 点击后按已配置的键");
    auto state = text(Status);
    state.Style(style(L"CaptionTextBlockStyle"));
    children(activity, {trial, state});
    place(footer, activity, 0);
    auto actions = stack(8, true);
    actions.VerticalAlignment(xaml::VerticalAlignment::Center);
    auto save = button(Save, L"保存");
    save.Style(style(L"AccentButtonStyle"));
    children(actions, {button(Defaults, L"恢复默认"), button(Close, L"关闭"), save});
    place(footer, actions, 0, 1);
    auto footerCard = card(footer);
    footerCard.Margin({20, 0, 20, 16});
    place(ui.root, footerCard, 2);

    ui.root.KeyDown([](auto &, const uiInput::KeyRoutedEventArgs &args) {
        if (args.Key() == winrt::Windows::System::VirtualKey::Escape && !app.recording && !ui.dialog) {
            args.Handled(true);
            PostMessageW(app.settings, WM_CLOSE, 0, 0);
        }
    });
    themeCaption();
}void changed(Field f, double v) {
    setValue(f, v);
    app.apply(f == X || f == Y || f == Width || f == Height);
    refreshRow();
    status();
    enable(Inherit, overrideKey() && overrideKey()->overrides.contains(f));
}
void command(int id, Event event) {
    if (ui.sync)
        return;    if (id == Profiles && event == Event::Selection) {
        app.select(unsigned(selection(Profiles)), false);
        return;
    }
    if (id == Name && event == Event::Text) {
        app.draft.name = content(Name);
        status();
        return;
    }
    if (id == Fields && event == Event::Selection) {
        int i = selection(Fields);
        if (i >= 0) {
            ui.field = ui.rows[i];
            editor();
        }
        return;
    }
    if (id == Scope && event == Event::Selection) {
        ui.scope = selection(Scope) - 1;
        rows();
        editor();
        return;
    }
    if (id == Value && event == Event::Text) {
        double v;
        if (parse(ui.field, content(Value), v)) {
            changed(ui.field, v);
            hint(L"已预览");
        } else
            hint(L"请输入有效值。有效范围见此项说明。");
        return;
    }
    if (id == Value && event == Event::LostFocus) {
        editor();
        return;
    }
    if (id == ToggleValue && event == Event::Action) {
        changed(ui.field, control<ux::ToggleSwitch>(id).IsOn());
        return;
    }
    if (id == Choice && event == Event::Selection) {
        int index = selection(Choice);
        if (index >= 0)
            changed(ui.field, ui.field == Fps ? (index == 0 ? 60 : 120) : index);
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
        Sync lock;
        auto k = selectedKey(ui.index);
        caption(Label, k ? k->label : L"");
        enable(Label, k);
        enable(Remove, k);
        enable(Up, ui.index > 0);
        enable(Down, k && ui.index + 1 < int(app.draft.keys.size()));
        return;
    }
    if (id == Label && event == Event::Text) {
        if (auto k = selectedKey(ui.index)) {
            k->label = content(Label);
            Sync lock;
            auto label = keyName(k->scan) + L"    " + k->label;
            renameItem(KeyList, ui.index, label);            app.apply(false, true);
            status();
        }
        return;
    }
    if (event != Event::Action)
        return;
    switch (id) {
    case Pick: {
        unsigned c = unsigned(value(ui.field)), rgb = c >> 8;
        colorPick(rgb, [c](unsigned selected) {
            changed(ui.field, double(selected << 8 | (c & 255)));
            editor();
        });        break;
    }
    case Inherit:
        if (auto k = overrideKey()) {
            k->overrides.erase(ui.field);
            app.apply();
            refreshRow();
            editor();
            status();
        }
        break;
    case ThemePick:
        colorPick(app.draft.themeRgb, [](unsigned rgb) {
            app.draft.themeRgb = rgb;
            themeCaption();
            status();
        });        break;
    case ThemeApply:
        theme(app.draft, app.draft.themeRgb);
        page();
        app.apply();
        break;
    case Trial:
        focusSettings(SettingsFocus::Preview);
        break;
    case Add:
    case Bind:
        app.recording = id == Add ? 1 : 2;
        hint(L"请按一下目标键，点击其他页面可取消。");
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
        page();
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
    page();
}
void App::updateGeometryFields() {
    if (!settings)
        return;
    if (ui.page == WindowPage) {
        rows();
        editor();
    }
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
void releaseSettingsView() {
    if (ui.dialog) {
        ui.dialog.Hide();
        ui.dialog = nullptr;
    }
    if (ui.island) {
        ui.island.Close();
        ui.island = nullptr;
    }
    ui.root = nullptr;
    ui.fieldsCard = nullptr;
    ui.keysCard = nullptr;
    ui.elements.fill(nullptr);
}
LRESULT CALLBACK settingsProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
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
        mm->ptMinTrackSize = {MulDiv(752, dpi, 96), MulDiv(630, dpi, 96)};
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
        ShowWindow(settings, SW_RESTORE);
        SetForegroundWindow(settings);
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
        ui.page = WindowPage;
        ui.field = X;
        ui.scope = -1;
        ui.index = 0;
        constexpr DWORD styles = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        constexpr DWORD extended = WS_EX_APPWINDOW;
        settings = CreateWindowExW(extended, settingsClass, L"MusePiano 设置", styles, CW_USEDEFAULT, CW_USEDEFAULT,
                                   900, 700, nullptr, nullptr, instance, nullptr);
        winrt::check_bool(settings != nullptr);
        const auto dpi = GetDpiForWindow(settings);
        RECT client{0, 0, MulDiv(866, dpi, 96), MulDiv(650, dpi, 96)};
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
            DwmSetWindowAttribute(app.settings, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        };
        ui.root.ActualThemeChanged(titleTheme);
        titleTheme(ui.root, nullptr);
        ui.restoreHidden = !visible;
        clearBar();
        if (!visible)
            visibility();
        ShowWindow(settings, SW_SHOW);
        SetForegroundWindow(settings);
        ui.root.UpdateLayout();
        // 等岛的消息循环开始分派后再启用云母，并在失败时保留主题底色。
        ui.root.DispatcherQueue().TryEnqueue([root = winrt::make_weak(ui.root)] {
            auto current = root.get();
            if (!current || current != ui.root)
                return;
            try {
                ui.island.SystemBackdrop(xaml::Media::MicaBackdrop());
                current.Background(xaml::Media::SolidColorBrush(winrt::Windows::UI::Color{}));
            } catch (const winrt::hresult_error &) {
            }
        });
        control<ux::NavigationView>(Pages).MenuItems().GetAt(ui.page)
            .as<ux::NavigationViewItem>().Focus(xaml::FocusState::Programmatic);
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
