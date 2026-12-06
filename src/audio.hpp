#pragma once
#include "model.hpp"
#include <thread>
#include <mutex>
#include <span>

namespace piano {
constexpr size_t fftSize = 2048;
using Bins = std::array<float, fftSize / 2>;
Bins analyze(const std::array<float, fftSize> &samples);
float sampleBand(const Bins &bins, unsigned rate, int index, int count);
std::vector<Str> runningPrograms();
class Audio {
    std::jthread worker;
    std::mutex mutex;
    Bins bins{};
    unsigned rate = 48000;
    Str source;
    void capture(std::stop_token stop, Str path);

  public:
    void configure(bool on, const Str &path);
    void snapshot(Bins &out, unsigned &sampleRate);
    ~Audio();
};
}
