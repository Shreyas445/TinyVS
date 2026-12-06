#include "icons.h"
#include "renderer.h"
#include "../resources/tinyvs_logo.h"

namespace tvs {

void Icons::renderAppLogoRGBA(int size, uint8_t* rgbaOut) {
    if (size <= 0 || !rgbaOut) return;
    constexpr int sourceSize = logo::size;
    constexpr uint32_t area = sourceSize * sourceSize;

    // Area filtering preserves the silhouette and alpha at taskbar and title-bar sizes.
    for (int y = 0; y < size; ++y) {
        const int top = y * sourceSize;
        const int bottom = top + sourceSize;
        for (int x = 0; x < size; ++x) {
            const int left = x * sourceSize;
            const int right = left + sourceSize;
            uint32_t red = 0, green = 0, blue = 0, alpha = 0;
            for (int sy = top / size; sy <= (bottom - 1) / size; ++sy) {
                int coverageY = std::min(bottom, (sy + 1) * size) - std::max(top, sy * size);
                for (int sx = left / size; sx <= (right - 1) / size; ++sx) {
                    int coverageX = std::min(right, (sx + 1) * size) - std::max(left, sx * size);
                    uint32_t color = logo::palette[logo::pixels[sy * sourceSize + sx]];
                    uint32_t weightedAlpha = (color & 0xff) * coverageX * coverageY;
                    red += (color >> 24) * weightedAlpha;
                    green += ((color >> 16) & 0xff) * weightedAlpha;
                    blue += ((color >> 8) & 0xff) * weightedAlpha;
                    alpha += weightedAlpha;
                }
            }

            uint8_t* pixel = rgbaOut + (static_cast<size_t>(y) * size + x) * 4;
            pixel[0] = alpha ? static_cast<uint8_t>((red + alpha / 2) / alpha) : 0;
            pixel[1] = alpha ? static_cast<uint8_t>((green + alpha / 2) / alpha) : 0;
            pixel[2] = alpha ? static_cast<uint8_t>((blue + alpha / 2) / alpha) : 0;
            pixel[3] = static_cast<uint8_t>((alpha + area / 2) / area);
        }
    }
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
    if (low == ".gitignore" || low == ".gitattributes" || low == ".gitmodules") return FileIconKind::GitIgnore;
    if (low == "dockerfile" || low == "makefile" || low == "cmakelists.txt") return FileIconKind::ConfigYamlToml;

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
    if (ext == "bat" || ext == "cmd" || ext == "ps1" || ext == "sh" || ext == "bash" || ext == "zsh") return FileIconKind::ShellScript;
    if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "webp" || ext == "gif" || ext == "bmp" || ext == "svg" || ext == "ico") return FileIconKind::Image;
    if (ext == "woff" || ext == "woff2" || ext == "ttf" || ext == "otf") return FileIconKind::FontFile;
    if (ext == "rs") return FileIconKind::Rust;
    if (ext == "go") return FileIconKind::GoLang;
    if (ext == "sql" || ext == "db" || ext == "sqlite") return FileIconKind::Sql;
    if (ext == "yml" || ext == "yaml" || ext == "toml" || ext == "ini" || ext == "env" || ext == "xml") return FileIconKind::ConfigYamlToml;
    if (ext == "zip" || ext == "tar" || ext == "gz" || ext == "7z" || ext == "vsix") return FileIconKind::Archive;
    if (ext == "exe" || ext == "dll" || ext == "so" || ext == "bin") return FileIconKind::BinaryExe;
    return FileIconKind::GenericFile;
}

void Icons::drawFileIcon(Renderer& r, const std::string& filename, int x, int y, int size) {
    const auto kind = classifyFile(filename);
    const int cx = x + size / 2, cy = y + size / 2;
    const auto stroke = [&](int x0, int y0, int x1, int y1, Color color) {
        r.drawLine(cx + x0, cy + y0, cx + x1, cy + y1, color);
    };
    const auto badge = [&](Color color, bool solid) {
        Rect box(cx - 5, cy - 5, 10, 10);
        if (solid) r.drawRect(box, color);
        else r.drawStrokeRect(box, color);
    };

    switch (kind) {
        case FileIconKind::Html: {
            Color c = Color::hex(0xE67150);
            stroke(-2, -3, -6, 0, c);
            stroke(-6, 0, -2, 3, c);
            stroke(2, -3, 6, 0, c);
            stroke(6, 0, 2, 3, c);
            stroke(1, -4, -1, 4, c);
            break;
        }
        case FileIconKind::Css:
        case FileIconKind::Json: {
            Color c = kind == FileIconKind::Css ? Color::hex(0x64A9ED) : Color::hex(0xC8AB46);
            r.drawStrokeRect(Rect(cx - 5, cy - 5, 3, 10), c);
            r.drawStrokeRect(Rect(cx + 3, cy - 5, 3, 10), c);
            r.drawRect(Rect(cx - 1, cy, 3, 1), c);
            break;
        }
        case FileIconKind::Js:
        case FileIconKind::Ts: {
            bool isTypeScript = kind == FileIconKind::Ts;
            Color c = isTypeScript ? Color::hex(0x579CE0) : Color::hex(0xE4C65F);
            badge(c, !isTypeScript);
            Color ink = isTypeScript ? c : Color::hex(0x3D3313);
            stroke(-2, -1, 2, -1, ink);
            stroke(isTypeScript ? 0 : 2, -1, isTypeScript ? 0 : 2, 2, ink);
            stroke(-1, 2, 2, 2, ink);
            break;
        }
        case FileIconKind::JsxReact:
        case FileIconKind::TsxReact: {
            Color c = kind == FileIconKind::TsxReact ? Color::hex(0x579CE0) : Color::hex(0x57BFCB);
            r.drawCircleOutline(cx, cy, 4, c);
            stroke(-5, -3, 5, 3, c);
            stroke(-5, 3, 5, -3, c);
            r.drawCircleFilled(cx, cy, 1, c);
            break;
        }
        case FileIconKind::Python:
            r.drawRect(Rect(cx - 5, cy - 5, 7, 5), Color::hex(0x579CE0));
            r.drawRect(Rect(cx - 2, cy + 1, 7, 5), Color::hex(0xE4C65F));
            break;
        case FileIconKind::Cpp:
        case FileIconKind::CFile:
        case FileIconKind::Header: {
            Color c = kind == FileIconKind::Header ? Color::hex(0xAE87D4) : Color::hex(0x5EA7D3);
            r.drawCircleOutline(cx, cy, 5, c);
            if (kind == FileIconKind::Cpp) {
                stroke(-2, 0, 2, 0, c);
                stroke(0, -2, 0, 2, c);
            } else {
                stroke(-2, 0, 2, 0, c);
            }
            break;
        }
        case FileIconKind::Markdown: {
            Color c = Color::hex(0x72A8DD);
            r.drawStrokeRect(Rect(cx - 6, cy - 4, 12, 9), c);
            stroke(0, -2, 0, 2, c);
            stroke(-2, 0, 0, 2, c);
            stroke(0, 2, 2, 0, c);
            break;
        }
        case FileIconKind::NodePackage:
            r.drawCircleOutline(cx, cy, 5, Color::hex(0x83B766), 2);
            break;
        case FileIconKind::GitIgnore: {
            Color c = Color::hex(0xE67150);
            r.drawCircleOutline(cx, cy, 5, c);
            stroke(-3, 3, 3, -3, c);
            break;
        }
        case FileIconKind::ShellScript: {
            Color c = Color::hex(0x79B88A);
            badge(c, false);
            stroke(-3, -2, 0, 0, c);
            stroke(0, 0, -3, 2, c);
            stroke(1, 2, 3, 2, c);
            break;
        }
        case FileIconKind::Image: {
            Color c = Color::hex(0xB088D5);
            badge(c, false);
            stroke(-3, 2, -1, 0, c);
            stroke(-1, 0, 1, 2, c);
            stroke(0, 2, 3, -1, c);
            r.drawRect(Rect(cx + 1, cy - 3, 2, 2), c);
            break;
        }
        case FileIconKind::FontFile: {
            Color c = Color::hex(0x97A6B6);
            stroke(-5, -4, 5, -4, c);
            stroke(0, -4, 0, 4, c);
            stroke(-2, 4, 2, 4, c);
            break;
        }
        case FileIconKind::Rust:
        case FileIconKind::ConfigYamlToml:
            drawUiIcon(r, UiIcon::SettingsGear, x + 1, y + 1, size - 2,
                       kind == FileIconKind::Rust ? Color::hex(0xD99474) : Color::hex(0x8FA7B0));
            break;
        case FileIconKind::GoLang: {
            Color c = Color::hex(0x60BBCA);
            stroke(-5, -3, 0, -3, c);
            stroke(-4, 0, 4, 0, c);
            stroke(-2, 3, 2, 3, c);
            break;
        }
        case FileIconKind::Sql:
        case FileIconKind::Archive:
        case FileIconKind::BinaryExe: {
            Color c = kind == FileIconKind::Sql ? Color::hex(0xC8AB46) :
                      kind == FileIconKind::Archive ? Color::hex(0xD99474) : Color::hex(0x8FA7B0);
            badge(c, false);
            if (kind == FileIconKind::Archive) stroke(0, -5, 0, 3, c);
            else {
                stroke(-3, -2, 3, -2, c);
                stroke(-3, 1, 3, 1, c);
            }
            break;
        }
        case FileIconKind::GenericFile: {
            Color c = Color::hex(0x97A6B6);
            r.drawStrokeRect(Rect(cx - 4, cy - 6, 9, 12), c);
            stroke(-2, -2, 2, -2, c);
            stroke(-2, 1, 1, 1, c);
            break;
        }
    }
}

FolderIconStyle Icons::classifyFolder(const std::string& folderName) {
    std::string low = toLowerAscii(folderName);
    if (low == "src" || low == "source" || low == "lib")
        return {Color::hex(0x4CAF50), Color::hex(0x388E3C)};
    if (low == "components" || low == "views" || low == "ui")
        return {Color::hex(0xAB47BC), Color::hex(0x8E24AA)};
    if (low == "app" || low == "pages" || low == "routes")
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
    return {Color::hex(0x90A4AE), Color::hex(0x78909C)};
}

void Icons::drawFolderIcon(Renderer& r, const std::string& folderName, bool isOpen, int x, int y, int size) {
    FolderIconStyle st = classifyFolder(folderName);
    int w = std::max(10, size - 3);
    int h = std::max(8, size * 62 / 100);
    int fx = x + (size - w) / 2;
    int fy = y + (size - h) / 2 + 1;

    // Folder top tab
    r.drawRect(Rect(fx, fy - 2, w * 44 / 100, 3), st.tab);
    if (isOpen) {
        r.drawStrokeRect(Rect(fx, fy, w, h), st.fill, 1);
        r.drawRect(Rect(fx + 1, fy + 3, w - 2, h - 4), st.fill.withAlpha(200));
    } else {
        r.drawRect(Rect(fx, fy, w, h), st.fill);
    }
}

} // namespace tvs
