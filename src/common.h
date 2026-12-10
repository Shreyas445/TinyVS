#pragma once
// Tiny VS - Shared Core Types, Themes, UTF-8 & Path Utilities
// MIT License

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace tvs {

inline constexpr const char* TINYVS_VERSION = "1.2.0";

struct Color {
    uint8_t r = 0, g = 0, b = 0, a = 255;

    constexpr Color() = default;
    constexpr Color(uint8_t r_, uint8_t g_, uint8_t b_, uint8_t a_ = 255)
        : r(r_), g(g_), b(b_), a(a_) {}

    static constexpr Color hex(uint32_t rgb, uint8_t alpha = 255) {
        return Color(
            static_cast<uint8_t>((rgb >> 16) & 0xFF),
            static_cast<uint8_t>((rgb >> 8) & 0xFF),
            static_cast<uint8_t>(rgb & 0xFF),
            alpha
        );
    }

    constexpr Color withAlpha(uint8_t newA) const {
        return Color(r, g, b, newA);
    }

    constexpr uint32_t toBGRA() const {
        return (static_cast<uint32_t>(a) << 24) |
               (static_cast<uint32_t>(r) << 16) |
               (static_cast<uint32_t>(g) << 8)  |
               static_cast<uint32_t>(b);
    }

    constexpr bool operator==(const Color& o) const {
        return r == o.r && g == o.g && b == o.b && a == o.a;
    }
};

struct Point {
    int x = 0, y = 0;
};

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;

    constexpr Rect() = default;
    constexpr Rect(int x_, int y_, int w_, int h_) : x(x_), y(y_), w(w_), h(h_) {}

    constexpr bool isEmpty() const { return w <= 0 || h <= 0; }
    constexpr int right() const { return x + w; }
    constexpr int bottom() const { return y + h; }

    constexpr bool contains(int px, int py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }

    Rect intersect(const Rect& o) const {
        int nx = std::max(x, o.x);
        int ny = std::max(y, o.y);
        int nr = std::min(right(), o.right());
        int nb = std::min(bottom(), o.bottom());
        if (nr <= nx || nb <= ny) return Rect(0, 0, 0, 0);
        return Rect(nx, ny, nr - nx, nb - ny);
    }

    Rect unionWith(const Rect& o) const {
        if (isEmpty()) return o;
        if (o.isEmpty()) return *this;
        int nx = std::min(x, o.x);
        int ny = std::min(y, o.y);
        int nr = std::max(right(), o.right());
        int nb = std::max(bottom(), o.bottom());
        return Rect(nx, ny, nr - nx, nb - ny);
    }

    constexpr Rect inset(int pad) const {
        return Rect(x + pad, y + pad, w - pad * 2, h - pad * 2);
    }
};

enum class FontRole : uint8_t {
    UI = 0,
    UIBold = 1,
    UISmall = 2,
    Code = 3,
    CodeBold = 4,
    Editor = 5,
    Count = 6
};

constexpr int DEFAULT_CODE_FONT_PX = 14;

struct Theme {
    std::string name;

    // Workbench chrome (matches VS Code Dark Modern from reference screenshots)
    Color titleBarBg;
    Color activityBarBg;
    Color activityBarFg;
    Color activityBarInactiveFg;
    Color sideBarBg;
    Color sideBarHeaderBg;
    Color editorBg;
    Color editorGroupEmptyBg;
    Color tabBarBg;
    Color tabActiveBg;
    Color tabInactiveBg;
    Color tabActiveTopBorder;
    Color breadcrumbBg;
    Color panelBg;
    Color statusBarBg;
    Color statusBarFg;
    Color menuBg;
    Color menuBorder;
    Color menuHoverBg;
    Color inputBg;
    Color inputBorder;
    Color inputFocusBorder;
    Color border;
    Color hoverBg;
    Color listActiveSelectionBg;
    Color listHoverBg;
    Color scrollbarSlider;
    Color scrollbarHover;

    // Editor surface
    Color lineNumberFg;
    Color lineNumberActiveFg;
    Color activeLineBg;
    Color selectionBg;
    Color findMatchBg;
    Color cursorColor;
    Color indentGuide;
    Color minimapBg;
    Color minimapSliderBg;

    // Text & semantic badges
    Color textPrimary;
    Color textBright;
    Color textMuted;
    Color accent;
    Color accentHover;
    Color errorFg;
    Color warningFg;
    Color infoFg;
    Color gitModifiedFg;
    Color gitAddedFg;
    Color gitUntrackedFg;
    Color gitIgnoredFg;

    // Syntax highlighting (Dark Modern / Dark+)
    Color synDefault;
    Color synKeyword;
    Color synControl;
    Color synType;
    Color synFunction;
    Color synVariable;
    Color synProperty;
    Color synConstant;
    Color synString;
    Color synNumber;
    Color synComment;
    Color synTag;
    Color synAttribute;
    Color synOperator;
    Color synPreprocessor;
    Color synHeading;

    static Theme darkModern() {
        Theme t;
        t.name                  = "Dark Modern";
        t.titleBarBg            = Color::hex(0x15191F);
        t.activityBarBg         = Color::hex(0x15191F);
        t.activityBarFg         = Color::hex(0xE3ECF6);
        t.activityBarInactiveFg = Color::hex(0x9CAABC);
        t.sideBarBg             = Color::hex(0x191E26);
        t.sideBarHeaderBg       = Color::hex(0x191E26);
        t.editorBg              = Color::hex(0x1C222B);
        t.editorGroupEmptyBg    = Color::hex(0x1C222B);
        t.tabBarBg              = Color::hex(0x161B22);
        t.tabActiveBg           = Color::hex(0x1C222B);
        t.tabInactiveBg         = Color::hex(0x161B22);
        t.tabActiveTopBorder    = Color::hex(0x79B4FA);
        t.breadcrumbBg          = Color::hex(0x1A2029);
        t.panelBg               = Color::hex(0x191E26);
        t.statusBarBg           = Color::hex(0x15191F);
        t.statusBarFg           = Color::hex(0xC5D0DF);
        t.menuBg                = Color::hex(0x222A35);
        t.menuBorder            = Color::hex(0x475468);
        t.menuHoverBg           = Color::hex(0x2C527F);
        t.inputBg               = Color::hex(0x171D26);
        t.inputBorder           = Color::hex(0x3C485A);
        t.inputFocusBorder      = Color::hex(0x79B4FA);
        t.border                = Color::hex(0x303A48);
        t.hoverBg               = Color::hex(0x293444);
        t.listActiveSelectionBg = Color::hex(0x2C4058);
        t.listHoverBg           = Color::hex(0x242E3C);
        t.scrollbarSlider       = Color(153, 172, 195, 125);
        t.scrollbarHover        = Color(177, 198, 223, 195);

        t.lineNumberFg          = Color::hex(0x8494A9);
        t.lineNumberActiveFg    = Color::hex(0xE4EDF7);
        t.activeLineBg          = Color::hex(0x242D39);
        t.selectionBg           = Color(38, 79, 120, 185);
        t.findMatchBg           = Color(158, 106, 3, 140);
        t.cursorColor           = Color::hex(0xAEAFAD);
        t.indentGuide           = Color::hex(0x364355);
        t.minimapBg             = Color::hex(0x191F27);
        t.minimapSliderBg       = Color(121, 121, 121, 52);

        t.textPrimary           = Color::hex(0xC9D4E2);
        t.textBright            = Color::hex(0xF1F5FA);
        t.textMuted             = Color::hex(0x9AAAC0);
        t.accent                = Color::hex(0x2A64A1);
        t.accentHover           = Color::hex(0x3473B5);
        t.errorFg               = Color::hex(0xF14C4C);
        t.warningFg             = Color::hex(0xCCA700);
        t.infoFg                = Color::hex(0x79B4FA);
        t.gitModifiedFg         = Color::hex(0xE2C08D);
        t.gitAddedFg            = Color::hex(0x73C991);
        t.gitUntrackedFg        = Color::hex(0x73C991);
        t.gitIgnoredFg          = Color::hex(0x6E7681);

        t.synDefault            = Color::hex(0xD4D4D4);
        t.synKeyword            = Color::hex(0x569CD6);
        t.synControl            = Color::hex(0xC586C0);
        t.synType               = Color::hex(0x4EC9B0);
        t.synFunction           = Color::hex(0xDCDCAA);
        t.synVariable           = Color::hex(0x9CDCFE);
        t.synProperty           = Color::hex(0x9CDCFE);
        t.synConstant           = Color::hex(0x4FC1FF);
        t.synString             = Color::hex(0xCE9178);
        t.synNumber             = Color::hex(0xB5CEA8);
        t.synComment            = Color::hex(0x6A9955);
        t.synTag                = Color::hex(0x569CD6);
        t.synAttribute          = Color::hex(0x9CDCFE);
        t.synOperator           = Color::hex(0xD4D4D4);
        t.synPreprocessor       = Color::hex(0xC586C0);
        t.synHeading            = Color::hex(0x569CD6);
        return t;
    }

    static Theme darkClassicPlus() {
        Theme t = darkModern();
        t.name            = "Dark+ (Classic VS Code)";
        t.titleBarBg      = Color::hex(0x323233);
        t.activityBarBg   = Color::hex(0x333333);
        t.sideBarBg       = Color::hex(0x252526);
        t.editorBg        = Color::hex(0x1E1E1E);
        t.tabBarBg        = Color::hex(0x252526);
        t.tabActiveBg     = Color::hex(0x1E1E1E);
        t.tabInactiveBg   = Color::hex(0x2D2D2D);
        t.panelBg         = Color::hex(0x1E1E1E);
        t.statusBarBg     = Color::hex(0x007ACC);
        t.statusBarFg     = Color::hex(0xFFFFFF);
        t.border          = Color::hex(0x333333);
        return t;
    }

    static Theme lightModern() {
        Theme t = darkModern();
        t.name                  = "Light Modern";
        t.titleBarBg            = Color::hex(0xF8F8F8);
        t.activityBarBg         = Color::hex(0xF8F8F8);
        t.activityBarFg         = Color::hex(0x1F1F1F);
        t.activityBarInactiveFg = Color::hex(0x616161);
        t.sideBarBg             = Color::hex(0xF8F8F8);
        t.sideBarHeaderBg       = Color::hex(0xF8F8F8);
        t.editorBg              = Color::hex(0xFFFFFF);
        t.editorGroupEmptyBg    = Color::hex(0xFFFFFF);
        t.tabBarBg              = Color::hex(0xF8F8F8);
        t.tabActiveBg           = Color::hex(0xFFFFFF);
        t.tabInactiveBg         = Color::hex(0xF8F8F8);
        t.tabActiveTopBorder    = Color::hex(0x005FB8);
        t.breadcrumbBg          = Color::hex(0xFFFFFF);
        t.panelBg               = Color::hex(0xF8F8F8);
        t.statusBarBg           = Color::hex(0xF8F8F8);
        t.statusBarFg           = Color::hex(0x3B3B3B);
        t.menuBg                = Color::hex(0xFFFFFF);
        t.menuBorder            = Color::hex(0xCECECE);
        t.menuHoverBg           = Color::hex(0x0060C0);
        t.inputBg               = Color::hex(0xFFFFFF);
        t.inputBorder           = Color::hex(0xCECECE);
        t.inputFocusBorder      = Color::hex(0x005FB8);
        t.scrollbarSlider       = Color(83, 101, 123, 125);
        t.scrollbarHover        = Color(68, 86, 110, 180);
        t.border                = Color::hex(0xE5E5E5);
        t.hoverBg               = Color::hex(0xE8E8E8);
        t.listActiveSelectionBg = Color::hex(0xE4E6F1);
        t.listHoverBg           = Color::hex(0xF2F2F2);
        t.lineNumberFg          = Color::hex(0x6E7681);
        t.lineNumberActiveFg    = Color::hex(0x0B216F);
        t.activeLineBg          = Color::hex(0xF5F5F5);
        t.selectionBg           = Color(173, 214, 255, 190);
        t.cursorColor           = Color::hex(0x000000);
        t.indentGuide           = Color::hex(0xE3E4E2);
        t.minimapBg             = Color::hex(0xF8F8F8);
        t.textPrimary           = Color::hex(0x3B3B3B);
        t.textBright            = Color::hex(0x000000);
        t.textMuted             = Color::hex(0x616161);
        t.synDefault            = Color::hex(0x000000);
        t.synKeyword            = Color::hex(0x0000FF);
        t.synControl            = Color::hex(0xAF00DB);
        t.synType               = Color::hex(0x267F99);
        t.synFunction           = Color::hex(0x795E26);
        t.synVariable           = Color::hex(0x001080);
        t.synProperty           = Color::hex(0x001080);
        t.synConstant           = Color::hex(0x0070C1);
        t.synString             = Color::hex(0xA31515);
        t.synNumber             = Color::hex(0x098658);
        t.synComment            = Color::hex(0x008000);
        t.synTag                = Color::hex(0x800000);
        t.synAttribute          = Color::hex(0xE50000);
        t.synOperator           = Color::hex(0x000000);
        t.synPreprocessor       = Color::hex(0xAF00DB);
        t.synHeading            = Color::hex(0x0000FF);
        return t;
    }
};

// FNV-1a 64-bit hash helpers for RenCache dirty-cell grid
inline uint64_t fnv1aInit() { return 14695981039346656037ULL; }
inline uint64_t fnv1aBytes(uint64_t h, const void* data, size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}
template <typename T>
inline uint64_t fnv1aVal(uint64_t h, const T& v) {
    return fnv1aBytes(h, &v, sizeof(T));
}

// Fast UTF-8 decoder: advances idx and returns Unicode codepoint
inline uint32_t utf8Next(const char* s, size_t len, size_t& idx) {
    if (idx >= len) return 0;
    uint8_t c0 = static_cast<uint8_t>(s[idx++]);
    if (c0 < 0x80) return c0;
    if ((c0 & 0xE0) == 0xC0 && idx < len) {
        uint8_t c1 = static_cast<uint8_t>(s[idx++]);
        return ((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu);
    }
    if ((c0 & 0xF0) == 0xE0 && idx + 1 < len) {
        uint8_t c1 = static_cast<uint8_t>(s[idx++]);
        uint8_t c2 = static_cast<uint8_t>(s[idx++]);
        return ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
    }
    if ((c0 & 0xF8) == 0xF0 && idx + 2 < len) {
        uint8_t c1 = static_cast<uint8_t>(s[idx++]);
        uint8_t c2 = static_cast<uint8_t>(s[idx++]);
        uint8_t c3 = static_cast<uint8_t>(s[idx++]);
        return ((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
    }
    return 0xFFFDu;
}

inline void utf8Append(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

inline std::string toLowerAscii(const std::string& s) {
    std::string r = s;
    for (char& c : r) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return r;
}

inline std::string getFileName(const std::string& path) {
    size_t p = path.find_last_of("/\\");
    return (p == std::string::npos) ? path : path.substr(p + 1);
}

inline std::string getParentPath(const std::string& path) {
    if (path.empty()) return "";
    size_t len = path.size();
    while (len > 1 && (path[len - 1] == '/' || path[len - 1] == '\\')) --len;
    size_t p = path.find_last_of("/\\", len - 1);
    if (p == std::string::npos) return "";
    if (p == 0) return path.substr(0, 1);
    if (p == 2 && path[1] == ':') return path.substr(0, 3);
    return path.substr(0, p);
}

inline std::string getExtensionLower(const std::string& path) {
    std::string name = getFileName(path);
    size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot == 0) return "";
    return toLowerAscii(name.substr(dot + 1));
}

inline std::string joinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    char sep =
#ifdef _WIN32
        '\\';
#else
        '/';
#endif
    if (a.back() == '/' || a.back() == '\\') return a + b;
    return a + sep + b;
}

inline std::string formatByteSize(uint64_t bytes) {
    if (bytes < 1024ULL) {
        return std::to_string(bytes) + " B";
    }
    char buf[64];
    if (bytes < 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.2f KB", static_cast<double>(bytes) / 1024.0);
    } else if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.2f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

} // namespace tvs
