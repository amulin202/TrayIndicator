#pragma once
#include "config.h"

namespace indicator {
unsigned OverlayMask(const Settings& settings, unsigned locks, bool transient);
RECT OverlayBounds(const Settings& settings, unsigned locks, bool transient, bool volume = false);
void PositionOverlay(HWND window, const Settings& settings, unsigned locks, bool transient, bool volume = false);
void PaintOverlay(HWND window, HDC dc, const Settings& settings, unsigned locks, bool transient,
                  HDC frame, bool ready, bool volume);
void PaintMuteOverlay(HWND window, HDC dc, const Settings& settings, bool muted, int volume);
// Renders with 32-bit premultiplied ARGB anti-aliased rounded corners via UpdateLayeredWindow.
void RenderLayeredOverlay(HWND window, const Settings& settings, unsigned locks, bool transient,
                          HDC frame, bool ready, bool volumeTip, bool muted, int volume, BYTE alpha);
}
