#define NOMINMAX
#include "battery.h"
#include "gdiplus_guard.h"
#include "icon_render.h"
#include <gdiplus.h>
#include <objidl.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace indicator {
namespace {
bool TaskbarIsLight() {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light != 0;
}

Gdiplus::Color LevelAccent(const BatteryDevice& device, int lowThreshold, BYTE fg) {
    const int warn = std::clamp(lowThreshold, 5, 50);
    if (device.charging) return Gdiplus::Color(255, 16, 196, 80);
    if (device.percent >= 0 && device.percent <= warn) return Gdiplus::Color(255, 232, 17, 35);
    if (device.percent >= 0 && device.percent <= std::min(65, warn + 15)) return Gdiplus::Color(255, 245, 175, 25);
    return Gdiplus::Color(255, fg, fg, fg);
}

void DrawCenteredText(Gdiplus::Graphics& g, const std::wstring& text, float fontPx,
                      const Gdiplus::RectF& box, const Gdiplus::Color& color, bool halo, bool light) {
    Gdiplus::FontFamily family(L"Segoe UI");
    Gdiplus::Font font(&family, fontPx, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    if (halo) {
        Gdiplus::SolidBrush shadow(light ? Gdiplus::Color(160, 255, 255, 255) : Gdiplus::Color(180, 12, 16, 22));
        for (float dx : {-2.0f, 2.0f}) {
            for (float dy : {-2.0f, 2.0f}) {
                Gdiplus::RectF r = box;
                r.Offset(dx, dy);
                g.DrawString(text.c_str(), -1, &font, r, &fmt, &shadow);
            }
        }
    }
    Gdiplus::SolidBrush brush(color);
    g.DrawString(text.c_str(), -1, &font, box, &fmt, &brush);
}
}

struct BatteryIconRenderer::Implementation {
    GdiplusGuard gdiplus;
    std::array<std::unique_ptr<Gdiplus::Bitmap>, 32> glyphs;

    explicit Implementation(HINSTANCE instance) {
        if (!gdiplus) return;
        for (int theme = 0; theme < 2; ++theme) {
            for (int kind = 0; kind < 5; ++kind) {
                const auto resource = FindResourceW(instance, MAKEINTRESOURCEW(2000 + theme * 16 + kind), RT_RCDATA);
                if (!resource) continue;
                const auto data = LoadResource(instance, resource);
                const DWORD size = SizeofResource(instance, resource);
                if (!data || !size) continue;
                const auto memory = GlobalAlloc(GMEM_MOVEABLE, size);
                if (!memory) continue;
                auto* bytes = GlobalLock(memory);
                if (!bytes) { GlobalFree(memory); continue; }
                CopyMemory(bytes, LockResource(data), size);
                GlobalUnlock(memory);
                IStream* stream = nullptr;
                if (FAILED(CreateStreamOnHGlobal(memory, TRUE, &stream))) { GlobalFree(memory); continue; }
                auto source = std::unique_ptr<Gdiplus::Bitmap>(Gdiplus::Bitmap::FromStream(stream));
                if (source && source->GetLastStatus() == Gdiplus::Ok)
                    glyphs[theme * 16 + kind].reset(source->Clone(0, 0, 64, 64, PixelFormat32bppARGB));
                source.reset();
                stream->Release();
            }
        }
    }
    ~Implementation() {
        for (auto& bitmap : glyphs) bitmap.reset();
    }
};

BatteryIconRenderer::BatteryIconRenderer(HINSTANCE instance) : impl_(new Implementation(instance)) {}
BatteryIconRenderer::~BatteryIconRenderer() = default;

HICON BatteryIconRenderer::Render(const BatteryDevice& device, int style, int lowThreshold) {
    if (!impl_->gdiplus) return nullptr;
    const bool light = TaskbarIsLight();
    const BYTE foreground = light ? 20 : 248;
    const bool active = device.percent >= 0 || device.charging;
    const int targetSize = TrayIconSize();
    const auto color = LevelAccent(device, lowThreshold, foreground);
    const std::wstring label = device.percent >= 0 ? std::to_wstring(device.percent) : L"?";

    Gdiplus::Bitmap bitmap(targetSize * 4, targetSize * 4, PixelFormat32bppARGB);
    Gdiplus::Graphics graphics(&bitmap);
    graphics.ScaleTransform(targetSize / 16.0f, targetSize / 16.0f);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    graphics.Clear(Gdiplus::Color(0, 0, 0, 0));

    if (style == 2) {
        // Style 2: Large Percentage Number (inspired by Windows-Battery-Indicator & Battery-Indicator).
        const float fontPx = device.percent >= 100 ? 33.0f : 44.0f;
        const auto textCol = device.charging ? Gdiplus::Color(255, 16, 196, 80)
            : (device.percent >= 0 && device.percent <= std::clamp(lowThreshold, 5, 50)) ? Gdiplus::Color(255, 232, 17, 35)
            : Gdiplus::Color(255, foreground, foreground, foreground);
        DrawCenteredText(graphics, label, fontPx, Gdiplus::RectF(-4.0f, 0.0f, 72.0f, 54.0f), textCol, false, light);
        Gdiplus::Pen track(Gdiplus::Color(70, foreground, foreground, foreground), 5.0f);
        track.SetStartCap(Gdiplus::LineCapRound); track.SetEndCap(Gdiplus::LineCapRound);
        graphics.DrawLine(&track, 6.0f, 57.0f, 58.0f, 57.0f);
        if (device.percent > 0) {
            Gdiplus::Pen fill(color, 5.0f);
            fill.SetStartCap(Gdiplus::LineCapRound); fill.SetEndCap(Gdiplus::LineCapRound);
            graphics.DrawLine(&fill, 6.0f, 57.0f, 6.0f + 52.0f * std::min(device.percent, 100) / 100.0f, 57.0f);
        }
    } else if (style == 3) {
        // Style 3: Classic Horizontal Battery Bar + Number.
        Gdiplus::Pen body(Gdiplus::Color(255, foreground, foreground, foreground), 4.0f);
        graphics.DrawRectangle(&body, 4.0f, 12.0f, 50.0f, 40.0f);
        Gdiplus::SolidBrush nub(Gdiplus::Color(255, foreground, foreground, foreground));
        graphics.FillRectangle(&nub, 56.0f, 23.0f, 6.0f, 18.0f);
        if (device.percent > 0) {
            Gdiplus::SolidBrush fill(color);
            const float fillW = 42.0f * std::min(device.percent, 100) / 100.0f;
            graphics.FillRectangle(&fill, 8.0f, 16.0f, std::max(3.0f, fillW), 32.0f);
        }
        DrawCenteredText(graphics, label, device.percent >= 100 ? 22.0f : 27.0f,
                         Gdiplus::RectF(4.0f, 12.0f, 50.0f, 40.0f),
                         Gdiplus::Color(255, foreground, foreground, foreground), true, light);
    } else {
        // Style 0 (Ring + Silhouette) & Style 1 (Ring + Percentage Number).
        Gdiplus::Pen track(Gdiplus::Color(active ? 70 : 45, foreground, foreground, foreground), 6.5f);
        graphics.DrawEllipse(&track, 3.75f, 3.75f, 56.5f, 56.5f);
        Gdiplus::Pen arc(color, 6.5f);
        arc.SetStartCap(Gdiplus::LineCapRound);
        arc.SetEndCap(Gdiplus::LineCapRound);
        if (device.percent >= 100) {
            graphics.DrawEllipse(&arc, 3.75f, 3.75f, 56.5f, 56.5f);
        } else if (device.percent > 0) {
            graphics.DrawArc(&arc, 3.75f, 3.75f, 56.5f, 56.5f, -90.0f, 3.6f * std::max(device.percent, 2));
        } else if (device.charging) {
            for (int start = -90; start < 270; start += 45)
                graphics.DrawArc(&arc, 3.75f, 3.75f, 56.5f, 56.5f, static_cast<float>(start), 30.0f);
        }
        if (style == 1) {
            DrawCenteredText(graphics, label, device.percent >= 100 ? 22.0f : 28.0f,
                             Gdiplus::RectF(4.0f, 4.0f, 56.0f, 56.0f),
                             Gdiplus::Color(255, foreground, foreground, foreground), true, light);
        } else {
            const int kind = static_cast<int>(device.kind);
            const int index = (light ? 16 : 0) + (kind <= 4 ? kind : 0);
            if (device.kind == BatteryKind::Phone) {
                Gdiplus::Pen outline(Gdiplus::Color(255, foreground, foreground, foreground), 3.0f);
                graphics.DrawRectangle(&outline, 23.0f, 17.0f, 18.0f, 31.0f);
                graphics.DrawLine(&outline, 29.0f, 42.0f, 35.0f, 42.0f);
            } else if (device.kind == BatteryKind::Unknown || device.kind == BatteryKind::Portable) {
                Gdiplus::Pen outline(Gdiplus::Color(255, foreground, foreground, foreground), 3.0f);
                if (device.source == L"USB receiver") {
                    graphics.DrawRectangle(&outline, 22.0f, 25.0f, 20.0f, 23.0f);
                    graphics.DrawRectangle(&outline, 26.0f, 16.0f, 12.0f, 9.0f);
                    graphics.DrawLine(&outline, 30.0f, 18.0f, 30.0f, 22.0f);
                    graphics.DrawLine(&outline, 34.0f, 18.0f, 34.0f, 22.0f);
                } else {
                    graphics.DrawRectangle(&outline, 22.0f, 22.0f, 20.0f, 24.0f);
                    graphics.DrawLine(&outline, 28.0f, 17.0f, 36.0f, 17.0f);
                }
            } else if (impl_->glyphs[index]) {
                Gdiplus::ImageAttributes attributes;
                Gdiplus::ColorMatrix matrix = {
                    1, 0, 0, 0, 0,
                    0, 1, 0, 0, 0,
                    0, 0, 1, 0, 0,
                    0, 0, 0, active ? 1.0f : 0.43f, 0,
                    0, 0, 0, 0, 1
                };
                attributes.SetColorMatrix(&matrix);
                graphics.DrawImage(impl_->glyphs[index].get(), Gdiplus::Rect(0, 0, 64, 64),
                                   0, 0, 64, 64, Gdiplus::UnitPixel, &attributes);
            }
        }
    }

    graphics.Flush(Gdiplus::FlushIntentionSync);
    return AlphaIcon(bitmap, targetSize);
}
}
