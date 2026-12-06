#pragma once
#include "audio.hpp"
#include <wrl/client.h>
#include <d2d1.h>
#include <dwrite.h>
#include <deque>
namespace piano {
double seconds();
struct Stroke {
    unsigned scan;
    double start, end = -1;
};
struct LaneState {
    bool down = false;
    double changed = -100, from = 0;
};
class Renderer {
    friend struct RenderProbe;
    Microsoft::WRL::ComPtr<ID2D1Factory> factory;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> target;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    Microsoft::WRL::ComPtr<ID2D1BitmapBrush> sheenBrush;
    struct HeadBrush {
        unsigned rgba{};
        Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> brush;
    };
    std::map<unsigned, HeadBrush> headBrushes;
    Microsoft::WRL::ComPtr<IDWriteFactory> writer;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> textFormat;
    std::map<Str, Microsoft::WRL::ComPtr<IDWriteTextLayout>> labels;
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ original = nullptr;
    BYTE *pixels = nullptr;
    int width = 0, height = 0;
    std::map<unsigned, LaneState> lanes;
    std::deque<Stroke> strokes;
    std::vector<float> levels;
    bool surface(int w, int h);
    bool prepareSheen();
    void releaseSurface();

  public:
    ~Renderer();
    void clear();
    bool input(const Profile &p, unsigned scan, bool down, double now);
    bool draw(HWND hwnd, const Profile &p, Audio &audio, bool editing, double now);
    bool painted = false;
};
}
