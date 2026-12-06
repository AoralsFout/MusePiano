#include "audio.hpp"
#include "render.hpp"
#include <iostream>
#include <fstream>
#include <numbers>
using namespace piano;
static void check(bool ok, const char *name) {
    if (!ok) {
        std::cerr << name << '\n';
        std::exit(1);
    }
}
int wmain(int argc, wchar_t** argv) {
    if (argc == 2) {
        Store parsed;
        Str error;
        check(std::filesystem::is_regular_file(argv[1]) && readStore(parsed, argv[1], error),
              "configuration validation failed");
        std::cout << "v3 OK: " << parsed.profiles.size() << " profiles, active index " << parsed.active
                  << ", " << parsed.profiles.at(parsed.active).keys.size() << " active bindings\n";
        return 0;
    }
    auto store = defaults();
    check(store.profiles.size() == builtinCount, "presets");
    auto p = preset(Preset::Soft);
    check(p.keys.size() == 4 && p.values[Bars] == 0, "quiet startup");
    p.name = L"青色 \"练习\"";
    p.source = L"C:\\音乐\\player.exe";
    p.keys[0].label = L"跳跃";
    p.keys[0].overrides[KeyW] = 93;
    p.keys[1].overrides[NoteBg] = 0x123456AB;
    theme(p, 0x0BADC0);
    check(p.get(KeyW, p.keys[0]) == 93 && p.get(KeyW, p.keys[1]) == 52, "inheritance");
    check(unsigned(p.get(NoteBg, p.keys[1])) == 0x0BADC0AB, "theme and alpha");
    p.values[KeySheenPeriod] = .6;
    p.values[KeyBreathPeriod] = 2.4;
    p.values[NoteSheenPeriod] = 1.25;
    p.values[NoteBreathPeriod] = 7;
    store.profiles.push_back(p);
    store.active = builtinCount;
    auto dir = std::filesystem::temp_directory_path() /
               (L"MusePiano-check-" + std::to_wstring(GetCurrentProcessId()));
    auto file = dir / L"settings.cfg";
    Str err;
    check(writeStore(store, file, err), "write");
    Store actual;
    check(readStore(actual, file, err) && actual == store, "roundtrip");
    store.profiles[builtinCount].values[X] = -880;
    check(writeStore(store, file, err) && readStore(actual, file, err) && actual == store,
          "atomic replacement");
    for (int version : {1, 2}) {
        std::ofstream(file) << "MusePiano " << version << "\n0 312 0\n";
        check(!readStore(actual, file, err) && actual == store, "old format must be rejected");
    }
    std::ofstream(file) << "MusePiano 3\n3 312 1\ninvalid";
    check(!readStore(actual, file, err) && actual == store, "invalid config changed state");
    std::filesystem::remove(file);
    std::filesystem::remove(dir);
    check(!accepts(Fps, 90) && !accepts(Width, -1) && !accepts(Bars, .3) && accepts(X, -900), "validation");
    std::array<float, fftSize> samples{};
    for (size_t i = 0; i < fftSize; ++i)
        samples[i] = .7f * std::sin(float(i) * 2 * std::numbers::pi_v<float> * 32 / fftSize);
    auto bins = analyze(samples);
    check(std::max_element(bins.begin(), bins.end()) - bins.begin() == 32, "fft pitch");
    bins.fill(.2f);
    for (int i = 0; i < 500; ++i)
        check(sampleBand(bins, 48000, i, 500) > .5, "empty spectrum edge");
    bins.fill(0);
    check(sampleBand(bins, 44100, 0, 1) == 0, "silence");
    std::cout << "configuration, theme, presets, FFT, adaptive sampling: OK\n";
}
