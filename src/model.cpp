#include "model.hpp"
#include <shlobj.h>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <set>

namespace piano {
#define N(label, g, v, lo, hi)                                                                               \
    Spec { L##label, g, Number, v, lo, hi }
#define B(label, g) Spec{L##label, g, Toggle, 0, 0, 1}
#define C(label, g, v) Spec{L##label, g, Color, v, 0, 4294967295.0}
const std::array<Spec, FieldCount> specs = {{N("横坐标", Layout, 100, -100000, 100000),
                                             N("纵坐标", Layout, 100, -100000, 100000),
                                             N("窗口宽", Layout, 480, 120, 4096),
                                             N("窗口高", Layout, 260, 80, 2160),
                                             B("反转方向", Layout),
                                             N("键间距", Layout, 8, 0, 100),
                                             N("流速（逻辑像素/秒）", Layout, 220, 10, 1600),
                                             {L"动画帧率", Layout, FrameRate, 60, 60, 120},
                                             N("键宽", Keys, 52, 8, 400),
                                             N("键高", Keys, 42, 8, 240),
                                             C("键帽底色", Keys, 0x182332CE),
                                             C("边框颜色", Keys, 0x93A9C987),
                                             N("边框粗细", Keys, 1, 0, 12),
                                             N("圆角", Keys, 7, 0, 100),
                                             C("文字颜色", Keys, 0xEAF1FAFF),
                                             N("字号", Keys, 17, 6, 80),
                                             C("按下底色", Keys, 0x709ACDFF),
                                             C("按下边框", Keys, 0xBCD8FFFF),
                                             C("按下文字", Keys, 0x101A28FF),
                                             N("过渡（毫秒）", Keys, 75, 0, 1000),
                                             N("音符宽", Notes, 36, 2, 400),
                                             C("音符底色", Notes, 0x89AEDBCC),
                                             C("音符边框", Notes, 0xB5CFF2C0),
                                             N("音符边框粗细", Notes, 1, 0, 12),
                                             N("音符圆角", Notes, 6, 0, 100),
                                             B("键帽流光", Surface),
                                             B("键帽呼吸", Surface),
                                             B("音符流光", Surface),
                                             B("音符呼吸", Surface),
                                             N("流光强度（%）", Surface, 22, 0, 100),
                                             N("呼吸强度（%）", Surface, 16, 0, 100),
                                             N("键帽流光周期（秒）", Surface, 3.2, 0.2, 20),
                                             B("粒子火焰", Junction),
                                             C("火焰颜色", Junction, 0xFFBC79DB),
                                             N("火焰寿命（秒）", Junction, .55, .1, 3),
                                             N("每键火焰粒子数", Junction, 20, 1, 120),
                                             B("接缝流动光", Junction),
                                             C("接缝光色", Junction, 0x9EBFE5D0),
                                             B("柱形频谱", Spectrum),
                                             C("频谱颜色", Spectrum, 0x94B9E4FF),
                                             N("默认亮度（%）", Spectrum, 32, 0, 100),
                                             N("激活亮度（%）", Spectrum, 95, 0, 100),
                                             N("柱宽", Spectrum, 3, 1, 30),
                                             N("激活柱宽", Spectrum, 5, 1, 60),
                                             N("柱间距", Spectrum, 3, 0, 30),
                                             B("按下粒子喷射", Strike),
                                             C("喷射颜色", Strike, 0xAFDDEEE0),
                                             N("喷射粒子数", Strike, 9, 1, 80),
                                             N("喷射半径", Strike, 42, 4, 160),
                                             B("按下波浪", Strike),
                                             C("波浪颜色", Strike, 0x92BFE6B0),
                                             N("波浪半径", Strike, 48, 4, 180),
                                             N("按下特效寿命（秒）", Strike, .45, .1, 2),
                                             {L"键帽流光方向", Surface, Direction, 0, 0, 1},
                                             {L"音符流光方向", Surface, Direction, 1, 0, 1},
                                             N("流光波峰间距", Surface, 32, 8, 160),
                                             B("音符外发光", Notes),
                                             N("外发光半径", Notes, 9, 1, 32),
                                             C("外发光颜色", Notes, 0x87C9FF99),
                                             B("音符头部亮光", Notes),
                                             C("头部亮光颜色", Notes, 0xF5FCFFEF),
                                             N("键帽呼吸周期（秒）", Surface, 3.2, 0.2, 20),
                                             N("音符流光周期（秒）", Surface, 3.2, 0.2, 20),
                                             N("音符呼吸周期（秒）", Surface, 3.2, 0.2, 20)}};
#undef B
#undef C
#undef N
double Profile::get(Field f, const Key &k) const {
    auto it = k.overrides.find(f);
    return it == k.overrides.end() ? values[f] : it->second;
}
bool localStyle(Field f) { return specs[f].group == Keys || specs[f].group == Notes; }
bool accepts(Field f, double v) {
    const auto &s = specs[f];
    if (!std::isfinite(v) || v < s.lo || v > s.hi)
        return false;
    if (s.kind == FrameRate)
        return v == 60 || v == 120;
    return (s.kind == Number && f != X && f != Y && f != Width && f != Height && f != FlameCount &&
            f != BurstCount) ||
           std::floor(v) == v;
}
static unsigned shade(unsigned rgb, double factor, double white) {
    unsigned result = 0;
    for (int shift : {16, 8, 0}) {
        double channel = (rgb >> shift) & 255;
        result = (result << 8) | unsigned(std::clamp(channel * factor + 255 * white, 0., 255.));
    }
    return result;
}
void theme(Profile &p, unsigned rgb) {
    p.themeRgb = rgb;
    auto paint = [&](Field f, double &value) {
        unsigned color = rgb;
        switch (f) {
        case KeyBg:
            color = shade(rgb, .18, .025);
            break;
        case KeyEdge:
            color = shade(rgb, .64, .24);
            break;
        case TextColor:
            color = shade(rgb, .08, .92);
            break;
        case ActiveText:
            color = (((rgb >> 16) * .299 + ((rgb >> 8) & 255) * .587 + (rgb & 255) * .114) > 145) ? 0x101820
                                                                                                  : 0xFAFCFF;
            break;
        case NoteEdge:
        case ActiveEdge:
            color = shade(rgb, .46, .54);
            break;
        default:
            break;
        }
        value = double((color << 8) | (static_cast<unsigned>(value) & 255));
    };
    for (int i = 0; i < FieldCount; ++i)
        if (specs[i].kind == Color)
            paint(Field(i), p.values[i]);
    for (auto &k : p.keys)
        for (auto &[f, v] : k.overrides)
            if (specs[f].kind == Color)
                paint(f, v);
}
Profile preset(Preset style) {
    Profile p;
    p.name = L"简约";
    for (int i = 0; i < FieldCount; ++i)
        p.values[i] = specs[i].initial;
    p.keys = {{0x20, L"D", {}}, {0x21, L"F", {}}, {0x24, L"J", {}}, {0x25, L"K", {}}};
    if (style == Preset::Soft) {
        p.name = L"柔光";
        theme(p, 0x65BEAF);
        p.values[NoteSheen] = p.values[Glow] = p.values[Burst] = 1;
        p.values[NoteSheenDirection] = 0;
    } else if (style == Preset::Rainbow) {
        p.name = L"彩虹";
        p.values[NoteSheen] = p.values[NoteHalo] = p.values[HeadLight] = 1;
        p.values[SheenPower] = 42;
        for (Field period : {KeySheenPeriod, KeyBreathPeriod, NoteSheenPeriod, NoteBreathPeriod})
            p.values[period] = 1.8;
        constexpr unsigned body[] = {0xFA667B, 0xFFBC51, 0x49CEAA, 0x957BF3};
        constexpr unsigned light[] = {0xFFAF81, 0xFAFCA1, 0x9FECFF, 0xE5B6FF};
        for (size_t i = 0; i < p.keys.size(); ++i) {
            auto &colors = p.keys[i].overrides;
            colors[KeyBg] = (shade(body[i], .30, .015) << 8) | 0xE0;
            colors[KeyEdge] = (body[i] << 8) | 0xAF;
            colors[ActiveBg] = (body[i] << 8) | 0xFF;
            colors[NoteBg] = (body[i] << 8) | 0xD6;
            colors[NoteEdge] = (light[i] << 8) | 0xAA;
            colors[ActiveEdge] = colors[HeadColor] = (light[i] << 8) | 0xFF;
            colors[HaloColor] = (body[i] << 8) | 0xB0;
        }
    }
    return p;
}
Store defaults() {
    return {{preset(Preset::Simple), preset(Preset::Soft), preset(Preset::Rainbow)}, 0, 0x138};
}
Str keyName(unsigned scan) {
    wchar_t buf[80]{};
    if (GetKeyNameTextW(LONG((scan & 255) << 16 | (scan & 256) << 16), buf, 80))
        return buf;
    return L"键 " + std::to_wstring(scan);
}
std::filesystem::path configPath() {
    PWSTR dir = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &dir)))
        return {};
    std::filesystem::path path(dir);
    CoTaskMemFree(dir);
    return path / L"MusePiano" / L"profiles.cfg";
}
static std::string utf8(const Str &s) {
    if (s.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0, nullptr,
                                nullptr);
    if (!n)
        throw std::runtime_error("unicode");
    std::string out(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}
static Str wide(const std::string &s) {
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
    if (!n)
        throw std::runtime_error("unicode");
    Str out(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}
bool writeStore(const Store &s, const std::filesystem::path &path, Str &error) {
    try {
        std::filesystem::create_directories(path.parent_path());
        auto tmp = path;
        tmp += L".tmp";
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << "MusePiano 3\n"
            << s.active << ' ' << s.edit << ' ' << s.profiles.size() - builtinCount << '\n'
            << std::setprecision(17);
        for (size_t n = builtinCount; n < s.profiles.size(); ++n) {
            const auto &p = s.profiles[n];
            out << std::quoted(utf8(p.name)) << ' ' << std::quoted(utf8(p.source)) << ' ' << p.themeRgb
                << '\n';
            for (double v : p.values)
                out << v << ' ';
            out << '\n' << p.keys.size() << '\n';
            for (const auto &k : p.keys) {
                out << k.scan << ' ' << std::quoted(utf8(k.label)) << ' ' << k.overrides.size();
                for (auto [f, v] : k.overrides)
                    out << ' ' << int(f) << ' ' << v;
                out << '\n';
            }
        }
        out.close();
        if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("replace");
        return true;
    } catch (...) {
        error = L"无法保存配置。请检查配置目录的可写权限和可用空间。";
        return false;
    }
}
bool readStore(Store &s, const std::filesystem::path &path, Str &error) {
    try {
        if (!std::filesystem::exists(path)) {
            s = defaults();
            return true;
        }
        if (std::filesystem::file_size(path) > 16 * 1024 * 1024)
            throw 0;
        Store next = defaults();
        std::ifstream in(path, std::ios::binary);
        in.exceptions(std::ios::badbit | std::ios::failbit);
        std::string magic;
        int version = 0, count = 0;
        in >> magic >> version >> next.active >> next.edit >> count;
        if (magic == "MusePiano" && version != 3) {
            error = L"配置版本不受支持。请手动迁移至 v3。保存新设置会替换当前文件。";
            return false;
        }
        if (magic != "MusePiano" || count < 0 || count > 256 ||
            next.active >= unsigned(count) + builtinCount || !next.edit || next.edit > 511)
            throw 0;
        std::set<Str> names{L"简约", L"柔光"};
        while (count--) {
            Profile p;
            std::string name, source;
            in >> std::quoted(name) >> std::quoted(source) >> p.themeRgb;
            p.name = wide(name);
            p.source = wide(source);
            if (p.themeRgb > 0xffffff)
                throw 0;
            if (p.name.empty() || !names.insert(p.name).second)
                throw 0;
            for (int i = 0; i < FieldCount; ++i) {
                in >> p.values[i];
                if (!accepts(Field(i), p.values[i]))
                    throw 0;
            }
            unsigned keys;
            in >> keys;
            if (keys > 511)
                throw 0;
            std::set<unsigned> scans;
            while (keys--) {
                Key k;
                std::string label;
                unsigned overrides;
                in >> k.scan >> std::quoted(label) >> overrides;
                if (!k.scan || k.scan > 511 || !scans.insert(k.scan).second || overrides > FieldCount)
                    throw 0;
                k.label = wide(label);
                while (overrides--) {
                    int f;
                    double v;
                    in >> f >> v;
                    if (f < 0 || f >= FieldCount || !localStyle(Field(f)) || !accepts(Field(f), v))
                        throw 0;
                    k.overrides[Field(f)] = v;
                }
                p.keys.push_back(std::move(k));
            }
            next.profiles.push_back(std::move(p));
        }
        // 旧版允许自建同名方案；保留用户名称，仅为内置方案消歧。
        auto &rainbowName = next.profiles[static_cast<unsigned>(Preset::Rainbow)].name;
        if (names.contains(rainbowName)) {
            rainbowName = L"彩虹（内置）";
            for (int i = 2; names.contains(rainbowName); ++i)
                rainbowName = L"彩虹（内置 " + std::to_wstring(i) + L"）";
        }
        for (const auto &p : next.profiles)
            for (auto &k : p.keys)
                if (k.scan == next.edit)
                    throw 0;
        s = std::move(next);
        return true;
    } catch (...) {
        error = L"配置文件无法读取，已载入内置方案。原文件保留至下次保存。";
        return false;
    }
}
}
