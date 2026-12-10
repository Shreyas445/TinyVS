#pragma once
// Tiny VS - Complete VS Code Workbench UI, Menus, Chord Shortcuts, Split Editors & Overlays
// MIT License

#include "agent.h"
#include "cli_agent.h"
#include "common.h"
#include "extensions.h"
#include "icons.h"
#include "piecetree.h"
#include "platform.h"
#include "renderer.h"
#include "syntax.h"
#include "terminal.h"
#include "workspace.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace tvs {

enum class TabContentMode : uint8_t {
    Code = 0,
    ImagePreview,
    MarkdownPreview,
    ExtensionDetail
};

struct EditorTab {
    struct LinePosition { size_t byte = 0, column = 0; };
    struct LongLine {
        size_t start = 0;
        size_t length = 0;
        size_t columns = 0;
        bool simpleAscii = true;
        std::vector<LinePosition> checkpoints;
    };

    std::unique_ptr<PieceTreeDocument> doc;
    SyntaxHighlighter syntax;
    LanguageProfile langProfile;
    MinimapCache minimap;
    TabContentMode mode = TabContentMode::Code;

    // Image viewer state
    DecodedImage image;
    float imageZoom = 1.0f;

    // Extension Detail view state (matches VS Code "Extension: <Name>" tab)
    MarketplaceItem extItem;
    int extSubTab = 0; // 0 = DETAILS (README), 1 = FEATURES, 2 = CHANGELOG
    int extScrollPx = 0;
    int extMaxScrollPx = 0;
    Rect extInstallBtn, extApplyThemeBtn, extOpenFolderBtn, extRepoBtn, extLicenseBtn, extMarketBtn;
    Rect extSubTabDetails, extSubTabFeatures, extSubTabChangelog;
    std::vector<std::pair<Rect, std::string>> extThemeApplyHits;

    // Scroll & folding state
    struct View {
        int topLine = 0;
        size_t leftColumn = 0;
        int measuredTopLine = -1;
        int measuredRows = 0;
        uint64_t measuredVersion = 0;
        uint64_t measuredFolds = 0;
        size_t measuredColumns = 0;
    };
    View views[2];
    uint64_t lineLayoutVersion = 0;
    std::vector<LongLine> longLines;
    size_t nextLongLineSlot = 0;
    std::set<size_t> foldedLines;
    uint64_t foldVersion = 0;
    std::vector<DocumentSymbol> cachedSymbols;
    uint64_t symbolsVersion = 0;
};

enum class ActivityTab : uint8_t {
    Explorer = 0,
    Search,
    SourceControl,
    RunDebug,
    Extensions
};

enum class BottomPanelTab : uint8_t {
    Problems = 0,
    Output,
    DebugConsole,
    Terminal,
    Ports
};

enum class FocusTarget : uint8_t {
    Editor = 0,
    Terminal,
    FindInput,
    ReplaceInput,
    SidebarSearchInput,
    SidebarReplaceInput,
    ExtensionsSearchInput,
    GitCommitInput,
    PaletteInput,
    AgentInput,
    CliTui
};

enum class PaletteMode : uint8_t {
    Closed = 0,
    Commands,       // Ctrl+Shift+P / F1 or ">..."
    QuickOpenFiles, // Ctrl+P
    RecentFolders,
    OpenFolderPrompt,
    GoToLine,       // Ctrl+G
    NewFilePrompt,
    NewFolderPrompt,
    ApiKeyPrompt,
    ModelNamePrompt,
    CustomCliPrompt
};

struct MenuEntry {
    std::string label;
    std::string shortcut;
    std::string commandId;
    bool separatorAfter = false;
    bool checked = false;
};

struct TopMenu {
    std::string title;
    Rect headerRect;
    std::vector<MenuEntry> items;
};

struct CommandItem {
    std::string id;
    std::string title;
    std::string shortcut;
};

class Workbench {
public:
    Workbench(Platform& platform, Renderer& renderer);
    ~Workbench();

    void initialize(const std::vector<std::string>& cliArgs);
    void handleEvent(const PlatformEvent& ev);
    void render(int width, int height);

    HitTestZone hitTestTitleBar(int x, int y) const;
    bool needsCursorBlinkTimer() const;
    void tickCursorBlink();
    int tooltipWaitMs() const;

    bool shouldQuit() const { return quitRequested_; }

    // Command execution hub (used by Menus, Shortcuts, and Command Palette)
    void executeCommand(const std::string& cmdId);
    void openFileInTab(const std::string& path, int lineJump = -1, int colJump = -1);

private:
    // Layout calculation
    void computeLayout(int w, int h);
    void buildMenus();
    void buildCommandRegistry();
    void loadSettings();
    void saveSettings() const;
    void updateWindowTitle();
    void openWorkspaceFolder(const std::string& path);
    void setEditorFontSize(int size);
    void setUiScalePercent(int percent);
    void applyUiScale();
    std::vector<size_t> matchingRecentFolders(const std::string& query) const;

    // Sub-renderers
    void renderTitleBar();
    void renderActivityBar();
    void renderPrimarySidebar();
    void renderExplorerSidebar(const Rect& area);
    void renderSearchSidebar(const Rect& area);
    void renderSourceControlSidebar(const Rect& area);
    void renderRunSidebar(const Rect& area);
    void renderExtensionsSidebar(const Rect& area);

    void renderEditorArea();
    void renderWelcome();
    struct EditorPane {
        Rect bounds, text, gutter, minimap, horizontalTrack, horizontalThumb, verticalTrack, verticalThumb;
        Rect splitButton, previewButton;
        size_t maxColumn = 0;
        int maxLine = 0;
        std::vector<std::pair<size_t, Rect>> tabHits;
    };
    void renderSingleEditorPane(EditorPane& pane, const Rect& paneRect, EditorTab* tab, bool hasFocus);
    void renderCodeSurface(EditorPane& pane, const Rect& codeRect, EditorTab& tab, bool hasFocus);
    void renderImageSurface(const Rect& area, EditorTab& tab);
    void renderMarkdownSurface(const Rect& area, EditorTab& tab, int scrollLine);
    void renderExtensionDetailSurface(const Rect& area, EditorTab& tab);
    void openExtensionDetailTab(const MarketplaceItem& item);
    void uninstallExtensionWithThemeReset(const std::string& extensionId, const std::string& displayLabel);
    void checkForUpdatesAsync();
    Rect findOverlayRect(const Rect& area) const;
    void renderFindOverlay(const Rect& editorRect);
    void renderAutocompletePopup();

    void renderBottomPanel();
    void renderTerminalCanvas(const Rect& area, TerminalSession* sess, bool activeFocus);

    void renderAgentSidebar();
    void renderCliAgentBody(const Rect& area);
    void sendAgentOrCliPrompt();
    void renderStatusBar();
    void renderOpenDropdownMenu();
    void renderCommandPalette();
    void renderPublisherTrustModal();
    void renderTooltip();
    void hoverInfo(const Rect& area, std::string_view label, std::string_view shortcut = {});
    void dismissTooltip();
    void renderUiSizeControl(const Rect& row);

    // Mouse & Keyboard handlers
    void onMouseDown(const PlatformEvent& ev);
    void onMouseDoubleClick(const PlatformEvent& ev);
    void onMouseMove(const PlatformEvent& ev);
    void onMouseUp(const PlatformEvent& ev);
    void onMouseWheel(const PlatformEvent& ev);
    void onKeyDown(const PlatformEvent& ev);
    void onTextInput(const PlatformEvent& ev);

    bool handleGlobalShortcuts(uint16_t key, uint8_t mods);
    void handleEditorKeyDown(EditorTab& tab, uint16_t key, uint8_t mods);
    void ensureCursorVisible(EditorTab& tab);
    void updateAutocomplete(EditorTab& tab);
    void acceptAutocomplete(EditorTab& tab);
    size_t mouseToDocOffset(EditorTab& tab, const Rect& textArea, int mx, int my, size_t& outLine, size_t& outCol) const;
    std::vector<size_t> buildVisibleLinesMap(const EditorTab& tab, size_t startLine, int maxCount) const;
    int& selectedTabIndex() { return secondaryFocused_ ? secondaryTabIdx_ : activeTabIdx_; }
    int selectedTabIndex() const { return secondaryFocused_ ? secondaryTabIdx_ : activeTabIdx_; }
    int focusedPaneIndex() const { return secondaryFocused_ ? 1 : 0; }
    EditorPane& focusedPane() { return editorPanes_[focusedPaneIndex()]; }
    int paneIndexAt(int x, int y) const;
    EditorTab* tabInPane(int pane);
    void dragEditorScrollbar(EditorTab& tab, const EditorPane& pane, int x, int y);

    EditorTab* activeTab();
    const EditorTab* activeTab() const;
    void createUntitledTab();
    void closeTab(int idx);

    Platform& platform_;
    Renderer& renderer_;
    WorkspaceManager workspace_;
    TerminalManager terminals_;
    AgentPanel agent_;
    CliAgentManager cliAgent_;
    ExtensionManager extensions_;

    Theme theme_;
    int themeIndex_ = 0;
    std::string activeThemeExtId_;
    int codeFontSize_ = DEFAULT_CODE_FONT_PX;
    int uiScalePercent_ = 100;
    bool autoSave_ = false;
    bool showMinimap_ = true;
    bool showLeftSidebar_ = true;
    bool showBottomPanel_ = false;
    bool showRightAgent_ = false;
    bool bottomPanelMaximized_ = false;
    bool splitEditorRight_ = false;

    int leftSidebarWidth_ = 250;
    int rightAgentWidth_  = 350;
    int bottomPanelHeight_ = 220;

    enum class DragSplitter : uint8_t {
        None = 0,
        LeftSidebar,
        RightAgent,
        BottomPanel,
        EditorSelection,
        MinimapScroll,
        HorizontalScroll,
        VerticalScroll
    };
    DragSplitter activeDrag_ = DragSplitter::None;
    bool boxSelecting_ = false;
    int dragScrollAnchor_ = 0;
    size_t boxStartLine_ = 0, boxStartCol_ = 0;

    ActivityTab activityTab_ = ActivityTab::Explorer;
    BottomPanelTab bottomTab_ = BottomPanelTab::Terminal;
    FocusTarget focus_ = FocusTarget::Editor;

    // Explorer drawers
    int explorerScroll_ = 0;
    bool explorerExpanded_ = true;
    bool outlineExpanded_ = false;
    bool timelineExpanded_ = false;

    // Tabs & closed tab history (Ctrl+Shift+T)
    std::vector<std::unique_ptr<EditorTab>> tabs_;
    int activeTabIdx_ = -1;
    int secondaryTabIdx_ = -1;
    bool secondaryFocused_ = false;
    std::vector<std::string> recentFolders_;
    std::vector<std::string> closedTabPaths_;
    std::vector<std::string> navHistory_;
    int navHistoryPos_ = -1;

    // Editor Find / Replace widget (Ctrl+F / Ctrl+H)
    bool showFindBar_ = false;
    bool showReplaceRow_ = false;
    std::string findQuery_;
    std::string replaceQuery_;
    bool findMatchCase_ = false;
    bool findWholeWord_ = false;
    bool findRegex_ = false;
    size_t activeMatchIdx_ = 0;

    // Sidebar Find in Files (Ctrl+Shift+F)
    std::string globalSearchQuery_;
    std::string globalReplaceQuery_;
    bool globalMatchCase_ = false;
    bool globalWholeWord_ = false;
    bool globalUseRegex_ = false;
    int searchResultsScroll_ = 0;

    // Source Control (Git) UI state
    std::string gitCommitMsg_;
    int scmScroll_ = 0;
    int scmMaxScroll_ = 0;
    bool scmBranchesExpanded_ = false;
    Rect rScmRefreshBtn_, rScmCommitInput_, rScmCommitBtn_, rScmBranchHdr_, rScmStageAllBtn_, rScmUnstageAllBtn_;
    struct ScmFileHit {
        Rect row;
        Rect actionBtn;
        std::string relPath;
        std::string fullPath;
        bool staged = false;
    };
    std::vector<ScmFileHit> scmFileHits_;
    std::vector<std::pair<Rect, std::string>> scmBranchHits_;

    // Command Palette / Quick Open / Prompts
    PaletteMode paletteMode_ = PaletteMode::Closed;
    std::string paletteInput_;
    int paletteSelected_ = 0;
    std::vector<CommandItem> commands_;

    // Autocomplete state
    bool showAutocomplete_ = false;
    std::string acPrefix_;
    std::vector<std::string> acItems_;
    std::vector<ContributedSnippet> acSnippets_;
    int acSelected_ = 0;
    Point acAnchorPx_{0, 0};

    // Extensions Marketplace & Mandatory Publisher Trust Modal state
    std::string extSearchQuery_;
    int extViewTab_ = 0; // 0 = Marketplace, 1 = Installed, 2 = Themes
    int extScroll_ = 0;
    struct ExtCardHit {
        Rect card;
        Rect actionBtn;
        Rect secondaryBtn;
        std::string id;
        std::string themeJsonPath;
        int marketIdx = -1;
        std::string ownerExtId{};
    };
    std::vector<ExtCardHit> extHits_;
    Rect rExtSearchBox_, rExtVsixBtn_, rExtTabMarket_, rExtTabInst_, rExtTabThemes_;
    bool showTrustModal_ = false;
    bool wasExtInstalling_ = false;
    MarketplaceItem pendingTrustItem_;
    bool trustRememberPublisher_ = false;
    Rect rTrustModalBox_, rTrustConfirmBtn_, rTrustCancelBtn_, rTrustRememberBox_, rTrustRepoBtn_;

    // AI Agent & CLI Prettier UI state
    std::string agentInput_;
    bool showAgentHistory_ = false;
    bool showModelPopup_ = false;
    int agentScrollY_ = 0;
    bool agentCliMode_ = false;        // false = API BYOK Chat, true = Coding Agent CLI Prettier
    bool cliPrettyMode_ = true;        // true = Pretty Structured Cards, false = Live Interactive TUI
    bool cliAttachActiveFile_ = true;  // Attach @ active file path to CLI prompts
    bool showCliMorePopup_ = false;
    int cliScrollY_ = 0;
    int cliMaxScrollY_ = 0;
    Rect rAgentModeApi_, rAgentModeCli_, rAgentPrettyBtn_, rAgentKeyBtn_, rAgentNewBtn_, rAgentCloseBtn_;
    Rect rCliTabCodex_, rCliTabGemini_, rCliTabClaude_, rCliTabMore_;
    Rect rCliAttachChip_, rCliAutoBtn_, rCliLoginBtn_, rCliCopyInstallBtn_, rCliRunInstallBtn_;
    Rect rCliTuiArea_, rCliTuiFileBtn_, rCliTuiCtrlCBtn_, rCliTuiRestartBtn_, rCliTuiPrettyBtn_;
    struct CliCodeActionHit {
        Rect applyBtn;
        Rect copyBtn;
        std::string code;
    };
    std::vector<CliCodeActionHit> cliCodeHits_;

    // Menus & Two-step Chord Shortcut state (e.g. Ctrl+K -> Ctrl+O)
    std::vector<TopMenu> menus_;
    int openMenuIdx_ = -1;
    Rect openMenuBox_;
    int menuScrollOffset_ = 0;
    int menuScrollLimit_ = 0;
    Rect uiSizeMinus_, uiSizeReset_, uiSizePlus_;
    bool waitingCtrlKChord_ = false;

    // Mouse hover & cursor blink
    int mouseX_ = -1, mouseY_ = -1;
    Point mousePixel_{-1, -1};
    struct Tooltip {
        Rect target;
        std::string label;
        std::string shortcut;
    };
    Tooltip hoverCandidate_;
    Tooltip activeTooltip_;
    uint64_t tooltipDueMs_ = 0;
    bool tooltipSuppressed_ = true;
    bool cursorBlinkOn_ = true;
    bool visibleEditorCaret_ = false;
    uint64_t lastRamPollMs_ = 0;
    uint64_t cachedRamBytes_ = 0;
    std::string statusToast_;
    bool quitRequested_ = false;

    // On-demand GitHub Releases update checker (0% background CPU/RAM)
    std::thread updateThread_;
    std::mutex updateMutex_;
    std::atomic<bool> updateChecking_{false};
    std::atomic<bool> updateCancel_{false};
    std::atomic<bool> hasUpdateResult_{false};
    std::string pendingUpdateToast_;
    std::string pendingUpdateUrl_;

    // Computed layout rectangles
    Rect rTitleBar_;
    Rect rMinBtn_, rMaxBtn_, rCloseBtn_;
    Rect rToggleLeftBtn_, rTogglePanelBtn_, rToggleRightBtn_, rGearBtn_;
    Rect rActivityBar_;
    Rect rLeftSidebar_;
    Rect rEditorArea_;
    Rect rBottomPanel_;
    Rect rRightAgent_;
    Rect rAgentModelButton_;
    Rect rStatusBar_;
    EditorPane editorPanes_[2];
    Rect welcomeOpenFolder_, welcomeOpenFile_;
    std::vector<Rect> welcomeRecentRows_;
    Rect rPaletteBox_;
    int paletteRowCount_ = 0;
};

} // namespace tvs
