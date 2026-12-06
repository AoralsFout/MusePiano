#include "app.hpp"
#include "control_ids.hpp"
#include <commdlg.h>
#include <windowsx.h>
#include <cwctype>
#include <sstream>
#include <iomanip>
#include <set>

namespace piano {
using namespace controls;
namespace {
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
    int page = 0, index = 0, scope = -1;
    Field field = X;
    bool sync = false, restoreHidden = false;
    HWND win{};
    HFONT font{};
    int drag = -1;
    std::vector<Field> rows;
    std::vector<Str> sources;
    COLORREF custom[16]{};
} ui;
struct Sync {
    bool before = ui.sync;
    Sync() { ui.sync = true; }
    ~Sync() { ui.sync = before; }
};
HWND control(int id) { return GetDlgItem(ui.win, id); }
void caption(int id, const Str &s) {
    HWND h = control(id);
    if (h)
        SetWindowTextW(h, s.c_str());
}
Str content(int id) {
    HWND h = control(id);
    int n = GetWindowTextLengthW(h);
    Str s(n + 1, 0);
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(n);
    return s;
}
void show(int id, bool yes) { ShowWindow(control(id), yes ? SW_SHOW : SW_HIDE); }
void enable(int id, bool yes) { EnableWindow(control(id), yes); }
int selection(int id, bool combo = false) {
    return int(SendMessageW(control(id), combo ? CB_GETCURSEL : LB_GETCURSEL, 0, 0));
}
void choose(int id, int i, bool combo = false) {
    SendMessageW(control(id), combo ? CB_SETCURSEL : LB_SETCURSEL, i, 0);
}
void item(int id, const Str &s, bool combo = false) {
    SendMessageW(control(id), combo ? CB_ADDSTRING : LB_ADDSTRING, 0, LPARAM(s.c_str()));
}
void empty(int id, bool combo = false) {
    SendMessageW(control(id), combo ? CB_RESETCONTENT : LB_RESETCONTENT, 0, 0);
}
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
void layout() {
    if (!ui.win)
        return;
    RECT r{};
    GetClientRect(ui.win, &r);
    float d = GetDpiForWindow(ui.win) / 96.f;
    int w = int(r.right / d), h = int(r.bottom / d);
    auto move = [&](int id, int x, int y, int cw, int ch) {
        MoveWindow(control(id), int(x * d), int(y * d), int(cw * d), int(ch * d), TRUE);
    };
    int x = 170, right = w - 18, inner = right - x;
    move(ProfileTitle, 18, 14, 66, 22);
    move(Profiles, 84, 11, 152, 300);
    move(NameTitle, 250, 14, 42, 22);
    move(Name, 292, 10, std::max(90, w - 508), 26);
    move(Duplicate, w - 202, 9, 88, 28);
    move(Delete, w - 106, 9, 88, 28);
    move(Pages, 16, 58, 137, h - 134);
    move(Heading, x, 59, inner, 26);
    move(Scope, x, 90, inner, 360);
    move(Bind, x, 90, inner, 29);
    move(Source, x, 90, inner, 400);
    move(Fields, x, 132, inner, h - 330);
    move(ValueTitle, x, h - 187, inner, 21);
    move(Value, x, h - 161, inner - 130, 27);
    move(ToggleValue, x, h - 161, inner - 130, 27);
    move(Choice, x, h - 161, inner - 130, 90);
    move(Pick, right - 122, h - 162, 122, 28);
    move(Inherit, right - 122, h - 130, 122, 26);
    move(Hint, x, h - 127, inner - 128, 43);
    move(KeyList, x, 95, inner - 135, h - 295);
    move(Add, right - 123, 95, 123, 29);
    move(Remove, right - 123, 132, 123, 29);
    move(Up, right - 123, 178, 123, 29);
    move(Down, right - 123, 215, 123, 29);
    move(LabelTitle, x, h - 188, inner, 22);
    move(Label, x, h - 162, inner, 27);
    move(ThemePick, 16, h - 66, 136, 26);
    move(ThemeApply, 16, h - 36, 136, 26);
    move(Trial, x, h - 67, inner, 28);
    move(Status, x, h - 31, std::max(80, inner - 255), 24);
    move(Defaults, right - 249, h - 36, 90, 27);
    move(Save, right - 151, h - 36, 75, 27);
    move(Close, right - 70, h - 36, 70, 27);
}
void make(int id, const wchar_t *cls, const wchar_t *text, DWORD style = 0) {
    bool passive = Str(cls) == L"STATIC";
    HWND h = CreateWindowExW(Str(cls) == L"EDIT" || Str(cls) == L"LISTBOX" ? WS_EX_CLIENTEDGE : 0, cls, text,
                             WS_CHILD | WS_VISIBLE | (passive ? 0 : WS_TABSTOP) | style, 0, 0, 0, 0, ui.win,
                             reinterpret_cast<HMENU>(INT_PTR(id)), app.instance, nullptr);
    SendMessageW(h, WM_SETFONT, WPARAM(ui.font), 0);
}
void makeFont() {
    if (ui.font)
        DeleteObject(ui.font);
    float dpi = GetDpiForWindow(ui.win) / 96.f;
    ui.font = CreateFontW(-int(15 * dpi), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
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
    int top = int(SendMessageW(control(Fields), LB_GETTOPINDEX, 0, 0));
    auto s = rowText(ui.field);
    SendMessageW(control(Fields), WM_SETREDRAW, FALSE, 0);
    SendMessageW(control(Fields), LB_DELETESTRING, index, 0);
    SendMessageW(control(Fields), LB_INSERTSTRING, index, LPARAM(s.c_str()));
    choose(Fields, index);
    SendMessageW(control(Fields), LB_SETTOPINDEX, top, 0);
    SendMessageW(control(Fields), WM_SETREDRAW, TRUE, 0);
    InvalidateRect(control(Fields), nullptr, TRUE);
}
void editor() {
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
        empty(Choice, true);
        bool fps = s.kind == FrameRate;
        item(Choice, fps ? L"60 FPS" : L"横向", true);
        item(Choice, fps ? L"120 FPS" : L"竖向", true);
        choose(Choice, v == (fps ? 120 : 1) ? 1 : 0, true);
    }
    SendMessageW(control(ToggleValue), BM_SETCHECK, v ? BST_CHECKED : BST_UNCHECKED, 0);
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
    for (auto &k : app.draft.keys)
        item(KeyList, keyName(k.scan) + L"    " + k.label);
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
    empty(Source, true);
    item(Source, L"默认播放设备（扬声器）", true);
    int idx = 0;
    for (size_t i = 0; i < ui.sources.size(); ++i) {
        auto &exe = ui.sources[i];
        item(Source, std::filesystem::path(exe).filename().wstring() + L"  ·  " + exe, true);
        if (exe == path)
            idx = int(i + 1);
    }
    choose(Source, idx, true);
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
    show(Fields, !keys);
    caption(Bind, L"录入窗口编辑键    " + keyName(app.editScan));
    if (scope) {
        empty(Scope, true);
        item(Scope, L"全局样式 · 所有按键", true);
        for (auto &k : app.draft.keys)
            item(Scope, L"仅此键 · " + keyName(k.scan) + L"  " + k.label, true);
        if (!selectedKey(ui.scope))
            ui.scope = -1;
        choose(Scope, ui.scope + 1, true);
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
LRESULT CALLBACK dragList(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_LBUTTONDOWN) {
        DWORD at = DWORD(SendMessageW(h, LB_ITEMFROMPOINT, 0, l));
        ui.drag = HIWORD(at) ? -1 : LOWORD(at);
    }
    if (m == WM_LBUTTONUP && ui.drag >= 0) {
        DWORD at = DWORD(SendMessageW(h, LB_ITEMFROMPOINT, 0, l));
        int from = ui.drag;
        ui.drag = -1;
        auto result = DefSubclassProc(h, m, w, l);
        if (!HIWORD(at))
            moveKey(from, LOWORD(at));
        return result;
    }
    return DefSubclassProc(h, m, w, l);
}
bool colorPick(unsigned &rgb) {
    CHOOSECOLORW dialog{sizeof(dialog)};
    dialog.hwndOwner = ui.win;
    dialog.lpCustColors = ui.custom;
    dialog.rgbResult = RGB(rgb >> 16, (rgb >> 8) & 255, rgb & 255);
    dialog.Flags = CC_RGBINIT | CC_FULLOPEN;
    if (!ChooseColorW(&dialog))
        return false;
    auto c = dialog.rgbResult;
    rgb = (GetRValue(c) << 16) | (GetGValue(c) << 8) | GetBValue(c);
    return true;
}
void themeCaption() {
    wchar_t text[32];
    swprintf_s(text, L"主题色  #%06X", app.draft.themeRgb);
    caption(ThemePick, text);
}
void createControls() {
    makeFont();
    make(ProfileTitle, L"STATIC", L"当前方案");
    make(Profiles, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL);
    make(NameTitle, L"STATIC", L"名称");
    make(Name, L"EDIT", L"", ES_AUTOHSCROLL);
    SendMessageW(control(Name), EM_SETLIMITTEXT, 64, 0);
    make(Duplicate, L"BUTTON", L"复制方案");
    make(Delete, L"BUTTON", L"删除方案");
    make(Pages, L"LISTBOX", L"", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT);
    for (auto label : pages)
        item(Pages, label);
    make(Heading, L"STATIC", L"");
    make(Scope, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL);
    make(Fields, L"LISTBOX", L"", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL);
    make(ValueTitle, L"STATIC", L"");
    make(Value, L"EDIT", L"", ES_AUTOHSCROLL);
    make(Choice, L"COMBOBOX", L"", CBS_DROPDOWNLIST);
    make(ToggleValue, L"BUTTON", L"启用", BS_AUTOCHECKBOX);
    make(Pick, L"BUTTON", L"选择颜色…");
    make(Inherit, L"BUTTON", L"恢复此项继承");
    make(Hint, L"STATIC", L"");
    make(KeyList, L"LISTBOX", L"", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL);
    SetWindowSubclass(control(KeyList), dragList, 1, 0);
    make(Add, L"BUTTON", L"添加按键");
    make(Remove, L"BUTTON", L"移除按键");
    make(Up, L"BUTTON", L"上移");
    make(Down, L"BUTTON", L"下移");
    make(LabelTitle, L"STATIC", L"显示文字");
    make(Label, L"EDIT", L"", ES_AUTOHSCROLL);
    SendMessageW(control(Label), EM_SETLIMITTEXT, 48, 0);
    make(Bind, L"BUTTON", L"");
    make(Source, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL);
    make(ThemePick, L"BUTTON", L"");
    make(ThemeApply, L"BUTTON", L"应用到全部颜色");
    themeCaption();
    make(Trial, L"BUTTON", L"试按区 · 点击后按已配置的键");
    app.trial = control(Trial);
    make(Status, L"STATIC", L"");
    make(Save, L"BUTTON", L"保存");
    make(Defaults, L"BUTTON", L"恢复默认");
    make(Close, L"BUTTON", L"关闭");
    choose(Pages, ui.page);
    layout();
}
void changed(Field f, double v) {
    setValue(f, v);
    app.apply(f == X || f == Y || f == Width || f == Height);
    refreshRow();
    status();
    enable(Inherit, overrideKey() && overrideKey()->overrides.contains(f));
}
void command(int id, int event) {
    if (ui.sync)
        return;
    if (id == Pages && event == LBN_SELCHANGE) {
        ui.page = selection(Pages);
        app.recording = 0;
        page();
        return;
    }
    if (id == Profiles && event == CBN_SELCHANGE) {
        app.select(unsigned(selection(Profiles, true)), false);
        return;
    }
    if (id == Name && event == EN_CHANGE) {
        app.draft.name = content(Name);
        status();
        return;
    }
    if (id == Fields && event == LBN_SELCHANGE) {
        int i = selection(Fields);
        if (i >= 0) {
            ui.field = ui.rows[i];
            editor();
        }
        return;
    }
    if (id == Scope && event == CBN_SELCHANGE) {
        ui.scope = selection(Scope, true) - 1;
        rows();
        editor();
        return;
    }
    if (id == Value && event == EN_CHANGE) {
        double v;
        if (parse(ui.field, content(Value), v)) {
            changed(ui.field, v);
            hint(L"已预览");
        } else
            hint(L"请输入有效值。有效范围见此项说明。");
        return;
    }
    if (id == Value && event == EN_KILLFOCUS) {
        editor();
        return;
    }
    if (id == ToggleValue && event == BN_CLICKED) {
        changed(ui.field, SendMessageW(control(id), BM_GETCHECK, 0, 0) == BST_CHECKED);
        return;
    }
    if (id == Choice && event == CBN_SELCHANGE) {
        int index = selection(Choice, true);
        if (index >= 0)
            changed(ui.field, ui.field == Fps ? (index == 0 ? 60 : 120) : index);
        return;
    }
    if (id == Source && event == CBN_SELCHANGE) {
        int i = selection(Source, true);
        app.draft.source = i > 0 ? ui.sources[i - 1] : L"";
        app.apply();
        status();
        return;
    }
    if (id == Source && event == CBN_DROPDOWN) {
        populateSources();
        return;
    }
    if (id == KeyList && event == LBN_SELCHANGE) {
        ui.index = selection(KeyList);
        Sync lock;
        auto k = selectedKey(ui.index);
        caption(Label, k ? k->label : L"");
        enable(Up, ui.index > 0);
        enable(Down, k && ui.index + 1 < int(app.draft.keys.size()));
        return;
    }
    if (id == Label && event == EN_CHANGE) {
        if (auto k = selectedKey(ui.index)) {
            k->label = content(Label);
            Sync lock;
            auto label = keyName(k->scan) + L"    " + k->label;
            SendMessageW(control(KeyList), LB_DELETESTRING, ui.index, 0);
            SendMessageW(control(KeyList), LB_INSERTSTRING, ui.index, LPARAM(label.c_str()));
            choose(KeyList, ui.index);
            app.apply(false, true);
            status();
        }
        return;
    }
    if (event != BN_CLICKED)
        return;
    switch (id) {
    case Pick: {
        unsigned c = unsigned(value(ui.field)), rgb = c >> 8;
        if (colorPick(rgb)) {
            changed(ui.field, double(rgb << 8 | (c & 255)));
            editor();
        }
        break;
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
        if (colorPick(app.draft.themeRgb)) {
            themeCaption();
            status();
        }
        break;
    case ThemeApply:
        theme(app.draft, app.draft.themeRgb);
        page();
        app.apply();
        break;
    case Trial:
        SetFocus(app.trial);
        break;
    case Add:
    case Bind:
        app.recording = id == Add ? 1 : 2;
        hint(L"请按一下目标键，点击其他页面可取消。");
        SetFocus(ui.win);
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
        SetFocus(control(Name));
        SendMessageW(control(Name), EM_SETSEL, 0, -1);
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
        app.closeSettings();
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
    if (!settings || !ui.win)
        return;
    Sync lock;
    empty(Profiles, true);
    for (auto &p : saved.profiles)
        item(Profiles, p.name, true);
    choose(Profiles, selected, true);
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
void App::openSettings() {
    if (settings) {
        ShowWindow(settings, SW_RESTORE);
        SetForegroundWindow(settings);
        return;
    }
    clearBar();
    ui.restoreHidden = !visible;
    if (!visible)
        visibility();
    ui.page = 0;
    ui.field = X;
    ui.scope = -1;
    ui.index = 0;
    settings = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_CONTROLPARENT, L"MusePiano.Settings",
                               L"MusePiano 设置", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
                               CW_USEDEFAULT, 780, 600, nullptr, nullptr, instance, nullptr);
    if (!settings)
        return;
    UINT dpi = GetDpiForWindow(settings);
    RECT client{0, 0, MulDiv(750, dpi, 96), MulDiv(530, dpi, 96)};
    AdjustWindowRectExForDpi(&client, DWORD(GetWindowLongPtrW(settings, GWL_STYLE)), FALSE,
                             WS_EX_APPWINDOW | WS_EX_CONTROLPARENT, dpi);
    SetWindowPos(settings, nullptr, 0, 0, client.right - client.left, client.bottom - client.top,
                 SWP_NOMOVE | SWP_NOZORDER);
    refreshSettings();
    ShowWindow(settings, SW_SHOW);
    SetForegroundWindow(settings);
}
void App::closeSettings() {
    if (!settings)
        return;
    DestroyWindow(settings);
    settings = nullptr;
    trial = nullptr;
    reset();
    clearBar();
    if (ui.restoreHidden && visible)
        visibility();
    apply(true, true);
}
LRESULT CALLBACK settingsProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE:
        ui.win = h;
        createControls();
        return 0;
    case WM_SIZE:
        layout();
        return 0;
    case WM_GETMINMAXINFO: {
        auto mm = reinterpret_cast<MINMAXINFO *>(l);
        UINT d = GetDpiForWindow(h);
        mm->ptMinTrackSize = {MulDiv(690, d, 96), MulDiv(520, d, 96)};
        return 0;
    }
    case WM_DPICHANGED: {
        auto r = reinterpret_cast<RECT *>(l);
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
        makeFont();
        EnumChildWindows(
            h,
            [](HWND child, LPARAM font) -> BOOL {
                SendMessageW(child, WM_SETFONT, font, TRUE);
                return TRUE;
            },
            LPARAM(ui.font));
        layout();
        return 0;
    }
    case WM_COMMAND:
        command(LOWORD(w), HIWORD(w));
        return 0;
    case WM_CLOSE:
        app.closeSettings();
        return 0;
    case WM_DESTROY:
        ui.win = nullptr;
        if (ui.font) {
            DeleteObject(ui.font);
            ui.font = nullptr;
        }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
}
