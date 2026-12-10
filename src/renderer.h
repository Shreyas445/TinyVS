#pragma once
// Tiny VS - RenCache 96x96 Hash-Grid Dirty-Rectangle Software Renderer & Glyph Cache
// Inspired by rxi/lite & Sublime Text: 0% idle CPU, redraws ONLY modified screen cells!
// MIT License

#include "common.h"
#include "platform.h"
#include <unordered_map>
#include <vector>

namespace tvs {

class Renderer {
public:
    static constexpr int CELL_SIZE = 96;

    explicit Renderer(Platform& platform);
    ~Renderer() = default;

    void resize(int width, int height);
    void invalidateAll();
    void setUiScale(int percent);
    int toLayout(int pixel) const;
    int toPixelLength(int layoutLen) const { return pixelLength(layoutLen); }

    int width() const { return toLayout(width_ - 1) + 1; }
    int height() const { return toLayout(height_ - 1) + 1; }

    void beginFrame(Color clearColor);
    // Computes changed 96x96 hash cells, rasterizes ONLY dirty rects, and blits them!
    // Returns number of dirty rects updated (0 = zero pixels touched!).
    int endFrame();

    // Clipping stack
    void pushClip(const Rect& r);
    void popClip();
    Rect currentClip() const;

    // Immediate-mode cached draw primitives
    void drawRect(const Rect& r, Color c);
    void drawRoundedRect(const Rect& r, int radius, Color fill, Color border = Color(0, 0, 0, 0));
    void drawStrokeRect(const Rect& r, Color c, int thickness = 1);
    void drawLine(int x0, int y0, int x1, int y1, Color c);
    void drawLineThick(int x0, int y0, int x1, int y1, Color c, int thickness);
    void drawCircleFilled(int cx, int cy, int radius, Color c);
    void drawCircleOutline(int cx, int cy, int radius, Color c, int thickness = 1);

    // Cached app logo blitter
    void drawAppLogo(int x, int y, int size, uint8_t alpha = 255);

    // Arbitrary BGRA image blit (nearest/bilinear scaled for Image Viewer & Minimap)
    void drawImageBGRA(const Rect& dst, const uint32_t* pixels, int srcW, int srcH);

    // Fast cached glyph-atlas text rendering
    int drawText(FontRole role, const std::string& text, int x, int y, Color c);
    int drawTextSpan(FontRole role, const char* text, size_t len, int x, int y, Color c);
    int drawTextClipped(FontRole role, const std::string& text, const Rect& box, Color c, bool ellipsis = true);
    int measureText(FontRole role, const std::string& text);
    int measureTextSpan(FontRole role, const char* text, size_t len);
    FontMetrics fontMetrics(FontRole role) const;

    void clearGlyphCache();
    void refreshEditorFont();

private:
    enum class CmdKind : uint8_t {
        FillRect = 0,
        RoundedRect,
        StrokeRect,
        Line,
        CircleFilled,
        CircleOutline,
        Text,
        AppLogo,
        ImageBGRA
    };

    struct DrawCmd {
        CmdKind kind = CmdKind::FillRect;
        FontRole font = FontRole::UI;
        uint8_t thickness = 1;
        uint8_t radius = 0;
        Rect bounds;
        Rect clip;
        Color color;
        Color color2;
        int p0x = 0, p0y = 0, p1x = 0, p1y = 0;
        uint32_t textOffset = 0;
        uint32_t textLen = 0;
        const uint32_t* imgPtr = nullptr;
        int imgW = 0, imgH = 0;
    };

    const GlyphBitmap& getGlyph(FontRole role, uint32_t cp);
    int toPixel(int position) const;
    Rect toPixels(const Rect& rect) const;
    Rect pixelClip() const;
    int pixelLength(int length) const;
    int layoutLength(int length) const;
    int gridCellWidth(FontRole role) const;
    int textAdvance(FontRole role, uint32_t cp);
    void hashCmdToCells(const DrawCmd& cmd);
    void rasterizeTile(const Rect& tile);
    void blendPixel(int x, int y, Color c, const Rect& clip);
    void fillSpan(int y, int x0, int x1, Color c, const Rect& clip);

    Platform& platform_;
    int width_ = 0;
    int height_ = 0;
    int cols_ = 0;
    int rows_ = 0;
    int scalePercent_ = 100;
    int codeCellWidth_ = 8;
    int editorCellWidth_ = 8;
    bool forceFullRedraw_ = true;

    std::vector<uint32_t> backbuffer_;
    std::vector<uint64_t> cellsCurr_;
    std::vector<uint64_t> cellsPrev_;
    struct ClipRegion { Rect layout; Rect pixels; };
    std::vector<ClipRegion> clipStack_;
    std::vector<DrawCmd> cmds_;
    std::string textArena_;

    FontMetrics metrics_[static_cast<size_t>(FontRole::Count)];
    std::unordered_map<uint64_t, GlyphBitmap> glyphCache_;

    struct LogoCacheEntry {
        int size = 0;
        std::vector<uint8_t> rgba;
    };
    std::vector<LogoCacheEntry> logoCache_;
};

} // namespace tvs
