#pragma once
// Tiny VS - Zero-Idle Native OS Platform Abstraction (Windows Win32 & Linux/Raspberry Pi X11)
// MIT License

#include "common.h"
#include <functional>
#include <string>
#include <vector>

namespace tvs {

enum KeyMod : uint8_t {
    Mod_None  = 0,
    Mod_Ctrl  = 1 << 0,
    Mod_Shift = 1 << 1,
    Mod_Alt   = 1 << 2,
    Mod_Super = 1 << 3
};

enum KeyCode : uint16_t {
    Key_Unknown   = 0,
    Key_Enter     = 256,
    Key_Tab       = 257,
    Key_Backspace = 258,
    Key_Delete    = 259,
    Key_Escape    = 260,
    Key_Up        = 261,
    Key_Down      = 262,
    Key_Left      = 263,
    Key_Right     = 264,
    Key_Home      = 265,
    Key_End       = 266,
    Key_PageUp    = 267,
    Key_PageDown  = 268,
    Key_Insert    = 269,
    Key_F1        = 270,
    Key_F2        = 271,
    Key_F3        = 272,
    Key_F4        = 273,
    Key_F5        = 274,
    Key_F6        = 275,
    Key_F7        = 276,
    Key_F8        = 277,
    Key_F9        = 278,
    Key_F10       = 279,
    Key_F11       = 280,
    Key_F12       = 281
};

enum class MouseButton : uint8_t {
    None = 0,
    Left = 1,
    Middle = 2,
    Right = 3
};

enum class EventType : uint8_t {
    None = 0,
    Quit,
    Resize,
    MouseMove,
    MouseLeave,
    MouseDown,
    MouseUp,
    MouseDoubleClick,
    MouseWheel,
    KeyDown,
    TextInput,
    FocusIn,
    FocusOut,
    DropFile,
    AsyncWake
};

struct PlatformEvent {
    EventType type = EventType::None;
    int x = 0, y = 0;
    int width = 0, height = 0;
    int wheelDeltaY = 0;
    int wheelDeltaX = 0;
    MouseButton button = MouseButton::None;
    uint16_t key = Key_Unknown; // ASCII uppercase 'A'-'Z', '0'-'9', punctuation, or KeyCode
    uint8_t mods = Mod_None;
    std::string text;           // UTF-8 text for TextInput or path for DropFile
};

enum class HitTestZone : uint8_t {
    Client = 0,
    TitleBarCaption,
    ResizeLeft,
    ResizeRight,
    ResizeTop,
    ResizeBottom,
    ResizeTopLeft,
    ResizeTopRight,
    ResizeBottomLeft,
    ResizeBottomRight,
    MaxButton
};

enum class CursorShape : uint8_t {
    Arrow = 0,
    IBeam,
    Hand,
    SizeWE,
    SizeNS
};

struct FontMetrics {
    int height = 16;
    int ascent = 13;
    int descent = 3;
    int aveCharWidth = 8;
};

struct GlyphBitmap {
    int width = 0;
    int height = 0;
    int bearingX = 0;
    int bearingY = 0;
    int advance = 8;
    std::vector<uint8_t> alpha; // width * height 8-bit coverage mask
};

struct DirEntry {
    std::string name;
    bool isDir = false;
    uint64_t size = 0;
};

struct DecodedImage {
    int width = 0;
    int height = 0;
    uint64_t fileBytes = 0;
    std::vector<uint32_t> pixelsBGRA; // 0xAARRGGBB
};

// Zero-copy read-only OS Memory-Mapped File (opens 100MB+ files in <1MB RAM)
class MappedFile {
public:
    MappedFile() = default;
    ~MappedFile();
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;

    bool open(const std::string& path);
    void close();

    bool isOpen() const { return data_ != nullptr; }
    const char* data() const { return data_; }
    size_t size() const { return size_; }

private:
    const char* data_ = nullptr;
    size_t size_ = 0;
    void* osFileHandle_ = nullptr;
    void* osMapHandle_ = nullptr;
};

// Cross-platform Interactive Pseudo-Terminal (ConPTY / Pipe fallback on Win32, openpty on Linux)
class PtyProcess {
public:
    PtyProcess();
    ~PtyProcess();
    PtyProcess(const PtyProcess&) = delete;
    PtyProcess& operator=(const PtyProcess&) = delete;

    bool start(const std::string& shellName, const std::string& workingDir, int cols, int rows);
    int readAvailable(char* buf, int maxBytes);
    bool writeInput(const char* data, int len);
    void resize(int cols, int rows);
    void stop();
    bool isRunning() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

class Platform {
public:
    Platform();
    ~Platform();

    bool createWindow(const std::string& title, int width, int height);
    void destroyWindow();

    void setWindowTitle(const std::string& title);
    void setHitTestCallback(std::function<HitTestZone(int x, int y)> cb);
    void setLiveRepaintCallback(std::function<void(int w, int h)> cb);

    void minimizeWindow();
    void toggleMaximizeWindow();
    void closeWindow();
    bool isMaximized() const;
    bool isFocused() const;
    float dpiScale() const;
    void getClientSize(int& w, int& h) const;
    void setCursor(CursorShape shape);

    // Zero-Idle Blocking Event Loop:
    // timeoutMs < 0 sleeps strictly at 0.00% CPU until input or wakeEventLoop()!
    void waitEvents(int timeoutMs);
    bool pollEvent(PlatformEvent& outEvent);
    void wakeEventLoop();

    // Blit only changed dirty rectangles from 32-bit BGRA backbuffer to OS window
    void presentDirtyRects(const uint32_t* bgraPixels, int bufW, int bufH, const std::vector<Rect>& dirtyRects);

    // Font metrics & on-demand single-glyph alpha rasterizer
    void configureFonts(int uiScalePercent = 100);
    void configureEditorFont(int fontPx);
    FontMetrics getFontMetrics(FontRole role) const;
    GlyphBitmap rasterizeGlyph(FontRole role, uint32_t codepoint);

    // Clipboard
    std::string getClipboardText();
    void setClipboardText(const std::string& text);

    // Native File & Folder Dialogs
    std::string openFileDialog(const std::string& initialDir);
    std::string saveFileDialog(const std::string& initialPath);
    std::string openFolderDialog(const std::string& initialDir);

    // Fast filesystem & OS utilities
    static bool listDirectory(const std::string& dirPath, std::vector<DirEntry>& outEntries);
    static bool fileExists(const std::string& path);
    static bool isDirectory(const std::string& path);
    static std::string absolutePath(const std::string& path);
    static bool createDirectories(const std::string& path);
    static bool removeDirectoryRecursive(const std::string& path);
    static uint64_t getFileSize(const std::string& path);
    static std::string getAppConfigDir();
    static std::string getUserHomeDir();
    static std::string findExecutableInPath(const std::string& exeName);
    static std::string getCurrentWorkingDir();
    static std::string getExecutableDir();
    static void openExternalUrl(const std::string& url);
    static uint64_t monotonicMillis();
    static uint64_t processRamBytes();
    static void setBackgroundThreadPriority();

    // Streaming subprocess runner (stdout+stderr merged, optional stdin, clean cancel on onChunk()==false)
    static bool runProcessStream(
        const std::string& commandLine,
        const std::string& workingDir,
        const std::string& stdinData,
        const std::function<bool(const char* data, size_t len)>& onChunk,
        int& outExitCode,
        std::string& outError
    );

    // Zero-bloat image loader (WIC on Windows: PNG/JPG/WEBP/BMP/GIF/ICO; BMP/PPM/convert on Linux)
    static bool loadImageFile(const std::string& path, DecodedImage& outImg);

    // Native HTTPS POST client with streaming chunk callback (WinHTTP on Windows, curl on Linux)
    static bool httpsPostStream(
        const std::string& url,
        const std::vector<std::pair<std::string, std::string>>& headers,
        const std::string& jsonBody,
        const std::function<bool(const char* data, size_t len)>& onChunk,
        std::string& outError
    );

    // Native HTTPS GET client with redirect support & streaming callback (OpenVSX search & .vsix download)
    static bool httpsGetStream(
        const std::string& url,
        const std::vector<std::pair<std::string, std::string>>& headers,
        const std::function<bool(const char* data, size_t len)>& onChunk,
        std::string& outError
    );

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace tvs
