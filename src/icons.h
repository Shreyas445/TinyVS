#pragma once
// Tiny VS - Zero-File-Overhead Procedural UI Icons, Colored File/Folder Icons & Tiny VS Logo
// MIT License

#include "common.h"

namespace tvs {

class Renderer;

enum class UiIcon : uint8_t {
    AppLogo = 0,
    Explorer,
    Search,
    SourceControl,
    RunDebug,
    Extensions,
    Testing,
    SettingsGear,
    Account,
    LayoutSidebarLeft,
    LayoutPanelBottom,
    LayoutSidebarRight,
    SplitEditorRight,
    ChevronRight,
    ChevronDown,
    ChevronUp,
    Close,
    Minimize,
    Maximize,
    Restore,
    ArrowLeft,
    ArrowRight,
    Plus,
    Trash,
    TerminalPrompt,
    SparkleAI,
    SendArrow,
    HistoryClock,
    Check,
    ErrorCircle,
    WarningTriangle,
    GitBranch,
    SyncArrows,
    Bell,
    MoreDots,
    FolderClosed,
    FolderOpen,
    NewFile,
    NewFolder,
    Preview
};

enum class FileIconKind : uint8_t {
    GenericFile = 0,
    TextFile,
    Html,
    Css,
    Js,
    Vite,
    JsxReact,
    Ts,
    TsxReact,
    Python,
    Cpp,
    CFile,
    Header,
    Markdown,
    Readme,
    Json,
    NodePackage,
    Vercel,
    GitIgnore,
    EnvFile,
    Yaml,
    License,
    DockerProc,
    ShellScript,
    Image,
    FontFile,
    Rust,
    GoLang,
    Sql,
    ConfigYamlToml,
    Archive,
    BinaryExe
};

struct FolderIconStyle {
    Color fill;
    Color tab;
};

class Icons {
public:
    // Renders the Tiny VS app logo into an RGBA8 buffer (size x size * 4)
    static void renderAppLogoRGBA(int size, uint8_t* rgbaOut);

    // Draws a crisp VS Code UI icon inside [x, y, size, size]
    static void drawUiIcon(Renderer& r, UiIcon icon, int x, int y, int size, Color color, bool activeFill = false);

    // Resolves file icon kind & draws Seti-style colored file icon inside [x, y, size, size]
    static FileIconKind classifyFile(const std::string& filename);
    static void drawFileIcon(Renderer& r, const std::string& filename, int x, int y, int size);

    // Draws colored folder icon (open or closed) inside [x, y, size, size]
    static FolderIconStyle classifyFolder(const std::string& folderName);
    static void drawFolderIcon(Renderer& r, const std::string& folderName, bool isOpen, int x, int y, int size);
};

} // namespace tvs
