#include "audio.hpp"
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#include <ksmedia.h>
#include <tlhelp32.h>
#include <wrl.h>
#include <complex>
#include <numbers>
#include <set>

namespace piano {
using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;
constexpr float tau = 2 * std::numbers::pi_v<float>;
Bins analyze(const std::array<float, fftSize> &samples) {
    using Complex = std::complex<float>;
    struct Tables {
        std::array<float, fftSize> window{};
        std::array<Complex, fftSize / 2> roots{};
        Tables() {
            for (size_t i = 0; i < fftSize; ++i)
                window[i] = .5f - .5f * std::cos(tau * float(i) / (fftSize - 1));
            for (size_t i = 0; i < roots.size(); ++i)
                roots[i] = std::polar(1.f, -tau * float(i) / fftSize);
        }
    };
    static const Tables tables;
    std::array<Complex, fftSize> data{};
    for (size_t i = 0, j = 0; i < fftSize; ++i) {
        data[j] = samples[i] * tables.window[i];
        size_t bit = fftSize >> 1;
        for (; bit && (j & bit); bit >>= 1)
            j ^= bit;
        j ^= bit;
    }
    for (size_t len = 2; len <= fftSize; len *= 2)
        for (size_t i = 0; i < fftSize; i += len)
            for (size_t j = 0; j < len / 2; ++j) {
                auto a = data[i + j], b = data[i + j + len / 2] * tables.roots[j * (fftSize / len)];
                data[i + j] = a + b;
                data[i + j + len / 2] = a - b;
            }
    Bins out{};
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = std::abs(data[i]) * (4.f / fftSize);
    return out;
}
float sampleBand(const Bins &bins, unsigned rate, int index, int count) {
    if (count < 1 || !rate)
        return 0;
    auto edge = [&](int i) {
        double hz = 45 * std::pow(std::min(18000., rate * .47) / 45., double(i) / count);
        return float(std::clamp(hz * fftSize / rate, 1., double(bins.size() - 1)));
    };
    float lo = edge(index), hi = edge(index + 1), mid = (lo + hi) * .5f;
    size_t m = size_t(mid);
    float peak = std::lerp(bins[m], bins[std::min(m + 1, bins.size() - 1)], mid - float(m));
    for (size_t i = size_t(std::ceil(lo)); i <= size_t(hi); ++i)
        peak = std::max(peak, bins[i]);
    return std::clamp((20 * std::log10(std::max(peak, .0001f)) + 68) / 68, 0.f, 1.f);
}
struct Program {
    DWORD pid, parent;
    Str path;
};
static std::vector<Program> processes(const Str &basename = {}) {
    std::vector<Program> result;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return result;
    PROCESSENTRY32W entry{sizeof(entry)};
    if (Process32FirstW(snap, &entry))
        do {
            if (!basename.empty() && _wcsicmp(entry.szExeFile, basename.c_str()) != 0)
                continue;
            HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
            if (!proc)
                continue;
            wchar_t name[32768];
            DWORD len = 32768;
            if (QueryFullProcessImageNameW(proc, 0, name, &len))
                result.push_back({entry.th32ProcessID, entry.th32ParentProcessID, Str(name, len)});
            CloseHandle(proc);
        } while (Process32NextW(snap, &entry));
    CloseHandle(snap);
    return result;
}
std::vector<Str> runningPrograms() {
    std::set<Str> paths;
    for (auto &program : processes())
        paths.insert(std::move(program.path));
    return {paths.begin(), paths.end()};
}
class Activation final
    : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
                                          IActivateAudioInterfaceCompletionHandler, Microsoft::WRL::FtmBase> {
  public:
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ~Activation() {
        if (done)
            CloseHandle(done);
    }
    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation *) override {
        SetEvent(done);
        return S_OK;
    }
};
static ComPtr<IAudioClient> processClient(DWORD pid, std::stop_token stop) {
    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams = {pid, PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE};
    PROPVARIANT data{};
    data.vt = VT_BLOB;
    data.blob = {sizeof(params), reinterpret_cast<BYTE *>(&params)};
    auto callback = Microsoft::WRL::Make<Activation>();
    ComPtr<IActivateAudioInterfaceAsyncOperation> op;
    if (!callback || !callback->done ||
        FAILED(ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient),
                                           &data, callback.Get(), &op)))
        return {};
    while (!stop.stop_requested()) {
        auto wait = WaitForSingleObject(callback->done, 20);
        if (wait == WAIT_TIMEOUT)
            continue;
        if (wait != WAIT_OBJECT_0)
            return {};
        HRESULT hr = E_FAIL;
        ComPtr<IUnknown> object;
        ComPtr<IAudioClient> client;
        if (SUCCEEDED(op->GetActivateResult(&hr, &object)) && SUCCEEDED(hr) && object)
            object.As(&client);
        return client;
    }
    return {};
}
static Str defaultId(IMMDeviceEnumerator *devices) {
    ComPtr<IMMDevice> device;
    LPWSTR id = nullptr;
    if (!devices || FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
        FAILED(device->GetId(&id)))
        return {};
    Str result = id;
    CoTaskMemFree(id);
    return result;
}
static float mono(const BYTE *p, const WAVEFORMATEX &fmt, bool floating) {
    float sum = 0;
    unsigned bytes = fmt.wBitsPerSample / 8;
    for (unsigned c = 0; c < fmt.nChannels; ++c, p += bytes) {
        if (floating && bytes == 4) {
            float v;
            memcpy(&v, p, 4);
            sum += v;
        } else if (bytes == 2) {
            short v;
            memcpy(&v, p, 2);
            sum += v / 32768.f;
        } else if (bytes == 3) {
            int v = (int(p[2]) << 16) | (p[1] << 8) | p[0];
            sum += (v >= 8388608 ? v - 16777216 : v) / 8388608.f;
        } else if (bytes == 4) {
            int v;
            memcpy(&v, p, 4);
            sum += v / 2147483648.f;
        } else if (bytes == 1)
            sum += (int(*p) - 128) / 128.f;
    }
    return sum / std::max<WORD>(1, fmt.nChannels);
}
void Audio::capture(std::stop_token stop, Str path) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return;
    auto session = [&] {
        ComPtr<IMMDeviceEnumerator> devices;
        if (FAILED(
                CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))))
            return;
        ComPtr<IAudioClient> client;
        Str id;
        DWORD pid = 0;
        WAVEFORMATEX pcm{WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
        WAVEFORMATEX *allocated = nullptr, *fmt = &pcm;
        struct FormatGuard {
            WAVEFORMATEX *&ptr;
            ~FormatGuard() { CoTaskMemFree(ptr); }
        } guard{allocated};
        if (path.empty()) {
            ComPtr<IMMDevice> dev;
            id = defaultId(devices.Get());
            if (id.empty() || FAILED(devices->GetDevice(id.c_str(), &dev)) ||
                FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)) ||
                FAILED(client->GetMixFormat(&allocated)))
                return;
            fmt = allocated;
        } else {
            auto candidates = processes(std::filesystem::path(path).filename().wstring());
            std::erase_if(candidates,
                          [&](auto &item) { return _wcsicmp(item.path.c_str(), path.c_str()) != 0; });
            std::set<DWORD> matching;
            for (auto &item : candidates)
                matching.insert(item.pid);
            for (auto &item : candidates)
                if (!matching.contains(item.parent)) {
                    pid = item.pid;
                    break;
                }
            if (!pid)
                return;
            client = processClient(pid, stop);
            if (!client)
                return;
        }
        bool floating = fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
        if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
            floating =
                reinterpret_cast<WAVEFORMATEXTENSIBLE *>(fmt)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
        if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 200000, 0, fmt,
                                      nullptr)))
            return;
        ComPtr<IAudioCaptureClient> stream;
        if (FAILED(client->GetService(IID_PPV_ARGS(&stream))) || FAILED(client->Start()))
            return;
        HANDLE proc = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
        std::array<float, fftSize> ring{}, ordered{};
        size_t pos = 0;
        auto check = std::chrono::steady_clock::now(), last = check;
        while (!stop.stop_requested()) {
            UINT32 pending = 0;
            bool fresh = false;
            HRESULT hr = stream->GetNextPacketSize(&pending);
            while (SUCCEEDED(hr) && pending && !stop.stop_requested()) {
                BYTE *data = nullptr;
                DWORD flags = 0;
                UINT32 frames = 0;
                hr = stream->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
                if (FAILED(hr))
                    break;
                for (UINT32 n = 0; n < frames; ++n) {
                    ring[pos] = (flags & AUDCLNT_BUFFERFLAGS_SILENT)
                                    ? 0
                                    : mono(data + size_t(n) * fmt->nBlockAlign, *fmt, floating);
                    pos = (pos + 1) % fftSize;
                }
                stream->ReleaseBuffer(frames);
                fresh = true;
                hr = stream->GetNextPacketSize(&pending);
            }
            if (FAILED(hr))
                break;
            auto now = std::chrono::steady_clock::now();
            if (fresh) {
                std::rotate_copy(ring.begin(), ring.begin() + pos, ring.end(), ordered.begin());
                auto result = analyze(ordered);
                std::lock_guard lock(mutex);
                bins = result;
                rate = fmt->nSamplesPerSec;
                last = now;
            } else if (now - last > 100ms) {
                std::lock_guard lock(mutex);
                bins.fill(0);
                ring.fill(0);
            }
            if (now - check > 1s) {
                check = now;
                if ((pid && (!proc || WaitForSingleObject(proc, 0) != WAIT_TIMEOUT)) ||
                    (!pid && defaultId(devices.Get()) != id))
                    break;
            }
            std::this_thread::sleep_for(16ms);
        }
        if (proc)
            CloseHandle(proc);
        client->Stop();
    };
    while (!stop.stop_requested()) {
        session();
        {
            std::lock_guard lock(mutex);
            bins.fill(0);
        }
        for (int i = 0; i < 50 && !stop.stop_requested(); ++i)
            std::this_thread::sleep_for(20ms);
    }
    CoUninitialize();
}
void Audio::configure(bool on, const Str &path) {
    if (worker.joinable() == on && (!on || source == path))
        return;
    if (worker.joinable()) {
        worker.request_stop();
        worker.join();
    }
    {
        std::lock_guard lock(mutex);
        bins.fill(0);
    }
    source = path;
    if (on)
        worker = std::jthread([this, path](std::stop_token stop) { capture(stop, path); });
}
void Audio::snapshot(Bins &out, unsigned &sampleRate) {
    std::lock_guard lock(mutex);
    out = bins;
    sampleRate = rate;
}
Audio::~Audio() { configure(false, {}); }
}
