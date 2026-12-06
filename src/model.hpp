#pragma once
#include <windows.h>
#include <array>
#include <map>
#include <optional>
#include <filesystem>
#include <vector>
#include <string>
#include <cmath>
#include <algorithm>

namespace piano {
using Str = std::wstring;
enum Group { Layout, Keys, Notes, Surface, Junction, Spectrum, Strike };
enum Kind { Number, Toggle, Color, FrameRate, Direction };
enum class Preset : unsigned { Simple, Soft, Rainbow, Count };
constexpr unsigned builtinCount = static_cast<unsigned>(Preset::Count);
enum Field {
    X,
    Y,
    Width,
    Height,
    Reverse,
    Gap,
    Speed,
    Fps,
    KeyW,
    KeyH,
    KeyBg,
    KeyEdge,
    KeyLine,
    KeyRadius,
    TextColor,
    TextSize,
    ActiveBg,
    ActiveEdge,
    ActiveText,
    Transition,
    NoteW,
    NoteBg,
    NoteEdge,
    NoteLine,
    NoteRadius,
    KeySheen,
    KeyBreath,
    NoteSheen,
    NoteBreath,
    SheenPower,
    BreathPower,
    KeySheenPeriod,
    Flame,
    FlameColor,
    FlameLife,
    FlameCount,
    Glow,
    GlowColor,
    Bars,
    BarColor,
    BarDim,
    BarLit,
    BarW,
    BarActiveW,
    BarGap,
    Burst,
    BurstColor,
    BurstCount,
    BurstRange,
    Wave,
    WaveColor,
    WaveRange,
    StrikeLife,
    KeySheenDirection,
    NoteSheenDirection,
    SheenSpacing,
    NoteHalo,
    HaloRadius,
    HaloColor,
    HeadLight,
    HeadColor,
    KeyBreathPeriod,
    NoteSheenPeriod,
    NoteBreathPeriod,
    FieldCount
};
struct Spec {
    const wchar_t *label;
    Group group;
    Kind kind;
    double initial, lo, hi;
};
extern const std::array<Spec, FieldCount> specs;
using Values = std::array<double, FieldCount>;
struct Key {
    unsigned scan;
    Str label;
    std::map<Field, double> overrides;
    bool operator==(const Key &) const = default;
};
struct Profile {
    Str name, source;
    unsigned themeRgb = 0x709ACD;
    Values values{};
    std::vector<Key> keys;
    bool operator==(const Profile &) const = default;
    double get(Field f, const Key &k) const;
};
struct Store {
    std::vector<Profile> profiles;
    unsigned active = 0, edit = 0x138;
    bool operator==(const Store &) const = default;
};
Profile preset(Preset style);
Store defaults();
bool accepts(Field f, double v);
bool localStyle(Field f);
void theme(Profile &p, unsigned rgb);
Str keyName(unsigned scan);
std::filesystem::path configPath();
bool writeStore(const Store &s, const std::filesystem::path &path, Str &error);
bool readStore(Store &s, const std::filesystem::path &path, Str &error);
}
