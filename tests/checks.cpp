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
int main() {
    auto store = defaults();
    check(store.profiles.size() == 2, "presets");
    auto p = preset(true);
    check(p.keys.size() == 4 && p.values[Bars] == 0, "quiet startup");
    p.name = L"青色 \"练习\"";
    p.source = L"C:\\音乐\\player.exe";
    p.keys[0].label = L"跳跃";
    p.keys[0].overrides[KeyW] = 93;
    p.keys[1].overrides[NoteBg] = 0x123456AB;
    theme(p, 0x0BADC0);
    check(p.get(KeyW, p.keys[0]) == 93 && p.get(KeyW, p.keys[1]) == 52, "inheritance");
    check(unsigned(p.get(NoteBg, p.keys[1])) == 0x0BADC0AB, "theme and alpha");
    store.profiles.push_back(p);
    store.active = 2;
    auto dir = std::filesystem::temp_directory_path() /
               (L"MusePiano-check-" + std::to_wstring(GetCurrentProcessId()));
    auto file = dir / L"settings.cfg";
    Str err;
    check(writeStore(store, file, err), "write");
    Store actual;
    check(readStore(actual, file, err) && actual == store, "roundtrip");
    store.profiles[2].values[X] = -880;
    check(writeStore(store, file, err) && readStore(actual, file, err) && actual == store,
          "atomic replacement");
    std::ofstream(file) << "MusePiano 1\n2 312 1\ninvalid";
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
