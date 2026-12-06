#pragma once
#include "render.hpp"
#include <commctrl.h>
#include <shellapi.h>
namespace piano {
constexpr UINT TrayEvent = WM_APP + 1;
enum MenuId { ShowHide = 4001, OpenSettings, Exit, QuickSave, QuickUndo, ProfileMenu = 5000 };
struct App {
    HINSTANCE instance{};
    HWND overlay{}, settings{}, bar{};
    HFONT font{};
    Store saved = defaults();
    Profile draft;
    unsigned selected = 0, editScan = 0x138;
    std::filesystem::path file;
    bool visible = true, editing = false, placing = false, moved = false, pendingDelete = false, copy = false,
         frame = false, running = true;
    int recording = 0;
    unsigned recordingKeyHeld = 0;
    Renderer renderer;
    Audio audio;
    NOTIFYICONDATAW tray{};
    void reset();
    bool dirty() const;
    bool save();
    void select(unsigned index, bool persist);
    Str unique(Str base) const;
    void apply(bool position = false, bool clear = false);
    void place();
    void draw();
    void visibility();
    bool openSettings(Str &error);
    void closeSettings();
    void refreshSettings();
    void updateGeometryFields();
    void recorded(unsigned scan);
    void editMode(bool on);
    void quickBar();
    void clearBar();
    void popup();
    void notify(const Str &msg);
};
extern App app;
int run(HINSTANCE instance);
void keyboardPacket(const RAWINPUT &packet, UINT bytes, HWND foreground);
bool settingsTyping();
enum class SettingsFocus { Name, Preview };
void focusSettings(SettingsFocus target);
bool translateSettingsMessage(MSG &message);
void shutdownSettings();
LRESULT CALLBACK overlayProc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK barProc(HWND, UINT, WPARAM, LPARAM);
}
