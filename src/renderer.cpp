#include "renderer.h"
#include "icons.h"
#include <cstdlib>

namespace tvs {

Renderer::Renderer(Platform& platform) : platform_(platform) {
    cmds_.reserve(4096);
    textArena_.reserve(65536);
    clearGlyphCache();
}

void Renderer::clearGlyphCache() {
    glyphCache_.clear();
    for (size_t i = 0; i < static_cast<size_t>(FontRole::Count); ++i) {
        metrics_[i] = platform_.getFontMetrics(static_cast<FontRole>(i));
    }
    codeCellWidth_ = fontMetrics(FontRole::Code).aveCharWidth;
    editorCellWidth_ = fontMetrics(FontRole::Editor).aveCharWidth;
    forceFullRedraw_ = true;
}

void Renderer::refreshEditorFont() {
    const auto role = static_cast<size_t>(FontRole::Editor);
    metrics_[role] = platform_.getFontMetrics(FontRole::Editor);
    editorCellWidth_ = fontMetrics(FontRole::Editor).aveCharWidth;
    for (auto it = glyphCache_.begin(); it != glyphCache_.end();) {
        if ((it->first >> 32) == role) it = glyphCache_.erase(it);
        else ++it;
    }
    forceFullRedraw_ = true;
}

void Renderer::resize(int width, int height) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) return;
    if (width == width_ && height == height_) return;
    width_ = width;
    height_ = height;
    cols_ = (width_ + CELL_SIZE - 1) / CELL_SIZE;
    rows_ = (height_ + CELL_SIZE - 1) / CELL_SIZE;
    backbuffer_.assign(static_cast<size_t>(width_) * static_cast<size_t>(height_), 0xFF181818u);
    cellsCurr_.assign(static_cast<size_t>(cols_) * static_cast<size_t>(rows_), fnv1aInit());
    cellsPrev_.assign(static_cast<size_t>(cols_) * static_cast<size_t>(rows_), 0ULL);
    forceFullRedraw_ = true;
}

void Renderer::invalidateAll() {
    forceFullRedraw_ = true;
}

void Renderer::setUiScale(int percent) {
    scalePercent_ = percent;
    logoCache_.clear();
    clearGlyphCache();
}

// Layout uses logical coordinates. Draw commands and the dirty grid use device pixels.
int Renderer::toPixel(int position) const {
    if (scalePercent_ == 100) return position;
    auto scaled = static_cast<int64_t>(position) * scalePercent_;
    return static_cast<int>((scaled < 0 ? scaled - 99 : scaled) / 100);
}

int Renderer::toLayout(int pixel) const {
    if (scalePercent_ == 100) return pixel;
    auto edge = (static_cast<int64_t>(pixel) + 1) * 100 - 1;
    return static_cast<int>((edge < 0 ? edge - scalePercent_ + 1 : edge) / scalePercent_);
}

Rect Renderer::toPixels(const Rect& rect) const {
    if (scalePercent_ == 100 || rect.isEmpty()) return rect;
    int x = toPixel(rect.x), y = toPixel(rect.y);
    return Rect(x, y, toPixel(rect.right()) - x, toPixel(rect.bottom()) - y);
}

int Renderer::pixelLength(int length) const {
    return (length * scalePercent_ + 50) / 100;
}

int Renderer::layoutLength(int length) const {
    return (length * 100 + scalePercent_ - 1) / scalePercent_;
}

void Renderer::beginFrame(Color clearColor) {
    cmds_.clear();
    textArena_.clear();
    clipStack_.clear();
    clipStack_.push_back({Rect(0, 0, width(), height()), Rect(0, 0, width_, height_)});

    std::fill(cellsCurr_.begin(), cellsCurr_.end(), fnv1aInit());
    if (width_ > 0 && height_ > 0) {
        drawRect(Rect(0, 0, width(), height()), clearColor);
    }
}

void Renderer::pushClip(const Rect& r) {
    Rect layout = currentClip().intersect(r);
    Rect pixels = toPixels(layout).intersect(Rect(0, 0, width_, height_));
    clipStack_.push_back({layout, pixels});
}

void Renderer::popClip() {
    if (clipStack_.size() > 1) clipStack_.pop_back();
}

Rect Renderer::currentClip() const {
    if (clipStack_.empty()) return Rect(0, 0, width(), height());
    return clipStack_.back().layout;
}

Rect Renderer::pixelClip() const {
    return clipStack_.empty() ? Rect(0, 0, width_, height_) : clipStack_.back().pixels;
}

FontMetrics Renderer::fontMetrics(FontRole role) const {
    FontMetrics fm = metrics_[static_cast<size_t>(role)];
    if (scalePercent_ != 100) {
        fm.height = layoutLength(fm.height);
        fm.ascent = layoutLength(fm.ascent);
        fm.descent = layoutLength(fm.descent);
        fm.aveCharWidth = std::max(1, (fm.aveCharWidth * 100 + scalePercent_ / 2) / scalePercent_);
    }
    return fm;
}

const GlyphBitmap& Renderer::getGlyph(FontRole role, uint32_t cp) {
    uint64_t key = (static_cast<uint64_t>(role) << 32) | cp;
    auto it = glyphCache_.find(key);
    if (it != glyphCache_.end()) return it->second;
    // Cap glyph cache at 4096 entries to guarantee strict bounded RAM
    if (glyphCache_.size() > 4096) glyphCache_.clear();
    GlyphBitmap bmp = platform_.rasterizeGlyph(role, cp);
    auto res = glyphCache_.emplace(key, std::move(bmp));
    return res.first->second;
}

void Renderer::hashCmdToCells(const DrawCmd& cmd) {
    Rect clipped = cmd.bounds.intersect(cmd.clip);
    if (clipped.isEmpty()) return;

    int c0 = std::max(0, clipped.x / CELL_SIZE);
    int r0 = std::max(0, clipped.y / CELL_SIZE);
    int c1 = std::min(cols_ - 1, (clipped.right() - 1) / CELL_SIZE);
    int r1 = std::min(rows_ - 1, (clipped.bottom() - 1) / CELL_SIZE);

    uint64_t cmdHash = fnv1aInit();
    cmdHash = fnv1aVal(cmdHash, cmd.kind);
    cmdHash = fnv1aVal(cmdHash, cmd.font);
    cmdHash = fnv1aVal(cmdHash, cmd.thickness);
    cmdHash = fnv1aVal(cmdHash, cmd.radius);
    cmdHash = fnv1aVal(cmdHash, cmd.bounds);
    cmdHash = fnv1aVal(cmdHash, cmd.clip);
    cmdHash = fnv1aVal(cmdHash, cmd.color);
    cmdHash = fnv1aVal(cmdHash, cmd.color2);
    cmdHash = fnv1aVal(cmdHash, cmd.p0x);
    cmdHash = fnv1aVal(cmdHash, cmd.p0y);
    cmdHash = fnv1aVal(cmdHash, cmd.p1x);
    cmdHash = fnv1aVal(cmdHash, cmd.p1y);
    if (cmd.textLen > 0) {
        cmdHash = fnv1aBytes(cmdHash, textArena_.data() + cmd.textOffset, cmd.textLen);
    }
    if (cmd.imgPtr != nullptr) {
        cmdHash = fnv1aVal(cmdHash, cmd.imgPtr);
        cmdHash = fnv1aVal(cmdHash, cmd.imgW);
        cmdHash = fnv1aVal(cmdHash, cmd.imgH);
    }

    for (int ry = r0; ry <= r1; ++ry) {
        size_t rowBase = static_cast<size_t>(ry) * static_cast<size_t>(cols_);
        for (int cx = c0; cx <= c1; ++cx) {
            cellsCurr_[rowBase + cx] = fnv1aVal(cellsCurr_[rowBase + cx], cmdHash);
        }
    }
}

void Renderer::drawRect(const Rect& r, Color c) {
    if (r.isEmpty() || c.a == 0) return;
    DrawCmd cmd;
    cmd.kind = CmdKind::FillRect;
    cmd.bounds = toPixels(r);
    cmd.clip = pixelClip();
    cmd.color = c;
    if (cmd.bounds.intersect(cmd.clip).isEmpty()) return;
    hashCmdToCells(cmd);
    cmds_.push_back(cmd);
}

void Renderer::drawRoundedRect(const Rect& r, int radius, Color fill, Color border) {
    if (r.isEmpty()) return;
    DrawCmd cmd;
    cmd.kind = CmdKind::RoundedRect;
    cmd.bounds = toPixels(r);
    cmd.clip = pixelClip();
    cmd.radius = static_cast<uint8_t>(std::clamp(pixelLength(radius), 0, 48));
    cmd.color = fill;
    cmd.color2 = border;
    if (cmd.bounds.intersect(cmd.clip).isEmpty()) return;
    hashCmdToCells(cmd);
    cmds_.push_back(cmd);
}

void Renderer::drawStrokeRect(const Rect& r, Color c, int thickness) {
    if (r.isEmpty() || c.a == 0 || thickness <= 0) return;
    DrawCmd cmd;
    cmd.kind = CmdKind::StrokeRect;
    cmd.bounds = toPixels(r);
    cmd.clip = pixelClip();
    cmd.color = c;
    cmd.thickness = static_cast<uint8_t>(std::clamp(pixelLength(thickness), 1, 24));
    if (cmd.bounds.intersect(cmd.clip).isEmpty()) return;
    hashCmdToCells(cmd);
    cmds_.push_back(cmd);
}

void Renderer::drawLine(int x0, int y0, int x1, int y1, Color c) {
    drawLineThick(x0, y0, x1, y1, c, 1);
}

void Renderer::drawLineThick(int x0, int y0, int x1, int y1, Color c, int thickness) {
    if (c.a == 0 || thickness <= 0) return;
    x0 = toPixel(x0); y0 = toPixel(y0);
    x1 = toPixel(x1); y1 = toPixel(y1);
    thickness = std::clamp(pixelLength(thickness), 1, 12);
    int pad = thickness;
    int bx = std::min(x0, x1) - pad;
    int by = std::min(y0, y1) - pad;
    int bw = std::abs(x1 - x0) + 1 + pad * 2;
    int bh = std::abs(y1 - y0) + 1 + pad * 2;

    DrawCmd cmd;
    cmd.kind = CmdKind::Line;
    cmd.bounds = Rect(bx, by, bw, bh);
    cmd.clip = pixelClip();
    cmd.color = c;
    cmd.thickness = static_cast<uint8_t>(thickness);
    cmd.p0x = x0; cmd.p0y = y0; cmd.p1x = x1; cmd.p1y = y1;
    if (cmd.bounds.intersect(cmd.clip).isEmpty()) return;
    hashCmdToCells(cmd);
    cmds_.push_back(cmd);
}

void Renderer::drawCircleFilled(int cx, int cy, int radius, Color c) {
    if (radius <= 0 || c.a == 0) return;
    cx = toPixel(cx); cy = toPixel(cy);
    radius = std::max(1, pixelLength(radius));
    DrawCmd cmd;
    cmd.kind = CmdKind::CircleFilled;
    cmd.bounds = Rect(cx - radius - 1, cy - radius - 1, radius * 2 + 3, radius * 2 + 3);
    cmd.clip = pixelClip();
    cmd.color = c;
    cmd.p0x = cx; cmd.p0y = cy; cmd.p1x = radius;
    if (cmd.bounds.intersect(cmd.clip).isEmpty()) return;
    hashCmdToCells(cmd);
    cmds_.push_back(cmd);
}

void Renderer::drawCircleOutline(int cx, int cy, int radius, Color c, int thickness) {
    if (radius <= 0 || c.a == 0) return;
    cx = toPixel(cx); cy = toPixel(cy);
    radius = std::max(1, pixelLength(radius));
    DrawCmd cmd;
    thickness = std::clamp(pixelLength(thickness), 1, 24);
    cmd.kind = CmdKind::CircleOutline;
    cmd.bounds = Rect(cx - radius - thickness, cy - radius - thickness, (radius + thickness) * 2 + 2, (radius + thickness) * 2 + 2);
    cmd.clip = pixelClip();
    cmd.color = c;
    cmd.thickness = static_cast<uint8_t>(std::max(1, thickness));
    cmd.p0x = cx; cmd.p0y = cy; cmd.p1x = radius;
    if (cmd.bounds.intersect(cmd.clip).isEmpty()) return;
    hashCmdToCells(cmd);
    cmds_.push_back(cmd);
}

void Renderer::drawAppLogo(int x, int y, int size, uint8_t alpha) {
    if (size <= 0 || alpha == 0) return;
    DrawCmd cmd;
    cmd.kind = CmdKind::AppLogo;
    size = std::max(1, pixelLength(size));
    cmd.bounds = Rect(toPixel(x), toPixel(y), size, size);
    cmd.clip = pixelClip();
    cmd.color = Color(255, 255, 255, alpha);
    if (cmd.bounds.intersect(cmd.clip).isEmpty()) return;
    hashCmdToCells(cmd);
    cmds_.push_back(cmd);
}

void Renderer::drawImageBGRA(const Rect& dst, const uint32_t* pixels, int srcW, int srcH) {
    if (dst.isEmpty() || !pixels || srcW <= 0 || srcH <= 0) return;
    DrawCmd cmd;
    cmd.kind = CmdKind::ImageBGRA;
    cmd.bounds = toPixels(dst);
    cmd.clip = pixelClip();
    cmd.imgPtr = pixels;
    cmd.imgW = srcW;
    cmd.imgH = srcH;
    if (cmd.bounds.intersect(cmd.clip).isEmpty()) return;
    hashCmdToCells(cmd);
    cmds_.push_back(cmd);
}

int Renderer::gridCellWidth(FontRole role) const {
    if (role == FontRole::Editor) return editorCellWidth_;
    if (role == FontRole::Code || role == FontRole::CodeBold) return codeCellWidth_;
    return 0;
}

int Renderer::textAdvance(FontRole role, uint32_t cp) {
    if (cp == '\r' || cp == '\n') return 0;
    int cellWidth = gridCellWidth(role);
    if (cellWidth) return cellWidth * (cp == '\t' ? 4 : 1);
    return cp == '\t' ? getGlyph(role, ' ').advance * 4 : getGlyph(role, cp).advance;
}

int Renderer::measureTextSpan(FontRole role, const char* text, size_t len) {
    if (!text || len == 0) return 0;
    int width = 0;
    for (size_t byte = 0; byte < len;) width += textAdvance(role, utf8Next(text, len, byte));
    return gridCellWidth(role) || scalePercent_ == 100 ? width : layoutLength(width);
}

int Renderer::measureText(FontRole role, const std::string& text) {
    return measureTextSpan(role, text.data(), text.size());
}

int Renderer::drawTextSpan(FontRole role, const char* text, size_t len, int x, int y, Color c) {
    if (!text || len == 0 || c.a == 0) return 0;
    int w = measureTextSpan(role, text, len);
    int left = toPixel(x);
    int top = toPixel(y);
    int right = toPixel(x + w);
    int h = metrics_[static_cast<size_t>(role)].height + pixelLength(4);

    DrawCmd cmd;
    cmd.kind = CmdKind::Text;
    cmd.font = role;
    cmd.bounds = Rect(left - 3, top, right - left + 6, h);
    cmd.clip = pixelClip();
    cmd.color = c;
    cmd.p0x = left;
    cmd.p0y = top;
    cmd.p1x = x;
    cmd.textOffset = static_cast<uint32_t>(textArena_.size());
    cmd.textLen = static_cast<uint32_t>(len);
    textArena_.append(text, len);

    if (!cmd.bounds.intersect(cmd.clip).isEmpty()) {
        hashCmdToCells(cmd);
        cmds_.push_back(cmd);
    }
    return w;
}

int Renderer::drawText(FontRole role, const std::string& text, int x, int y, Color c) {
    return drawTextSpan(role, text.data(), text.size(), x, y, c);
}

int Renderer::drawTextClipped(FontRole role, const std::string& text, const Rect& box, Color c, bool ellipsis) {
    if (box.isEmpty() || text.empty()) return 0;
    int fullW = measureText(role, text);
    int ty = box.y + (box.h - fontMetrics(role).height) / 2;
    if (fullW <= box.w || !ellipsis) {
        pushClip(box);
        int w = drawText(role, text, box.x, ty, c);
        popClip();
        return w;
    }

    int dotsW = measureText(role, "...");
    int budget = std::max(0, box.w - dotsW);
    if (!gridCellWidth(role)) budget = toPixel(budget);
    size_t i = 0, lastGood = 0;
    int acc = 0;
    while (i < text.size()) {
        acc += textAdvance(role, utf8Next(text.data(), text.size(), i));
        if (acc > budget) break;
        lastGood = i;
    }
    std::string truncated = text.substr(0, lastGood) + "...";
    pushClip(box);
    int w = drawText(role, truncated, box.x, ty, c);
    popClip();
    return w;
}

void Renderer::blendPixel(int x, int y, Color c, const Rect& clip) {
    if (!clip.contains(x, y)) return;
    uint32_t& dst = backbuffer_[static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x)];
    if (c.a == 255) {
        dst = c.toBGRA();
        return;
    }
    if (c.a == 0) return;
    uint32_t a = c.a;
    uint32_t inv = 255u - a;
    uint32_t dr = (dst >> 16) & 0xFFu;
    uint32_t dg = (dst >> 8) & 0xFFu;
    uint32_t db = dst & 0xFFu;
    uint32_t nr = (c.r * a + dr * inv + 127u) / 255u;
    uint32_t ng = (c.g * a + dg * inv + 127u) / 255u;
    uint32_t nb = (c.b * a + db * inv + 127u) / 255u;
    dst = 0xFF000000u | (nr << 16) | (ng << 8) | nb;
}

void Renderer::fillSpan(int y, int x0, int x1, Color c, const Rect& clip) {
    if (y < clip.y || y >= clip.bottom()) return;
    int sx = std::max(x0, clip.x);
    int ex = std::min(x1, clip.right());
    if (sx >= ex) return;

    uint32_t* row = backbuffer_.data() + static_cast<size_t>(y) * static_cast<size_t>(width_);
    if (c.a == 255) {
        uint32_t bgra = c.toBGRA();
        std::fill(row + sx, row + ex, bgra);
    } else if (c.a > 0) {
        uint32_t a = c.a;
        uint32_t inv = 255u - a;
        for (int x = sx; x < ex; ++x) {
            uint32_t dst = row[x];
            uint32_t nr = (c.r * a + ((dst >> 16) & 0xFFu) * inv + 127u) / 255u;
            uint32_t ng = (c.g * a + ((dst >> 8) & 0xFFu) * inv + 127u) / 255u;
            uint32_t nb = (c.b * a + (dst & 0xFFu) * inv + 127u) / 255u;
            row[x] = 0xFF000000u | (nr << 16) | (ng << 8) | nb;
        }
    }
}

void Renderer::rasterizeTile(const Rect& tile) {
    for (const DrawCmd& cmd : cmds_) {
        Rect clip = tile.intersect(cmd.clip);
        if (clip.isEmpty()) continue;
        Rect vis = cmd.bounds.intersect(clip);
        if (vis.isEmpty()) continue;

        switch (cmd.kind) {
            case CmdKind::FillRect: {
                for (int y = vis.y; y < vis.bottom(); ++y) {
                    fillSpan(y, vis.x, vis.right(), cmd.color, clip);
                }
                break;
            }
            case CmdKind::StrokeRect: {
                int t = cmd.thickness;
                const Rect& b = cmd.bounds;
                for (int i = 0; i < t; ++i) {
                    fillSpan(b.y + i, b.x, b.right(), cmd.color, clip);
                    fillSpan(b.bottom() - 1 - i, b.x, b.right(), cmd.color, clip);
                }
                for (int y = b.y + t; y < b.bottom() - t; ++y) {
                    fillSpan(y, b.x, b.x + t, cmd.color, clip);
                    fillSpan(y, b.right() - t, b.right(), cmd.color, clip);
                }
                break;
            }
            case CmdKind::RoundedRect: {
                const Rect& b = cmd.bounds;
                int rad = std::min(static_cast<int>(cmd.radius), std::min(b.w, b.h) / 2);
                bool hasBorder = cmd.color2.a > 0;
                float cx0 = b.x + rad - 0.5f;
                float cx1 = b.right() - rad - 0.5f;
                float cy0 = b.y + rad - 0.5f;
                float cy1 = b.bottom() - rad - 0.5f;

                for (int y = vis.y; y < vis.bottom(); ++y) {
                    bool inCornerY = (y < b.y + rad) || (y >= b.bottom() - rad);
                    if (!inCornerY && !hasBorder && rad > 0) {
                        fillSpan(y, b.x, b.right(), cmd.color, clip);
                        continue;
                    }
                    for (int x = vis.x; x < vis.right(); ++x) {
                        float dx = 0.0f, dy = 0.0f;
                        if (x < cx0) dx = cx0 - x;
                        else if (x > cx1) dx = x - cx1;
                        if (y < cy0) dy = cy0 - y;
                        else if (y > cy1) dy = y - cy1;

                        float dist = std::sqrt(dx * dx + dy * dy) - (rad - 0.5f);
                        if (dist <= 0.5f) {
                            float cov = std::clamp(0.5f - dist, 0.0f, 1.0f);
                            if (hasBorder && dist >= -1.0f) {
                                Color bc = cmd.color2;
                                bc.a = static_cast<uint8_t>(bc.a * cov);
                                if (cmd.color.a > 0 && dist < 0.0f) blendPixel(x, y, cmd.color, clip);
                                blendPixel(x, y, bc, clip);
                            } else if (cmd.color.a > 0) {
                                Color fc = cmd.color;
                                fc.a = static_cast<uint8_t>(fc.a * cov);
                                blendPixel(x, y, fc, clip);
                            }
                        }
                    }
                }
                break;
            }
            case CmdKind::Line: {
                int x0 = cmd.p0x, y0 = cmd.p0y, x1 = cmd.p1x, y1 = cmd.p1y;
                if (y0 == y1 && cmd.thickness == 1) {
                    fillSpan(y0, std::min(x0, x1), std::max(x0, x1) + 1, cmd.color, clip);
                    break;
                }
                if (x0 == x1 && cmd.thickness == 1) {
                    int sy = std::max(std::min(y0, y1), clip.y);
                    int ey = std::min(std::max(y0, y1) + 1, clip.bottom());
                    for (int y = sy; y < ey; ++y) blendPixel(x0, y, cmd.color, clip);
                    break;
                }
                // Anti-aliased Xiaolin/SDF segment rasterizer
                float fx0 = static_cast<float>(x0), fy0 = static_cast<float>(y0);
                float fx1 = static_cast<float>(x1), fy1 = static_cast<float>(y1);
                float vx = fx1 - fx0, vy = fy1 - fy0;
                float len2 = vx * vx + vy * vy;
                float halfT = cmd.thickness * 0.5f;
                for (int y = vis.y; y < vis.bottom(); ++y) {
                    for (int x = vis.x; x < vis.right(); ++x) {
                        float wx = x - fx0, wy = y - fy0;
                        float t = len2 > 1e-5f ? std::clamp((wx * vx + wy * vy) / len2, 0.0f, 1.0f) : 0.0f;
                        float dx = x - (fx0 + t * vx);
                        float dy = y - (fy0 + t * vy);
                        float d = std::sqrt(dx * dx + dy * dy);
                        float cov = std::clamp(halfT + 0.5f - d, 0.0f, 1.0f);
                        if (cov > 0.0f) {
                            Color lc = cmd.color;
                            lc.a = static_cast<uint8_t>(lc.a * cov);
                            blendPixel(x, y, lc, clip);
                        }
                    }
                }
                break;
            }
            case CmdKind::CircleFilled: {
                float cx = static_cast<float>(cmd.p0x);
                float cy = static_cast<float>(cmd.p0y);
                float rad = static_cast<float>(cmd.p1x);
                for (int y = vis.y; y < vis.bottom(); ++y) {
                    for (int x = vis.x; x < vis.right(); ++x) {
                        float d = std::hypot(x - cx, y - cy);
                        float cov = std::clamp(rad + 0.5f - d, 0.0f, 1.0f);
                        if (cov > 0.0f) {
                            Color cc = cmd.color;
                            cc.a = static_cast<uint8_t>(cc.a * cov);
                            blendPixel(x, y, cc, clip);
                        }
                    }
                }
                break;
            }
            case CmdKind::CircleOutline: {
                float cx = static_cast<float>(cmd.p0x);
                float cy = static_cast<float>(cmd.p0y);
                float rad = static_cast<float>(cmd.p1x);
                float halfT = cmd.thickness * 0.5f;
                for (int y = vis.y; y < vis.bottom(); ++y) {
                    for (int x = vis.x; x < vis.right(); ++x) {
                        float d = std::fabs(std::hypot(x - cx, y - cy) - rad);
                        float cov = std::clamp(halfT + 0.5f - d, 0.0f, 1.0f);
                        if (cov > 0.0f) {
                            Color cc = cmd.color;
                            cc.a = static_cast<uint8_t>(cc.a * cov);
                            blendPixel(x, y, cc, clip);
                        }
                    }
                }
                break;
            }
            case CmdKind::AppLogo: {
                int sz = cmd.bounds.w;
                const std::vector<uint8_t>* rgbaPtr = nullptr;
                for (const auto& entry : logoCache_) {
                    if (entry.size == sz) { rgbaPtr = &entry.rgba; break; }
                }
                if (!rgbaPtr) {
                    if (logoCache_.size() > 8) logoCache_.clear();
                    LogoCacheEntry ne;
                    ne.size = sz;
                    ne.rgba.resize(static_cast<size_t>(sz) * sz * 4u);
                    Icons::renderAppLogoRGBA(sz, ne.rgba.data());
                    logoCache_.push_back(std::move(ne));
                    rgbaPtr = &logoCache_.back().rgba;
                }
                const uint8_t* src = rgbaPtr->data();
                uint32_t modA = cmd.color.a;
                for (int y = vis.y; y < vis.bottom(); ++y) {
                    int sy = y - cmd.bounds.y;
                    for (int x = vis.x; x < vis.right(); ++x) {
                        int sx = x - cmd.bounds.x;
                        size_t idx = (static_cast<size_t>(sy) * sz + sx) * 4u;
                        uint8_t sa = static_cast<uint8_t>((src[idx + 3] * modA) / 255u);
                        if (sa > 0) {
                            blendPixel(x, y, Color(src[idx + 0], src[idx + 1], src[idx + 2], sa), clip);
                        }
                    }
                }
                break;
            }
            case CmdKind::ImageBGRA: {
                const Rect& b = cmd.bounds;
                for (int y = vis.y; y < vis.bottom(); ++y) {
                    int sy = ((y - b.y) * cmd.imgH) / std::max(1, b.h);
                    sy = std::clamp(sy, 0, cmd.imgH - 1);
                    const uint32_t* srcRow = cmd.imgPtr + static_cast<size_t>(sy) * cmd.imgW;
                    for (int x = vis.x; x < vis.right(); ++x) {
                        int sx = ((x - b.x) * cmd.imgW) / std::max(1, b.w);
                        sx = std::clamp(sx, 0, cmd.imgW - 1);
                        uint32_t px = srcRow[sx];
                        uint8_t a = static_cast<uint8_t>((px >> 24) & 0xFFu);
                        if (a > 0) {
                            Color ic(
                                static_cast<uint8_t>((px >> 16) & 0xFFu),
                                static_cast<uint8_t>((px >> 8) & 0xFFu),
                                static_cast<uint8_t>(px & 0xFFu),
                                a
                            );
                            blendPixel(x, y, ic, clip);
                        }
                    }
                }
                break;
            }
            case CmdKind::Text: {
                const char* str = textArena_.data() + cmd.textOffset;
                size_t len = cmd.textLen;
                int penX = cmd.p0x;
                int baselineY = cmd.p0y + metrics_[static_cast<size_t>(cmd.font)].ascent;
                int cellWidth = gridCellWidth(cmd.font);
                int logicalX = cmd.p1x;
                size_t i = 0;
                while (i < len) {
                    uint32_t cp = utf8Next(str, len, i);
                    if (cp == '\r' || cp == '\n') continue;
                    if (cp == '\t') {
                        if (cellWidth) {
                            logicalX += cellWidth * 4;
                            penX = toPixel(logicalX);
                        } else {
                            penX += getGlyph(cmd.font, ' ').advance * 4;
                        }
                        continue;
                    }
                    const GlyphBitmap& g = getGlyph(cmd.font, cp);
                    int gx = penX + g.bearingX;
                    int gy = baselineY - g.bearingY;
                    Rect gRect(gx, gy, g.width, g.height);
                    Rect gVis = gRect.intersect(clip);
                    if (!gVis.isEmpty() && !g.alpha.empty()) {
                        uint32_t cr = cmd.color.r, cg = cmd.color.g, cb = cmd.color.b, ca = cmd.color.a;
                        for (int y = gVis.y; y < gVis.bottom(); ++y) {
                            const uint8_t* aRow = g.alpha.data() + static_cast<size_t>(y - gy) * g.width;
                            uint32_t* dstRow = backbuffer_.data() + static_cast<size_t>(y) * width_;
                            for (int x = gVis.x; x < gVis.right(); ++x) {
                                uint32_t cov = aRow[x - gx];
                                if (cov == 0) continue;
                                uint32_t effA = (cov * ca + 127u) / 255u;
                                if (effA == 255u) {
                                    dstRow[x] = 0xFF000000u | (cr << 16) | (cg << 8) | cb;
                                } else {
                                    uint32_t dst = dstRow[x];
                                    uint32_t inv = 255u - effA;
                                    uint32_t nr = (cr * effA + ((dst >> 16) & 0xFFu) * inv + 127u) / 255u;
                                    uint32_t ng = (cg * effA + ((dst >> 8) & 0xFFu) * inv + 127u) / 255u;
                                    uint32_t nb = (cb * effA + (dst & 0xFFu) * inv + 127u) / 255u;
                                    dstRow[x] = 0xFF000000u | (nr << 16) | (ng << 8) | nb;
                                }
                            }
                        }
                    }
                    if (cellWidth) {
                        logicalX += cellWidth;
                        penX = toPixel(logicalX);
                    } else {
                        penX += g.advance;
                    }
                    if (penX >= clip.right() + 32) break;
                }
                break;
            }
        }
    }
}

int Renderer::endFrame() {
    if (width_ <= 0 || height_ <= 0) return 0;

    std::vector<uint8_t> dirtyGrid(static_cast<size_t>(cols_) * static_cast<size_t>(rows_), 0);
    for (int ry = 0; ry < rows_; ++ry) {
        for (int cx = 0; cx < cols_; ++cx) {
            size_t idx = static_cast<size_t>(ry) * cols_ + cx;
            if (forceFullRedraw_ || cellsCurr_[idx] != cellsPrev_[idx]) {
                dirtyGrid[idx] = 1;
            }
        }
    }

    // Greedy rectangle merging of dirty 96x96 cells
    std::vector<Rect> dirtyRects;
    for (int ry = 0; ry < rows_; ++ry) {
        for (int cx = 0; cx < cols_; ++cx) {
            size_t idx = static_cast<size_t>(ry) * cols_ + cx;
            if (!dirtyGrid[idx]) continue;

            int spanW = 1;
            while (cx + spanW < cols_ && dirtyGrid[static_cast<size_t>(ry) * cols_ + (cx + spanW)]) {
                ++spanW;
            }
            int spanH = 1;
            while (ry + spanH < rows_) {
                bool rowOk = true;
                for (int k = 0; k < spanW; ++k) {
                    if (!dirtyGrid[static_cast<size_t>(ry + spanH) * cols_ + (cx + k)]) {
                        rowOk = false;
                        break;
                    }
                }
                if (!rowOk) break;
                ++spanH;
            }
            for (int dy = 0; dy < spanH; ++dy) {
                for (int dx = 0; dx < spanW; ++dx) {
                    dirtyGrid[static_cast<size_t>(ry + dy) * cols_ + (cx + dx)] = 0;
                }
            }

            Rect r(cx * CELL_SIZE, ry * CELL_SIZE, spanW * CELL_SIZE, spanH * CELL_SIZE);
            r = r;
            if (!r.isEmpty()) dirtyRects.push_back(r);
        }
    }

    for (const Rect& tile : dirtyRects) {
        rasterizeTile(tile);
    }

    if (!dirtyRects.empty()) {
        platform_.presentDirtyRects(backbuffer_.data(), width_, height_, dirtyRects);
    }

    cellsPrev_ = cellsCurr_;
    forceFullRedraw_ = false;
    return static_cast<int>(dirtyRects.size());
}

} // namespace tvs
