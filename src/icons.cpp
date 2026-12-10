#include "icons.h"
#include "renderer.h"
#include "tv_logo_render.h"
#include <unordered_map>

namespace tvs {

void Icons::renderAppLogoRGBA(int size, uint8_t* rgbaOut) {
    tvlogo::renderRetroTvLogoRGBA(size, rgbaOut);
}

void Icons::drawUiIcon(Renderer& r, UiIcon icon, int x, int y, int size, Color c, bool activeFill) {
    int cx = x + size / 2;
    int cy = y + size / 2;

    switch (icon) {
        case UiIcon::AppLogo: {
            r.drawAppLogo(x, y, size);
            break;
        }
        case UiIcon::Explorer: {
            // Two overlapping document pages (VS Code Explorer)
            int w = std::max(8, size * 50 / 100);
            int h = std::max(10, size * 62 / 100);
            int bx = x + size / 2 - w / 2 + 2;
            int by = y + size / 2 - h / 2 - 2;
            // back page: only top + right edges visible
            r.drawLine(bx, by, bx + w - 1, by, c);
            r.drawLine(bx + w - 1, by, bx + w - 1, by + h - 1, c);
            int fx = bx - 4;
            int fy = by + 4;
            r.drawStrokeRect(Rect(fx, fy, w, h), c, 1);
            (void)activeFill;
            break;
        }
        case UiIcon::Search: {
            int rad = std::max(4, size * 27 / 100);
            int scx = cx - 2, scy = cy - 2;
            r.drawCircleOutline(scx, scy, rad, c, 2);
            r.drawLineThick(scx + rad - 1, scy + rad - 1, x + size - 3, y + size - 3, c, 2);
            break;
        }
        case UiIcon::SourceControl: {
            int lx = x + size * 30 / 100;
            int rx = x + size * 70 / 100;
            int ty = y + size * 22 / 100;
            int by = y + size * 78 / 100;
            int my = y + size * 45 / 100;
            r.drawLine(lx, ty + 3, lx, by - 3, c);
            r.drawLine(lx, my + 3, rx, my, c);
            r.drawLine(rx, ty + 4, rx, my, c);
            r.drawCircleOutline(lx, ty + 2, 2, c, 1);
            r.drawCircleOutline(lx, by - 2, 2, c, 1);
            r.drawCircleOutline(rx, ty + 3, 2, c, 1);
            break;
        }
        case UiIcon::RunDebug: {
            // Play triangle + mini bug circle
            int px0 = x + size * 28 / 100;
            int py0 = y + size * 20 / 100;
            int py1 = y + size * 80 / 100;
            int px1 = x + size * 78 / 100;
            r.drawLine(px0, py0, px0, py1, c);
            r.drawLine(px0, py0, px1, cy, c);
            r.drawLine(px0, py1, px1, cy, c);
            r.drawCircleFilled(x + size * 32 / 100, y + size * 72 / 100, 3, c);
            break;
        }
        case UiIcon::Extensions: {
            // 4-blocks VS Code Extensions icon (top-right detached)
            int s = std::max(5, size * 30 / 100);
            int gx = x + size * 20 / 100;
            int gy = y + size * 24 / 100;
            r.drawStrokeRect(Rect(gx, gy + s, s, s), c, 1);
            r.drawStrokeRect(Rect(gx + s, gy + s, s, s), c, 1);
            r.drawStrokeRect(Rect(gx, gy, s, s), c, 1);
            r.drawStrokeRect(Rect(gx + s + 2, gy - 2, s, s), c, 1);
            break;
        }
        case UiIcon::Testing: {
            // Erlenmeyer flask
            int topW = std::max(4, size * 24 / 100);
            int botW = std::max(8, size * 64 / 100);
            int ty = y + size * 20 / 100;
            int ny = y + size * 42 / 100;
            int by = y + size * 80 / 100;
            r.drawLine(cx - topW / 2 - 1, ty, cx + topW / 2 + 1, ty, c);
            r.drawLine(cx - topW / 2, ty, cx - topW / 2, ny, c);
            r.drawLine(cx + topW / 2, ty, cx + topW / 2, ny, c);
            r.drawLine(cx - topW / 2, ny, cx - botW / 2, by, c);
            r.drawLine(cx + topW / 2, ny, cx + botW / 2, by, c);
            r.drawLine(cx - botW / 2, by, cx + botW / 2, by, c);
            break;
        }
        case UiIcon::SettingsGear: {
            int rad = std::max(3, size * 24 / 100);
            r.drawCircleOutline(cx, cy, rad, c, 2);
            int outer = rad + 3;
            r.drawLine(cx, cy - outer, cx, cy - rad - 1, c);
            r.drawLine(cx, cy + rad + 1, cx, cy + outer, c);
            r.drawLine(cx - outer, cy, cx - rad - 1, cy, c);
            r.drawLine(cx + rad + 1, cy, cx + outer, cy, c);
            int d = (outer * 7) / 10;
            int dr = (rad * 7) / 10;
            r.drawLine(cx - d, cy - d, cx - dr, cy - dr, c);
            r.drawLine(cx + dr, cy + dr, cx + d, cy + d, c);
            r.drawLine(cx + d, cy - d, cx + dr, cy - dr, c);
            r.drawLine(cx - dr, cy + dr, cx - d, cy + d, c);
            break;
        }
        case UiIcon::Account: {
            int rad = std::max(5, size * 40 / 100);
            r.drawCircleOutline(cx, cy, rad, c, 1);
            r.drawCircleOutline(cx, cy - rad / 3, std::max(2, rad / 3), c, 1);
            r.drawLine(cx - rad / 2, cy + rad / 2, cx + rad / 2, cy + rad / 2, c);
            break;
        }
        case UiIcon::LayoutSidebarLeft: {
            Rect box(x + 2, y + 3, size - 4, size - 6);
            r.drawStrokeRect(box, c, 1);
            int splitX = box.x + box.w * 35 / 100;
            r.drawLine(splitX, box.y, splitX, box.bottom() - 1, c);
            if (activeFill) r.drawRect(Rect(box.x + 1, box.y + 1, splitX - box.x - 1, box.h - 2), c.withAlpha(110));
            break;
        }
        case UiIcon::LayoutPanelBottom: {
            Rect box(x + 2, y + 3, size - 4, size - 6);
            r.drawStrokeRect(box, c, 1);
            int splitY = box.y + box.h * 64 / 100;
            r.drawLine(box.x, splitY, box.right() - 1, splitY, c);
            if (activeFill) r.drawRect(Rect(box.x + 1, splitY + 1, box.w - 2, box.bottom() - splitY - 2), c.withAlpha(110));
            break;
        }
        case UiIcon::LayoutSidebarRight: {
            Rect box(x + 2, y + 3, size - 4, size - 6);
            r.drawStrokeRect(box, c, 1);
            int splitX = box.x + box.w * 65 / 100;
            r.drawLine(splitX, box.y, splitX, box.bottom() - 1, c);
            if (activeFill) r.drawRect(Rect(splitX + 1, box.y + 1, box.right() - splitX - 2, box.h - 2), c.withAlpha(110));
            break;
        }
        case UiIcon::SplitEditorRight: {
            Rect box(x + 2, y + 3, size - 4, size - 6);
            r.drawStrokeRect(box, c, 1);
            r.drawLine(cx, box.y, cx, box.bottom() - 1, c);
            break;
        }
        case UiIcon::ChevronRight: {
            int s = std::max(3, size * 24 / 100);
            r.drawLine(cx - s / 2, cy - s, cx + s / 2 + 1, cy, c);
            r.drawLine(cx + s / 2 + 1, cy, cx - s / 2, cy + s, c);
            break;
        }
        case UiIcon::ChevronDown: {
            int s = std::max(3, size * 24 / 100);
            r.drawLine(cx - s, cy - s / 2, cx, cy + s / 2 + 1, c);
            r.drawLine(cx, cy + s / 2 + 1, cx + s, cy - s / 2, c);
            break;
        }
        case UiIcon::ChevronUp: {
            int s = std::max(3, size * 24 / 100);
            r.drawLine(cx - s, cy + s / 2, cx, cy - s / 2 - 1, c);
            r.drawLine(cx, cy - s / 2 - 1, cx + s, cy + s / 2, c);
            break;
        }
        case UiIcon::Close: {
            int s = std::max(3, size * 26 / 100);
            r.drawLine(cx - s, cy - s, cx + s, cy + s, c);
            r.drawLine(cx + s, cy - s, cx - s, cy + s, c);
            break;
        }
        case UiIcon::Minimize: {
            int w = std::max(8, size * 56 / 100);
            r.drawLine(cx - w / 2, cy, cx + w / 2, cy, c);
            break;
        }
        case UiIcon::Maximize: {
            int s = std::max(8, size * 56 / 100);
            r.drawStrokeRect(Rect(cx - s / 2, cy - s / 2, s, s), c, 1);
            break;
        }
        case UiIcon::Restore: {
            int s = std::max(7, size * 46 / 100);
            // back square: top + right edges only (no background fill => works on any theme)
            int bx = cx - s / 2 + 2, by = cy - s / 2 - 2;
            r.drawLine(bx, by, bx + s - 1, by, c);
            r.drawLine(bx + s - 1, by, bx + s - 1, by + s - 1, c);
            r.drawStrokeRect(Rect(cx - s / 2 - 1, cy - s / 2 + 1, s, s), c, 1);
            break;
        }
        case UiIcon::ArrowLeft: {
            int s = std::max(4, size * 28 / 100);
            r.drawLine(cx - s, cy, cx + s, cy, c);
            r.drawLine(cx - s, cy, cx - 1, cy - s + 1, c);
            r.drawLine(cx - s, cy, cx - 1, cy + s - 1, c);
            break;
        }
        case UiIcon::ArrowRight: {
            int s = std::max(4, size * 28 / 100);
            r.drawLine(cx - s, cy, cx + s, cy, c);
            r.drawLine(cx + s, cy, cx + 1, cy - s + 1, c);
            r.drawLine(cx + s, cy, cx + 1, cy + s - 1, c);
            break;
        }
        case UiIcon::Plus: {
            int s = std::max(4, size * 30 / 100);
            r.drawLine(cx - s, cy, cx + s, cy, c);
            r.drawLine(cx, cy - s, cx, cy + s, c);
            break;
        }
        case UiIcon::Trash: {
            int w = std::max(6, size * 46 / 100);
            int h = std::max(7, size * 50 / 100);
            int top = cy - h / 2;
            r.drawLine(cx - 2, top - 2, cx + 2, top - 2, c);
            r.drawLine(cx - w / 2 - 2, top, cx + w / 2 + 2, top, c);
            r.drawStrokeRect(Rect(cx - w / 2, top + 1, w, h), c, 1);
            r.drawLine(cx - 1, top + 3, cx - 1, top + h - 2, c);
            r.drawLine(cx + 1, top + 3, cx + 1, top + h - 2, c);
            break;
        }
        case UiIcon::TerminalPrompt: {
            Rect box(x + 1, y + 2, size - 2, size - 4);
            r.drawStrokeRect(box, c, 1);
            r.drawLine(box.x + 3, cy - 2, box.x + 6, cy, c);
            r.drawLine(box.x + 6, cy, box.x + 3, cy + 2, c);
            r.drawLine(box.x + 7, cy + 2, box.x + 10, cy + 2, c);
            break;
        }
        case UiIcon::SparkleAI: {
            int s = std::max(4, size * 34 / 100);
            r.drawLine(cx, cy - s, cx, cy + s, c);
            r.drawLine(cx - s, cy, cx + s, cy, c);
            int d = s / 2;
            r.drawLine(cx - d, cy - d, cx + d, cy + d, c);
            r.drawLine(cx + d, cy - d, cx - d, cy + d, c);
            break;
        }
        case UiIcon::SendArrow: {
            int s = std::max(4, size * 28 / 100);
            r.drawLine(cx - s, cy, cx + s, cy, c);
            r.drawLine(cx + s, cy, cx + 1, cy - s + 1, c);
            r.drawLine(cx + s, cy, cx + 1, cy + s - 1, c);
            break;
        }
        case UiIcon::HistoryClock: {
            int rad = std::max(4, size * 34 / 100);
            r.drawCircleOutline(cx, cy, rad, c, 1);
            r.drawLine(cx, cy - rad / 2 - 1, cx, cy, c);
            r.drawLine(cx, cy, cx + rad / 2, cy + 1, c);
            break;
        }
        case UiIcon::Check: {
            r.drawLine(x + 3, cy, cx - 1, cy + 4, c);
            r.drawLine(cx - 1, cy + 4, x + size - 3, cy - 4, c);
            break;
        }
        case UiIcon::ErrorCircle: {
            int rad = std::max(4, size * 34 / 100);
            r.drawCircleOutline(cx, cy, rad, c, 1);
            r.drawLine(cx - 2, cy - 2, cx + 2, cy + 2, c);
            r.drawLine(cx + 2, cy - 2, cx - 2, cy + 2, c);
            break;
        }
        case UiIcon::WarningTriangle: {
            int ty = y + 2;
            int by = y + size - 3;
            r.drawLine(cx, ty, x + 2, by, c);
            r.drawLine(cx, ty, x + size - 2, by, c);
            r.drawLine(x + 2, by, x + size - 2, by, c);
            r.drawLine(cx, ty + 4, cx, by - 4, c);
            r.drawRect(Rect(cx, by - 2, 1, 1), c);
            break;
        }
        case UiIcon::GitBranch: {
            r.drawLine(x + 4, y + 3, x + 4, y + size - 3, c);
            r.drawLine(x + 4, cy + 1, x + size - 4, cy - 2, c);
            r.drawCircleOutline(x + 4, y + 3, 2, c, 1);
            r.drawCircleOutline(x + 4, y + size - 3, 2, c, 1);
            r.drawCircleOutline(x + size - 4, cy - 3, 2, c, 1);
            break;
        }
        case UiIcon::SyncArrows: {
            int rad = std::max(3, size * 30 / 100);
            r.drawCircleOutline(cx, cy, rad, c, 1);
            // arrow heads (no background-colored masking)
            r.drawLine(cx + rad, cy - 3, cx + rad, cy, c);
            r.drawLine(cx + rad, cy, cx + rad - 3, cy, c);
            r.drawLine(cx - rad, cy + 3, cx - rad, cy, c);
            r.drawLine(cx - rad, cy, cx - rad + 3, cy, c);
            break;
        }
        case UiIcon::Bell: {
            int w = std::max(6, size * 50 / 100);
            r.drawStrokeRect(Rect(cx - w / 2, y + 3, w, size - 7), c, 1);
            r.drawLine(cx - w / 2 - 2, y + size - 4, cx + w / 2 + 2, y + size - 4, c);
            break;
        }
        case UiIcon::MoreDots: {
            r.drawRect(Rect(cx - 5, cy - 1, 2, 2), c);
            r.drawRect(Rect(cx - 1, cy - 1, 2, 2), c);
            r.drawRect(Rect(cx + 3, cy - 1, 2, 2), c);
            break;
        }
        case UiIcon::NewFile: {
            Rect page(x + 2, y + 2, size - 6, size - 4);
            r.drawStrokeRect(page, c);
            r.drawLine(cx - 2, cy, cx + 4, cy, c);
            r.drawLine(cx + 1, cy - 3, cx + 1, cy + 3, c);
            break;
        }
        case UiIcon::FolderClosed:
        case UiIcon::NewFolder:
        case UiIcon::FolderOpen: {
            Rect folder(x + 2, y + 5, size - 4, size - 8);
            r.drawStrokeRect(folder, c);
            r.drawLine(folder.x, folder.y, folder.x, folder.y - 2, c);
            r.drawLine(folder.x, folder.y - 2, cx - 1, folder.y - 2, c);
            r.drawLine(cx - 1, folder.y - 2, cx + 1, folder.y, c);
            if (icon == UiIcon::NewFolder) {
                r.drawLine(cx - 2, cy + 1, cx + 2, cy + 1, c);
                r.drawLine(cx, cy - 1, cx, cy + 3, c);
            } else if (icon == UiIcon::FolderOpen) {
                r.drawLine(folder.x + 2, folder.bottom() - 1, folder.x + 4, cy, c);
                r.drawLine(folder.x + 4, cy, folder.right() - 1, cy, c);
            }
            break;
        }
        case UiIcon::Preview: {
            int width = size / 2 - 2;
            int height = size / 4;
            r.drawLine(cx - width, cy, cx, cy - height, c);
            r.drawLine(cx, cy - height, cx + width, cy, c);
            r.drawLine(cx + width, cy, cx, cy + height, c);
            r.drawLine(cx, cy + height, cx - width, cy, c);
            r.drawCircleFilled(cx, cy, 1, c);
            break;
        }
    }
}

FileIconKind Icons::classifyFile(const std::string& filename) {
    std::string low = toLowerAscii(getFileName(filename));
    if (low == "package.json" || low == "package-lock.json") return FileIconKind::NodePackage;
    if (low == "vercel.json") return FileIconKind::Vercel;
    if (low == "readme.md" || low == "readme.txt" || low == "readme") return FileIconKind::Readme;
    if (low == "license" || low == "license.md" || low == "license.txt") return FileIconKind::License;
    if (low == "dockerfile" || low == "procfile" || low == "docker-compose.yml" || low == "docker-compose.yaml") return FileIconKind::DockerProc;
    if (low == ".gitignore" || low == ".gitattributes" || low == ".gitmodules") return FileIconKind::GitIgnore;
    if (low == ".env" || low.rfind(".env.", 0) == 0) return FileIconKind::EnvFile;
    if (low.rfind("vite.config.", 0) == 0) return FileIconKind::Vite;
    if (low == "makefile" || low == "cmakelists.txt") return FileIconKind::ConfigYamlToml;

    std::string ext = getExtensionLower(low);
    if (ext == "html" || ext == "htm") return FileIconKind::Html;
    if (ext == "css" || ext == "scss" || ext == "less") return FileIconKind::Css;
    if (ext == "js" || ext == "mjs" || ext == "cjs") return FileIconKind::Js;
    if (ext == "jsx") return FileIconKind::JsxReact;
    if (ext == "ts" || ext == "mts") return FileIconKind::Ts;
    if (ext == "tsx") return FileIconKind::TsxReact;
    if (ext == "py" || ext == "pyw" || ext == "pyi") return FileIconKind::Python;
    if (ext == "cpp" || ext == "cc" || ext == "cxx") return FileIconKind::Cpp;
    if (ext == "c") return FileIconKind::CFile;
    if (ext == "h" || ext == "hpp" || ext == "hxx") return FileIconKind::Header;
    if (ext == "md" || ext == "mdx" || ext == "markdown") return FileIconKind::Markdown;
    if (ext == "json" || ext == "jsonc") return FileIconKind::Json;
    if (ext == "yml" || ext == "yaml") return FileIconKind::Yaml;
    if (ext == "bat" || ext == "cmd" || ext == "ps1" || ext == "sh" || ext == "bash" || ext == "zsh") return FileIconKind::ShellScript;
    if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "webp" || ext == "gif" || ext == "bmp" || ext == "svg" || ext == "ico") return FileIconKind::Image;
    if (ext == "woff" || ext == "woff2" || ext == "ttf" || ext == "otf") return FileIconKind::FontFile;
    if (ext == "rs") return FileIconKind::Rust;
    if (ext == "go") return FileIconKind::GoLang;
    if (ext == "sql" || ext == "db" || ext == "sqlite") return FileIconKind::Sql;
    if (ext == "toml" || ext == "ini" || ext == "xml" || ext == "cfg" || ext == "conf" || ext == "iss") return FileIconKind::ConfigYamlToml;
    if (ext == "zip" || ext == "tar" || ext == "gz" || ext == "7z" || ext == "vsix") return FileIconKind::Archive;
    if (ext == "exe" || ext == "dll" || ext == "so" || ext == "bin") return FileIconKind::BinaryExe;
    if (ext == "txt" || ext == "log") return FileIconKind::TextFile;
    return FileIconKind::GenericFile;
}

namespace {

// High-Craft 3x3 Supersampled SDF Icon Engine (normalized [0..16] coordinates -> razor-sharp at any DPI!)
static inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

struct PxColor {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
};

static inline void overPx(PxColor& dst, uint32_t hexRgb, float alpha) {
    alpha = clamp01(alpha);
    if (alpha <= 0.0f) return;
    float sr = static_cast<float>((hexRgb >> 16) & 0xFFu) / 255.0f;
    float sg = static_cast<float>((hexRgb >> 8) & 0xFFu) / 255.0f;
    float sb = static_cast<float>(hexRgb & 0xFFu) / 255.0f;
    float inv = 1.0f - alpha;
    float outA = alpha + dst.a * inv;
    if (outA > 1e-6f) {
        dst.r = (sr * alpha + dst.r * dst.a * inv) / outA;
        dst.g = (sg * alpha + dst.g * dst.a * inv) / outA;
        dst.b = (sb * alpha + dst.b * dst.a * inv) / outA;
    }
    dst.a = outA;
}

static inline void overRgb(PxColor& dst, Color c, float cov) {
    float alpha = clamp01((c.a / 255.0f) * cov);
    if (alpha <= 0.0f) return;
    float sr = c.r / 255.0f, sg = c.g / 255.0f, sb = c.b / 255.0f;
    float inv = 1.0f - alpha;
    float outA = alpha + dst.a * inv;
    if (outA > 1e-6f) {
        dst.r = (sr * alpha + dst.r * dst.a * inv) / outA;
        dst.g = (sg * alpha + dst.g * dst.a * inv) / outA;
        dst.b = (sb * alpha + dst.b * dst.a * inv) / outA;
    }
    dst.a = outA;
}

static inline float sdRBox(float x, float y, float cx, float cy, float hw, float hh, float rad) {
    float dx = std::fabs(x - cx) - (hw - rad);
    float dy = std::fabs(y - cy) - (hh - rad);
    float ox = dx > 0.0f ? dx : 0.0f;
    float oy = dy > 0.0f ? dy : 0.0f;
    float outside = std::sqrt(ox * ox + oy * oy);
    float inside = (dx > dy ? dx : dy);
    if (inside > 0.0f) inside = 0.0f;
    return outside + inside - rad;
}

static inline float sdSeg(float px, float py, float ax, float ay, float bx, float by) {
    float vx = bx - ax, vy = by - ay;
    float wx = px - ax, wy = py - ay;
    float l2 = vx * vx + vy * vy;
    float t = l2 > 1e-6f ? clamp01((wx * vx + wy * vy) / l2) : 0.0f;
    return std::hypot(px - (ax + t * vx), py - (ay + t * vy));
}

static inline float sdHex(float x, float y, float cx, float cy, float r) {
    float px = std::fabs(x - cx);
    float py = std::fabs(y - cy);
    // Pointy-top hexagon (like Node.js / C++)
    return std::max(px * 0.8660254f + py * 0.5f, py) - r;
}

static inline float sdTri(float px, float py, float x0, float y0, float x1, float y1, float x2, float y2) {
    auto edge = [&](float ax, float ay, float bx, float by) {
        return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
    };
    float e0 = edge(x0, y0, x1, y1);
    float e1 = edge(x1, y1, x2, y2);
    float e2 = edge(x2, y2, x0, y0);
    bool inside = (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
    float d = std::min({sdSeg(px, py, x0, y0, x1, y1), sdSeg(px, py, x1, y1, x2, y2), sdSeg(px, py, x2, y2, x0, y0)});
    return inside ? -d : d;
}

static inline float sdRotEllipseRing(float x, float y, float cx, float cy, float a, float b, float deg, float thick) {
    float rad = deg * 0.0174532925f;
    float cs = std::cos(rad), sn = std::sin(rad);
    float dx = x - cx, dy = y - cy;
    float rx = dx * cs + dy * sn;
    float ry = -dx * sn + dy * cs;
    float k0 = std::hypot(rx / a, ry / b);
    if (k0 < 1e-4f) return std::min(a, b);
    float k1 = std::hypot(rx / (a * a), ry / (b * b));
    float d = std::fabs(k0 * (k0 - 1.0f) / std::max(k1, 1e-4f));
    return d - thick;
}

static inline float aaFill(float d) { return clamp01(0.45f - d * 1.4f); }
static inline float aaStroke(float d, float halfW) { return clamp01(0.45f - (d - halfW) * 1.4f); }

static PxColor sampleFileIcon(FileIconKind kind, float x, float y) {
    PxColor out;

    switch (kind) {
        case FileIconKind::Python: {
            // Iconic interlocking Python two-snake silhouette (Blue top-left + Gold bottom-right)
            float topBar   = sdRBox(x, y, 8.0f, 3.8f, 3.0f, 1.9f, 1.4f);
            float leftArm  = sdRBox(x, y, 5.2f, 6.7f, 2.9f, 2.3f, 1.4f);
            float midJoinT = sdRBox(x, y, 8.4f, 6.5f, 2.6f, 1.4f, 1.0f);
            float dBlue = std::min({topBar, leftArm, midJoinT});
            if (x > 8.1f && y > 7.7f) dBlue = std::max(dBlue, y - 7.7f);
            overPx(out, 0x3776AB, aaFill(dBlue));
            if (y < 7.5f) overPx(out, 0x4B8BBE, aaFill(dBlue) * 0.35f);

            float botBar   = sdRBox(x, y, 8.0f, 12.2f, 3.0f, 1.9f, 1.4f);
            float rightArm = sdRBox(x, y, 10.8f, 9.3f, 2.9f, 2.3f, 1.4f);
            float midJoinB = sdRBox(x, y, 7.6f, 9.5f, 2.6f, 1.4f, 1.0f);
            float dGold = std::min({botBar, rightArm, midJoinB});
            if (x < 7.9f && y < 8.3f) dGold = std::max(dGold, 8.3f - y);
            overPx(out, 0xFFD43B, aaFill(dGold));
            if (y > 9.0f) overPx(out, 0xFFE873, aaFill(dGold) * 0.25f);

            // Crisp eyes on each snake head
            overPx(out, 0x1E222A, aaFill(std::hypot(x - 6.3f, y - 3.6f) - 0.72f));
            overPx(out, 0x1E222A, aaFill(std::hypot(x - 9.7f, y - 12.4f) - 0.72f));
            break;
        }
        case FileIconKind::Html:
        case FileIconKind::Css: {
            // HTML5 Orange Shield / CSS3 Blue Shield
            bool isHtml = (kind == FileIconKind::Html);
            float d1 = sdTri(x, y, 2.5f, 2.0f, 13.5f, 2.0f, 12.4f, 12.2f);
            float d2 = sdTri(x, y, 2.5f, 2.0f, 12.4f, 12.2f, 3.6f, 12.2f);
            float d3 = sdTri(x, y, 3.6f, 12.2f, 12.4f, 12.2f, 8.0f, 14.4f);
            float shield = std::min({d1, d2, d3});
            overPx(out, isHtml ? 0xE44D26 : 0x1572B6, aaFill(shield));
            if (x >= 8.0f) {
                overPx(out, isHtml ? 0xF16529 : 0x33A9DC, aaFill(shield) * 0.78f);
            }
            if (isHtml) {
                // Crisp white '5' inside shield
                float s1 = sdSeg(x, y, 10.6f, 4.9f, 5.6f, 4.9f);
                float s2 = sdSeg(x, y, 5.6f, 4.9f, 5.8f, 7.6f);
                float s3 = sdSeg(x, y, 5.8f, 7.6f, 10.2f, 7.6f);
                float s4 = sdSeg(x, y, 10.2f, 7.6f, 9.8f, 10.7f);
                float s5 = sdSeg(x, y, 9.8f, 10.7f, 8.0f, 11.4f);
                float s6 = sdSeg(x, y, 8.0f, 11.4f, 6.0f, 10.6f);
                overPx(out, 0xFFFFFF, aaStroke(std::min({s1, s2, s3, s4, s5, s6}), 0.65f));
            } else {
                // Crisp white '3' inside shield
                float s1 = sdSeg(x, y, 5.4f, 4.9f, 10.5f, 4.9f);
                float s2 = sdSeg(x, y, 10.5f, 4.9f, 10.2f, 7.8f);
                float s3 = sdSeg(x, y, 6.2f, 7.8f, 10.2f, 7.8f);
                float s4 = sdSeg(x, y, 10.2f, 7.8f, 9.8f, 10.8f);
                float s5 = sdSeg(x, y, 9.8f, 10.8f, 8.0f, 11.4f);
                float s6 = sdSeg(x, y, 8.0f, 11.4f, 5.8f, 10.6f);
                overPx(out, 0xFFFFFF, aaStroke(std::min({s1, s2, s3, s4, s5, s6}), 0.65f));
            }
            break;
        }
        case FileIconKind::Js:
        case FileIconKind::Ts: {
            bool isTs = (kind == FileIconKind::Ts);
            float box = sdRBox(x, y, 8.0f, 8.0f, 6.0f, 6.0f, 1.8f);
            overPx(out, isTs ? 0x3178C6 : 0xF7DF1E, aaFill(box));
            uint32_t ink = isTs ? 0xFFFFFF : 0x1E1E1E;
            if (!isTs) {
                // 'J'
                float j1 = sdSeg(x, y, 6.8f, 6.0f, 6.8f, 10.6f);
                float j2 = sdSeg(x, y, 6.8f, 10.6f, 5.6f, 11.5f);
                float j3 = sdSeg(x, y, 5.6f, 11.5f, 4.5f, 10.8f);
                overPx(out, ink, aaStroke(std::min({j1, j2, j3}), 0.68f));
            } else {
                // 'T'
                float t1 = sdSeg(x, y, 4.1f, 6.3f, 7.7f, 6.3f);
                float t2 = sdSeg(x, y, 5.9f, 6.3f, 5.9f, 11.5f);
                overPx(out, ink, aaStroke(std::min(t1, t2), 0.68f));
            }
            // 'S'
            float s1 = sdSeg(x, y, 12.1f, 6.6f, 10.2f, 6.2f);
            float s2 = sdSeg(x, y, 10.2f, 6.2f, 9.3f, 7.2f);
            float s3 = sdSeg(x, y, 9.3f, 7.2f, 10.3f, 8.6f);
            float s4 = sdSeg(x, y, 10.3f, 8.6f, 11.9f, 9.3f);
            float s5 = sdSeg(x, y, 11.9f, 9.3f, 11.5f, 11.1f);
            float s6 = sdSeg(x, y, 11.5f, 11.1f, 9.4f, 11.4f);
            overPx(out, ink, aaStroke(std::min({s1, s2, s3, s4, s5, s6}), 0.65f));
            break;
        }
        case FileIconKind::Vite: {
            // Signature Vite purple-blue V triangle + golden lightning bolt
            float vTri = sdTri(x, y, 2.2f, 3.3f, 13.8f, 3.3f, 8.0f, 14.0f);
            overPx(out, x < 8.0f ? 0x646CFF : 0x41D1FF, aaFill(vTri));
            float bolt1 = sdTri(x, y, 8.8f, 1.8f, 11.8f, 1.8f, 7.6f, 7.6f);
            float bolt2 = sdTri(x, y, 7.3f, 6.4f, 10.6f, 6.4f, 7.2f, 12.6f);
            overPx(out, 0xFFCA28, aaFill(std::min(bolt1, bolt2)));
            break;
        }
        case FileIconKind::JsxReact:
        case FileIconKind::TsxReact: {
            uint32_t col = (kind == FileIconKind::TsxReact) ? 0x4FC3F7 : 0x61DAFB;
            float r1 = sdRotEllipseRing(x, y, 8.0f, 8.0f, 6.3f, 2.4f, 0.0f, 0.55f);
            float r2 = sdRotEllipseRing(x, y, 8.0f, 8.0f, 6.3f, 2.4f, 60.0f, 0.55f);
            float r3 = sdRotEllipseRing(x, y, 8.0f, 8.0f, 6.3f, 2.4f, -60.0f, 0.55f);
            overPx(out, col, aaFill(std::min({r1, r2, r3})));
            overPx(out, col, aaFill(std::hypot(x - 8.0f, y - 8.0f) - 1.45f));
            break;
        }
        case FileIconKind::NodePackage: {
            // Iconic Green Node.js Filled Hexagon
            float hex = sdHex(x, y, 8.0f, 8.0f, 6.2f);
            overPx(out, 0x68A063, aaFill(hex));
            if (x > 8.0f) overPx(out, 0x8CC84B, aaFill(hex) * 0.55f);
            float inner = sdHex(x, y, 8.0f, 8.0f, 2.7f);
            overPx(out, 0x263B24, aaFill(inner) * 0.75f);
            break;
        }
        case FileIconKind::Vercel: {
            float pill = sdRBox(x, y, 8.0f, 8.0f, 6.0f, 6.0f, 2.4f);
            overPx(out, 0x111111, aaFill(pill));
            overPx(out, 0x454545, aaStroke(std::fabs(pill), 0.35f));
            float tri = sdTri(x, y, 8.0f, 4.0f, 12.2f, 11.2f, 3.8f, 11.2f);
            overPx(out, 0xFFFFFF, aaFill(tri));
            break;
        }
        case FileIconKind::Json: {
            // Smooth anti-aliased golden curly braces { }
            float l1 = sdSeg(x, y, 6.5f, 3.0f, 4.9f, 3.5f);
            float l2 = sdSeg(x, y, 4.9f, 3.5f, 4.9f, 6.8f);
            float l3 = sdSeg(x, y, 4.9f, 6.8f, 3.2f, 8.0f);
            float l4 = sdSeg(x, y, 3.2f, 8.0f, 4.9f, 9.2f);
            float l5 = sdSeg(x, y, 4.9f, 9.2f, 4.9f, 12.5f);
            float l6 = sdSeg(x, y, 4.9f, 12.5f, 6.5f, 13.0f);
            float r1 = sdSeg(x, y, 9.5f, 3.0f, 11.1f, 3.5f);
            float r2 = sdSeg(x, y, 11.1f, 3.5f, 11.1f, 6.8f);
            float r3 = sdSeg(x, y, 11.1f, 6.8f, 12.8f, 8.0f);
            float r4 = sdSeg(x, y, 12.8f, 8.0f, 11.1f, 9.2f);
            float r5 = sdSeg(x, y, 11.1f, 9.2f, 11.1f, 12.5f);
            float r6 = sdSeg(x, y, 11.1f, 12.5f, 9.5f, 13.0f);
            float d = std::min({l1, l2, l3, l4, l5, l6, r1, r2, r3, r4, r5, r6});
            overPx(out, 0xFBC02D, aaStroke(d, 0.72f));
            break;
        }
        case FileIconKind::Readme: {
            // Material Icon Theme Sky-Blue (i) Info Badge
            float circ = std::hypot(x - 8.0f, y - 8.0f) - 5.9f;
            overPx(out, 0x42A5F5, aaFill(circ));
            overPx(out, 0xFFFFFF, aaFill(std::hypot(x - 8.0f, y - 4.7f) - 0.95f));
            overPx(out, 0xFFFFFF, aaStroke(sdSeg(x, y, 8.0f, 7.2f, 8.0f, 11.8f), 0.95f));
            break;
        }
        case FileIconKind::Markdown: {
            float box = sdRBox(x, y, 8.0f, 8.0f, 6.4f, 4.7f, 1.5f);
            overPx(out, 0x42A5F5, aaFill(box));
            // M
            float m1 = sdSeg(x, y, 3.5f, 10.3f, 3.5f, 5.7f);
            float m2 = sdSeg(x, y, 3.5f, 5.7f, 5.6f, 8.2f);
            float m3 = sdSeg(x, y, 5.6f, 8.2f, 7.7f, 5.7f);
            float m4 = sdSeg(x, y, 7.7f, 5.7f, 7.7f, 10.3f);
            // Down arrow
            float a1 = sdSeg(x, y, 11.4f, 5.7f, 11.4f, 10.3f);
            float a2 = sdSeg(x, y, 9.8f, 8.6f, 11.4f, 10.4f);
            float a3 = sdSeg(x, y, 13.0f, 8.6f, 11.4f, 10.4f);
            overPx(out, 0xFFFFFF, aaStroke(std::min({m1, m2, m3, m4, a1, a2, a3}), 0.62f));
            break;
        }
        case FileIconKind::GitIgnore: {
            // Official Git Orange-Red Rotated Diamond with Branch Nodes
            float dx = std::fabs(x - 8.0f), dy = std::fabs(y - 8.0f);
            float diam = (dx + dy) * 0.70710678f - 4.6f;
            overPx(out, 0xF05032, aaFill(diam));
            float s1 = sdSeg(x, y, 7.4f, 4.8f, 7.4f, 11.4f);
            float s2 = sdSeg(x, y, 7.4f, 6.2f, 10.4f, 9.2f);
            overPx(out, 0xFFFFFF, aaStroke(std::min(s1, s2), 0.55f));
            overPx(out, 0xFFFFFF, aaFill(std::hypot(x - 7.4f, y - 5.4f) - 1.0f));
            overPx(out, 0xFFFFFF, aaFill(std::hypot(x - 7.4f, y - 11.1f) - 1.0f));
            overPx(out, 0xFFFFFF, aaFill(std::hypot(x - 10.4f, y - 9.2f) - 1.0f));
            break;
        }
        case FileIconKind::Cpp:
        case FileIconKind::CFile:
        case FileIconKind::Header: {
            uint32_t bg = (kind == FileIconKind::Header) ? 0x9B4F96 :
                          (kind == FileIconKind::Cpp) ? 0x00599C : 0x5C9BD1;
            float hex = sdHex(x, y, 8.0f, 8.0f, 6.2f);
            overPx(out, bg, aaFill(hex));
            if (kind == FileIconKind::Header) {
                float h1 = sdSeg(x, y, 5.5f, 4.8f, 5.5f, 11.2f);
                float h2 = sdSeg(x, y, 10.5f, 4.8f, 10.5f, 11.2f);
                float h3 = sdSeg(x, y, 5.5f, 8.0f, 10.5f, 8.0f);
                overPx(out, 0xFFFFFF, aaStroke(std::min({h1, h2, h3}), 0.75f));
            } else {
                // C arc
                float cxC = (kind == FileIconKind::Cpp) ? 6.5f : 8.2f;
                float ring = std::fabs(std::hypot(x - cxC, y - 8.0f) - 2.6f);
                if (x < cxC + 1.4f) overPx(out, 0xFFFFFF, aaStroke(ring, 0.75f));
                if (kind == FileIconKind::Cpp) {
                    float p1 = std::min(sdSeg(x, y, 9.0f, 8.0f, 11.0f, 8.0f), sdSeg(x, y, 10.0f, 7.0f, 10.0f, 9.0f));
                    float p2 = std::min(sdSeg(x, y, 11.6f, 8.0f, 13.4f, 8.0f), sdSeg(x, y, 12.5f, 7.0f, 12.5f, 9.0f));
                    overPx(out, 0xFFFFFF, aaStroke(std::min(p1, p2), 0.45f));
                }
            }
            break;
        }
        case FileIconKind::Yaml: {
            // Coral-red YAML structured key-value emblem
            float box = sdRBox(x, y, 8.0f, 8.0f, 5.6f, 6.0f, 1.5f);
            overPx(out, 0xE53935, aaFill(box));
            float l1 = sdSeg(x, y, 4.5f, 5.2f, 7.2f, 5.2f);
            float l2 = sdSeg(x, y, 8.8f, 5.2f, 11.5f, 5.2f);
            float l3 = sdSeg(x, y, 5.8f, 8.0f, 11.5f, 8.0f);
            float l4 = sdSeg(x, y, 5.8f, 10.8f, 10.2f, 10.8f);
            overPx(out, 0xFFFFFF, aaStroke(std::min({l1, l2, l3, l4}), 0.62f));
            break;
        }
        case FileIconKind::EnvFile: {
            // Gold Environment Settings Sliders Badge
            float box = sdRBox(x, y, 8.0f, 8.0f, 5.8f, 5.4f, 1.5f);
            overPx(out, 0xECD53F, aaFill(box));
            float l1 = sdSeg(x, y, 4.5f, 5.8f, 11.5f, 5.8f);
            float l2 = sdSeg(x, y, 4.5f, 10.2f, 11.5f, 10.2f);
            overPx(out, 0x2B2508, aaStroke(std::min(l1, l2), 0.55f));
            overPx(out, 0x2B2508, aaFill(std::hypot(x - 6.6f, y - 5.8f) - 1.15f));
            overPx(out, 0x2B2508, aaFill(std::hypot(x - 9.8f, y - 10.2f) - 1.15f));
            break;
        }
        case FileIconKind::License: {
            // Gold Ribbon Certificate Seal
            float medal = std::hypot(x - 8.0f, y - 6.4f) - 4.0f;
            float rL = sdSeg(x, y, 6.2f, 9.5f, 5.4f, 13.8f);
            float rR = sdSeg(x, y, 9.8f, 9.5f, 10.6f, 13.8f);
            overPx(out, 0xFFA000, aaStroke(std::min(rL, rR), 1.0f));
            overPx(out, 0xFFCA28, aaFill(medal));
            overPx(out, 0xFFF8E1, aaFill(std::hypot(x - 8.0f, y - 6.4f) - 1.8f));
            break;
        }
        case FileIconKind::DockerProc: {
            // Indigo/Blue Container Blocks Emblem
            float box = sdRBox(x, y, 8.0f, 8.0f, 6.0f, 5.6f, 1.6f);
            overPx(out, 0x5C6BC0, aaFill(box));
            float b1 = sdRBox(x, y, 5.6f, 6.2f, 1.4f, 1.2f, 0.3f);
            float b2 = sdRBox(x, y, 9.6f, 6.2f, 1.4f, 1.2f, 0.3f);
            float b3 = sdRBox(x, y, 8.0f, 10.2f, 3.8f, 1.3f, 0.4f);
            overPx(out, 0xFFFFFF, aaFill(std::min({b1, b2, b3})));
            break;
        }
        case FileIconKind::ShellScript:
        case FileIconKind::BinaryExe: {
            bool isBin = (kind == FileIconKind::BinaryExe);
            float frame = sdRBox(x, y, 8.0f, 8.0f, 6.2f, 5.2f, 1.5f);
            overPx(out, 0x22272E, aaFill(frame));
            overPx(out, isBin ? 0x64B5F6 : 0x4EAA25, aaStroke(std::fabs(frame), 0.55f));
            float p1 = sdSeg(x, y, 4.4f, 5.8f, 6.8f, 8.0f);
            float p2 = sdSeg(x, y, 6.8f, 8.0f, 4.4f, 10.2f);
            float p3 = sdSeg(x, y, 8.0f, 10.2f, 11.4f, 10.2f);
            overPx(out, isBin ? 0x90CAF9 : 0x7EE787, aaStroke(std::min({p1, p2, p3}), 0.65f));
            break;
        }
        case FileIconKind::Image: {
            float card = sdRBox(x, y, 8.0f, 8.0f, 6.2f, 5.4f, 1.6f);
            overPx(out, 0x8E24AA, aaFill(card));
            overPx(out, 0xCE93D8, aaStroke(std::fabs(card), 0.4f));
            float m1 = sdTri(x, y, 2.8f, 12.6f, 6.6f, 6.8f, 10.4f, 12.6f);
            float m2 = sdTri(x, y, 7.6f, 12.6f, 10.8f, 8.2f, 13.4f, 12.6f);
            overPx(out, 0xE1BEE7, aaFill(std::max(m1, card)));
            overPx(out, 0xBA68C8, aaFill(std::max(m2, card)));
            overPx(out, 0xFFCA28, aaFill(std::hypot(x - 11.0f, y - 5.2f) - 1.35f));
            break;
        }
        case FileIconKind::Rust: {
            float ring = std::fabs(std::hypot(x - 8.0f, y - 8.0f) - 4.4f);
            overPx(out, 0xDEA584, aaStroke(ring, 1.25f));
            overPx(out, 0xDEA584, aaFill(std::hypot(x - 8.0f, y - 8.0f) - 1.8f));
            break;
        }
        case FileIconKind::GoLang: {
            float pill = sdRBox(x, y, 8.0f, 8.0f, 6.4f, 4.2f, 2.0f);
            overPx(out, 0x00ADD8, aaFill(pill));
            overPx(out, 0xFFFFFF, aaStroke(std::fabs(std::hypot(x - 5.6f, y - 8.0f) - 1.7f), 0.62f));
            overPx(out, 0xFFFFFF, aaStroke(std::fabs(std::hypot(x - 10.4f, y - 8.0f) - 1.7f), 0.62f));
            break;
        }
        case FileIconKind::Sql: {
            // 3D Database Cylinder
            float body = sdRBox(x, y, 8.0f, 8.6f, 4.8f, 4.6f, 1.6f);
            overPx(out, 0xFFA000, aaFill(body));
            float topCap = sdRBox(x, y, 8.0f, 4.6f, 4.8f, 1.7f, 1.5f);
            overPx(out, 0xFFD54F, aaFill(topCap));
            float r1 = sdSeg(x, y, 4.2f, 8.2f, 11.8f, 8.2f);
            float r2 = sdSeg(x, y, 4.2f, 10.6f, 11.8f, 10.6f);
            overPx(out, 0x4E342E, aaStroke(std::min(r1, r2), 0.45f));
            break;
        }
        case FileIconKind::FontFile: {
            float a1 = sdSeg(x, y, 4.2f, 12.8f, 8.0f, 3.2f);
            float a2 = sdSeg(x, y, 8.0f, 3.2f, 11.8f, 12.8f);
            float a3 = sdSeg(x, y, 5.4f, 9.6f, 10.6f, 9.6f);
            overPx(out, 0x90CAF9, aaStroke(std::min({a1, a2, a3}), 0.85f));
            break;
        }
        case FileIconKind::Archive: {
            float box = sdRBox(x, y, 8.0f, 8.2f, 5.6f, 5.6f, 1.5f);
            overPx(out, 0xD99474, aaFill(box));
            overPx(out, 0x3E2723, aaStroke(sdSeg(x, y, 8.0f, 3.0f, 8.0f, 13.0f), 0.7f));
            overPx(out, 0xFFF8E1, aaFill(sdRBox(x, y, 8.0f, 7.6f, 1.4f, 1.8f, 0.4f)));
            break;
        }
        case FileIconKind::ConfigYamlToml: {
            // Precision Gear
            float dC = std::hypot(x - 8.0f, y - 8.0f);
            float ang = std::atan2(y - 8.0f, x - 8.0f);
            float gearR = 4.6f + 1.15f * std::cos(ang * 8.0f);
            float gear = std::max(dC - gearR, 2.2f - dC);
            overPx(out, 0x90A4AE, aaFill(gear));
            break;
        }
        case FileIconKind::TextFile:
        case FileIconKind::GenericFile: {
            // Crisp Folded-Corner Document Page
            bool isTxt = (kind == FileIconKind::TextFile);
            float page = sdRBox(x, y, 8.0f, 8.0f, 4.9f, 6.1f, 1.0f);
            if (x > 9.4f && y < 5.4f && (x - 9.4f) + (5.4f - y) > 3.5f) page = 2.0f;
            overPx(out, isTxt ? 0x64B5F6 : 0x90A4AE, aaFill(page));
            float fold = sdTri(x, y, 9.4f, 1.9f, 12.9f, 5.4f, 9.4f, 5.4f);
            overPx(out, isTxt ? 0xBBDEFB : 0xCFD8DC, aaFill(fold));
            float l1 = sdSeg(x, y, 5.0f, 7.6f, 11.0f, 7.6f);
            float l2 = sdSeg(x, y, 5.0f, 9.8f, 11.0f, 9.8f);
            float l3 = sdSeg(x, y, 5.0f, 12.0f, 8.8f, 12.0f);
            overPx(out, 0x1E222A, aaStroke(std::min({l1, l2, l3}), 0.48f));
            break;
        }
    }
    return out;
}

static PxColor sampleFolderIcon(FolderIconStyle st, bool isOpen, float x, float y) {
    PxColor out;
    // Back tab + upper folder shell
    float tab = sdRBox(x, y, 5.0f, 4.2f, 3.4f, 1.6f, 0.9f);
    float backBody = sdRBox(x, y, 8.0f, 8.6f, 6.4f, 4.6f, 1.3f);
    float backShape = std::min(tab, backBody);
    overRgb(out, st.tab, aaFill(backShape));

    if (isOpen) {
        // Subtle open document peek inside folder
        float paper = sdRBox(x, y, 8.2f, 6.6f, 4.6f, 2.0f, 0.6f);
        overPx(out, 0xFFFFFF, aaFill(paper) * 0.25f);
        // Slightly tilted open front flap
        float slant = (y - 6.6f) * 0.14f;
        float flap = sdRBox(x + slant, y, 8.4f, 10.0f, 6.3f, 3.4f, 1.2f);
        overRgb(out, st.fill, aaFill(flap));
        // Subtle top rim highlight on flap
        if (y > 6.4f && y < 7.6f) overPx(out, 0xFFFFFF, aaFill(flap) * 0.20f);
    } else {
        float front = sdRBox(x, y, 8.0f, 9.1f, 6.4f, 4.1f, 1.3f);
        overRgb(out, st.fill, aaFill(front));
        if (y > 4.9f && y < 6.2f) overPx(out, 0xFFFFFF, aaFill(front) * 0.16f);
    }
    return out;
}

static const std::vector<uint32_t>& getCachedFileSprite(FileIconKind kind, int pxSize) {
    static std::unordered_map<uint64_t, std::vector<uint32_t>> cache;
    uint64_t key = (static_cast<uint64_t>(kind) << 16) | static_cast<uint64_t>(pxSize);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;

    std::vector<uint32_t> buf(static_cast<size_t>(pxSize) * static_cast<size_t>(pxSize), 0);
    const int SS = 3;
    const float invSS = 1.0f / static_cast<float>(SS * SS);
    const float scale = 16.0f / static_cast<float>(pxSize);

    for (int py = 0; py < pxSize; ++py) {
        for (int px = 0; px < pxSize; ++px) {
            float rS = 0, gS = 0, bS = 0, aS = 0;
            for (int sy = 0; sy < SS; ++sy) {
                for (int sx = 0; sx < SS; ++sx) {
                    float ux = (static_cast<float>(px) + (static_cast<float>(sx) + 0.5f) / SS) * scale;
                    float uy = (static_cast<float>(py) + (static_cast<float>(sy) + 0.5f) / SS) * scale;
                    PxColor c = sampleFileIcon(kind, ux, uy);
                    rS += c.r * c.a;
                    gS += c.g * c.a;
                    bS += c.b * c.a;
                    aS += c.a;
                }
            }
            float a = aS * invSS;
            float r = aS > 1e-6f ? rS / aS : 0.0f;
            float g = aS > 1e-6f ? gS / aS : 0.0f;
            float b = aS > 1e-6f ? bS / aS : 0.0f;
            uint32_t ia = static_cast<uint32_t>(clamp01(a) * 255.0f + 0.5f);
            uint32_t ir = static_cast<uint32_t>(clamp01(r) * 255.0f + 0.5f);
            uint32_t ig = static_cast<uint32_t>(clamp01(g) * 255.0f + 0.5f);
            uint32_t ib = static_cast<uint32_t>(clamp01(b) * 255.0f + 0.5f);
            buf[static_cast<size_t>(py) * pxSize + px] = (ia << 24) | (ir << 16) | (ig << 8) | ib;
        }
    }
    auto res = cache.emplace(key, std::move(buf));
    return res.first->second;
}

static const std::vector<uint32_t>& getCachedFolderSprite(FolderIconStyle st, bool isOpen, int pxSize) {
    static std::unordered_map<uint64_t, std::vector<uint32_t>> cache;
    uint64_t colorId = (static_cast<uint64_t>(st.fill.r) << 16) | (static_cast<uint64_t>(st.fill.g) << 8) | st.fill.b;
    uint64_t key = (colorId << 20) | (static_cast<uint64_t>(isOpen ? 1 : 0) << 16) | static_cast<uint64_t>(pxSize);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;

    std::vector<uint32_t> buf(static_cast<size_t>(pxSize) * static_cast<size_t>(pxSize), 0);
    const int SS = 3;
    const float invSS = 1.0f / static_cast<float>(SS * SS);
    const float scale = 16.0f / static_cast<float>(pxSize);

    for (int py = 0; py < pxSize; ++py) {
        for (int px = 0; px < pxSize; ++px) {
            float rS = 0, gS = 0, bS = 0, aS = 0;
            for (int sy = 0; sy < SS; ++sy) {
                for (int sx = 0; sx < SS; ++sx) {
                    float ux = (static_cast<float>(px) + (static_cast<float>(sx) + 0.5f) / SS) * scale;
                    float uy = (static_cast<float>(py) + (static_cast<float>(sy) + 0.5f) / SS) * scale;
                    PxColor c = sampleFolderIcon(st, isOpen, ux, uy);
                    rS += c.r * c.a;
                    gS += c.g * c.a;
                    bS += c.b * c.a;
                    aS += c.a;
                }
            }
            float a = aS * invSS;
            float r = aS > 1e-6f ? rS / aS : 0.0f;
            float g = aS > 1e-6f ? gS / aS : 0.0f;
            float b = aS > 1e-6f ? bS / aS : 0.0f;
            uint32_t ia = static_cast<uint32_t>(clamp01(a) * 255.0f + 0.5f);
            uint32_t ir = static_cast<uint32_t>(clamp01(r) * 255.0f + 0.5f);
            uint32_t ig = static_cast<uint32_t>(clamp01(g) * 255.0f + 0.5f);
            uint32_t ib = static_cast<uint32_t>(clamp01(b) * 255.0f + 0.5f);
            buf[static_cast<size_t>(py) * pxSize + px] = (ia << 24) | (ir << 16) | (ig << 8) | ib;
        }
    }
    auto res = cache.emplace(key, std::move(buf));
    return res.first->second;
}

} // namespace

void Icons::drawFileIcon(Renderer& r, const std::string& filename, int x, int y, int size) {
    if (size <= 0) return;
    int px = std::clamp(r.toPixelLength(size), 12, 48);
    const auto& sprite = getCachedFileSprite(classifyFile(filename), px);
    r.drawImageBGRA(Rect(x, y, size, size), sprite.data(), px, px);
}

FolderIconStyle Icons::classifyFolder(const std::string& folderName) {
    std::string low = toLowerAscii(folderName);
    if (low == "src" || low == "source" || low == "lib")
        return {Color::hex(0x4CAF50), Color::hex(0x388E3C)};
    if (low == "backend" || low == "server" || low == "api")
        return {Color::hex(0x5C6BC0), Color::hex(0x3F51B5)};
    if (low == "frontend" || low == "client" || low == "web")
        return {Color::hex(0x26A69A), Color::hex(0x00897B)};
    if (low == "components" || low == "views" || low == "ui" || low == "game")
        return {Color::hex(0xAB47BC), Color::hex(0x8E24AA)};
    if (low == "app" || low == "pages" || low == "routes" || low == "security")
        return {Color::hex(0xEF5350), Color::hex(0xD32F2F)};
    if (low == "public" || low == "static" || low == "www")
        return {Color::hex(0x29B6F6), Color::hex(0x0288D1)};
    if (low == "assets" || low == "images" || low == "media" || low == "resources")
        return {Color::hex(0xFFCA28), Color::hex(0xFFA000)};
    if (low == "node_modules" || low == "vendor" || low == "packages")
        return {Color::hex(0x66BB6A), Color::hex(0x43A047)};
    if (low == "dist" || low == "build" || low == "out" || low == ".next")
        return {Color::hex(0xFFA726), Color::hex(0xF57C00)};
    if (low == "data" || low == "db" || low == "config" || low == ".vscode" || low == ".tinyvs")
        return {Color::hex(0x26A69A), Color::hex(0x00897B)};
    if (low == "tools" || low == "scripts" || low == "installer")
        return {Color::hex(0x42A5F5), Color::hex(0x1E88E5)};
    if (low == "__pycache__" || low == ".git" || low == "cache")
        return {Color::hex(0x607D8B), Color::hex(0x455A64)};
    return {Color::hex(0x90A4AE), Color::hex(0x78909C)};
}

void Icons::drawFolderIcon(Renderer& r, const std::string& folderName, bool isOpen, int x, int y, int size) {
    if (size <= 0) return;
    int px = std::clamp(r.toPixelLength(size), 12, 48);
    const auto& sprite = getCachedFolderSprite(classifyFolder(folderName), isOpen, px);
    r.drawImageBGRA(Rect(x, y, size, size), sprite.data(), px, px);
}

} // namespace tvs
