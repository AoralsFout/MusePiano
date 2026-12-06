#include "render.hpp"
#include <chrono>
#include <numbers>
namespace piano {
using Microsoft::WRL::ComPtr;
double seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
static float strength(const LaneState &l, double time, double ms) {
    float t = ms ? float(std::clamp((time - l.changed) * 1000 / ms, 0., 1.)) : 1.f;
    return std::lerp(float(l.from), l.down ? 1.f : 0.f, t);
}
bool Renderer::input(const Profile &p, unsigned scan, bool down, double now) {
    auto k = std::find_if(p.keys.begin(), p.keys.end(), [&](auto &item) { return item.scan == scan; });
    if (k == p.keys.end())
        return false;
    auto &l = lanes[scan];
    if (l.down == down)
        return false;
    l.from = strength(l, now, p.get(Transition, *k));
    l.changed = now;
    l.down = down;
    if (down)
        strokes.push_back({scan, now});
    else
        for (auto it = strokes.rbegin(); it != strokes.rend(); ++it)
            if (it->scan == scan && it->end < 0) {
                it->end = now;
                break;
            }
    return true;
}
void Renderer::clear() {
    lanes.clear();
    strokes.clear();
    levels.clear();
    labels.clear();
    headBrushes.clear();
}
void Renderer::releaseSurface() {
    sheenBrush.Reset();
    headBrushes.clear();
    brush.Reset();
    target.Reset();
    if (original && dc)
        SelectObject(dc, original);
    if (bitmap)
        DeleteObject(bitmap);
    if (dc)
        DeleteDC(dc);
    dc = nullptr;
    original = nullptr;
    bitmap = nullptr;
    pixels = nullptr;
    width = height = 0;
}
Renderer::~Renderer() { releaseSurface(); }
bool Renderer::surface(int w, int h) {
    if (w == width && h == height && brush)
        return true;
    releaseSurface();
    if (w < 1 || h < 1)
        return false;
    if (!factory && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())))
        return false;
    if (!writer && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                              reinterpret_cast<IUnknown **>(writer.GetAddressOf()))))
        return false;
    if (!textFormat) {
        if (FAILED(writer->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 32,
                                            L"zh-CN", &textFormat)))
            return false;
        textFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        textFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        textFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    auto &head = info.bmiHeader;
    head.biSize = sizeof(head);
    head.biWidth = w;
    head.biHeight = -h;
    head.biPlanes = 1;
    head.biBitCount = 32;
    head.biCompression = BI_RGB;
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(&pixels), nullptr, 0);
    if (!dc || !bitmap)
        return false;
    original = SelectObject(dc, bitmap);
    auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    RECT rect{0, 0, w, h};
    if (FAILED(factory->CreateDCRenderTarget(&props, &target)) || FAILED(target->BindDC(dc, &rect)) ||
        FAILED(target->CreateSolidColorBrush(D2D1::ColorF(0U), &brush)))
        return false;
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    width = w;
    height = h;
    return true;
}
static D2D1_COLOR_F color(double packed, float opacity = 1) {
    unsigned c = unsigned(packed);
    return {float(c >> 24) / 255, float((c >> 16) & 255) / 255, float((c >> 8) & 255) / 255,
            float(c & 255) / 255 * opacity};
}
static D2D1_COLOR_F mix(D2D1_COLOR_F a, D2D1_COLOR_F b, float t) {
    return {std::lerp(a.r, b.r, t), std::lerp(a.g, b.g, t), std::lerp(a.b, b.b, t), std::lerp(a.a, b.a, t)};
}
struct Placement {
    const Key *key;
    float x, w, h, note, seam, active;
};
static float randomUnit(unsigned seed) {
    seed ^= seed >> 16;
    seed *= 0x7feb352d;
    seed ^= seed >> 15;
    seed *= 0x846ca68b;
    seed ^= seed >> 16;
    return float(seed >> 8) / 16777216.f;
}
constexpr int waveTile = 64;
bool Renderer::prepareSheen() {
    if (sheenBrush)
        return true;
    // 一块可平铺的波纹遮罩供全部键帽和音符复用，动画帧只移动画刷。
    static const auto tile = [] {
        std::array<UINT32, waveTile * waveTile> data{};
        constexpr float tau = 2 * std::numbers::pi_v<float>;
        for (int y = 0; y < waveTile; ++y) {
            float bend = .14f * std::cos(tau * (y + .5f) / waveTile);
            for (int x = 0; x < waveTile; ++x) {
                float crest = .5f + .5f * std::cos(tau * ((x + .5f) / waveTile - bend));
                BYTE alpha = BYTE(std::round(255 * crest * crest * crest));
                data[y * waveTile + x] = alpha * 0x01010101u;
            }
        }
        return data;
    }();
    ComPtr<ID2D1Bitmap> bitmapTile;
    auto props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (FAILED(target->CreateBitmap({waveTile, waveTile}, tile.data(), waveTile * sizeof(UINT32), props,
                                    &bitmapTile)))
        return false;
    return SUCCEEDED(target->CreateBitmapBrush(
        bitmapTile.Get(), D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP),
        &sheenBrush));
}
bool Renderer::draw(HWND hwnd, const Profile &p, Audio &audio, bool editing, double now) {
    RECT r{};
    GetClientRect(hwnd, &r);
    painted = false;
    if (!surface(r.right, r.bottom))
        return false;
    const auto &v = p.values;
    auto V = [&](Field f) { return float(v[f]); };
    float dpi = GetDpiForWindow(hwnd) / 96.f, W = width / dpi, H = height / dpi;
    float span = 0, maxH = 0, pad = 3;
    if (v[Burst])
        pad = std::max(pad, V(BurstRange) + 4);
    if (v[Wave])
        pad = std::max(pad, V(WaveRange) + 3);
    if (v[Flame])
        pad = std::max(pad, 40.f);
    if (v[Glow])
        pad = std::max(pad, 12.f);
    std::vector<float> slots;
    for (const auto &k : p.keys) {
        if (p.get(NoteHalo, k))
            pad = std::max(pad, float(p.get(HaloRadius, k)) + 1);
        float slot = float(std::max(p.get(KeyW, k), p.get(NoteW, k)));
        slots.push_back(slot);
        span += slot;
        maxH = std::max(maxH, float(p.get(KeyH, k)));
    }
    if (!slots.empty())
        span += (slots.size() - 1) * V(Gap);
    float scale = std::min({1.f, W / (span + 2 * pad), H / (2 * pad + maxH + 64)});
    float unit = scale * dpi, worldW = W / scale, worldH = H / scale;
    float left = (worldW - span) * .5f;
    bool reverse = v[Reverse] != 0;
    // 统一在键排上方绘制，再将纵坐标映射成窗口方向，文字保持正立。
    auto sy = [&](float y) { return reverse ? worldH - y : y; };
    target->BeginDraw();
    target->SetTransform(D2D1::Matrix3x2F::Scale(unit, unit));
    target->Clear(D2D1::ColorF(0, 0, 0, editing ? .035f : 0.f));
    auto block = [&](float x, float a, float w, float b, float rad, D2D1_COLOR_F fill, D2D1_COLOR_F edge,
                     float line) {
        float top = std::min(sy(a), sy(b)), bottom = std::max(sy(a), sy(b));
        if (w <= 0 || bottom <= top)
            return;
        rad = std::min({rad, w * .5f, (bottom - top) * .5f});
        auto box = D2D1::RoundedRect(D2D1::RectF(x, top, x + w, bottom), rad, rad);
        brush->SetColor(fill);
        target->FillRoundedRectangle(box, brush.Get());
        if (line > 0) {
            float half = std::min({line * .5f, w * .49f, (bottom - top) * .49f});
            box.rect = D2D1::RectF(x + half, top + half, x + w - half, bottom - half);
            box.radiusX = box.radiusY = std::max(0.f, rad - half);
            brush->SetColor(edge);
            target->DrawRoundedRectangle(box, brush.Get(), 2 * half);
        }
    };
    auto dot = [&](float x, float y, float radius, D2D1_COLOR_F c, bool outline = false) {
        brush->SetColor(c);
        auto e = D2D1::Ellipse(D2D1::Point2F(x, sy(y)), radius, radius);
        if (outline)
            target->DrawEllipse(e, brush.Get(), 1.5f);
        else
            target->FillEllipse(e, brush.Get());
    };
    auto phaseOf = [&](Field period) { return float(std::fmod(now / v[period], 1.)); };
    auto breathOpacity = [&](Field enabled, Field period) {
        if (!v[enabled])
            return 1.f;
        float pulse = .5f + .5f * std::sin(phaseOf(period) * 2 * std::numbers::pi_v<float>);
        return 1 - V(BreathPower) * .01f * pulse;
    };
    float keyOpacity = breathOpacity(KeyBreath, KeyBreathPeriod);
    float noteOpacity = breathOpacity(NoteBreath, NoteBreathPeriod);
    float keyPhase = v[KeySheen] ? phaseOf(KeySheenPeriod) : 0.f;
    float notePhase = v[NoteSheen] ? phaseOf(NoteSheenPeriod) : 0.f;
    auto surfaceColor = [](D2D1_COLOR_F c, float opacity) {
        c.a *= opacity;
        return c;
    };
    float seam = worldH - pad - maxH;
    auto roundedSurface = [&](float x, float top, float w, float bottom, float radius) {
        auto rect = D2D1::RectF(x, std::min(sy(top), sy(bottom)), x + w, std::max(sy(top), sy(bottom)));
        float rad = std::min({radius, w * .5f, (bottom - top) * .5f});
        return D2D1::RoundedRect(rect, rad, rad);
    };
    auto sheen = [&](float x, float top, float w, float bottom, float radius, Field direction, float phase) {
        if (!prepareSheen())
            return;
        float spacing = V(SheenSpacing), step = spacing / waveTile;
        float sign = reverse ? 1.f : -1.f;
        // 纵向波峰从接缝连续出发，音符变长时不会拉伸波距。
        auto transform =
            v[direction] ? D2D1::Matrix3x2F(0, sign * step, w / waveTile, 0, x, sy(seam - phase * spacing))
                         : D2D1::Matrix3x2F(step, 0, 0, sign * step, x + phase * spacing, sy(seam));
        sheenBrush->SetTransform(transform);
        sheenBrush->SetOpacity(V(SheenPower) * .01f);
        target->FillRoundedRectangle(roundedSurface(x, top, w, bottom, radius), sheenBrush.Get());
    };
    auto headLight = [&](const Placement &q, float head, float tail, float radius, float depth) {
        auto &cached = headBrushes[q.key->scan];
        unsigned rgba = unsigned(p.get(HeadColor, *q.key));
        if (!cached.brush || rgba != cached.rgba) {
            cached.brush.Reset();
            auto c = color(rgba);
            D2D1_GRADIENT_STOP stops[] = {{0, c},
                                          {.18f, {c.r, c.g, c.b, .75f * c.a}},
                                          {.55f, {c.r, c.g, c.b, .20f * c.a}},
                                          {1, {c.r, c.g, c.b, 0}}};
            ComPtr<ID2D1GradientStopCollection> colors;
            if (FAILED(target->CreateGradientStopCollection(stops, 4, &colors)) ||
                FAILED(target->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, 0}, {0, 1}),
                                                         colors.Get(), &cached.brush)))
                return;
            cached.rgba = rgba;
        }
        cached.brush->SetStartPoint({q.x, sy(head)});
        cached.brush->SetEndPoint({q.x, sy(head + depth)});
        target->FillRoundedRectangle(roundedSurface(q.x - q.note / 2, head, q.note, tail, radius),
                                     cached.brush.Get());
    };
    std::vector<Placement> placed;
    float cursor = left;
    bool animate = (!p.keys.empty() && (v[KeySheen] || v[KeyBreath] || v[Bars]));
    for (size_t i = 0; i < p.keys.size(); ++i) {
        auto &k = p.keys[i];
        auto &state = lanes[k.scan];
        float h = float(p.get(KeyH, k)), ms = float(p.get(Transition, k));
        // 所有轨道在同一条接缝对齐，单键高度向外延伸。
        placed.push_back({&k, cursor + slots[i] / 2, float(p.get(KeyW, k)), h, float(p.get(NoteW, k)),
                          worldH - pad - maxH, strength(state, now, ms)});
        animate |= now - state.changed < ms / 1000.;
        cursor += slots[i] + V(Gap);
    }
    std::erase_if(strokes, [&](const Stroke &s) {
        return s.end >= 0 &&
               now - s.end > std::max({double((seam + pad + 1) / V(Speed)), v[StrikeLife], v[FlameLife]});
    });
    for (auto &q : placed) {
        const auto &k = *q.key;
        auto get = [&](Field f) { return float(p.get(f, k)); };
        for (auto &s : strokes) {
            if (s.scan != k.scan)
                continue;
            float age = float(now - s.start), released = s.end < 0 ? 0.f : float(now - s.end);
            float tail = q.seam - released * V(Speed),
                  head = q.seam - std::max(age * V(Speed), released * V(Speed) + 3);
            float halo = get(NoteHalo) ? get(HaloRadius) : 0.f;
            float depth = std::clamp(q.note * .48f, 5.f, 24.f);
            float clip = -std::max({12.f, get(NoteRadius) + halo, depth});
            if (tail + halo > 0) {
                float visibleHead = std::max(clip, head);
                if (halo > 0) {
                    // 同心圆角轮廓由内向外衰减，松开后跟随整段音符移动。
                    for (int ring = 6; ring >= 1; --ring) {
                        float spread = halo * ring / 6;
                        block(q.x - q.note / 2 - spread, visibleHead - spread, q.note + 2 * spread,
                              tail + spread, get(NoteRadius) + spread,
                              color(p.get(HaloColor, k), (7 - ring) * .036f), {}, 0);
                    }
                }
                block(q.x - q.note / 2, visibleHead, q.note, tail, get(NoteRadius),
                      surfaceColor(color(p.get(NoteBg, k)), noteOpacity), color(p.get(NoteEdge, k)),
                      get(NoteLine));
                if (v[NoteSheen])
                    sheen(q.x - q.note / 2, visibleHead, q.note, tail, get(NoteRadius), NoteSheenDirection, notePhase);
                if (get(HeadLight) && head + depth > 0)
                    headLight(q, head, tail, get(NoteRadius), depth);
            }
            bool held = s.end < 0;
            animate |= !held || head > clip || v[Flame] || v[Glow] || v[NoteSheen] || v[NoteBreath] ||
                       age < V(StrikeLife);
            if (v[Flame] && (held || released < V(FlameLife))) {
                int count = int(v[FlameCount]);
                float life = V(FlameLife);
                for (int i = 0; i < count; ++i) {
                    float offset = life * i / count;
                    if (age < offset)
                        continue;
                    int cycle = int((age - offset) / life);
                    float t = (age - offset) / life - cycle;
                    if (!held && t * life < released)
                        continue;
                    unsigned seed = k.scan * 101 + i * 7919 + cycle * 3571;
                    float lateral = (randomUnit(seed) * 2 - 1) * (q.note * .38f + 32 * t);
                    dot(q.x + lateral, q.seam - t * (24 + 34 * randomUnit(seed + 5)), .7f + 1.9f * (1 - t),
                        color(v[FlameColor], 1 - t));
                }
            }
            if ((v[Burst] || v[Wave]) && age < V(StrikeLife)) {
                animate = true;
            }
        }
    }
    if (v[Bars] && !placed.empty()) {
        Bins bins;
        unsigned rate;
        audio.snapshot(bins, rate);
        int count = std::max(1, int(std::round(span / (V(BarW) + V(BarGap)))));
        float pitch = span / count;
        if (levels.size() != size_t(count))
            levels.assign(count, 0);
        for (int i = 0; i < count; ++i) {
            float x = left + pitch * (i + .5f), activation = 0;
            for (auto &q : placed) {
                float influence =
                    std::clamp(1 - (std::abs(x - q.x) - q.w * .45f) / std::max(pitch, q.w * .16f), 0.f, 1.f);
                activation = std::max(activation, influence * q.active);
            }
            float band = sampleBand(bins, rate, i, count);
            levels[i] = std::lerp(levels[i], band, band > levels[i] ? .55f : .22f);
            float h = 1.6f + levels[i] * 17 + activation * (5 + levels[i] * 22);
            float w = std::min(pitch, std::lerp(V(BarW), std::max(V(BarW), V(BarActiveW)), activation));
            block(x - w / 2, seam - h, w, seam, 1,
                  color(v[BarColor], std::lerp(V(BarDim), V(BarLit), activation) * .01f), {}, 0);
        }
    }
    for (auto &q : placed) {
        const auto &k = *q.key;
        auto get = [&](Field f) { return float(p.get(f, k)); };
        if (v[Glow] && q.active > 0) {
            for (int j = 12; j >= 1; --j) {
                float t = j / 12.f, glide = .88f + .12f * std::sin(float(std::fmod(now * 6, 6.283)) + t * 4);
                block(q.x - (q.note + 12 * t) / 2, seam - 32 * t * glide, q.note + 12 * t, seam, 8 * t,
                      color(v[GlowColor], q.active * .068f), {}, 0);
            }
        }
        auto blend = [&](Field a, Field b) { return mix(color(p.get(a, k)), color(p.get(b, k)), q.active); };
        block(q.x - q.w / 2, seam, q.w, seam + q.h, get(KeyRadius),
              surfaceColor(blend(KeyBg, ActiveBg), keyOpacity), blend(KeyEdge, ActiveEdge),
              get(KeyLine));
        if (v[KeySheen])
            sheen(q.x - q.w / 2, seam, q.w, seam + q.h, get(KeyRadius), KeySheenDirection, keyPhase);
        if (!k.label.empty()) {
            auto &layout = labels[k.label];
            if (!layout)
                writer->CreateTextLayout(k.label.c_str(), UINT32(k.label.size()), textFormat.Get(), 8192, 128,
                                         &layout);
            if (layout) {
                DWRITE_TEXT_METRICS metrics{};
                layout->GetMetrics(&metrics);
                float fontScale = std::min({get(TextSize) / 32, (q.w - 3) / std::max(1.f, metrics.width),
                                            q.h / std::max(1.f, metrics.height)});
                auto transform = D2D1::Matrix3x2F::Scale(fontScale, fontScale) *
                                 D2D1::Matrix3x2F::Translation(q.x - 4096 * fontScale,
                                                               sy(seam + q.h / 2) - 64 * fontScale) *
                                 D2D1::Matrix3x2F::Scale(unit, unit);
                target->SetTransform(transform);
                brush->SetColor(blend(TextColor, ActiveText));
                target->DrawTextLayout({0, 0}, layout.Get(), brush.Get());
                target->SetTransform(D2D1::Matrix3x2F::Scale(unit, unit));
            }
        }
        for (auto &s : strokes)
            if (s.scan == k.scan) {
                float t = float((now - s.start) / v[StrikeLife]);
                if (t >= 1)
                    continue;
                float center = seam + q.h / 2;
                if (v[Wave])
                    dot(q.x, center, std::max(.1f, V(WaveRange) * t), color(v[WaveColor], 1 - t), true);
                if (v[Burst])
                    for (int j = 0; j < int(v[BurstCount]); ++j) {
                        float a = randomUnit(j * 771 + k.scan) * 6.2831853f;
                        float dist =
                            V(BurstRange) * (1 - (1 - t) * (1 - t)) * (.55f + .45f * randomUnit(11 + j * 89));
                        dot(q.x + std::cos(a) * dist, center + std::sin(a) * dist, 2 * (1 - t) + .3f,
                            color(v[BurstColor], 1 - t));
                    }
            }
    }
    if (editing) {
        brush->SetColor({.47f, .77f, .94f, .85f});
        target->DrawRectangle(D2D1::RectF(1, 1, worldW - 1, worldH - 1), brush.Get(), 1.5f);
    }
    if (FAILED(target->EndDraw())) {
        releaseSurface();
        return true;
    }
    // 在预乘透明度空间淡出远端，颜色和透明度一起缩放。
    int fade = std::min(height / 4, std::max(1, int(14 * unit)));
    GdiFlush();
    if (!editing && !strokes.empty())
        for (int row = 0; row < fade; ++row) {
            int y = reverse ? height - 1 - row : row;
            BYTE *line = pixels + size_t(y) * width * 4;
            for (int x = 0; x < width * 4; ++x)
                line[x] = BYTE(int(line[x]) * row / fade);
        }
    POINT src{};
    SIZE size{width, height};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    painted = UpdateLayeredWindow(hwnd, nullptr, nullptr, &size, dc, &src, 0, &blend, ULW_ALPHA) != FALSE;
    return animate;
}
}
