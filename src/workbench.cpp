#include "workbench.h"
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <string_view>

namespace tvs {
namespace {

constexpr size_t RECENT_FOLDER_LIMIT = 8;
constexpr size_t HIGHLIGHT_BYTES = 1024;
constexpr size_t LINE_CHUNK_BYTES = 4096;
constexpr int CODE_INSET = 8;
constexpr int TAB_HEIGHT = 36;
constexpr int ACTIVITY_SLOT_HEIGHT = 44;
constexpr int ACTIVITY_COUNT = 5;
constexpr int UI_SCALE_MIN = 80;
constexpr int UI_SCALE_MAX = 150;
constexpr int UI_SCALE_STEP = 10;
constexpr int UI_SIZE_ROW_HEIGHT = 36;
constexpr uint64_t TOOLTIP_DELAY_MS = 500;

int menuRowHeight(const MenuEntry& item) {
    return item.commandId.empty() ? UI_SIZE_ROW_HEIGHT : 24;
}

int menuRowAdvance(const MenuEntry& item) {
    return menuRowHeight(item) + 1 + (item.separatorAfter ? 7 : 0);
}

Rect explorerOpenButton(const Rect& sidebar) {
    return Rect(sidebar.x + 14, sidebar.y + 62, sidebar.w - 28, 32);
}

Rect explorerRecentButton(const Rect& sidebar) {
    return Rect(sidebar.x + 14, sidebar.y + 103, sidebar.w - 28, 30);
}

std::string folderLabel(const std::string& path) {
    std::string name = getFileName(path);
    return name.empty() ? path : name;
}

std::string fitRecentLocation(Renderer& renderer, FontRole role, const std::string& path, int width) {
    std::string location = getParentPath(path);
    if (location.empty() || location == path) return path;
    if (renderer.measureText(role, location) <= width) return location;

    int remaining = width - renderer.measureText(role, "...");
    size_t offset = location.size();
    while (offset > 0) {
        size_t previous = location.find_last_of("/\\", offset - 1);
        if (previous == std::string::npos ||
            renderer.measureTextSpan(role, location.data() + previous, location.size() - previous) > remaining) break;
        offset = previous;
    }
    return offset < location.size() ? "..." + location.substr(offset) : location;
}

int editorLineHeight(const Renderer& renderer) {
    return std::max(14, renderer.fontMetrics(FontRole::Editor).height + 4);
}

size_t nextCodeCell(std::string_view text, size_t& byte) {
    auto c = utf8Next(text.data(), text.size(), byte);
    if (c == '\t') return 4;
    return c == '\r' || c == '\n' ? 0 : 1;
}

class CodeLine {
public:
    using Position = EditorTab::LinePosition;

    CodeLine(EditorTab& tab, size_t line) : doc_(*tab.doc) {
        doc_.getLineByteRange(line, start, endWithEol, end);
        if (length() <= LINE_CHUNK_BYTES) {
            prefix_ = doc_.getTextRange(start, length());
            columns_ = countColumns(prefix_, simpleAscii_);
            return;
        }

        if (tab.lineLayoutVersion != doc_.version()) {
            tab.longLines.clear();
            tab.nextLongLineSlot = 0;
            tab.lineLayoutVersion = doc_.version();
        }
        auto& lines = tab.longLines;
        auto cached = std::find_if(lines.begin(), lines.end(), [&](const EditorTab::LongLine& item) {
            return item.start == start && item.length == length();
        });
        if (cached == lines.end()) {
            // Keep sparse positions for long lines. The document continues to own the text.
            EditorTab::LongLine entry;
            entry.start = start;
            entry.length = length();
            const size_t spacing = std::max(LINE_CHUNK_BYTES, length() / 32);
            size_t nextCheckpoint = spacing;
            for (size_t byte = 0; byte < length();) {
                if (byte >= nextCheckpoint) {
                    entry.checkpoints.push_back({byte, entry.columns});
                    nextCheckpoint = byte + spacing;
                }
                std::string chunk = read(byte, LINE_CHUNK_BYTES);
                bool asciiChunk = true;
                entry.columns += countColumns(chunk, asciiChunk);
                entry.simpleAscii = entry.simpleAscii && asciiChunk;
                byte += chunk.size();
            }
            if (lines.size() < 64) {
                lines.push_back(std::move(entry));
                cached = std::prev(lines.end());
            } else {
                cached = lines.begin() + tab.nextLongLineSlot;
                *cached = std::move(entry);
                tab.nextLongLineSlot = (tab.nextLongLineSlot + 1) % lines.size();
            }
        }
        columns_ = cached->columns;
        simpleAscii_ = cached->simpleAscii;
        checkpoints_ = &cached->checkpoints;
    }

    size_t start = 0, end = 0, endWithEol = 0;
    size_t length() const { return end - start; }
    size_t columns() const { return columns_; }

    std::string read(size_t byte, size_t maxBytes) const {
        if (byte >= length()) return {};
        size_t count = std::min(length() - byte, maxBytes + 1);
        std::string text = prefix_.size() == length() ? prefix_.substr(byte, count) : doc_.getTextRange(start + byte, count);
        if (text.size() > maxBytes) {
            size_t boundary = maxBytes;
            while (boundary > 0 && maxBytes - boundary < 3 && (static_cast<unsigned char>(text[boundary]) & 0xC0) == 0x80) {
                --boundary;
            }
            text.resize(boundary > 0 ? boundary : maxBytes);
        }
        return text;
    }

    Position at(size_t target, bool byColumn, bool nearest = false) const {
        if (target >= (byColumn ? columns_ : length())) return {length(), columns_};
        if (simpleAscii_) return {target, target};
        auto coordinate = [byColumn](Position p) { return byColumn ? p.column : p.byte; };
        Position pos;
        if (checkpoints_) {
            auto it = std::upper_bound(checkpoints_->begin(), checkpoints_->end(), target,
                                       [&](size_t value, Position p) { return value < coordinate(p); });
            if (it != checkpoints_->begin()) pos = *std::prev(it);
        }
        while (coordinate(pos) < target && pos.byte < length()) {
            std::string buffer;
            std::string_view chunk;
            if (prefix_.size() == length()) {
                chunk = std::string_view(prefix_).substr(pos.byte);
            } else {
                buffer = read(pos.byte, LINE_CHUNK_BYTES);
                chunk = buffer;
            }
            for (size_t byte = 0; byte < chunk.size();) {
                size_t next = byte;
                size_t cells = nextCodeCell(chunk, next);
                Position after{pos.byte + next - byte, pos.column + cells};
                if (coordinate(after) > target) {
                    return nearest && target - coordinate(pos) >= coordinate(after) - target ? after : pos;
                }
                pos = after;
                if (coordinate(pos) == target) return pos;
                byte = next;
            }
        }
        return pos;
    }

private:
    static size_t countColumns(const std::string& text, bool& ascii) {
        ascii = std::none_of(text.begin(), text.end(), [](unsigned char c) {
            return c >= 0x80 || c == '\t' || c == '\r';
        });
        if (ascii) return text.size();
        size_t count = 0;
        for (size_t byte = 0; byte < text.size();) count += nextCodeCell(text, byte);
        return count;
    }

    const PieceTreeDocument& doc_;
    std::string prefix_;
    const std::vector<Position>* checkpoints_ = nullptr;
    size_t columns_ = 0;
    bool simpleAscii_ = true;
};

} // namespace

Workbench::Workbench(Platform& platform, Renderer& renderer)
    : platform_(platform),
      renderer_(renderer),
      workspace_(platform),
      terminals_(platform),
      agent_(platform),
      theme_(Theme::darkModern()) {
    loadSettings();
    buildMenus();
    buildCommandRegistry();
}

void Workbench::initialize(const std::vector<std::string>& cliArgs) {
    for (size_t i = 1; i < cliArgs.size(); ++i) {
        if (cliArgs[i].empty() || cliArgs[i][0] == '-') continue;
        const std::string arg = Platform::absolutePath(cliArgs[i]);
        if (Platform::isDirectory(arg)) {
            openWorkspaceFolder(arg);
        } else if (Platform::fileExists(arg)) {
            std::string parent = getParentPath(arg);
            if (!workspace_.hasFolder() && !parent.empty()) {
                openWorkspaceFolder(parent);
            }
            openFileInTab(arg);
        }
    }
    updateWindowTitle();
}

void Workbench::loadSettings() {
    std::string path = joinPath(Platform::getAppConfigDir(), "settings.cfg");
    std::ifstream in(path);
    if (!in) return;
    int tIdx = 0, fontSz = DEFAULT_CODE_FONT_PX, autoSv = 0, mini = 1, leftW = 250, rightW = 350, botH = 220;
    if (in >> tIdx >> fontSz >> autoSv >> mini >> leftW >> rightW >> botH) {
        themeIndex_ = std::clamp(tIdx, 0, 2);
        theme_ = (themeIndex_ == 1) ? Theme::darkClassicPlus() :
                 (themeIndex_ == 2) ? Theme::lightModern() : Theme::darkModern();
        codeFontSize_ = std::clamp(fontSz, 9, 32);
        autoSave_ = (autoSv != 0);
        showMinimap_ = (mini != 0);
        leftSidebarWidth_ = std::clamp(leftW, 160, 600);
        rightAgentWidth_  = std::clamp(rightW, 240, 700);
        bottomPanelHeight_ = std::clamp(botH, 100, 600);
        std::string extraSettings;
        std::getline(in, extraSettings);
        int scale = 100;
        std::sscanf(extraSettings.c_str(), "%d", &scale);
        uiScalePercent_ = std::clamp(scale, UI_SCALE_MIN, UI_SCALE_MAX);
        if (uiScalePercent_ != 100) {
            applyUiScale();
        } else if (codeFontSize_ != DEFAULT_CODE_FONT_PX) {
            platform_.configureEditorFont(codeFontSize_);
            renderer_.refreshEditorFont();
        }
        std::string recent;
        while (recentFolders_.size() < RECENT_FOLDER_LIMIT && in >> std::quoted(recent)) {
            if (!recent.empty()) recentFolders_.push_back(std::move(recent));
        }
    }
}

void Workbench::saveSettings() const {
    std::string path = joinPath(Platform::getAppConfigDir(), "settings.cfg");
    std::ofstream out(path, std::ios::trunc);
    if (!out) return;
    out << themeIndex_ << " " << codeFontSize_ << " " << (autoSave_ ? 1 : 0) << " "
        << (showMinimap_ ? 1 : 0) << " " << leftSidebarWidth_ << " "
        << rightAgentWidth_ << " " << bottomPanelHeight_ << " " << uiScalePercent_ << "\n";
    for (const std::string& folder : recentFolders_) out << std::quoted(folder) << '\n';
}

void Workbench::openWorkspaceFolder(const std::string& path) {
    const std::string full = Platform::absolutePath(path);
    if (!workspace_.openFolder(full)) {
        statusToast_ = "Folder unavailable: " + path;
        return;
    }
    const std::string opened = workspace_.rootPath();
    auto previous = std::find_if(recentFolders_.begin(), recentFolders_.end(), [&](const std::string& folder) {
#ifdef _WIN32
        return toLowerAscii(folder) == toLowerAscii(opened);
#else
        return folder == opened;
#endif
    });
    if (recentFolders_.empty() || previous != recentFolders_.begin()) {
        if (previous != recentFolders_.end()) recentFolders_.erase(previous);
        recentFolders_.insert(recentFolders_.begin(), opened);
        if (recentFolders_.size() > RECENT_FOLDER_LIMIT) recentFolders_.pop_back();
        saveSettings();
    }
    explorerScroll_ = 0;
    explorerExpanded_ = true;
    searchResultsScroll_ = 0;
    showLeftSidebar_ = true;
    activityTab_ = ActivityTab::Explorer;
    focus_ = FocusTarget::Editor;
    statusToast_.clear();
    updateWindowTitle();
}

std::vector<size_t> Workbench::matchingRecentFolders(const std::string& query) const {
    std::vector<size_t> matches;
    std::string term = toLowerAscii(query);
    for (size_t i = 0; i < recentFolders_.size(); ++i) {
        if (term.empty() || toLowerAscii(recentFolders_[i]).find(term) != std::string::npos) matches.push_back(i);
    }
    return matches;
}

void Workbench::setEditorFontSize(int size) {
    size = std::clamp(size, 9, 32);
    if (size == codeFontSize_) return;
    codeFontSize_ = size;
    platform_.configureEditorFont(size);
    renderer_.refreshEditorFont();
    showAutocomplete_ = false;
    saveSettings();
}

void Workbench::applyUiScale() {
    platform_.configureFonts(uiScalePercent_);
    if (codeFontSize_ != DEFAULT_CODE_FONT_PX) platform_.configureEditorFont(codeFontSize_);
    renderer_.setUiScale(uiScalePercent_);
    mouseX_ = renderer_.toLayout(mousePixel_.x);
    mouseY_ = renderer_.toLayout(mousePixel_.y);
}

void Workbench::setUiScalePercent(int percent) {
    percent = std::clamp(percent, UI_SCALE_MIN, UI_SCALE_MAX);
    if (uiScalePercent_ == percent) return;
    uiScalePercent_ = percent;
    applyUiScale();
    dismissTooltip();
    showAutocomplete_ = false;
    saveSettings();
}

void Workbench::updateWindowTitle() {
    std::string title;
    if (workspace_.hasFolder()) {
        title += workspace_.rootName() + " - ";
    }
    title += "Tiny VS";
    if (const EditorTab* t = activeTab()) {
        title += " - " + t->doc->displayName();
        if (t->doc->isDirty()) title += " *";
    }
    platform_.setWindowTitle(title);
}

EditorTab* Workbench::activeTab() {
    return tabInPane(secondaryFocused_ ? 1 : 0);
}

const EditorTab* Workbench::activeTab() const {
    int idx = selectedTabIndex();
    if (idx < 0 || idx >= static_cast<int>(tabs_.size())) return nullptr;
    return tabs_[static_cast<size_t>(idx)].get();
}

EditorTab* Workbench::tabInPane(int pane) {
    int idx = pane == 0 ? activeTabIdx_ : secondaryTabIdx_;
    if (idx < 0 || idx >= static_cast<int>(tabs_.size())) return nullptr;
    return tabs_[static_cast<size_t>(idx)].get();
}

void Workbench::createUntitledTab() {
    auto tab = std::make_unique<EditorTab>();
    tab->doc = std::make_unique<PieceTreeDocument>();
    std::string vname = "Untitled-" + std::to_string(tabs_.size() + 1);
    tab->doc->loadFromString("", vname);
    tab->langProfile = SyntaxHighlighter::detectLanguage("");
    tab->syntax.setLanguage(tab->langProfile.id);
    tabs_.push_back(std::move(tab));
    selectedTabIndex() = static_cast<int>(tabs_.size()) - 1;
    focus_ = FocusTarget::Editor;
    updateWindowTitle();
}

void Workbench::openFileInTab(const std::string& path, int lineJump, int colJump) {
    if (path.empty()) return;

    // Focus existing tab if already open
    for (size_t i = 0; i < tabs_.size(); ++i) {
        if (toLowerAscii(tabs_[i]->doc->filePath()) == toLowerAscii(path)) {
            selectedTabIndex() = static_cast<int>(i);
            if (lineJump >= 0 && tabs_[i]->mode == TabContentMode::Code) {
                size_t off = tabs_[i]->doc->posToOffset(static_cast<size_t>(lineJump), static_cast<size_t>(std::max(0, colJump)));
                tabs_[i]->doc->setSingleCursor(off, false);
                tabs_[i]->views[focusedPaneIndex()].topLine = std::max(0, lineJump - 5);
                ensureCursorVisible(*tabs_[i]);
            }
            focus_ = FocusTarget::Editor;
            updateWindowTitle();
            return;
        }
    }

    auto tab = std::make_unique<EditorTab>();
    tab->doc = std::make_unique<PieceTreeDocument>();

    FileIconKind fkind = Icons::classifyFile(path);
    if (fkind == FileIconKind::Image && Platform::loadImageFile(path, tab->image)) {
        tab->doc->setFilePath(path);
        tab->mode = TabContentMode::ImagePreview;
        tab->langProfile = {LangId::PlainText, "Image", "", "", ""};
    } else {
        if (!tab->doc->loadFromFile(path)) {
            statusToast_ = "Could not open file: " + getFileName(path);
            return;
        }
        tab->langProfile = SyntaxHighlighter::detectLanguage(path);
        tab->syntax.setLanguage(tab->langProfile.id);
        tab->mode = TabContentMode::Code;
        if (lineJump >= 0) {
            size_t off = tab->doc->posToOffset(static_cast<size_t>(lineJump), static_cast<size_t>(std::max(0, colJump)));
            tab->doc->setSingleCursor(off, false);
            tab->views[focusedPaneIndex()].topLine = std::max(0, lineJump - 5);
            ensureCursorVisible(*tab);
        }
    }

    tabs_.push_back(std::move(tab));
    selectedTabIndex() = static_cast<int>(tabs_.size()) - 1;
    if (secondaryTabIdx_ < 0 && tabs_.size() >= 2) secondaryTabIdx_ = 0;

    if (navHistory_.empty() || navHistory_.back() != path) {
        navHistory_.push_back(path);
        navHistoryPos_ = static_cast<int>(navHistory_.size()) - 1;
    }
    focus_ = FocusTarget::Editor;
    updateWindowTitle();
}

void Workbench::closeTab(int idx) {
    if (idx < 0 || idx >= static_cast<int>(tabs_.size())) return;
    if (!tabs_[static_cast<size_t>(idx)]->doc->filePath().empty()) {
        closedTabPaths_.push_back(tabs_[static_cast<size_t>(idx)]->doc->filePath());
    }
    tabs_.erase(tabs_.begin() + idx);
    if (tabs_.empty()) {
        activeTabIdx_ = -1;
        secondaryTabIdx_ = -1;
        splitEditorRight_ = false;
        secondaryFocused_ = false;
    } else {
        const int last = static_cast<int>(tabs_.size()) - 1;
        if (activeTabIdx_ >= idx) activeTabIdx_ = std::min(last, activeTabIdx_ - (activeTabIdx_ > idx));
        if (secondaryTabIdx_ >= idx) secondaryTabIdx_ = std::min(last, secondaryTabIdx_ - (secondaryTabIdx_ > idx));
    }
    updateWindowTitle();
}

// ============================================================================
// VS Code Menus & Command Registry (Matches Reference Screenshots 5, 6, 7, 9)
// ============================================================================

void Workbench::buildMenus() {
    menus_.clear();

    TopMenu fileMenu{"File", {}, {
        {"New Text File",        "Ctrl+N",       "file.newText", false, false},
        {"New File in Folder...","Ctrl+Alt+N",   "file.newInWorkspace", true, false},
        {"Open File...",         "Ctrl+O",       "file.open", false, false},
        {"Open Folder...",       "Ctrl+K Ctrl+O","file.openFolder", false, false},
        {"Open Recent Folder...","Ctrl+Shift+O","file.openRecentFolder", true, false},
        {"Save",                 "Ctrl+S",       "file.save", false, false},
        {"Save As...",           "Ctrl+Shift+S", "file.saveAs", false, false},
        {"Save All",             "Ctrl+K S",     "file.saveAll", true, false},
        {"Auto Save",            "",             "file.toggleAutoSave", true, autoSave_},
        {"Revert File",          "",             "file.revert", false, false},
        {"Close Editor",         "Ctrl+W",       "file.closeEditor", false, false},
        {"Close Folder",         "Ctrl+K F",     "file.closeFolder", true, false},
        {"Exit",                 "Alt+F4",       "app.exit", false, false}
    }};

    TopMenu editMenu{"Edit", {}, {
        {"Undo",                    "Ctrl+Z",       "edit.undo", false, false},
        {"Redo",                    "Ctrl+Y",       "edit.redo", true, false},
        {"Cut",                     "Ctrl+X",       "edit.cut", false, false},
        {"Copy",                    "Ctrl+C",       "edit.copy", false, false},
        {"Paste",                   "Ctrl+V",       "edit.paste", true, false},
        {"Find",                    "Ctrl+F",       "edit.find", false, false},
        {"Replace",                 "Ctrl+H",       "edit.replace", true, false},
        {"Find in Files",           "Ctrl+Shift+F", "view.search", false, false},
        {"Replace in Files",        "Ctrl+Shift+H", "view.search", true, false},
        {"Toggle Line Comment",     "Ctrl+/",       "edit.lineComment", false, false},
        {"Toggle Block Comment",    "Shift+Alt+A",  "edit.blockComment", false, false},
        {"Emmet: Expand Abbreviation","Tab",        "edit.emmet", false, false}
    }};

    TopMenu selMenu{"Selection", {}, {
        {"Select All",              "Ctrl+A",            "sel.all", false, false},
        {"Expand Selection",        "Shift+Alt+Right",   "sel.expand", false, false},
        {"Shrink Selection",        "Shift+Alt+Left",    "sel.shrink", true, false},
        {"Copy Line Up",            "Shift+Alt+Up",      "sel.copyLineUp", false, false},
        {"Copy Line Down",          "Shift+Alt+Down",    "sel.copyLineDown", false, false},
        {"Move Line Up",            "Alt+Up",            "sel.moveLineUp", false, false},
        {"Move Line Down",          "Alt+Down",          "sel.moveLineDown", false, false},
        {"Duplicate Selection",     "",                  "sel.duplicate", true, false},
        {"Add Cursor Above",        "Ctrl+Alt+Up",       "sel.cursorAbove", false, false},
        {"Add Cursor Below",        "Ctrl+Alt+Down",      "sel.cursorBelow", false, false},
        {"Add Cursors to Line Ends","Shift+Alt+I",       "sel.lineEnds", false, false},
        {"Add Next Occurrence",     "Ctrl+D",            "sel.nextOccurrence", false, false},
        {"Select All Occurrences",  "Ctrl+Shift+L",      "sel.allOccurrences", false, false}
    }};

    TopMenu viewMenu{"View", {}, {
        {"Tiny VS Size",             "",             "", true, false},
        {"Command Palette...",      "Ctrl+Shift+P", "view.commandPalette", true, false},
        {"Explorer",                "Ctrl+Shift+E", "view.explorer", false, false},
        {"Search",                  "Ctrl+Shift+F", "view.search", false, false},
        {"Source Control",          "Ctrl+Shift+G", "view.scm", false, false},
        {"Extensions & Themes",     "Ctrl+Shift+X", "view.extensions", true, false},
        {"Toggle Primary Side Bar", "Ctrl+B",       "view.toggleLeftSidebar", false, showLeftSidebar_},
        {"Toggle Panel",            "Ctrl+J",       "view.togglePanel", false, showBottomPanel_},
        {"Toggle AI Agent Bar",     "Ctrl+Alt+B",   "view.toggleAgent", false, showRightAgent_},
        {"Split Editor Right",      "Ctrl+\\",      "view.splitEditor", false, splitEditorRight_},
        {"Toggle Markdown Preview", "Ctrl+Shift+V", "view.markdownPreview", false, false},
        {"Toggle Minimap",          "",             "view.toggleMinimap", true, showMinimap_},
        {"Increase Editor Font",    "Ctrl++",       "view.zoomIn", false, false},
        {"Decrease Editor Font",    "Ctrl+-",       "view.zoomOut", false, false},
        {"Reset Editor Font",       "Ctrl+0",       "view.zoomReset", true, false},
        {"Switch Color Theme",      "",             "theme.cycle", false, false}
    }};

    TopMenu goMenu{"Go", {}, {
        {"Back",             "Alt+Left",     "go.back", false, false},
        {"Forward",          "Alt+Right",    "go.forward", true, false},
        {"Go to File...",    "Ctrl+P",       "go.quickOpen", false, false},
        {"Go to Line/Column...","Ctrl+G",    "go.line", true, false},
        {"Next Problem",     "F8",           "go.nextProblem", false, false}
    }};

    TopMenu runMenu{"Run", {}, {
        {"Run Active File",  "F5",           "run.activeFile", false, false},
        {"Run Without Debug","Ctrl+F5",      "run.activeFile", true, false},
        {"Run Build Task...", "Ctrl+Shift+B","run.buildTask", false, false}
    }};

    TopMenu termMenu{"Terminal", {}, {
        {"New Terminal",     "Ctrl+Shift+`", "term.new", false, false},
        {"New CMD Terminal", "",             "term.newCmd", false, false},
        {"Split Terminal",   "Ctrl+Shift+5", "term.split", true, false},
        {"Run Build Task...","Ctrl+Shift+B", "run.buildTask", false, false},
        {"Run Active File",  "F5",           "run.activeFile", true, false},
        {"Clear Terminal",   "",             "term.clear", false, false}
    }};

    TopMenu helpMenu{"Help", {}, {
        {"Show All Commands","Ctrl+Shift+P", "view.commandPalette", false, false},
        {"Configure AI Key...","",           "agent.setKey", true, false},
        {"About Tiny VS (Open Source MIT)", "", "help.about", false, false}
    }};

    menus_ = {fileMenu, editMenu, selMenu, viewMenu, goMenu, runMenu, termMenu, helpMenu};
}

void Workbench::buildCommandRegistry() {
    commands_.clear();
    for (const TopMenu& m : menus_) {
        for (const MenuEntry& e : m.items) {
            if (e.commandId.empty()) continue;
            commands_.push_back(CommandItem{e.commandId, m.title + ": " + e.label, e.shortcut});
        }
    }
    commands_.push_back({"theme.loadJson", "Preferences: Load VS Code Theme JSON File...", ""});
    commands_.push_back({"agent.setModel", "AI Agent: Set Custom Model Name...", ""});
    commands_.push_back({"file.reopenClosed", "View: Reopen Closed Editor", "Ctrl+Shift+T"});
    commands_.push_back({"file.newFolder", "Explorer: New Folder in Workspace...", ""});
    commands_.push_back({"view.increaseUiSize", "View: Increase Tiny VS Size", ""});
    commands_.push_back({"view.decreaseUiSize", "View: Decrease Tiny VS Size", ""});
    commands_.push_back({"view.resetUiSize", "View: Reset Tiny VS Size", ""});
}

void Workbench::executeCommand(const std::string& cmdId) {
    openMenuIdx_ = -1;
    EditorTab* tab = activeTab();

    if (cmdId == "file.newText") {
        createUntitledTab();
    } else if (cmdId == "file.newInWorkspace") {
        paletteMode_ = PaletteMode::NewFilePrompt;
        paletteInput_.clear();
        focus_ = FocusTarget::PaletteInput;
    } else if (cmdId == "file.newFolder") {
        paletteMode_ = PaletteMode::NewFolderPrompt;
        paletteInput_.clear();
        focus_ = FocusTarget::PaletteInput;
    } else if (cmdId == "file.open") {
        std::string p = platform_.openFileDialog(workspace_.hasFolder() ? workspace_.rootPath() : "");
        if (!p.empty()) openFileInTab(p);
    } else if (cmdId == "file.openFolder") {
#ifdef _WIN32
        std::string f = platform_.openFolderDialog(workspace_.rootPath());
        if (!f.empty()) openWorkspaceFolder(f);
#else
        paletteMode_ = PaletteMode::OpenFolderPrompt;
        paletteInput_.clear();
        focus_ = FocusTarget::PaletteInput;
#endif
    } else if (cmdId == "file.openRecentFolder") {
        paletteMode_ = PaletteMode::RecentFolders;
        paletteInput_.clear();
        paletteSelected_ = 0;
        focus_ = FocusTarget::PaletteInput;
    } else if (cmdId == "file.save" && tab) {
        if (tab->doc->filePath().empty()) {
            std::string p = platform_.saveFileDialog(joinPath(workspace_.rootPath(), tab->doc->displayName()));
            if (!p.empty()) {
                tab->doc->saveToFile(p);
                tab->langProfile = SyntaxHighlighter::detectLanguage(p);
                tab->syntax.setLanguage(tab->langProfile.id);
                workspace_.refreshTree();
            }
        } else {
            tab->doc->saveToFile();
        }
        if (!tab->doc->filePath().empty()) {
            workspace_.recordTimelineSnapshot(tab->doc->filePath(), tab->doc->getTextRange(0, std::min<size_t>(tab->doc->totalBytes(), 512 * 1024)));
            statusToast_ = "Saved " + tab->doc->displayName();
        }
        updateWindowTitle();
    } else if (cmdId == "file.saveAs" && tab) {
        std::string p = platform_.saveFileDialog(tab->doc->filePath().empty() ? tab->doc->displayName() : tab->doc->filePath());
        if (!p.empty()) {
            tab->doc->saveToFile(p);
            tab->langProfile = SyntaxHighlighter::detectLanguage(p);
            tab->syntax.setLanguage(tab->langProfile.id);
            workspace_.refreshTree();
            updateWindowTitle();
        }
    } else if (cmdId == "file.saveAll") {
        for (auto& t : tabs_) {
            if (!t->doc->filePath().empty() && t->doc->isDirty()) {
                t->doc->saveToFile();
            }
        }
        statusToast_ = "Saved all modified files";
        updateWindowTitle();
    } else if (cmdId == "file.toggleAutoSave") {
        autoSave_ = !autoSave_;
        buildMenus();
        saveSettings();
        statusToast_ = autoSave_ ? "Auto Save: ON" : "Auto Save: OFF";
    } else if (cmdId == "file.revert" && tab && !tab->doc->filePath().empty()) {
        tab->doc->loadFromFile(tab->doc->filePath());
        tab->longLines.clear();
        tab->nextLongLineSlot = 0;
        for (auto& view : tab->views) view.measuredVersion = 0;
        updateWindowTitle();
    } else if (cmdId == "file.closeEditor") {
        closeTab(selectedTabIndex());
    } else if (cmdId == "file.reopenClosed") {
        if (!closedTabPaths_.empty()) {
            std::string p = closedTabPaths_.back();
            closedTabPaths_.pop_back();
            openFileInTab(p);
        }
    } else if (cmdId == "file.closeFolder") {
        workspace_.closeFolder();
        updateWindowTitle();
    } else if (cmdId == "app.exit") {
        quitRequested_ = true;
    } else if (cmdId == "edit.undo" && tab) {
        tab->doc->undo();
    } else if (cmdId == "edit.redo" && tab) {
        tab->doc->redo();
    } else if (cmdId == "edit.cut" && tab) {
        platform_.setClipboardText(tab->doc->cutSelectionOrLine());
    } else if (cmdId == "edit.copy" && tab) {
        bool fl = false;
        platform_.setClipboardText(tab->doc->getCopyText(fl));
    } else if (cmdId == "edit.paste" && tab) {
        tab->doc->pasteText(platform_.getClipboardText());
    } else if (cmdId == "edit.find") {
        showFindBar_ = true;
        showReplaceRow_ = false;
        focus_ = FocusTarget::FindInput;
    } else if (cmdId == "edit.replace") {
        showFindBar_ = true;
        showReplaceRow_ = true;
        focus_ = FocusTarget::FindInput;
    } else if (cmdId == "edit.lineComment" && tab) {
        tab->doc->toggleLineComment(tab->langProfile.lineComment);
    } else if (cmdId == "edit.blockComment" && tab) {
        tab->doc->toggleBlockComment(tab->langProfile.blockCommentOpen, tab->langProfile.blockCommentClose);
    } else if (cmdId == "edit.emmet" && tab) {
        tab->doc->indentOrEmmet(false, tab->langProfile.name);
    } else if (cmdId == "sel.all" && tab) {
        tab->doc->selectAll();
    } else if (cmdId == "sel.expand" && tab) {
        tab->doc->expandSelection();
    } else if (cmdId == "sel.shrink" && tab) {
        tab->doc->shrinkSelection();
    } else if (cmdId == "sel.copyLineUp" && tab) {
        tab->doc->copyLinesVertical(-1);
    } else if (cmdId == "sel.copyLineDown" && tab) {
        tab->doc->copyLinesVertical(1);
    } else if (cmdId == "sel.moveLineUp" && tab) {
        tab->doc->moveLinesVertical(-1);
    } else if (cmdId == "sel.moveLineDown" && tab) {
        tab->doc->moveLinesVertical(1);
    } else if (cmdId == "sel.duplicate" && tab) {
        tab->doc->duplicateSelection();
    } else if (cmdId == "sel.cursorAbove" && tab) {
        tab->doc->addCursorVertical(-1);
    } else if (cmdId == "sel.cursorBelow" && tab) {
        tab->doc->addCursorVertical(1);
    } else if (cmdId == "sel.lineEnds" && tab) {
        tab->doc->addCursorsToLineEnds();
    } else if (cmdId == "sel.nextOccurrence" && tab) {
        tab->doc->addNextOccurrence();
    } else if (cmdId == "sel.allOccurrences" && tab) {
        tab->doc->selectAllOccurrences();
    } else if (cmdId == "view.commandPalette") {
        paletteMode_ = PaletteMode::Commands;
        paletteInput_.clear();
        paletteSelected_ = 0;
        focus_ = FocusTarget::PaletteInput;
    } else if (cmdId == "go.quickOpen") {
        paletteMode_ = PaletteMode::QuickOpenFiles;
        paletteInput_.clear();
        paletteSelected_ = 0;
        focus_ = FocusTarget::PaletteInput;
    } else if (cmdId == "go.line") {
        paletteMode_ = PaletteMode::GoToLine;
        paletteInput_.clear();
        focus_ = FocusTarget::PaletteInput;
    } else if (cmdId == "view.explorer") {
        showLeftSidebar_ = true;
        activityTab_ = ActivityTab::Explorer;
    } else if (cmdId == "view.search") {
        showLeftSidebar_ = true;
        activityTab_ = ActivityTab::Search;
        focus_ = FocusTarget::SidebarSearchInput;
    } else if (cmdId == "view.scm") {
        showLeftSidebar_ = true;
        activityTab_ = ActivityTab::SourceControl;
    } else if (cmdId == "view.extensions") {
        showLeftSidebar_ = true;
        activityTab_ = ActivityTab::Extensions;
    } else if (cmdId == "view.toggleLeftSidebar") {
        showLeftSidebar_ = !showLeftSidebar_;
        buildMenus();
    } else if (cmdId == "view.togglePanel") {
        showBottomPanel_ = !showBottomPanel_;
        if (showBottomPanel_ && terminals_.count() == 0) {
            terminals_.createTerminal("", workspace_.rootPath());
        }
        if (!showBottomPanel_ && focus_ == FocusTarget::Terminal) focus_ = FocusTarget::Editor;
        buildMenus();
    } else if (cmdId == "view.toggleAgent") {
        showRightAgent_ = !showRightAgent_;
        if (!showRightAgent_ && focus_ == FocusTarget::AgentInput) focus_ = FocusTarget::Editor;
        buildMenus();
    } else if (cmdId == "view.splitEditor") {
        splitEditorRight_ = !splitEditorRight_ && !tabs_.empty();
        if (splitEditorRight_ && secondaryTabIdx_ < 0) {
            secondaryTabIdx_ = activeTabIdx_;
            if (tab) tab->views[1] = tab->views[0];
        } else if (!splitEditorRight_ && secondaryFocused_) {
            std::swap(activeTabIdx_, secondaryTabIdx_);
            if (tab) tab->views[0] = tab->views[1];
        }
        secondaryFocused_ = false;
        buildMenus();
    } else if (cmdId == "view.markdownPreview" && tab && tab->langProfile.id == LangId::Markdown) {
        tab->mode = (tab->mode == TabContentMode::MarkdownPreview) ? TabContentMode::Code : TabContentMode::MarkdownPreview;
    } else if (cmdId == "view.toggleMinimap") {
        showMinimap_ = !showMinimap_;
        buildMenus();
        saveSettings();
    } else if (cmdId == "view.zoomIn") {
        setEditorFontSize(codeFontSize_ + 1);
    } else if (cmdId == "view.zoomOut") {
        setEditorFontSize(codeFontSize_ - 1);
    } else if (cmdId == "view.zoomReset") {
        setEditorFontSize(DEFAULT_CODE_FONT_PX);
    } else if (cmdId == "view.increaseUiSize") {
        setUiScalePercent(uiScalePercent_ + UI_SCALE_STEP);
    } else if (cmdId == "view.decreaseUiSize") {
        setUiScalePercent(uiScalePercent_ - UI_SCALE_STEP);
    } else if (cmdId == "view.resetUiSize") {
        setUiScalePercent(100);
    } else if (cmdId == "theme.cycle") {
        themeIndex_ = (themeIndex_ + 1) % 3;
        theme_ = (themeIndex_ == 1) ? Theme::darkClassicPlus() :
                 (themeIndex_ == 2) ? Theme::lightModern() : Theme::darkModern();
        renderer_.invalidateAll();
        saveSettings();
        statusToast_ = "Theme: " + theme_.name;
    } else if (cmdId == "theme.loadJson") {
        std::string p = platform_.openFileDialog("");
        Theme loaded;
        if (!p.empty() && AgentPanel::loadVsCodeThemeJson(p, loaded)) {
            theme_ = loaded;
            renderer_.invalidateAll();
            statusToast_ = "Loaded Theme: " + loaded.name;
        }
    } else if (cmdId == "go.back") {
        if (navHistoryPos_ > 0) {
            --navHistoryPos_;
            openFileInTab(navHistory_[static_cast<size_t>(navHistoryPos_)]);
        }
    } else if (cmdId == "go.forward") {
        if (navHistoryPos_ + 1 < static_cast<int>(navHistory_.size())) {
            ++navHistoryPos_;
            openFileInTab(navHistory_[static_cast<size_t>(navHistoryPos_)]);
        }
    } else if (cmdId == "go.nextProblem") {
        if (!terminals_.diagnostics().empty()) {
            const auto& d = terminals_.diagnostics().front();
            openFileInTab(d.filePath, static_cast<int>(d.line), static_cast<int>(d.col));
        }
    } else if (cmdId == "run.activeFile") {
        if (tab) {
            if (tab->doc->isDirty() && !tab->doc->filePath().empty()) tab->doc->saveToFile();
            showBottomPanel_ = true;
            bottomTab_ = BottomPanelTab::Terminal;
            terminals_.runActiveFile(tab->doc->filePath(), workspace_.rootPath());
        }
    } else if (cmdId == "run.buildTask") {
        showBottomPanel_ = true;
        bottomTab_ = BottomPanelTab::Terminal;
        terminals_.runBuildTask(workspace_.rootPath());
    } else if (cmdId == "term.new") {
        showBottomPanel_ = true;
        bottomTab_ = BottomPanelTab::Terminal;
        terminals_.createTerminal("", workspace_.rootPath());
        focus_ = FocusTarget::Terminal;
    } else if (cmdId == "term.newCmd") {
        showBottomPanel_ = true;
        bottomTab_ = BottomPanelTab::Terminal;
        terminals_.createTerminal("cmd", workspace_.rootPath());
        focus_ = FocusTarget::Terminal;
    } else if (cmdId == "term.split") {
        showBottomPanel_ = true;
        bottomTab_ = BottomPanelTab::Terminal;
        terminals_.toggleSplit(workspace_.rootPath());
    } else if (cmdId == "term.clear") {
        if (auto* s = terminals_.activeSession()) s->clearScreen();
    } else if (cmdId == "agent.setKey") {
        paletteMode_ = PaletteMode::ApiKeyPrompt;
        paletteInput_ = agent_.apiKey();
        focus_ = FocusTarget::PaletteInput;
    } else if (cmdId == "agent.setModel") {
        paletteMode_ = PaletteMode::ModelNamePrompt;
        paletteInput_ = agent_.modelName();
        focus_ = FocusTarget::PaletteInput;
    } else if (cmdId == "help.about") {
        statusToast_ = "Tiny VS v1.0.0 (MIT Open Source) - Ultra-Lightweight Native C++ IDE";
    }
}

// ============================================================================
// Layout & Hit-Testing (Aero Snap + Frameless Title Bar)
// ============================================================================

void Workbench::computeLayout(int w, int h) {
    float dpi = platform_.dpiScale();
    int titleH  = static_cast<int>(std::round(32 * dpi));
    int statusH = static_cast<int>(std::round(22 * dpi));
    int actW    = static_cast<int>(std::round(48 * dpi));

    rTitleBar_  = Rect(0, 0, w, titleH);
    rStatusBar_ = Rect(0, h - statusH, w, statusH);

    int winBtnW = static_cast<int>(std::round(46 * dpi));
    rCloseBtn_ = Rect(w - winBtnW, 0, winBtnW, titleH);
    rMaxBtn_   = Rect(w - winBtnW * 2, 0, winBtnW, titleH);
    rMinBtn_   = Rect(w - winBtnW * 3, 0, winBtnW, titleH);

    int icoBtn = static_cast<int>(std::round(26 * dpi));
    int rx = rMinBtn_.x - 8 - icoBtn;
    rGearBtn_        = Rect(rx, (titleH - icoBtn) / 2, icoBtn, icoBtn); rx -= (icoBtn + 4);
    rToggleRightBtn_ = Rect(rx, (titleH - icoBtn) / 2, icoBtn, icoBtn); rx -= (icoBtn + 2);
    rTogglePanelBtn_ = Rect(rx, (titleH - icoBtn) / 2, icoBtn, icoBtn); rx -= (icoBtn + 2);
    rToggleLeftBtn_  = Rect(rx, (titleH - icoBtn) / 2, icoBtn, icoBtn);

    // Position top menu headers
    int mx = static_cast<int>(std::round(36 * dpi));
    for (TopMenu& m : menus_) {
        int mw = renderer_.measureText(FontRole::UI, m.title) + static_cast<int>(std::round(16 * dpi));
        m.headerRect = mx + mw <= rMinBtn_.x - 6 ? Rect(mx, 0, mw, titleH) : Rect{};
        if (!m.headerRect.isEmpty()) mx += mw;
    }
    for (Rect* button : {&rToggleLeftBtn_, &rTogglePanelBtn_, &rToggleRightBtn_, &rGearBtn_}) {
        if (button->x < mx + 6) *button = {};
    }

    int bodyY = titleH;
    int bodyH = std::max(0, h - titleH - statusH);
    rActivityBar_ = Rect(0, bodyY, actW, bodyH);

    int curX = actW;
    int remW = std::max(0, w - actW);

    if (showLeftSidebar_) {
        int lw = std::min(leftSidebarWidth_, remW / 2);
        rLeftSidebar_ = Rect(curX, bodyY, lw, bodyH);
        curX += lw;
        remW -= lw;
    } else {
        rLeftSidebar_ = Rect(0, 0, 0, 0);
    }

    if (showRightAgent_) {
        int rw = std::min(rightAgentWidth_, remW / 2);
        rRightAgent_ = Rect(curX + remW - rw, bodyY, rw, bodyH);
        remW -= rw;
    } else {
        rRightAgent_ = Rect(0, 0, 0, 0);
    }

    if (showBottomPanel_) {
        int ph = bottomPanelMaximized_ ? std::max(0, bodyH - 36) : std::min(bottomPanelHeight_, bodyH * 6 / 10);
        rEditorArea_  = Rect(curX, bodyY, remW, std::max(0, bodyH - ph));
        rBottomPanel_ = Rect(curX, bodyY + rEditorArea_.h, remW, ph);
    } else {
        rEditorArea_  = Rect(curX, bodyY, remW, bodyH);
        rBottomPanel_ = Rect(0, 0, 0, 0);
    }
}

HitTestZone Workbench::hitTestTitleBar(int x, int y) const {
    x = renderer_.toLayout(x);
    y = renderer_.toLayout(y);
    int w = renderer_.width();
    int h = renderer_.height();
    const int border = std::max(3, renderer_.toLayout(5) + 1);
    if (!platform_.isMaximized()) {
        bool left   = x < border;
        bool right  = x >= w - border;
        bool top    = y < border;
        bool bottom = y >= h - border;
        if (top && left)     return HitTestZone::ResizeTopLeft;
        if (top && right)    return HitTestZone::ResizeTopRight;
        if (bottom && left)  return HitTestZone::ResizeBottomLeft;
        if (bottom && right) return HitTestZone::ResizeBottomRight;
        if (left)   return HitTestZone::ResizeLeft;
        if (right)  return HitTestZone::ResizeRight;
        if (top)    return HitTestZone::ResizeTop;
        if (bottom) return HitTestZone::ResizeBottom;
    }

    if (rMaxBtn_.contains(x, y)) return HitTestZone::MaxButton;
    if (rMinBtn_.contains(x, y) || rCloseBtn_.contains(x, y) ||
        rToggleLeftBtn_.contains(x, y) || rTogglePanelBtn_.contains(x, y) ||
        rToggleRightBtn_.contains(x, y) || rGearBtn_.contains(x, y)) {
        return HitTestZone::Client;
    }
    for (const TopMenu& m : menus_) {
        if (m.headerRect.contains(x, y)) return HitTestZone::Client;
    }
    if (rTitleBar_.contains(x, y) && x > 32) {
        return HitTestZone::TitleBarCaption;
    }
    return HitTestZone::Client;
}

bool Workbench::needsCursorBlinkTimer() const {
    return platform_.isFocused() && focus_ == FocusTarget::Editor &&
           paletteMode_ == PaletteMode::Closed && openMenuIdx_ < 0 && visibleEditorCaret_;
}

void Workbench::tickCursorBlink() {
    cursorBlinkOn_ = !cursorBlinkOn_;
}

int Workbench::tooltipWaitMs() const {
    if (tooltipDueMs_ == 0) return -1;
    uint64_t now = Platform::monotonicMillis();
    return now < tooltipDueMs_ ? static_cast<int>(tooltipDueMs_ - now) : 0;
}

void Workbench::dismissTooltip() {
    activeTooltip_.target = {};
    tooltipDueMs_ = 0;
    tooltipSuppressed_ = true;
}

void Workbench::hoverInfo(const Rect& area, std::string_view label, std::string_view shortcut) {
    if (tooltipSuppressed_ || activeDrag_ != DragSplitter::None || !area.contains(mouseX_, mouseY_)) return;
    Rect visible = area.intersect(renderer_.currentClip());
    if (!visible.contains(mouseX_, mouseY_)) return;
    hoverCandidate_.target = visible;
    hoverCandidate_.label = label;
    hoverCandidate_.shortcut = shortcut;
}

void Workbench::renderTooltip() {
    const Tooltip& candidate = hoverCandidate_;
    if (candidate.target.isEmpty()) {
        activeTooltip_.target = {};
        tooltipDueMs_ = 0;
        return;
    }
    uint64_t now = Platform::monotonicMillis();
    if (activeTooltip_.target.isEmpty() || activeTooltip_.target.x != candidate.target.x ||
        activeTooltip_.target.y != candidate.target.y || activeTooltip_.label != candidate.label ||
        activeTooltip_.shortcut != candidate.shortcut) {
        activeTooltip_ = candidate;
        tooltipDueMs_ = now + TOOLTIP_DELAY_MS;
    }
    if (now < tooltipDueMs_) return;
    tooltipDueMs_ = 0;

    constexpr int pad = 9;
    int maxWidth = renderer_.width() - 12;
    int height = renderer_.fontMetrics(FontRole::UI).height + 10;
    if (maxWidth < 60 || renderer_.height() < height + 12) return;
    int shortcutWidth = renderer_.measureText(FontRole::UI, candidate.shortcut);
    if (shortcutWidth > maxWidth / 2) shortcutWidth = 0;
    int shortcutSpace = shortcutWidth ? shortcutWidth + 12 : 0;
    int width = std::min(maxWidth, renderer_.measureText(FontRole::UI, candidate.label) + pad * 2 + shortcutSpace);
    int x = std::clamp(mouseX_ + 12, 6, renderer_.width() - width - 6);
    int y = candidate.target.bottom() + 6;
    if (y + height > renderer_.height() - 6) y = candidate.target.y - height - 6;
    y = std::clamp(y, 6, renderer_.height() - height - 6);
    renderer_.drawRoundedRect(Rect(x, y, width, height), 4, theme_.menuBg, theme_.menuBorder);
    renderer_.drawTextClipped(FontRole::UI, candidate.label, Rect(x + pad, y, width - pad * 2 - shortcutSpace, height), theme_.textBright);
    if (shortcutWidth) {
        renderer_.drawTextClipped(FontRole::UI, candidate.shortcut, Rect(x + width - pad - shortcutWidth, y, shortcutWidth, height), theme_.textMuted);
    }
}

// ============================================================================
// Rendering Pipeline
// ============================================================================

void Workbench::render(int width, int height) {
    if (width <= 0 || height <= 0) {
        dismissTooltip();
        return;
    }
    terminals_.pollDiagnostics();
    renderer_.resize(width, height);
    computeLayout(renderer_.width(), renderer_.height());

    uint64_t now = Platform::monotonicMillis();
    if (cachedRamBytes_ == 0 || now - lastRamPollMs_ > 2500) {
        cachedRamBytes_ = Platform::processRamBytes();
        lastRamPollMs_ = now;
    }

    renderer_.beginFrame(theme_.editorBg);
    hoverCandidate_.target = {};

    renderTitleBar();
    renderActivityBar();
    if (showLeftSidebar_) renderPrimarySidebar();
    renderEditorArea();
    if (showBottomPanel_) renderBottomPanel();
    if (showRightAgent_) renderAgentSidebar();
    renderStatusBar();

    if (showAutocomplete_ && focus_ == FocusTarget::Editor) renderAutocompletePopup();
    if (paletteMode_ != PaletteMode::Closed) {
        hoverCandidate_.target = {};
        renderCommandPalette();
    }
    if (openMenuIdx_ >= 0) {
        hoverCandidate_.target = {};
        renderOpenDropdownMenu();
    }
    renderTooltip();

    renderer_.endFrame();
}

void Workbench::renderTitleBar() {
    renderer_.drawRect(rTitleBar_, theme_.titleBarBg);
    renderer_.drawLine(0, rTitleBar_.bottom() - 1, rTitleBar_.w, rTitleBar_.bottom() - 1, theme_.border);

    // Signature Tiny VS Logo in top-left corner!
    int logoSz = std::max(18, rTitleBar_.h - 10);
    renderer_.drawAppLogo(8, (rTitleBar_.h - logoSz) / 2, logoSz);
    hoverInfo(Rect(8, (rTitleBar_.h - logoSz) / 2, logoSz, logoSz), "Tiny VS");

    // Top Menu Bar
    for (size_t i = 0; i < menus_.size(); ++i) {
        const Rect& hr = menus_[i].headerRect;
        if (hr.isEmpty()) continue;
        bool hov = hr.contains(mouseX_, mouseY_) || openMenuIdx_ == static_cast<int>(i);
        if (hov) {
            renderer_.drawRoundedRect(hr.inset(3), 4, theme_.hoverBg);
        }
        int tw = renderer_.measureText(FontRole::UI, menus_[i].title);
        int ty = hr.y + (hr.h - renderer_.fontMetrics(FontRole::UI).height) / 2;
        renderer_.drawText(FontRole::UI, menus_[i].title, hr.x + (hr.w - tw) / 2, ty, theme_.textPrimary);
    }

    // Centered Title String
    std::string centerTitle = workspace_.hasFolder() ? workspace_.rootName() : "Tiny VS";
    if (const EditorTab* t = activeTab()) centerTitle = t->doc->displayName() + "  ·  " + centerTitle;
    int menuRight = 40;
    for (const TopMenu& menu : menus_) menuRight = std::max(menuRight, menu.headerRect.right() + 12);
    int rightBoundary = rMinBtn_.x;
    for (const Rect* button : {&rToggleLeftBtn_, &rTogglePanelBtn_, &rToggleRightBtn_, &rGearBtn_}) {
        if (!button->isEmpty()) rightBoundary = std::min(rightBoundary, button->x);
    }
    int maxCenterW = rightBoundary - menuRight - 12;
    if (maxCenterW > 80) {
        int tw = renderer_.measureText(FontRole::UI, centerTitle);
        int tx = std::clamp((rTitleBar_.w - std::min(tw, maxCenterW)) / 2, menuRight,
                            rightBoundary - 12 - std::min(tw, maxCenterW));
        renderer_.drawTextClipped(FontRole::UI, centerTitle, Rect(tx, 0, rightBoundary - 12 - tx, rTitleBar_.h), theme_.textMuted);
    }

    // Right Layout Toggle Icons & Gear
    auto drawToggle = [&](const Rect& r, UiIcon ic, bool active, const char* label, const char* shortcut) {
        if (r.isEmpty()) return;
        if (r.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(r, 4, theme_.hoverBg);
        Icons::drawUiIcon(renderer_, ic, r.x + 4, r.y + 4, r.w - 8, active ? theme_.textPrimary : theme_.textMuted, active);
        hoverInfo(r, label, shortcut);
    };
    drawToggle(rToggleLeftBtn_, UiIcon::LayoutSidebarLeft, showLeftSidebar_,
               showLeftSidebar_ ? "Hide the primary sidebar" : "Show the primary sidebar", "Ctrl+B");
    drawToggle(rTogglePanelBtn_, UiIcon::LayoutPanelBottom, showBottomPanel_,
               showBottomPanel_ ? "Hide the bottom panel" : "Show the bottom panel", "Ctrl+J");
    drawToggle(rToggleRightBtn_, UiIcon::LayoutSidebarRight, showRightAgent_,
               showRightAgent_ ? "Hide the AI Agent" : "Show the AI Agent", "Ctrl+Alt+B");
    drawToggle(rGearBtn_, UiIcon::SettingsGear, false, "Open Command Palette", "Ctrl+Shift+P");

    // Window Min / Max / Close controls
    if (rMinBtn_.contains(mouseX_, mouseY_)) renderer_.drawRect(rMinBtn_, theme_.hoverBg);
    if (rMaxBtn_.contains(mouseX_, mouseY_)) renderer_.drawRect(rMaxBtn_, theme_.hoverBg);
    bool closeHov = rCloseBtn_.contains(mouseX_, mouseY_);
    if (closeHov) renderer_.drawRect(rCloseBtn_, Color::hex(0xE81123));

    Icons::drawUiIcon(renderer_, UiIcon::Minimize, rMinBtn_.x + (rMinBtn_.w - 16) / 2, (rMinBtn_.h - 16) / 2, 16, theme_.textPrimary);
    Icons::drawUiIcon(renderer_, platform_.isMaximized() ? UiIcon::Restore : UiIcon::Maximize,
                      rMaxBtn_.x + (rMaxBtn_.w - 16) / 2, (rMaxBtn_.h - 16) / 2, 16, theme_.textPrimary);
    Icons::drawUiIcon(renderer_, UiIcon::Close, rCloseBtn_.x + (rCloseBtn_.w - 16) / 2, (rCloseBtn_.h - 16) / 2, 16,
                      closeHov ? Color::hex(0xFFFFFF) : theme_.textPrimary);
    hoverInfo(rMinBtn_, "Minimize window");
    hoverInfo(rMaxBtn_, platform_.isMaximized() ? "Restore window" : "Maximize window");
#ifdef _WIN32
    hoverInfo(rCloseBtn_, "Close window", "Alt+F4");
#else
    hoverInfo(rCloseBtn_, "Close window");
#endif
}

void Workbench::renderActivityBar() {
    renderer_.pushClip(rActivityBar_);
    renderer_.drawRect(rActivityBar_, theme_.activityBarBg);
    renderer_.drawLine(rActivityBar_.right() - 1, rActivityBar_.y, rActivityBar_.right() - 1, rActivityBar_.bottom(), theme_.border);

    const UiIcon topIcons[ACTIVITY_COUNT] = {
        UiIcon::Explorer, UiIcon::Search, UiIcon::SourceControl,
        UiIcon::RunDebug, UiIcon::Extensions
    };
    const char* activityLabels[] = {"Explorer", "Search in Files", "Source Control", "Run and Debug", "Extensions and Themes"};
    const char* activityShortcuts[] = {"Ctrl+Shift+E", "Ctrl+Shift+F", "Ctrl+Shift+G", "", "Ctrl+Shift+X"};
    for (int i = 0; i < ACTIVITY_COUNT; ++i) {
        Rect slot(rActivityBar_.x, rActivityBar_.y + i * ACTIVITY_SLOT_HEIGHT, rActivityBar_.w, ACTIVITY_SLOT_HEIGHT);
        bool active = showLeftSidebar_ && (static_cast<int>(activityTab_) == i);
        bool hov = slot.contains(mouseX_, mouseY_);
        if (active || hov) renderer_.drawRoundedRect(slot.inset(5), 6, theme_.hoverBg);
        if (active) renderer_.drawRect(Rect(slot.x + 1, slot.y + 13, 2, slot.h - 26), theme_.tabActiveTopBorder);
        Color icCol = (active || hov) ? theme_.activityBarFg : theme_.activityBarInactiveFg;
        Icons::drawUiIcon(renderer_, topIcons[i], slot.x + (slot.w - 20) / 2, slot.y + (slot.h - 20) / 2, 20, icCol, active);
        hoverInfo(slot, activityLabels[i], activityShortcuts[i]);
    }

    int botY = rActivityBar_.bottom() - ACTIVITY_SLOT_HEIGHT;
    if (botY >= rActivityBar_.y + ACTIVITY_SLOT_HEIGHT * ACTIVITY_COUNT) {
        Rect slot(rActivityBar_.x, botY, rActivityBar_.w, ACTIVITY_SLOT_HEIGHT);
        bool hovered = slot.contains(mouseX_, mouseY_);
        if (hovered) renderer_.drawRoundedRect(slot.inset(5), 6, theme_.hoverBg);
        Icons::drawUiIcon(renderer_, UiIcon::SettingsGear, slot.x + (slot.w - 20) / 2, slot.y + 12, 20,
                          hovered ? theme_.activityBarFg : theme_.activityBarInactiveFg);
        hoverInfo(slot, "Open Command Palette", "Ctrl+Shift+P");
    }
    renderer_.popClip();
}

void Workbench::renderPrimarySidebar() {
    renderer_.drawRect(rLeftSidebar_, theme_.sideBarBg);
    renderer_.drawLine(rLeftSidebar_.right() - 1, rLeftSidebar_.y, rLeftSidebar_.right() - 1, rLeftSidebar_.bottom(), theme_.border);

    renderer_.pushClip(rLeftSidebar_);
    switch (activityTab_) {
        case ActivityTab::Explorer:      renderExplorerSidebar(rLeftSidebar_); break;
        case ActivityTab::Search:        renderSearchSidebar(rLeftSidebar_); break;
        case ActivityTab::SourceControl: renderSourceControlSidebar(rLeftSidebar_); break;
        case ActivityTab::RunDebug:      renderRunSidebar(rLeftSidebar_); break;
        default:                         renderExtensionsSidebar(rLeftSidebar_); break;
    }
    renderer_.popClip();
}

void Workbench::renderExplorerSidebar(const Rect& area) {
    const int hdrH = 32;
    renderer_.drawTextClipped(FontRole::UIBold, "Explorer", Rect(area.x + 14, area.y, area.w - 84, hdrH), theme_.textPrimary);
    int drawerHdrH = 24;
    int bottomDrawersH = drawerHdrH * 2;
    if (outlineExpanded_)  bottomDrawersH += 130;
    if (timelineExpanded_) bottomDrawersH += 110;

    int treeTop = area.y + hdrH;
    int treeBottom = std::max(treeTop + 40, area.bottom() - bottomDrawersH);

    if (!workspace_.hasFolder()) {
        Rect open = explorerOpenButton(area);
        Rect recent = explorerRecentButton(area);
        renderer_.drawTextClipped(FontRole::UI, "No folder open", Rect(area.x + 14, area.y + 34, area.w - 28, 24), theme_.textMuted);
        renderer_.drawRoundedRect(open, 4, open.contains(mouseX_, mouseY_) ? theme_.hoverBg : theme_.tabBarBg, theme_.border);
        Icons::drawUiIcon(renderer_, UiIcon::FolderOpen, open.x + 8, open.y + 8, 16, theme_.textPrimary);
        hoverInfo(open, "Open Folder", "Ctrl+K Ctrl+O");
        renderer_.drawTextClipped(FontRole::UI, "Open Folder", Rect(open.x + 32, open.y, open.w - 36, open.h), theme_.textPrimary);
        if (!recentFolders_.empty()) {
            if (recent.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(recent, 4, theme_.hoverBg);
            Icons::drawUiIcon(renderer_, UiIcon::HistoryClock, recent.x + 8, recent.y + 7, 16, theme_.textMuted);
            hoverInfo(recent, "Open Recent Folder", "Ctrl+Shift+O");
            renderer_.drawTextClipped(FontRole::UI, "Recent Folders", Rect(recent.x + 32, recent.y, recent.w - 36, recent.h), theme_.textPrimary);
        }
        if (tabs_.empty()) return;
    } else {
        // File and folder actions belong to the open workspace.
        Rect btnNewFile(area.right() - 68, area.y + 6, 20, 20);
        Rect btnNewDir(area.right() - 46, area.y + 6, 20, 20);
        Rect btnRef(area.right() - 24, area.y + 6, 20, 20);
        if (btnNewFile.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(btnNewFile, 3, theme_.hoverBg);
        if (btnNewDir.contains(mouseX_, mouseY_))  renderer_.drawRoundedRect(btnNewDir, 3, theme_.hoverBg);
        if (btnRef.contains(mouseX_, mouseY_))     renderer_.drawRoundedRect(btnRef, 3, theme_.hoverBg);
        Icons::drawUiIcon(renderer_, UiIcon::NewFile, btnNewFile.x + 2, btnNewFile.y + 2, 16, theme_.textPrimary);
        Icons::drawUiIcon(renderer_, UiIcon::NewFolder, btnNewDir.x + 2, btnNewDir.y + 2, 16, theme_.textPrimary);
        Icons::drawUiIcon(renderer_, UiIcon::SyncArrows, btnRef.x + 3, btnRef.y + 3, 14, theme_.textPrimary);
        hoverInfo(btnNewFile, "New file in workspace", "Ctrl+Alt+N");
        hoverInfo(btnNewDir, "New folder in workspace");
        hoverInfo(btnRef, "Refresh Explorer");

        Rect wsHdr(area.x + 6, treeTop, area.w - 12, 24);
        if (wsHdr.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(wsHdr, 4, theme_.hoverBg);
        Icons::drawUiIcon(renderer_, explorerExpanded_ ? UiIcon::ChevronDown : UiIcon::ChevronRight,
                          wsHdr.x + 5, wsHdr.y + 4, 16, theme_.textMuted);
        hoverInfo(wsHdr, explorerExpanded_ ? "Collapse workspace folder" : "Expand workspace folder");
        renderer_.drawTextClipped(FontRole::UIBold, workspace_.rootName(), Rect(wsHdr.x + 26, wsHdr.y, wsHdr.w - 30, wsHdr.h), theme_.textBright);
        if (explorerExpanded_) {
            int listY = wsHdr.bottom();
            int listH = std::max(0, treeBottom - listY);
            int rowH = 22;
            int visibleRows = std::max(1, listH / rowH);
            const auto& items = workspace_.flatItems();
            int maxScroll = std::max(0, static_cast<int>(items.size()) - visibleRows);
            explorerScroll_ = std::clamp(explorerScroll_, 0, maxScroll);

            std::string activePath = activeTab() ? toLowerAscii(activeTab()->doc->filePath()) : "";

            renderer_.pushClip(Rect(area.x, listY, area.w - 1, listH));
            for (int i = 0; i <= visibleRows && (explorerScroll_ + i) < static_cast<int>(items.size()); ++i) {
                ExplorerNode* node = items[static_cast<size_t>(explorerScroll_ + i)].node;
                Rect row(area.x, listY + i * rowH, area.w - 1, rowH);
                bool isSel = !activePath.empty() && toLowerAscii(node->fullPath) == activePath;
                bool isHov = row.contains(mouseX_, mouseY_);
                if (isSel || isHov) {
                    renderer_.drawRoundedRect(Rect(row.x + 5, row.y, row.w - 10, row.h), 4,
                                              isSel ? theme_.listActiveSelectionBg : theme_.listHoverBg);
                }

                int indentX = row.x + 8 + (node->depth - 1) * 12;
                if (node->isDir) {
                    Icons::drawUiIcon(renderer_, node->expanded ? UiIcon::ChevronDown : UiIcon::ChevronRight,
                                      indentX, row.y + 4, 14, theme_.textMuted);
                    Icons::drawFolderIcon(renderer_, node->name, node->expanded, indentX + 15, row.y + 3, 16);
                    hoverInfo(Rect(indentX, row.y, 15, row.h), node->expanded ? "Collapse folder" : "Expand folder");
                    hoverInfo(Rect(indentX + 15, row.y, 16, row.h), node->fullPath);
                    Color nameCol = (node->gitState == GitFileState::Ignored) ? theme_.gitIgnoredFg : theme_.textPrimary;
                    renderer_.drawTextClipped(FontRole::UI, node->name, Rect(indentX + 35, row.y, row.right() - (indentX + 38), row.h), nameCol);
                } else {
                    Icons::drawFileIcon(renderer_, node->name, indentX + 14, row.y + 3, 16);
                    hoverInfo(Rect(indentX + 14, row.y, 16, row.h), node->fullPath);
                    Color fc = isSel ? theme_.textBright : theme_.textPrimary;
                    renderer_.drawTextClipped(FontRole::UI, node->name, Rect(indentX + 34, row.y, row.right() - (indentX + 38), row.h), fc);
                }
            }
            renderer_.popClip();
        }
    }

    // Bottom Pinned Collapsible Sections: "> Outline" & "> Timeline" (Matches Screenshots 1-10!)
    int curY = treeBottom;
    renderer_.drawLine(area.x, curY, area.right() - 1, curY, theme_.border);
    Rect outHdr(area.x, curY, area.w - 1, drawerHdrH);
    Icons::drawUiIcon(renderer_, outlineExpanded_ ? UiIcon::ChevronDown : UiIcon::ChevronRight, outHdr.x + 4, outHdr.y + 5, 14, theme_.textPrimary);
    hoverInfo(outHdr, outlineExpanded_ ? "Collapse Outline" : "Expand Outline");
    renderer_.drawText(FontRole::UISmall, "Outline", outHdr.x + 22, outHdr.y + 4, theme_.textPrimary);
    curY += drawerHdrH;

    if (outlineExpanded_) {
        Rect outBody(area.x, curY, area.w - 1, 130);
        renderer_.pushClip(outBody);
        if (EditorTab* t = activeTab()) {
            if (t->symbolsVersion != t->doc->version()) {
                t->cachedSymbols = SyntaxHighlighter::extractSymbols(*t->doc, t->langProfile.id);
                t->symbolsVersion = t->doc->version();
            }
            if (t->cachedSymbols.empty()) {
                renderer_.drawText(FontRole::UI, "No symbols in active editor", outBody.x + 18, outBody.y + 6, theme_.textMuted);
            } else {
                for (size_t s = 0; s < std::min<size_t>(t->cachedSymbols.size(), 6); ++s) {
                    Rect sr(outBody.x, outBody.y + static_cast<int>(s * 20), outBody.w, 20);
                    if (sr.contains(mouseX_, mouseY_)) renderer_.drawRect(sr, theme_.listHoverBg);
                    renderer_.drawText(FontRole::UISmall, t->cachedSymbols[s].kindLabel, sr.x + 14, sr.y + 2, theme_.synType);
                    renderer_.drawTextClipped(FontRole::UI, t->cachedSymbols[s].name, Rect(sr.x + 34, sr.y, sr.w - 38, sr.h), theme_.textPrimary);
                }
            }
        }
        renderer_.popClip();
        curY += 130;
    }

    renderer_.drawLine(area.x, curY, area.right() - 1, curY, theme_.border);
    Rect tlHdr(area.x, curY, area.w - 1, drawerHdrH);
    Icons::drawUiIcon(renderer_, timelineExpanded_ ? UiIcon::ChevronDown : UiIcon::ChevronRight, tlHdr.x + 4, tlHdr.y + 5, 14, theme_.textPrimary);
    hoverInfo(tlHdr, timelineExpanded_ ? "Collapse Timeline" : "Expand Timeline");
    renderer_.drawText(FontRole::UISmall, "Timeline", tlHdr.x + 22, tlHdr.y + 4, theme_.textPrimary);
    curY += drawerHdrH;

    if (timelineExpanded_) {
        Rect tlBody(area.x, curY, area.w - 1, 110);
        renderer_.pushClip(tlBody);
        if (EditorTab* t = activeTab()) {
            auto snaps = workspace_.getTimelineForFile(t->doc->filePath());
            if (snaps.empty()) {
                renderer_.drawText(FontRole::UI, "Save file (Ctrl+S) to record history", tlBody.x + 14, tlBody.y + 6, theme_.textMuted);
            } else {
                for (size_t i = 0; i < std::min<size_t>(snaps.size(), 5); ++i) {
                    Rect r(tlBody.x, tlBody.y + static_cast<int>(i * 20), tlBody.w, 20);
                    if (r.contains(mouseX_, mouseY_)) renderer_.drawRect(r, theme_.listHoverBg);
                    Icons::drawUiIcon(renderer_, UiIcon::HistoryClock, r.x + 12, r.y + 3, 14, theme_.infoFg);
                    hoverInfo(r, "Open this saved revision");
                    renderer_.drawTextClipped(FontRole::UI, snaps[i].timestampLabel, Rect(r.x + 30, r.y, r.w - 34, r.h), theme_.textPrimary);
                }
            }
        }
        renderer_.popClip();
    }
}

void Workbench::renderSearchSidebar(const Rect& area) {
    renderer_.drawText(FontRole::UISmall, "SEARCH", area.x + 14, area.y + 9, theme_.textMuted);

    // Search Input Box + Inline Aa / ab| / .* Toggles (Matches Screenshot 10!)
    Rect sBox(area.x + 10, area.y + 34, area.w - 20, 26);
    bool sFocused = (focus_ == FocusTarget::SidebarSearchInput);
    renderer_.drawRoundedRect(sBox, 3, theme_.inputBg, sFocused ? theme_.inputFocusBorder : theme_.inputBorder);

    std::string dispS = globalSearchQuery_.empty() && !sFocused ? "Search" : globalSearchQuery_;
    Color colS = (globalSearchQuery_.empty() && !sFocused) ? theme_.textMuted : theme_.textBright;
    renderer_.drawTextClipped(FontRole::UI, dispS, Rect(sBox.x + 6, sBox.y, sBox.w - 72, sBox.h), colS, false);

    auto drawInlineToggle = [&](int bx, const char* lbl, bool on, const char* tooltip) {
        Rect tr(bx, sBox.y + 3, 20, 20);
        if (on) renderer_.drawRoundedRect(tr, 3, theme_.accent.withAlpha(110), theme_.accent);
        renderer_.drawText(FontRole::UISmall, lbl, tr.x + 2, tr.y + 2, on ? theme_.textBright : theme_.textMuted);
        hoverInfo(tr, tooltip);
    };
    drawInlineToggle(sBox.right() - 64, "Aa", globalMatchCase_, "Match case");
    drawInlineToggle(sBox.right() - 43, "ab", globalWholeWord_, "Match whole word");
    drawInlineToggle(sBox.right() - 22, ".*", globalUseRegex_, "Use regular expressions");

    // Replace Input Box + [AB] Replace All button
    Rect rBox(area.x + 10, area.y + 66, area.w - 48, 26);
    bool rFocused = (focus_ == FocusTarget::SidebarReplaceInput);
    renderer_.drawRoundedRect(rBox, 3, theme_.inputBg, rFocused ? theme_.inputFocusBorder : theme_.inputBorder);
    std::string dispR = globalReplaceQuery_.empty() && !rFocused ? "Replace" : globalReplaceQuery_;
    renderer_.drawTextClipped(FontRole::UI, dispR, Rect(rBox.x + 6, rBox.y, rBox.w - 10, rBox.h),
                              (globalReplaceQuery_.empty() && !rFocused) ? theme_.textMuted : theme_.textBright, false);

    Rect repAllBtn(rBox.right() + 4, rBox.y, 24, 26);
    renderer_.drawRoundedRect(repAllBtn, 3, repAllBtn.contains(mouseX_, mouseY_) ? theme_.accent : theme_.hoverBg);
    renderer_.drawText(FontRole::UISmall, "AB", repAllBtn.x + 4, repAllBtn.y + 5, theme_.textBright);
    hoverInfo(repAllBtn, "Replace all matches in workspace");

    size_t scanned = 0;
    auto hits = workspace_.getSearchResultsSnapshot(scanned);
    char sumBuf[128];
    std::snprintf(sumBuf, sizeof(sumBuf), "%zu results (%zu files)%s",
                  hits.size(), scanned, workspace_.isSearching() ? " [Scanning...]" : "");
    renderer_.drawText(FontRole::UISmall, sumBuf, area.x + 12, area.y + 98, theme_.textMuted);

    int listY = area.y + 120;
    int rowH = 38;
    int maxRows = std::max(1, (area.bottom() - listY) / rowH);
    searchResultsScroll_ = std::clamp(searchResultsScroll_, 0, std::max(0, static_cast<int>(hits.size()) - maxRows));

    for (int i = 0; i < maxRows && (searchResultsScroll_ + i) < static_cast<int>(hits.size()); ++i) {
        const auto& h = hits[static_cast<size_t>(searchResultsScroll_ + i)];
        Rect hr(area.x, listY + i * rowH, area.w - 1, rowH);
        if (hr.contains(mouseX_, mouseY_)) renderer_.drawRect(hr, theme_.listHoverBg);
        Icons::drawFileIcon(renderer_, h.relPath, hr.x + 8, hr.y + 2, 15);
        hoverInfo(Rect(hr.x + 8, hr.y + 2, 15, 15), h.relPath);
        std::string hdr = h.relPath + ":" + std::to_string(h.line + 1);
        renderer_.drawTextClipped(FontRole::UISmall, hdr, Rect(hr.x + 26, hr.y + 1, hr.w - 30, 18), theme_.textBright);
        renderer_.drawTextClipped(FontRole::Code, h.previewLine, Rect(hr.x + 18, hr.y + 18, hr.w - 22, 18), theme_.textMuted);
    }
}

void Workbench::renderSourceControlSidebar(const Rect& area) {
    renderer_.drawText(FontRole::UISmall, "SOURCE CONTROL", area.x + 14, area.y + 9, theme_.textMuted);
    int y = area.y + 38;
    std::string br = workspace_.gitBranch().empty() ? "No Git repository detected" : ("Branch: " + workspace_.gitBranch());
    Icons::drawUiIcon(renderer_, UiIcon::GitBranch, area.x + 12, y, 16, theme_.accent);
    hoverInfo(Rect(area.x + 12, y, 16, 16), "Current Git branch");
    renderer_.drawText(FontRole::UIBold, br, area.x + 34, y, theme_.textBright);
    y += 30;
    renderer_.drawText(FontRole::UI, "Open Integrated Terminal (Ctrl+`)", area.x + 14, y, theme_.textMuted);
    y += 20;
    renderer_.drawText(FontRole::UI, "for full git status, diff & commit.", area.x + 14, y, theme_.textMuted);
}

void Workbench::renderRunSidebar(const Rect& area) {
    renderer_.drawText(FontRole::UISmall, "RUN AND DEBUG", area.x + 14, area.y + 9, theme_.textMuted);
    Rect runBtn(area.x + 14, area.y + 40, area.w - 28, 30);
    renderer_.drawRoundedRect(runBtn, 4, theme_.accent);
    renderer_.drawTextClipped(FontRole::UIBold, "Run Active File (F5)", runBtn.inset(6), Color::hex(0xFFFFFF));

    Rect bldBtn(area.x + 14, area.y + 80, area.w - 28, 30);
    renderer_.drawRoundedRect(bldBtn, 4, theme_.hoverBg, theme_.border);
    renderer_.drawTextClipped(FontRole::UI, "Run Build Task (Ctrl+Shift+B)", bldBtn.inset(6), theme_.textPrimary);
}

void Workbench::renderExtensionsSidebar(const Rect& area) {
    renderer_.drawText(FontRole::UISmall, "EXTENSIONS & THEMES", area.x + 14, area.y + 9, theme_.textMuted);
    int y = area.y + 36;
    renderer_.drawText(FontRole::UIBold, "Built-in Color Themes (0 MB RAM):", area.x + 12, y, theme_.textBright);
    y += 24;

    const char* themeNames[3] = {"Dark Modern (Default)", "Dark+ (Classic VS Code)", "Light Modern"};
    for (int i = 0; i < 3; ++i) {
        Rect r(area.x + 10, y, area.w - 20, 26);
        bool sel = (themeIndex_ == i);
        renderer_.drawRoundedRect(r, 4, sel ? theme_.listActiveSelectionBg : (r.contains(mouseX_, mouseY_) ? theme_.listHoverBg : theme_.inputBg), theme_.border);
        renderer_.drawTextClipped(FontRole::UI, themeNames[i], r.inset(6), sel ? theme_.textBright : theme_.textPrimary);
        y += 32;
    }

    Rect importBtn(area.x + 10, y + 6, area.w - 20, 28);
    renderer_.drawRoundedRect(importBtn, 4, theme_.accent);
    renderer_.drawTextClipped(FontRole::UI, "Import VS Code Theme (.json)", importBtn.inset(6), Color::hex(0xFFFFFF));
}

// ============================================================================
// Center Editor Area (Multi-Tab, Breadcrumbs, Code + Swatches + Minimap, Image & MD Preview)
// ============================================================================

void Workbench::renderEditorArea() {
    renderer_.drawRect(rEditorArea_, theme_.editorBg);
    visibleEditorCaret_ = false;
    welcomeOpenFolder_ = welcomeOpenFile_ = {};
    welcomeRecentRows_.clear();
    for (auto& pane : editorPanes_) {
        pane.bounds = pane.text = pane.gutter = pane.minimap = {};
        pane.horizontalTrack = pane.horizontalThumb = pane.verticalTrack = pane.verticalThumb = {};
        pane.splitButton = pane.previewButton = {};
        pane.maxColumn = 0;
        pane.maxLine = 0;
        pane.tabHits.clear();
    }

    if (tabs_.empty()) {
        renderWelcome();
        return;
    }

    Rect left = rEditorArea_;
    if (splitEditorRight_) left.w /= 2;
    renderSingleEditorPane(editorPanes_[0], left, tabInPane(0), !secondaryFocused_ && focus_ == FocusTarget::Editor);
    if (splitEditorRight_) {
        Rect right(left.right() + 1, left.y, rEditorArea_.right() - left.right() - 1, left.h);
        renderSingleEditorPane(editorPanes_[1], right, tabInPane(1), secondaryFocused_ && focus_ == FocusTarget::Editor);
        renderer_.drawRect(Rect(left.right(), left.y, 1, left.h), theme_.border);
    }
    if (showFindBar_) renderFindOverlay(rEditorArea_);
}

void Workbench::renderWelcome() {
    const Rect& area = rEditorArea_;
    const int width = std::min(440, area.w - 48);
    if (width < 160 || area.h < 108) return;
    const int fixedHeight = 114;
    const int recentCount = std::min(static_cast<int>(recentFolders_.size()),
                                     std::clamp((area.h - fixedHeight - 70) / 42, 0, 5));
    const int height = fixedHeight + (recentCount > 0 ? 36 + recentCount * 42 : 0);
    const int x = area.x + (area.w - width) / 2;
    const int y = area.y + std::max(12, (area.h - height) * 2 / 5);
    renderer_.pushClip(area);

    renderer_.drawAppLogo(x, y, 40);
    hoverInfo(Rect(x, y, 40, 40), "Tiny VS");
    renderer_.drawTextClipped(FontRole::UIBold, "Tiny VS", Rect(x + 52, y, width - 52, 22), theme_.textBright);
    renderer_.drawTextClipped(FontRole::UI, "New File  Ctrl+N     Commands  F1", Rect(x + 52, y + 22, width - 52, 20), theme_.textMuted);

    int actionWidth = std::min(164, (width - 10) / 2);
    welcomeOpenFolder_ = Rect(x, y + 60, actionWidth, 36);
    welcomeOpenFile_ = Rect(x + actionWidth + 10, y + 60, actionWidth, 36);
    const bool folderHover = welcomeOpenFolder_.contains(mouseX_, mouseY_);
    renderer_.drawRoundedRect(welcomeOpenFolder_, 5, folderHover ? theme_.accentHover : theme_.accent);
    renderer_.drawRoundedRect(welcomeOpenFile_, 5,
                              welcomeOpenFile_.contains(mouseX_, mouseY_) ? theme_.hoverBg : theme_.tabBarBg, theme_.border);
    Icons::drawUiIcon(renderer_, UiIcon::FolderOpen, x + 10, welcomeOpenFolder_.y + 10, 16, Color::hex(0xFFFFFF));
    Icons::drawUiIcon(renderer_, UiIcon::Explorer, welcomeOpenFile_.x + 10, welcomeOpenFile_.y + 10, 16, theme_.textPrimary);
    hoverInfo(welcomeOpenFolder_, "Open Folder", "Ctrl+K Ctrl+O");
    hoverInfo(welcomeOpenFile_, "Open File", "Ctrl+O");
    renderer_.drawTextClipped(FontRole::UIBold, "Open Folder", Rect(x + 32, welcomeOpenFolder_.y, actionWidth - 36, 36), Color::hex(0xFFFFFF));
    renderer_.drawTextClipped(FontRole::UI, "Open File", Rect(welcomeOpenFile_.x + 32, welcomeOpenFile_.y, actionWidth - 36, 36), theme_.textPrimary);

    if (recentCount > 0) {
        int top = y + fixedHeight + 8;
        renderer_.drawRect(Rect(x, top, width, 1), theme_.border);
        renderer_.drawTextClipped(FontRole::UIBold, "Recent Folders", Rect(x, top + 6, width, 26), theme_.textPrimary);
        for (int i = 0; i < recentCount; ++i) {
            const std::string& folder = recentFolders_[static_cast<size_t>(i)];
            const std::string name = folderLabel(folder);
            Rect row(x, top + 36 + i * 42, width, 40);
            welcomeRecentRows_.push_back(row.intersect(area));
            if (row.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(row, 4, theme_.hoverBg);
            Icons::drawFolderIcon(renderer_, name, false, row.x + 8, row.y + 11, 18);
            renderer_.drawTextClipped(FontRole::UI, name, Rect(row.x + 36, row.y + 2, row.w - 58, 18), theme_.textBright);
            Rect location(row.x + 36, row.y + 20, row.w - 58, 17);
            renderer_.drawTextClipped(FontRole::UISmall, fitRecentLocation(renderer_, FontRole::UISmall, folder, location.w),
                                      location, theme_.textMuted);
            Icons::drawUiIcon(renderer_, UiIcon::ChevronRight, row.right() - 20, row.y + 13, 12, theme_.textMuted);
            hoverInfo(row, folder);
        }
    }
    renderer_.popClip();
}

void Workbench::renderSingleEditorPane(EditorPane& pane, const Rect& paneRect, EditorTab* tab, bool hasFocus) {
    if (!tab || paneRect.isEmpty()) return;
    pane.bounds = paneRect;
    renderer_.pushClip(paneRect);

    Rect tabStrip(paneRect.x, paneRect.y, paneRect.w, TAB_HEIGHT);
    renderer_.drawRect(tabStrip, theme_.tabBarBg);
    renderer_.drawRect(Rect(tabStrip.x, tabStrip.bottom() - 1, tabStrip.w, 1), theme_.border);

    pane.splitButton = Rect(tabStrip.right() - 30, tabStrip.y + 6, 24, 24).intersect(tabStrip);
    if (tab->langProfile.id == LangId::Markdown) {
        pane.previewButton = Rect(tabStrip.right() - 58, tabStrip.y + 6, 24, 24).intersect(tabStrip);
    }
    int availableWidth = std::max(0, tabStrip.w - (pane.previewButton.isEmpty() ? 34 : 62));
    Rect tabsArea(tabStrip.x, tabStrip.y, availableWidth, TAB_HEIGHT);
    renderer_.pushClip(tabsArea);
    auto tabWidth = [&](const EditorTab& item) {
        return std::min(availableWidth, std::clamp(renderer_.measureText(FontRole::UI, item.doc->displayName()) + 60, 112, 224));
    };

    int selectedEnd = 0;
    for (const auto& item : tabs_) {
        selectedEnd += tabWidth(*item);
        if (item.get() == tab) break;
    }
    int tx = tabStrip.x - std::max(0, selectedEnd - availableWidth);
    for (size_t i = 0; i < tabs_.size() && tx < tabsArea.right(); ++i) {
        EditorTab& item = *tabs_[i];
        Rect tr(tx, tabStrip.y, tabWidth(item), TAB_HEIGHT);
        tx = tr.right();
        Rect hit = tr.intersect(tabsArea);
        if (hit.isEmpty()) continue;
        pane.tabHits.push_back({i, tr});
        bool selected = &item == tab;
        bool hovered = hit.contains(mouseX_, mouseY_);
        renderer_.drawRect(tr, selected ? theme_.tabActiveBg : hovered ? theme_.hoverBg : theme_.tabInactiveBg);
        if (selected) renderer_.drawRect(Rect(tr.x, tr.y, tr.w, 2), hasFocus ? theme_.tabActiveTopBorder : theme_.border);

        const std::string label = item.doc->displayName();
        Icons::drawFileIcon(renderer_, label, tr.x + 10, tr.y + 10, 16);
        hoverInfo(tr, item.doc->filePath().empty() ? std::string_view(label) : std::string_view(item.doc->filePath()));
        renderer_.drawTextClipped(FontRole::UI, label, Rect(tr.x + 31, tr.y, tr.w - 58, tr.h),
                                  selected ? theme_.textBright : theme_.textMuted);
        Rect closeBox(tr.right() - 25, tr.y + 8, 20, 20);
        bool closeHovered = hovered && closeBox.contains(mouseX_, mouseY_);
        if (closeHovered) renderer_.drawRoundedRect(closeBox, 4, theme_.hoverBg);
        if (item.doc->isDirty() && !closeHovered) {
            renderer_.drawCircleFilled(closeBox.x + 10, closeBox.y + 10, 3, theme_.textPrimary);
        } else if (selected || hovered) {
            Icons::drawUiIcon(renderer_, UiIcon::Close, closeBox.x + 4, closeBox.y + 4, 12, theme_.textPrimary);
            hoverInfo(closeBox, "Close editor", selected && &pane == &focusedPane() ? "Ctrl+W" : "");
        }
    }
    renderer_.popClip();

    auto drawAction = [&](const Rect& button, UiIcon icon, Color color) {
        if (button.isEmpty()) return;
        if (button.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(button, 4, theme_.hoverBg);
        Icons::drawUiIcon(renderer_, icon, button.x + 4, button.y + 4, 16, color);
    };
    drawAction(pane.splitButton, UiIcon::SplitEditorRight, theme_.textPrimary);
    drawAction(pane.previewButton, UiIcon::Preview, tab->mode == TabContentMode::MarkdownPreview ? theme_.infoFg : theme_.textPrimary);
    hoverInfo(pane.splitButton, splitEditorRight_ ? "Close split editor" : "Split editor right", "Ctrl+\\");
    hoverInfo(pane.previewButton, tab->mode == TabContentMode::MarkdownPreview ? "Close Markdown preview" : "Open Markdown preview", "Ctrl+Shift+V");

    Rect breadcrumb(paneRect.x, tabStrip.bottom(), paneRect.w, 25);
    renderer_.drawRect(breadcrumb, theme_.breadcrumbBg);
    renderer_.drawRect(Rect(breadcrumb.x, breadcrumb.bottom() - 1, breadcrumb.w, 1), theme_.border);
    std::string rel = tab->doc->filePath().empty() ? tab->doc->displayName() : workspace_.toRelativePath(tab->doc->filePath());
    std::string trail;
    for (char ch : rel) {
        if (ch == '/' || ch == '\\') trail += "  /  ";
        else trail += ch;
    }
    Icons::drawFileIcon(renderer_, tab->doc->displayName(), breadcrumb.x + 11, breadcrumb.y + 5, 15);
    hoverInfo(breadcrumb, tab->doc->filePath().empty() ? std::string_view(trail) : std::string_view(tab->doc->filePath()));
    renderer_.drawTextClipped(FontRole::UI, trail, Rect(breadcrumb.x + 33, breadcrumb.y, breadcrumb.w - 41, breadcrumb.h), theme_.textMuted);

    Rect content(paneRect.x, breadcrumb.bottom(), paneRect.w, paneRect.bottom() - breadcrumb.bottom());
    if (!content.isEmpty()) {
        if (tab->mode == TabContentMode::ImagePreview) renderImageSurface(content, *tab);
        else if (tab->mode == TabContentMode::MarkdownPreview) renderMarkdownSurface(content, *tab, tab->views[&pane == &editorPanes_[1]].topLine);
        else renderCodeSurface(pane, content, *tab, hasFocus);
    }
    renderer_.popClip();
}

std::vector<size_t> Workbench::buildVisibleLinesMap(const EditorTab& tab, size_t startLine, int maxCount) const {
    std::vector<size_t> res;
    res.reserve(static_cast<size_t>(maxCount));
    size_t lc = tab.doc->lineCount();
    size_t l = std::min(startLine, lc > 0 ? lc - 1 : 0);
    while (l < lc && static_cast<int>(res.size()) < maxCount) {
        res.push_back(l);
        if (tab.foldedLines.count(l)) {
            size_t foldEnd = l;
            if (SyntaxHighlighter::isFoldableLine(*tab.doc, l, foldEnd) && foldEnd > l) {
                l = foldEnd + 1;
                continue;
            }
        }
        ++l;
    }
    return res;
}

void Workbench::renderCodeSurface(EditorPane& pane, const Rect& codeRect, EditorTab& tab, bool hasFocus) {
    auto& view = tab.views[&pane == &editorPanes_[1]];
    const PieceTreeDocument& doc = *tab.doc;
    const int lineH = editorLineHeight(renderer_);
    const int charW = renderer_.fontMetrics(FontRole::Editor).aveCharWidth;
    const int barSize = 12;
    const int digits = static_cast<int>(std::to_string(doc.lineCount()).size());
    const int gutterWidth = std::min(codeRect.w / 3, std::max(46, digits * charW + 26));
    const int minimapWidth = showMinimap_ && codeRect.w > 420 ? MinimapCache::WIDTH : 0;
    const int contentH = std::max(0, codeRect.h - barSize);

    pane.gutter = Rect(codeRect.x, codeRect.y, gutterWidth, contentH);
    pane.text = Rect(pane.gutter.right(), codeRect.y, std::max(0, codeRect.w - gutterWidth - minimapWidth - barSize), contentH);
    pane.minimap = Rect(pane.text.right(), codeRect.y, minimapWidth, contentH);
    pane.verticalTrack = Rect(codeRect.right() - barSize, codeRect.y, barSize, contentH);
    if (pane.text.isEmpty()) return;

    const int fullRows = std::max(1, contentH / lineH);
    const int visibleRows = (contentH + lineH - 1) / lineH;
    pane.maxLine = static_cast<int>(doc.lineCount() - std::min(doc.lineCount(), static_cast<size_t>(fullRows)));
    view.topLine = std::clamp(view.topLine, 0, pane.maxLine);
    const auto lines = buildVisibleLinesMap(tab, static_cast<size_t>(view.topLine), visibleRows);

    if (view.measuredVersion != doc.version() || view.measuredFolds != tab.foldVersion ||
        view.measuredTopLine != view.topLine || view.measuredRows != visibleRows) {
        view.measuredColumns = 0;
        for (size_t index : lines) {
            size_t columns = CodeLine(tab, index).columns() + (tab.foldedLines.count(index) ? 5 : 1);
            view.measuredColumns = std::max(view.measuredColumns, columns);
        }
        view.measuredVersion = doc.version();
        view.measuredFolds = tab.foldVersion;
        view.measuredTopLine = view.topLine;
        view.measuredRows = visibleRows;
    }
    const size_t longest = view.measuredColumns;
    const size_t viewportColumns = static_cast<size_t>(std::max(1, (pane.text.w - CODE_INSET) / charW));
    pane.maxColumn = longest > viewportColumns ? longest - viewportColumns : 0;
    view.leftColumn = std::min(view.leftColumn, pane.maxColumn);
    if (pane.maxColumn) {
        pane.horizontalTrack = Rect(pane.text.x, pane.text.bottom(), pane.text.w, barSize);
        int thumbWidth = std::clamp(static_cast<int>(pane.text.w * double(viewportColumns) / longest),
                                    std::min(28, pane.text.w), pane.text.w);
        int thumbX = pane.horizontalTrack.x + static_cast<int>(std::lround(
            (pane.horizontalTrack.w - thumbWidth) * (double(view.leftColumn) / pane.maxColumn)));
        pane.horizontalThumb = Rect(thumbX, pane.horizontalTrack.y + 3, thumbWidth, 6);
    }

    const Cursor primary = doc.primaryCursor();
    const size_t activeLine = doc.offsetToPos(primary.head).line;
    std::vector<SearchMatch> findMatches;
    if (showFindBar_ && &pane == &focusedPane() && !findQuery_.empty()) {
        findMatches = doc.findMatches(findQuery_, findMatchCase_, findWholeWord_, findRegex_, 500);
    }

    renderer_.pushClip(Rect(codeRect.x, codeRect.y, codeRect.w, contentH));
    std::vector<TokenSpan> tokens;
    std::vector<InlineColorSwatch> swatches;
    for (size_t row = 0; row < lines.size(); ++row) {
        const size_t index = lines[row];
        CodeLine line(tab, index);
        const int y = codeRect.y + static_cast<int>(row) * lineH;
        const bool folded = tab.foldedLines.count(index) != 0;
        if (hasFocus && index == activeLine && !primary.hasSelection()) {
            renderer_.drawRect(Rect(codeRect.x, y, pane.text.right() - codeRect.x, lineH), theme_.activeLineBg);
        }

        std::string number = std::to_string(index + 1);
        int numberX = pane.gutter.right() - 18 - renderer_.measureText(FontRole::Editor, number);
        renderer_.pushClip(pane.gutter);
        renderer_.drawText(FontRole::Editor, number, numberX, y + 2, index == activeLine ? theme_.lineNumberActiveFg : theme_.lineNumberFg);
        size_t foldEnd = index;
        if (folded || (pane.gutter.contains(mouseX_, mouseY_) && mouseY_ >= y && mouseY_ < y + lineH &&
                       SyntaxHighlighter::isFoldableLine(doc, index, foldEnd))) {
            Icons::drawUiIcon(renderer_, folded ? UiIcon::ChevronRight : UiIcon::ChevronDown,
                              pane.gutter.right() - 15, y + (lineH - 12) / 2, 12, theme_.textMuted);
            hoverInfo(Rect(pane.gutter.right() - 18, y, 18, lineH), folded ? "Unfold code" : "Fold code");
        }
        renderer_.popClip();

        const auto first = line.at(view.leftColumn > 0 ? view.leftColumn - 1 : 0, true);
        const auto last = line.at(view.leftColumn + viewportColumns + 2, true, true);
        auto pixel = [&](size_t column) {
            auto delta = static_cast<int64_t>(column) - static_cast<int64_t>(view.leftColumn);
            return pane.text.x + CODE_INSET + static_cast<int>(std::clamp<int64_t>(delta * charW, -4096, pane.text.w + 4096));
        };
        auto bytePixel = [&](size_t byte) { return pixel(line.at(byte, false).column); };
        auto highlight = [&](size_t begin, size_t end, Color color, int inset) {
            if (end <= line.start || begin >= line.endWithEol || last.byte < first.byte) return;
            const size_t from = std::max(begin, line.start) - line.start;
            const size_t to = std::min(end, line.endWithEol) - line.start;
            if (to <= first.byte || from > last.byte) return;
            int left = bytePixel(std::max(from, first.byte));
            int right = bytePixel(std::min(to, last.byte));
            if (to > line.length() && last.byte == line.length()) right += charW;
            renderer_.drawRect(Rect(left, y + inset, std::max(2, right - left), lineH - inset * 2), color);
        };

        renderer_.pushClip(pane.text);
        if (view.leftColumn <= line.columns() + 5) {
            std::string prefix;
            if (first.byte < HIGHLIGHT_BYTES) {
                prefix = line.read(0, HIGHLIGHT_BYTES);
                size_t indent = 0;
                while (indent < prefix.size() && prefix[indent] == ' ') ++indent;
                for (size_t col = std::max<size_t>(4, (first.column + 3) / 4 * 4); col < std::min(indent, last.column); col += 4) {
                    int x = pixel(col);
                    renderer_.drawRect(Rect(x, y, 1, lineH), theme_.indentGuide);
                }
            }

            for (const Cursor& cursor : doc.cursors()) {
                if (cursor.hasSelection()) highlight(cursor.selStart(), cursor.selEnd(), theme_.selectionBg, 0);
            }
            for (const SearchMatch& match : findMatches) {
                if (match.line == index) highlight(match.start, match.end, theme_.findMatchBg, 1);
            }

            size_t drawnThrough = first.byte;
            if (first.byte < HIGHLIGHT_BYTES && last.byte > first.byte) {
                tab.syntax.tokenizeLine(doc, index, prefix, tokens, swatches);
                for (const TokenSpan& token : tokens) {
                    const size_t from = std::max<size_t>(token.start, first.byte);
                    const size_t to = std::min<size_t>(token.start + token.length, last.byte);
                    if (to <= from) continue;
                    renderer_.drawTextSpan(FontRole::Editor, prefix.data() + from, to - from,
                                           bytePixel(from), y + 2, SyntaxHighlighter::tokenColor(token.kind, theme_));
                }
                for (const InlineColorSwatch& swatch : swatches) {
                    if (swatch.colOffset < first.byte || swatch.colOffset >= last.byte) continue;
                    int x = bytePixel(swatch.colOffset) - 11;
                    Rect box(x, y + (lineH - 10) / 2, 10, 10);
                    renderer_.drawRect(box, swatch.color);
                    renderer_.drawStrokeRect(box, theme_.border);
                }
                drawnThrough = std::max(drawnThrough, prefix.size());
            }
            if (last.byte > drawnThrough) {
                // The syntax preview is bounded, and the rest of the line remains editable.
                std::string suffix = line.read(drawnThrough, last.byte - drawnThrough);
                renderer_.drawText(FontRole::Editor, suffix, bytePixel(drawnThrough), y + 2, theme_.synDefault);
            }

            if (folded && last.byte == line.length() && line.columns() + 1 >= view.leftColumn) {
                int x = pixel(line.columns() + 1);
                Rect marker(x, y + 2, 25, lineH - 4);
                renderer_.drawRoundedRect(marker, 3, theme_.hoverBg, theme_.border);
                renderer_.drawTextClipped(FontRole::UISmall, "...", Rect(x + 5, marker.y, 20, marker.h), theme_.textMuted);
            }

            if (hasFocus) {
                for (const Cursor& cursor : doc.cursors()) {
                    if (cursor.head < line.start || cursor.head > line.end) continue;
                    size_t byte = cursor.head - line.start;
                    if (byte < first.byte || byte > last.byte) continue;
                    int x = bytePixel(byte);
                    visibleEditorCaret_ |= x >= pane.text.x && x < pane.text.right();
                    if (cursorBlinkOn_) renderer_.drawRect(Rect(x, y + 2, 2, lineH - 4), theme_.cursorColor);
                    if (&cursor == &doc.cursors().back()) acAnchorPx_ = Point{x, y + lineH};
                }
            }
        }
        renderer_.popClip();
    }
    renderer_.popClip();

    if (!pane.minimap.isEmpty()) {
        tab.minimap.updateIfNeeded(doc, tab.syntax, theme_, pane.minimap.h);
        renderer_.drawImageBGRA(pane.minimap, tab.minimap.pixels(), tab.minimap.width(), tab.minimap.height());
        size_t total = doc.lineCount();
        int thumbH = std::clamp(static_cast<int>(fullRows * double(contentH) / total), std::min(18, contentH), contentH);
        int thumbY = pane.minimap.y + (pane.maxLine ? (contentH - thumbH) * int64_t(view.topLine) / pane.maxLine : 0);
        renderer_.drawRect(Rect(pane.minimap.x, thumbY, pane.minimap.w, thumbH), theme_.minimapSliderBg);
    }

    if (pane.maxLine > 0) {
        int thumbH = std::clamp(static_cast<int>(fullRows * double(contentH) / doc.lineCount()), std::min(24, contentH), contentH);
        int thumbY = pane.verticalTrack.y + static_cast<int>((contentH - thumbH) * int64_t(view.topLine) / pane.maxLine);
        pane.verticalThumb = Rect(pane.verticalTrack.x + 3, thumbY, 6, thumbH);
        renderer_.drawRect(pane.verticalThumb, pane.verticalTrack.contains(mouseX_, mouseY_) ? theme_.scrollbarHover : theme_.scrollbarSlider);
    } else {
        pane.verticalTrack = {};
    }
    if (!pane.horizontalTrack.isEmpty()) {
        renderer_.drawRect(pane.horizontalTrack, theme_.tabBarBg);
        renderer_.drawRect(pane.horizontalThumb, pane.horizontalTrack.contains(mouseX_, mouseY_) ? theme_.scrollbarHover : theme_.scrollbarSlider);
    }
}

void Workbench::renderImageSurface(const Rect& area, EditorTab& tab) {
    renderer_.pushClip(area);
    renderer_.drawRect(area, theme_.editorBg);

    if (tab.image.pixelsBGRA.empty()) {
        renderer_.drawText(FontRole::UI, "Unable to decode image preview.", area.x + 24, area.y + 24, theme_.textMuted);
        renderer_.popClip();
        return;
    }

    int dw = std::max(16, static_cast<int>(tab.image.width * tab.imageZoom));
    int dh = std::max(16, static_cast<int>(tab.image.height * tab.imageZoom));
    // Auto-fit huge images on initial view
    if (tab.imageZoom == 1.0f && (dw > area.w - 40 || dh > area.h - 40)) {
        float sx = static_cast<float>(area.w - 40) / static_cast<float>(tab.image.width);
        float sy = static_cast<float>(area.h - 40) / static_cast<float>(tab.image.height);
        float fit = std::max(0.05f, std::min(sx, sy));
        dw = static_cast<int>(tab.image.width * fit);
        dh = static_cast<int>(tab.image.height * fit);
    }

    Rect imgRect(area.x + (area.w - dw) / 2, area.y + (area.h - dh) / 2, dw, dh);
    // Subtle checkerboard frame for transparent PNG/WEBP images
    renderer_.drawRect(imgRect, Color::hex(0x2A2A2A));
    renderer_.drawStrokeRect(imgRect.inset(-1), theme_.border, 1);
    renderer_.drawImageBGRA(imgRect, tab.image.pixelsBGRA.data(), tab.image.width, tab.image.height);
    renderer_.popClip();
}

void Workbench::renderMarkdownSurface(const Rect& area, EditorTab& tab, int scrollLine) {
    renderer_.pushClip(area);
    renderer_.drawRect(area, theme_.editorBg);

    auto blocks = SyntaxHighlighter::parseMarkdownPreview(*tab.doc);
    int y = area.y + 20 - scrollLine * 22;
    int leftX = area.x + 32;
    int maxW = std::max(100, area.w - 64);

    for (const MdBlock& b : blocks) {
        if (y > area.bottom()) break;
        switch (b.kind) {
            case MdBlockKind::H1:
                if (y + 34 >= area.y) {
                    renderer_.drawTextClipped(FontRole::UIBold, b.text, Rect(leftX, y, maxW, 26), theme_.textBright, false);
                    renderer_.drawLine(leftX, y + 28, leftX + maxW, y + 28, theme_.border);
                }
                y += 38;
                break;
            case MdBlockKind::H2:
                if (y + 30 >= area.y) {
                    renderer_.drawTextClipped(FontRole::UIBold, b.text, Rect(leftX, y, maxW, 24), theme_.synHeading, false);
                }
                y += 30;
                break;
            case MdBlockKind::H3:
                if (y + 24 >= area.y) {
                    renderer_.drawTextClipped(FontRole::UIBold, b.text, Rect(leftX, y, maxW, 22), theme_.synType, false);
                }
                y += 26;
                break;
            case MdBlockKind::Rule:
                if (y >= area.y) renderer_.drawLine(leftX, y + 6, leftX + maxW, y + 6, theme_.border);
                y += 16;
                break;
            case MdBlockKind::Bullet:
                if (y + 22 >= area.y) {
                    renderer_.drawCircleFilled(leftX + 8, y + 10, 3, theme_.textPrimary);
                    renderer_.drawTextClipped(FontRole::UI, b.text, Rect(leftX + 20, y, maxW - 20, 22), theme_.textPrimary, false);
                }
                y += 23;
                break;
            case MdBlockKind::Numbered:
                if (y + 22 >= area.y) {
                    renderer_.drawText(FontRole::UIBold, b.meta, leftX + 2, y + 2, theme_.accent);
                    renderer_.drawTextClipped(FontRole::UI, b.text, Rect(leftX + 26, y, maxW - 26, 22), theme_.textPrimary, false);
                }
                y += 23;
                break;
            case MdBlockKind::Quote:
                if (y + 24 >= area.y) {
                    renderer_.drawRect(Rect(leftX, y + 2, 3, 20), theme_.accent);
                    renderer_.drawTextClipped(FontRole::UI, b.text, Rect(leftX + 12, y, maxW - 12, 22), theme_.textMuted, false);
                }
                y += 26;
                break;
            case MdBlockKind::CodeFence: {
                int lines = 1;
                for (char c : b.text) if (c == '\n') ++lines;
                int boxH = lines * 19 + 16;
                if (y + boxH >= area.y) {
                    Rect cb(leftX, y, maxW, boxH);
                    renderer_.drawRoundedRect(cb, 5, theme_.sideBarBg, theme_.border);
                    size_t p = 0;
                    int cy = y + 8;
                    while (p <= b.text.size()) {
                        size_t nl = b.text.find('\n', p);
                        std::string ln = (nl == std::string::npos) ? b.text.substr(p) : b.text.substr(p, nl - p);
                        renderer_.drawTextClipped(FontRole::Code, ln, Rect(cb.x + 12, cy, cb.w - 24, 18), theme_.synString, false);
                        cy += 19;
                        if (nl == std::string::npos) break;
                        p = nl + 1;
                    }
                }
                y += boxH + 10;
                break;
            }
            case MdBlockKind::Paragraph:
                if (y + 22 >= area.y) {
                    renderer_.drawTextClipped(FontRole::UI, b.text, Rect(leftX, y, maxW, 22), theme_.textPrimary, false);
                }
                y += 24;
                break;
        }
    }
    renderer_.popClip();
}

Rect Workbench::findOverlayRect(const Rect& area) const {
    int width = std::min(320, area.w - 24);
    return width >= 120 ? Rect(area.right() - width - 12, area.y + 40, width, showReplaceRow_ ? 68 : 36) : Rect{};
}

void Workbench::renderFindOverlay(const Rect& editorRect) {
    Rect bar = findOverlayRect(editorRect);
    if (bar.isEmpty()) return;
    if (bar.contains(mouseX_, mouseY_)) hoverCandidate_.target = {};
    renderer_.drawRoundedRect(bar, 5, theme_.menuBg, theme_.menuBorder);

    Rect fInput(bar.x + 8, bar.y + 6, bar.w - 94, 24);
    renderer_.drawRoundedRect(fInput, 3, theme_.inputBg, focus_ == FocusTarget::FindInput ? theme_.inputFocusBorder : theme_.inputBorder);
    renderer_.drawTextClipped(FontRole::UI, findQuery_.empty() ? "Find" : findQuery_, fInput.inset(4),
                              findQuery_.empty() ? theme_.textMuted : theme_.textBright, false);

    Rect caseBtn(fInput.right() + 4, fInput.y + 2, 20, 20);
    if (findMatchCase_) renderer_.drawRoundedRect(caseBtn, 3, theme_.accent.withAlpha(110), theme_.accent);
    renderer_.drawText(FontRole::UISmall, "Aa", caseBtn.x + 2, caseBtn.y + 2, theme_.textPrimary);
    hoverInfo(caseBtn, "Match case");

    Rect nextBtn(caseBtn.right() + 4, fInput.y + 2, 24, 20);
    renderer_.drawRoundedRect(nextBtn, 3, theme_.hoverBg);
    Icons::drawUiIcon(renderer_, UiIcon::ChevronDown, nextBtn.x + 5, nextBtn.y + 4, 13, theme_.textPrimary);
    hoverInfo(nextBtn, "Find next match", "Enter");

    Rect closeBtn(bar.right() - 24, fInput.y + 2, 20, 20);
    Icons::drawUiIcon(renderer_, UiIcon::Close, closeBtn.x + 4, closeBtn.y + 4, 12, theme_.textPrimary);
    hoverInfo(closeBtn, "Close Find", "Esc");

    if (showReplaceRow_) {
        Rect rInput(bar.x + 8, bar.y + 36, bar.w - 94, 24);
        renderer_.drawRoundedRect(rInput, 3, theme_.inputBg, focus_ == FocusTarget::ReplaceInput ? theme_.inputFocusBorder : theme_.inputBorder);
        renderer_.drawTextClipped(FontRole::UI, replaceQuery_.empty() ? "Replace" : replaceQuery_, rInput.inset(4),
                                  replaceQuery_.empty() ? theme_.textMuted : theme_.textBright, false);

        Rect repAll(rInput.right() + 6, rInput.y + 1, 68, 22);
        renderer_.drawRoundedRect(repAll, 3, theme_.accent);
        renderer_.drawText(FontRole::UISmall, "All", repAll.x + 24, repAll.y + 3, Color::hex(0xFFFFFF));
        hoverInfo(repAll, "Replace all matches in this file");
    }
}

void Workbench::renderAutocompletePopup() {
    if (acItems_.empty()) return;
    int itemH = 22;
    int popW = 240;
    int popH = static_cast<int>(acItems_.size()) * itemH + 6;
    int px = std::clamp(acAnchorPx_.x, rEditorArea_.x + 20, std::max(rEditorArea_.x + 20, rEditorArea_.right() - popW - 10));
    int py = acAnchorPx_.y + 2;
    if (py + popH > rEditorArea_.bottom()) py = acAnchorPx_.y - popH - 20;

    Rect pop(px, py, popW, popH);
    renderer_.drawRoundedRect(pop, 4, theme_.menuBg, theme_.menuBorder);
    for (size_t i = 0; i < acItems_.size(); ++i) {
        Rect ir(pop.x + 3, pop.y + 3 + static_cast<int>(i) * itemH, pop.w - 6, itemH);
        bool sel = (static_cast<int>(i) == acSelected_);
        if (sel) renderer_.drawRoundedRect(ir, 3, theme_.menuHoverBg);
        renderer_.drawText(FontRole::UISmall, "abc", ir.x + 5, ir.y + 3, theme_.synType);
        renderer_.drawTextClipped(FontRole::Code, acItems_[i], Rect(ir.x + 32, ir.y, ir.w - 36, ir.h),
                                  sel ? Color::hex(0xFFFFFF) : theme_.textPrimary);
    }
}

// ============================================================================
// Bottom Panel (Problems, Output, Debug Console, Terminal + Right Shell List, Ports)
// ============================================================================

void Workbench::renderBottomPanel() {
    renderer_.drawRect(rBottomPanel_, theme_.panelBg);
    renderer_.drawLine(rBottomPanel_.x, rBottomPanel_.y, rBottomPanel_.right(), rBottomPanel_.y, theme_.border);

    int tabH = 32;
    const char* tabLabels[5] = {"Problems", "Output", "Debug Console", "Terminal", "Ports"};
    int tx = rBottomPanel_.x + 12;
    renderer_.pushClip(Rect(rBottomPanel_.x, rBottomPanel_.y, rBottomPanel_.w - 104, tabH));
    for (int i = 0; i < 5; ++i) {
        std::string lbl = tabLabels[i];
        if (i == 0 && !terminals_.diagnostics().empty()) {
            lbl += " (" + std::to_string(terminals_.diagnostics().size()) + ")";
        }
        int tw = renderer_.measureText(FontRole::UI, lbl) + 18;
        Rect tr(tx, rBottomPanel_.y, tw, tabH);
        bool act = (static_cast<int>(bottomTab_) == i);
        renderer_.drawText(FontRole::UI, lbl, tr.x + 9, tr.y + 7, act ? theme_.textBright : theme_.textMuted);
        if (act) {
            renderer_.drawRect(Rect(tr.x + 8, tr.bottom() - 2, tr.w - 16, 2), theme_.accent);
        }
        tx += tw;
    }
    renderer_.popClip();

    // Panel right action buttons (+ New Terminal, Split, Maximize ^, Close X)
    Rect btnClose(rBottomPanel_.right() - 28, rBottomPanel_.y + 5, 22, 22);
    Rect btnMax(rBottomPanel_.right() - 52, rBottomPanel_.y + 5, 22, 22);
    Rect btnSplit(rBottomPanel_.right() - 78, rBottomPanel_.y + 5, 22, 22);
    Rect btnNew(rBottomPanel_.right() - 102, rBottomPanel_.y + 5, 22, 22);
    Icons::drawUiIcon(renderer_, UiIcon::Plus, btnNew.x + 4, btnNew.y + 4, 14, theme_.textPrimary);
    Icons::drawUiIcon(renderer_, UiIcon::SplitEditorRight, btnSplit.x + 4, btnSplit.y + 4, 14, theme_.textPrimary);
    Icons::drawUiIcon(renderer_, bottomPanelMaximized_ ? UiIcon::ChevronDown : UiIcon::ChevronRight, btnMax.x + 4, btnMax.y + 4, 14, theme_.textPrimary);
    Icons::drawUiIcon(renderer_, UiIcon::Close, btnClose.x + 4, btnClose.y + 4, 14, theme_.textPrimary);
    hoverInfo(btnNew, "New Terminal", "Ctrl+Shift+`");
    hoverInfo(btnSplit, terminals_.isSplit() ? "Exit split terminal" : "Split Terminal", "Ctrl+Shift+5");
    hoverInfo(btnMax, bottomPanelMaximized_ ? "Restore panel size" : "Maximize panel");
    hoverInfo(btnClose, "Hide the bottom panel", "Ctrl+J");

    Rect body(rBottomPanel_.x, rBottomPanel_.y + tabH, rBottomPanel_.w, std::max(0, rBottomPanel_.h - tabH));
    renderer_.pushClip(body);

    if (bottomTab_ == BottomPanelTab::Problems) {
        const auto& diags = terminals_.diagnostics();
        if (diags.empty()) {
            renderer_.drawText(FontRole::UI, "No problems have been detected in the workspace.", body.x + 16, body.y + 10, theme_.textMuted);
        } else {
            for (size_t i = 0; i < diags.size() && static_cast<int>(i * 22) < body.h; ++i) {
                Rect dr(body.x, body.y + static_cast<int>(i * 22), body.w, 22);
                if (dr.contains(mouseX_, mouseY_)) renderer_.drawRect(dr, theme_.listHoverBg);
                Icons::drawUiIcon(renderer_, diags[i].isError ? UiIcon::ErrorCircle : UiIcon::WarningTriangle,
                                  dr.x + 12, dr.y + 4, 14, diags[i].isError ? theme_.errorFg : theme_.warningFg);
                std::string text = getFileName(diags[i].filePath) + ":" + std::to_string(diags[i].line + 1) + " - " + diags[i].message;
                hoverInfo(dr, diags[i].message);
                renderer_.drawTextClipped(FontRole::UI, text, Rect(dr.x + 32, dr.y, dr.w - 38, dr.h), theme_.textPrimary);
            }
        }
    } else if (bottomTab_ == BottomPanelTab::Output || bottomTab_ == BottomPanelTab::DebugConsole) {
        const auto& logs = terminals_.outputLogs();
        if (logs.empty()) {
            renderer_.drawText(FontRole::Code, "[Tiny VS] Ready. Zero background Electron/Node processes running.", body.x + 16, body.y + 10, theme_.textMuted);
        } else {
            for (size_t i = 0; i < logs.size() && static_cast<int>(i * 20) < body.h; ++i) {
                renderer_.drawText(FontRole::Code, logs[i], body.x + 16, body.y + 6 + static_cast<int>(i * 20), theme_.textPrimary);
            }
        }
    } else if (bottomTab_ == BottomPanelTab::Ports) {
        renderer_.drawText(FontRole::UI, "No forwarded ports. Run a local dev server in Terminal to inspect.", body.x + 16, body.y + 10, theme_.textMuted);
    } else {
        // Terminal View + Right-hand Active Shell Switcher List (Matches Screenshots 2-10!)
        int shellListW = (body.w > 420) ? 130 : 0;
        Rect termArea(body.x, body.y, body.w - shellListW, body.h);
        Rect listArea(body.right() - shellListW, body.y, shellListW, body.h);

        if (terminals_.isSplit() && terminals_.count() >= 2) {
            int hw = termArea.w / 2;
            renderTerminalCanvas(Rect(termArea.x, termArea.y, hw, termArea.h),
                                 terminals_.sessionAt(0), focus_ == FocusTarget::Terminal && terminals_.activeIndex() == 0);
            renderer_.drawLine(termArea.x + hw, termArea.y, termArea.x + hw, termArea.bottom(), theme_.border);
            renderTerminalCanvas(Rect(termArea.x + hw + 1, termArea.y, termArea.w - hw - 1, termArea.h),
                                 terminals_.sessionAt(1), focus_ == FocusTarget::Terminal && terminals_.activeIndex() == 1);
        } else {
            renderTerminalCanvas(termArea, terminals_.activeSession(), focus_ == FocusTarget::Terminal);
        }

        if (shellListW > 0) {
            renderer_.drawLine(listArea.x, listArea.y, listArea.x, listArea.bottom(), theme_.border);
            for (int i = 0; i < terminals_.count(); ++i) {
                TerminalSession* s = terminals_.sessionAt(i);
                Rect sr(listArea.x + 1, listArea.y + i * 24, listArea.w - 1, 24);
                bool act = (i == terminals_.activeIndex());
                if (act) renderer_.drawRect(sr, theme_.listActiveSelectionBg);
                else if (sr.contains(mouseX_, mouseY_)) renderer_.drawRect(sr, theme_.listHoverBg);

                Icons::drawUiIcon(renderer_, UiIcon::TerminalPrompt, sr.x + 6, sr.y + 5, 14, theme_.textPrimary);
                renderer_.drawTextClipped(FontRole::UI, s ? s->title() : "shell", Rect(sr.x + 24, sr.y, sr.w - 44, sr.h),
                                          act ? theme_.textBright : theme_.textPrimary);
                Icons::drawUiIcon(renderer_, UiIcon::Trash, sr.right() - 18, sr.y + 5, 13, theme_.textMuted);
                hoverInfo(sr, s ? std::string_view(s->title()) : std::string_view("Switch terminal"));
                hoverInfo(Rect(sr.right() - 22, sr.y, 22, sr.h), "Close terminal");
            }
        }
    }

    renderer_.popClip();
}

void Workbench::renderTerminalCanvas(const Rect& area, TerminalSession* sess, bool activeFocus) {
    if (area.isEmpty() || !sess) return;
    FontMetrics fm = renderer_.fontMetrics(FontRole::Code);
    int charW = std::max(6, fm.aveCharWidth);
    int lineH = std::max(15, fm.height + 2);
    int visCols = std::max(20, (area.w - 16) / charW);
    int visRows = std::max(4, (area.h - 8) / lineH);
    sess->resizeGrid(visCols, visRows);

    auto snap = sess->getSnapshot();
    int totalLines = static_cast<int>(snap.lines.size());
    int startRow = std::max(0, totalLines - visRows);

    renderer_.pushClip(area);
    std::string runBuf;
    for (int r = 0; r < visRows && (startRow + r) < totalLines; ++r) {
        const TermLine& tl = snap.lines[static_cast<size_t>(startRow + r)];
        int y = area.y + 4 + r * lineH;
        for (size_t c = 0; c < tl.cells.size(); ++c) {
            const TermCell& cell = tl.cells[c];
            int x = area.x + 10 + static_cast<int>(c) * charW;
            if (x >= area.right()) break;
            if (cell.bg.a > 0) {
                renderer_.drawRect(Rect(x, y, charW, lineH), cell.bg);
            }
            if (cell.ch != ' ' && cell.ch != 0) {
                runBuf.clear();
                utf8Append(runBuf, cell.ch);
                renderer_.drawText(cell.bold ? FontRole::CodeBold : FontRole::Code, runBuf, x, y, cell.fg);
            }
        }
    }

    // Terminal Cursor
    int curRelRow = snap.cursorRow - startRow;
    if (curRelRow >= 0 && curRelRow < visRows) {
        int cx = area.x + 10 + snap.cursorCol * charW;
        int cy = area.y + 4 + curRelRow * lineH;
        if (activeFocus) {
            if (cursorBlinkOn_) renderer_.drawRect(Rect(cx, cy + 1, charW, lineH - 2), theme_.textPrimary.withAlpha(190));
        } else {
            renderer_.drawStrokeRect(Rect(cx, cy + 1, charW, lineH - 2), theme_.textMuted, 1);
        }
    }
    renderer_.popClip();
}

// ============================================================================
// Right Secondary Side Bar — Native Multi-Provider AI Agent Panel (Matches Screenshots 1-3, 6-10)
// ============================================================================

void Workbench::renderAgentSidebar() {
    renderer_.drawRect(rRightAgent_, theme_.sideBarBg);
    renderer_.drawLine(rRightAgent_.x, rRightAgent_.y, rRightAgent_.x, rRightAgent_.bottom(), theme_.border);

    renderer_.pushClip(rRightAgent_);

    // Top Header Bar
    int hdrH = 34;
    Rect btnHist(rRightAgent_.x + 8, rRightAgent_.y + 6, 22, 22);
    Rect btnKey(rRightAgent_.right() - 88, rRightAgent_.y + 6, 36, 22);
    Rect btnNew(rRightAgent_.right() - 48, rRightAgent_.y + 6, 20, 22);
    Rect btnClose(rRightAgent_.right() - 26, rRightAgent_.y + 6, 20, 22);

    Icons::drawUiIcon(renderer_, UiIcon::HistoryClock, btnHist.x + 3, btnHist.y + 3, 16,
                      showAgentHistory_ ? theme_.accent : theme_.textPrimary);
    renderer_.drawText(FontRole::UIBold, "Agent", btnHist.right() + 6, rRightAgent_.y + 8, theme_.textBright);

    renderer_.drawRoundedRect(btnKey, 4, btnKey.contains(mouseX_, mouseY_) ? theme_.accent : theme_.hoverBg, theme_.border);
    renderer_.drawText(FontRole::UISmall, "Key", btnKey.x + 7, btnKey.y + 3, theme_.textBright);
    Icons::drawUiIcon(renderer_, UiIcon::Plus, btnNew.x + 3, btnNew.y + 4, 14, theme_.textPrimary);
    Icons::drawUiIcon(renderer_, UiIcon::Close, btnClose.x + 3, btnClose.y + 4, 14, theme_.textPrimary);
    hoverInfo(btnHist, showAgentHistory_ ? "Hide conversation history" : "Show conversation history");
    hoverInfo(btnKey, "Configure API key");
    hoverInfo(btnNew, "New conversation");
    hoverInfo(btnClose, "Hide the AI Agent", "Ctrl+Alt+B");
    renderer_.drawLine(rRightAgent_.x, rRightAgent_.y + hdrH, rRightAgent_.right(), rRightAgent_.y + hdrH, theme_.border);

    // Composer Box at Bottom
    int compH = 92;
    Rect compBox(rRightAgent_.x + 10, rRightAgent_.bottom() - compH - 10, rRightAgent_.w - 20, compH);
    bool agentFocused = (focus_ == FocusTarget::AgentInput);
    renderer_.drawRoundedRect(compBox, 8, theme_.inputBg, agentFocused ? theme_.inputFocusBorder : theme_.inputBorder);

    // Active file context pill inside composer
    std::string ctxLabel = activeTab() ? ("@ " + activeTab()->doc->displayName()) : "@ workspace";
    renderer_.drawTextClipped(FontRole::UISmall, ctxLabel, Rect(compBox.x + 10, compBox.y + 6, compBox.w - 20, 16), theme_.textMuted);

    std::string promptDisp = agentInput_.empty() && !agentFocused
                                 ? "Ask anything, @ to mention..."
                                 : agentInput_;
    renderer_.drawTextClipped(FontRole::UI, promptDisp, Rect(compBox.x + 10, compBox.y + 26, compBox.w - 20, 30),
                              (agentInput_.empty() && !agentFocused) ? theme_.textMuted : theme_.textBright, false);

    // Provider / Model Picker Pill + Send Arrow Button (Matches Screenshot 10!)
    const auto& presets = AgentPanel::presets();
    std::string provLabel = std::string(presets[static_cast<size_t>(agent_.providerIndex())].providerName) + "  v";
    Rect modelBtn(compBox.x + 8, compBox.bottom() - 28, std::min(compBox.w - 52, renderer_.measureText(FontRole::UISmall, provLabel) + 22), 22);
    rAgentModelButton_ = modelBtn;
    renderer_.drawRoundedRect(modelBtn, 4, theme_.hoverBg);
    Icons::drawUiIcon(renderer_, UiIcon::SparkleAI, modelBtn.x + 4, modelBtn.y + 4, 13, theme_.accent);
    hoverInfo(modelBtn, "Choose an AI provider");
    renderer_.drawTextClipped(FontRole::UISmall, provLabel, Rect(modelBtn.x + 20, modelBtn.y, modelBtn.w - 24, modelBtn.h), theme_.textPrimary);

    Rect sendBtn(compBox.right() - 32, compBox.bottom() - 30, 24, 24);
    renderer_.drawCircleFilled(sendBtn.x + 12, sendBtn.y + 12, 11, agent_.isBusy() ? theme_.warningFg : theme_.accent);
    Icons::drawUiIcon(renderer_, agent_.isBusy() ? UiIcon::Close : UiIcon::SendArrow, sendBtn.x + 5, sendBtn.y + 5, 14, Color::hex(0xFFFFFF));
    hoverInfo(sendBtn, agent_.isBusy() ? "Stop response" : "Send message", agent_.isBusy() ? "" : "Enter");

    // Message History / Greeting Body
    Rect chatArea(rRightAgent_.x + 1, rRightAgent_.y + hdrH + 1, rRightAgent_.w - 2, compBox.y - (rRightAgent_.y + hdrH) - 8);
    renderer_.pushClip(chatArea);

    if (showAgentHistory_) {
        // Conversations Drawer (Matches Screenshots 6 & 7!)
        Rect newConvBtn(chatArea.x + 12, chatArea.y + 10, chatArea.w - 24, 28);
        renderer_.drawRoundedRect(newConvBtn, 5, theme_.hoverBg, theme_.border);
        renderer_.drawText(FontRole::UI, "+  New Conversation", newConvBtn.x + 12, newConvBtn.y + 5, theme_.textBright);
        renderer_.drawText(FontRole::UISmall, "Conversations", chatArea.x + 14, chatArea.y + 48, theme_.textMuted);

        for (int i = 0; i < agent_.conversationCount(); ++i) {
            Rect cr(chatArea.x + 8, chatArea.y + 70 + i * 28, chatArea.w - 16, 26);
            bool act = (i == agent_.activeConversationIndex());
            if (act) renderer_.drawRoundedRect(cr, 4, theme_.listActiveSelectionBg);
            else if (cr.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(cr, 4, theme_.listHoverBg);
            renderer_.drawTextClipped(FontRole::UI, agent_.conversationTitle(i), cr.inset(6), act ? theme_.textBright : theme_.textPrimary);
        }
    } else {
        auto msgs = agent_.activeMessagesSnapshot();
        if (msgs.empty()) {
            // Empty State Greeting (Matches Screenshots 2 & 3!)
            int cx = chatArea.x + chatArea.w / 2;
            int cy = chatArea.y + chatArea.h / 2 - 20;
            renderer_.drawAppLogo(cx - 28, cy - 52, 56, 75);
            hoverInfo(Rect(cx - 28, cy - 52, 56, 56), "Tiny VS Agent");
            std::string greet = "What should we build today?";
            renderer_.drawText(FontRole::UIBold, greet, cx - renderer_.measureText(FontRole::UIBold, greet) / 2, cy + 16, theme_.textBright);
            std::string sub = "Supports Gemini, NVIDIA NIM, OpenAI, OpenRouter, Grok & Ollama";
            renderer_.drawTextClipped(FontRole::UISmall, sub, Rect(chatArea.x + 14, cy + 42, chatArea.w - 28, 20), theme_.textMuted);
        } else {
            int y = chatArea.y + 10 - agentScrollY_;
            int wrapCols = std::max(22, (chatArea.w - 36) / std::max(6, renderer_.fontMetrics(FontRole::UI).aveCharWidth));

            for (size_t m = 0; m < msgs.size(); ++m) {
                const ChatMessage& msg = msgs[m];
                // Word/char wrap into visual lines
                std::vector<std::string> wrapped;
                size_t p = 0;
                const std::string& txt = msg.content.empty() && !msg.isUser && agent_.isBusy() ? "Thinking..." : msg.content;
                while (p <= txt.size()) {
                    size_t nl = txt.find('\n', p);
                    std::string para = (nl == std::string::npos) ? txt.substr(p) : txt.substr(p, nl - p);
                    if (para.empty()) {
                        wrapped.push_back("");
                    } else {
                        for (size_t k = 0; k < para.size(); k += static_cast<size_t>(wrapCols)) {
                            wrapped.push_back(para.substr(k, static_cast<size_t>(wrapCols)));
                        }
                    }
                    if (nl == std::string::npos) break;
                    p = nl + 1;
                }

                int bubbleH = static_cast<int>(wrapped.size()) * 19 + 16;
                if (msg.isUser) {
                    Rect ub(chatArea.x + 18, y, chatArea.w - 28, bubbleH);
                    renderer_.drawRoundedRect(ub, 7, theme_.inputBg, theme_.border);
                    for (size_t l = 0; l < wrapped.size(); ++l) {
                        renderer_.drawText(FontRole::UI, wrapped[l], ub.x + 10, ub.y + 8 + static_cast<int>(l) * 19, theme_.textBright);
                    }
                } else {
                    for (size_t l = 0; l < wrapped.size(); ++l) {
                        renderer_.drawText(FontRole::UI, wrapped[l], chatArea.x + 12, y + 4 + static_cast<int>(l) * 19, theme_.textPrimary);
                    }
                    if (!msg.proposedCode.empty() && activeTab()) {
                        Rect applyBtn(chatArea.x + 12, y + bubbleH, 168, 24);
                        renderer_.drawRoundedRect(applyBtn, 4, theme_.accent);
                        renderer_.drawText(FontRole::UISmall, "Apply Code to Editor", applyBtn.x + 14, applyBtn.y + 4, Color::hex(0xFFFFFF));
                        bubbleH += 30;
                    }
                }
                y += bubbleH + 12;
            }
        }
    }
    renderer_.popClip();

    // Model / Provider Popup Selector (Matches Screenshot 10!)
    if (showModelPopup_) {
        int itemH = 26;
        int popH = static_cast<int>(presets.size()) * itemH + 34;
        Rect pop(compBox.x, compBox.y - popH - 4, compBox.w, popH);
        if (pop.contains(mouseX_, mouseY_)) hoverCandidate_.target = {};
        renderer_.drawRoundedRect(pop, 6, theme_.menuBg, theme_.menuBorder);
        renderer_.drawText(FontRole::UISmall, "Select AI Provider (Bring Your Own Key)", pop.x + 10, pop.y + 6, theme_.textMuted);
        for (size_t i = 0; i < presets.size(); ++i) {
            Rect ir(pop.x + 4, pop.y + 26 + static_cast<int>(i) * itemH, pop.w - 8, itemH);
            bool sel = (static_cast<int>(i) == agent_.providerIndex());
            if (ir.contains(mouseX_, mouseY_) || sel) {
                renderer_.drawRoundedRect(ir, 4, sel ? theme_.menuHoverBg : theme_.hoverBg);
            }
            Icons::drawUiIcon(renderer_, UiIcon::SparkleAI, ir.x + 6, ir.y + 6, 13, theme_.accent);
            std::string rowTxt = std::string(presets[i].providerName) + " (" + presets[i].defaultModel + ")";
            renderer_.drawTextClipped(FontRole::UI, rowTxt, Rect(ir.x + 24, ir.y, ir.w - 44, ir.h), theme_.textBright);
            if (sel) Icons::drawUiIcon(renderer_, UiIcon::Check, ir.right() - 18, ir.y + 6, 13, theme_.textBright);
            hoverInfo(ir, sel ? "Current AI provider" : "Select AI provider");
        }
    }

    renderer_.popClip();
}

// ============================================================================
// Status Bar, Dropdown Menus & Command Palette
// ============================================================================

void Workbench::renderStatusBar() {
    renderer_.drawRect(rStatusBar_, theme_.statusBarBg);
    renderer_.drawLine(0, rStatusBar_.y, rStatusBar_.w, rStatusBar_.y, theme_.border);

    int lx = 12;
    if (!workspace_.gitBranch().empty()) {
        Icons::drawUiIcon(renderer_, UiIcon::GitBranch, lx, rStatusBar_.y + 4, 14, theme_.statusBarFg);
        hoverInfo(Rect(lx, rStatusBar_.y, 16, rStatusBar_.h), "Current Git branch");
        lx += 18;
        lx += renderer_.drawText(FontRole::UI, workspace_.gitBranch(), lx, rStatusBar_.y + 2, theme_.statusBarFg) + 14;
    }

    // Diagnostics Errors & Warnings count
    Icons::drawUiIcon(renderer_, UiIcon::ErrorCircle, lx, rStatusBar_.y + 4, 14, theme_.statusBarFg);
    hoverInfo(Rect(lx, rStatusBar_.y, 16, rStatusBar_.h), "Errors in the Problems panel");
    lx += 16;
    lx += renderer_.drawText(FontRole::UI, std::to_string(terminals_.errorCount()), lx, rStatusBar_.y + 2, theme_.statusBarFg) + 8;
    Icons::drawUiIcon(renderer_, UiIcon::WarningTriangle, lx, rStatusBar_.y + 4, 14, theme_.statusBarFg);
    hoverInfo(Rect(lx, rStatusBar_.y, 16, rStatusBar_.h), "Warnings in the Problems panel");
    lx += 16;
    lx += renderer_.drawText(FontRole::UI, std::to_string(terminals_.warningCount()), lx, rStatusBar_.y + 2, theme_.statusBarFg) + 16;

    // Live Tiny VS Memory Footprint Indicator (Proves ultra-low RAM!)
    if (cachedRamBytes_ > 0) {
        std::string ramStr = "RAM: " + formatByteSize(cachedRamBytes_);
        lx += renderer_.drawText(FontRole::UISmall, ramStr, lx, rStatusBar_.y + 4, theme_.textMuted) + 16;
    }

    // Right-aligned Status Items (Matches Screenshots 1-10!)
    std::string rightInfo;
    if (const EditorTab* t = activeTab()) {
        if (t->mode == TabContentMode::ImagePreview && t->image.width > 0) {
            char ibuf[128];
            std::snprintf(ibuf, sizeof(ibuf), "%d%%   %dx%d   %s",
                          static_cast<int>(t->imageZoom * 100.0f),
                          t->image.width, t->image.height,
                          formatByteSize(t->image.fileBytes).c_str());
            rightInfo = ibuf;
        } else {
            TextPos tp = t->doc->offsetToPos(t->doc->primaryCursor().head);
            char cbuf[196];
            if (t->doc->cursors().size() > 1) {
                std::snprintf(cbuf, sizeof(cbuf), "%zu cursors   Ln %zu, Col %zu   Spaces: %d   UTF-8   %s   %s",
                              t->doc->cursors().size(), tp.line + 1, tp.col + 1, t->doc->tabSize(),
                              t->doc->isCrlf() ? "CRLF" : "LF", t->langProfile.name);
            } else {
                std::snprintf(cbuf, sizeof(cbuf), "Ln %zu, Col %zu   Spaces: %d   UTF-8   %s   %s",
                              tp.line + 1, tp.col + 1, t->doc->tabSize(),
                              t->doc->isCrlf() ? "CRLF" : "LF", t->langProfile.name);
            }
            rightInfo = cbuf;
            if (t->mode == TabContentMode::Code && codeFontSize_ != DEFAULT_CODE_FONT_PX) {
                rightInfo += "   " + std::to_string(codeFontSize_) + " px";
            }
        }
    }

    int rw = renderer_.measureText(FontRole::UI, rightInfo);
    int rx = rStatusBar_.right() - 12 - rw;
    if (rx > lx + 20) {
        renderer_.drawTextClipped(FontRole::UI, rightInfo, Rect(rx, rStatusBar_.y, rw + 1, rStatusBar_.h), theme_.statusBarFg);
    } else {
        rx = rStatusBar_.right();
    }
    if (waitingCtrlKChord_) {
        renderer_.drawTextClipped(FontRole::UI, "Ctrl+K · Waiting for the next key", Rect(lx, rStatusBar_.y, rx - lx - 12, rStatusBar_.h), theme_.statusBarFg);
    } else if (!statusToast_.empty()) {
        renderer_.drawTextClipped(FontRole::UI, statusToast_, Rect(lx, rStatusBar_.y, rx - lx - 12, rStatusBar_.h), theme_.textMuted);
    }
}

void Workbench::renderOpenDropdownMenu() {
    if (openMenuIdx_ < 0 || openMenuIdx_ >= static_cast<int>(menus_.size())) return;
    const TopMenu& menu = menus_[static_cast<size_t>(openMenuIdx_)];

    int menuW = 220;
    int totalH = 8;
    for (const MenuEntry& e : menu.items) {
        int labelWidth = renderer_.measureText(FontRole::UI, e.label);
        int shortcutWidth = renderer_.measureText(FontRole::UI, e.shortcut);
        menuW = std::max(menuW, labelWidth + (e.commandId.empty() ? 144 : shortcutWidth + 56));
        totalH += menuRowAdvance(e);
    }
    menuW = std::min(menuW, renderer_.width());
    int availableHeight = std::max(0, renderer_.height() - rTitleBar_.bottom());
    int height = std::min(availableHeight, totalH);
    menuScrollLimit_ = totalH - height;
    menuScrollOffset_ = std::clamp(menuScrollOffset_, 0, menuScrollLimit_);
    openMenuBox_ = Rect(std::min(menu.headerRect.x, renderer_.width() - menuW), rTitleBar_.bottom(), menuW, height);
    uiSizeMinus_ = uiSizeReset_ = uiSizePlus_ = {};
    renderer_.drawRoundedRect(openMenuBox_, 5, theme_.menuBg, theme_.menuBorder);
    renderer_.pushClip(openMenuBox_.inset(1));

    int curY = openMenuBox_.y + 4 - menuScrollOffset_;
    for (const MenuEntry& e : menu.items) {
        Rect row(openMenuBox_.x + 4, curY, openMenuBox_.w - 8, menuRowHeight(e));
        curY += menuRowAdvance(e);
        if (row.bottom() < openMenuBox_.y || row.y >= openMenuBox_.bottom()) continue;
        if (e.separatorAfter) {
            renderer_.drawLine(openMenuBox_.x + 10, row.bottom() + 4, openMenuBox_.right() - 10, row.bottom() + 4, theme_.border);
        }
        if (e.commandId.empty()) {
            renderUiSizeControl(row);
            continue;
        }
        bool hov = row.contains(mouseX_, mouseY_);
        if (hov) renderer_.drawRoundedRect(row, 4, theme_.menuHoverBg);

        if (e.checked) {
            Icons::drawUiIcon(renderer_, UiIcon::Check, row.x + 5, row.y + 5, 13, hov ? Color::hex(0xFFFFFF) : theme_.textPrimary);
            hoverInfo(Rect(row.x + 2, row.y, 22, row.h), e.label, e.shortcut);
        }
        int sw = renderer_.measureText(FontRole::UI, e.shortcut);
        bool showShortcut = sw > 0 && row.w > sw + 116;
        renderer_.drawTextClipped(FontRole::UI, e.label, Rect(row.x + 24, row.y, row.w - 34 - (showShortcut ? sw + 12 : 0), row.h),
                                  hov ? Color::hex(0xFFFFFF) : theme_.textPrimary);

        if (showShortcut) {
            renderer_.drawText(FontRole::UI, e.shortcut, row.right() - sw - 10, row.y + 3,
                               hov ? Color::hex(0xFFFFFF) : theme_.textMuted);
        }
    }
    renderer_.popClip();
}

void Workbench::renderUiSizeControl(const Rect& row) {
    int controlsWidth = std::min(106, row.w - 12);
    if (controlsWidth < 72) return;
    Rect controls(row.right() - controlsWidth - 8, row.y + 5, controlsWidth, row.h - 10);
    uiSizeMinus_ = Rect(controls.x, controls.y, 27, controls.h);
    uiSizePlus_ = Rect(controls.right() - 27, controls.y, 27, controls.h);
    uiSizeReset_ = Rect(uiSizeMinus_.right(), controls.y, controls.w - 54, controls.h);
    renderer_.drawTextClipped(FontRole::UI, "Tiny VS Size", Rect(row.x + 24, row.y, controls.x - row.x - 32, row.h), theme_.textBright);
    renderer_.drawRoundedRect(controls, 4, theme_.inputBg, theme_.inputBorder);

    auto drawStep = [&](const Rect& button, UiIcon icon, bool enabled, const char* label) {
        if (enabled && button.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(button.inset(1), 3, theme_.hoverBg);
        Icons::drawUiIcon(renderer_, icon, button.x + (button.w - 14) / 2, button.y + (button.h - 14) / 2, 14,
                          enabled ? theme_.textBright : theme_.textMuted.withAlpha(130));
        hoverInfo(button, label);
    };
    drawStep(uiSizeMinus_, UiIcon::Minimize, uiScalePercent_ > UI_SCALE_MIN,
             uiScalePercent_ > UI_SCALE_MIN ? "Decrease Tiny VS size" : "Minimum Tiny VS size");
    drawStep(uiSizePlus_, UiIcon::Plus, uiScalePercent_ < UI_SCALE_MAX,
             uiScalePercent_ < UI_SCALE_MAX ? "Increase Tiny VS size" : "Maximum Tiny VS size");
    if (uiSizeReset_.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(uiSizeReset_.inset(1), 3, theme_.hoverBg);
    std::string zoom = std::to_string(uiScalePercent_) + "%";
    int textWidth = renderer_.measureText(FontRole::UI, zoom);
    int offset = std::max(0, (uiSizeReset_.w - textWidth) / 2);
    renderer_.drawTextClipped(FontRole::UI, zoom, Rect(uiSizeReset_.x + offset, uiSizeReset_.y, uiSizeReset_.w - offset, uiSizeReset_.h), theme_.textPrimary);
    hoverInfo(uiSizeReset_, "Reset Tiny VS size to 100%");
}

void Workbench::renderCommandPalette() {
    int palW = std::min(580, renderer_.width() - 40);
    int palX = (renderer_.width() - palW) / 2;
    int palY = rTitleBar_.bottom() + 6;

    std::vector<std::pair<std::string, std::string>> rows; // (left, right)
    std::string placeholder;

    if (paletteMode_ == PaletteMode::Commands) {
        placeholder = "Type the name of a command to run...";
        std::string q = toLowerAscii(paletteInput_);
        for (const auto& c : commands_) {
            if (q.empty() || toLowerAscii(c.title).find(q) != std::string::npos) {
                rows.push_back({c.title, c.shortcut});
                if (rows.size() >= 12) break;
            }
        }
    } else if (paletteMode_ == PaletteMode::QuickOpenFiles) {
        placeholder = "Search files by name (Ctrl+P)...";
        auto files = workspace_.queryQuickOpen(paletteInput_, 12);
        for (const auto& f : files) rows.push_back({f.relPath, ""});
    } else if (paletteMode_ == PaletteMode::RecentFolders) {
        placeholder = recentFolders_.empty() ? "No recent folders" : "Search recent folders";
        for (size_t i : matchingRecentFolders(paletteInput_)) {
            rows.push_back({folderLabel(recentFolders_[i]), recentFolders_[i]});
        }
    } else if (paletteMode_ == PaletteMode::OpenFolderPrompt) {
        placeholder = "Enter a folder path and press Enter";
    } else if (paletteMode_ == PaletteMode::GoToLine) {
        placeholder = "Type a line number (1.." + std::to_string(activeTab() ? activeTab()->doc->lineCount() : 1) + ") and press Enter";
    } else if (paletteMode_ == PaletteMode::NewFilePrompt) {
        placeholder = "Enter new relative file path (e.g. src/app.py) and press Enter";
    } else if (paletteMode_ == PaletteMode::NewFolderPrompt) {
        placeholder = "Enter new folder path and press Enter";
    } else if (paletteMode_ == PaletteMode::ApiKeyPrompt) {
        placeholder = "Paste API Key for " + std::string(AgentPanel::presets()[static_cast<size_t>(agent_.providerIndex())].providerName) + " (Ctrl+V, Enter)";
    } else if (paletteMode_ == PaletteMode::ModelNamePrompt) {
        placeholder = "Enter model ID and press Enter";
    }

    int itemH = 26;
    int maxRows = std::max(0, (rStatusBar_.y - palY - 52) / itemH);
    if (static_cast<int>(rows.size()) > maxRows) rows.resize(static_cast<size_t>(maxRows));
    int palH = 44 + static_cast<int>(rows.size()) * itemH + (rows.empty() ? 0 : 8);
    Rect box(palX, palY, palW, palH);
    rPaletteBox_ = box;
    paletteRowCount_ = static_cast<int>(rows.size());
    renderer_.drawRoundedRect(box, 6, theme_.menuBg, theme_.menuBorder);

    Rect inp(box.x + 8, box.y + 8, box.w - 16, 28);
    renderer_.drawRoundedRect(inp, 4, theme_.inputBg, theme_.inputFocusBorder);

    std::string shownText = paletteInput_;
    if (paletteMode_ == PaletteMode::ApiKeyPrompt && shownText.size() > 8) {
        shownText = shownText.substr(0, 5) + std::string(shownText.size() - 5, '*');
    }
    renderer_.drawTextClipped(FontRole::UI, shownText.empty() ? placeholder : shownText, inp.inset(5),
                              shownText.empty() ? theme_.textMuted : theme_.textBright, false);

    paletteSelected_ = std::clamp(paletteSelected_, 0, std::max(0, static_cast<int>(rows.size()) - 1));
    for (size_t i = 0; i < rows.size(); ++i) {
        Rect r(box.x + 6, box.y + 42 + static_cast<int>(i) * itemH, box.w - 12, itemH);
        bool sel = (static_cast<int>(i) == paletteSelected_);
        if (sel) renderer_.drawRoundedRect(r, 4, theme_.menuHoverBg);
        else if (r.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(r, 4, theme_.hoverBg);

        if (paletteMode_ == PaletteMode::QuickOpenFiles) {
            Icons::drawFileIcon(renderer_, rows[i].first, r.x + 6, r.y + 5, 16);
            hoverInfo(r, rows[i].first, "Enter");
            renderer_.drawTextClipped(FontRole::UI, rows[i].first, Rect(r.x + 26, r.y, r.w - 30, r.h),
                                      sel ? Color::hex(0xFFFFFF) : theme_.textPrimary);
        } else if (paletteMode_ == PaletteMode::RecentFolders) {
            Color foreground = sel ? Color::hex(0xFFFFFF) : theme_.textPrimary;
            Icons::drawFolderIcon(renderer_, rows[i].first, false, r.x + 7, r.y + 5, 16);
            hoverInfo(r, rows[i].second, "Enter");
            int nameWidth = std::min(r.w / 3, renderer_.measureText(FontRole::UIBold, rows[i].first) + 14);
            renderer_.drawTextClipped(FontRole::UIBold, rows[i].first, Rect(r.x + 30, r.y, nameWidth - 8, r.h), foreground);
            Rect location(r.x + 30 + nameWidth, r.y, r.w - 38 - nameWidth, r.h);
            renderer_.drawTextClipped(FontRole::UI, fitRecentLocation(renderer_, FontRole::UI, rows[i].second, location.w),
                                      location, sel ? foreground : theme_.textMuted);
        } else {
            renderer_.drawTextClipped(FontRole::UI, rows[i].first, Rect(r.x + 8, r.y, r.w - 120, r.h),
                                      sel ? Color::hex(0xFFFFFF) : theme_.textPrimary);
            if (!rows[i].second.empty()) {
                int sw = renderer_.measureText(FontRole::UI, rows[i].second);
                renderer_.drawText(FontRole::UI, rows[i].second, r.right() - sw - 8, r.y + 4,
                                   sel ? Color::hex(0xFFFFFF) : theme_.textMuted);
            }
        }
    }
}

// ============================================================================
// Event Dispatch: Mouse, Scroll, Keyboard & Complete VS Code Chord Shortcuts
// ============================================================================

void Workbench::handleEvent(const PlatformEvent& input) {
    if (input.type == EventType::MouseMove || input.type == EventType::MouseDown ||
        input.type == EventType::MouseDoubleClick || input.type == EventType::MouseUp ||
        input.type == EventType::MouseWheel) {
        PlatformEvent ev = input;
        mousePixel_ = Point{ev.x, ev.y};
        mouseX_ = ev.x = renderer_.toLayout(ev.x);
        mouseY_ = ev.y = renderer_.toLayout(ev.y);
        if (ev.type == EventType::MouseMove) tooltipSuppressed_ = false;
        else dismissTooltip();
        switch (ev.type) {
            case EventType::MouseMove: onMouseMove(ev); break;
            case EventType::MouseDown: onMouseDown(ev); break;
            case EventType::MouseDoubleClick: onMouseDoubleClick(ev); break;
            case EventType::MouseUp: onMouseUp(ev); break;
            case EventType::MouseWheel: onMouseWheel(ev); break;
            default: break;
        }
        return;
    }
    const PlatformEvent& ev = input;
    switch (ev.type) {
        case EventType::Quit:
            quitRequested_ = true;
            break;
        case EventType::Resize:
            renderer_.resize(ev.width, ev.height);
            computeLayout(renderer_.width(), renderer_.height());
            renderer_.invalidateAll();
            break;
        case EventType::MouseLeave:
        case EventType::FocusOut:
            mousePixel_ = {-1, -1};
            mouseX_ = mouseY_ = -1;
            dismissTooltip();
            break;
        case EventType::KeyDown:
            dismissTooltip();
            onKeyDown(ev);
            break;
        case EventType::TextInput:
            onTextInput(ev);
            break;
        case EventType::FocusIn:
            cursorBlinkOn_ = true;
            break;
        case EventType::DropFile:
            if (Platform::isDirectory(ev.text)) openWorkspaceFolder(ev.text);
            else openFileInTab(ev.text);
            break;
        default:
            break;
    }
}

int Workbench::paneIndexAt(int x, int y) const {
    for (int i = 0; i < 2; ++i) {
        if (editorPanes_[i].bounds.contains(x, y)) return i;
    }
    return -1;
}

void Workbench::dragEditorScrollbar(EditorTab& tab, const EditorPane& pane, int x, int y) {
    auto& view = tab.views[focusedPaneIndex()];
    if (activeDrag_ == DragSplitter::HorizontalScroll) {
        int travel = std::max(1, pane.horizontalTrack.w - pane.horizontalThumb.w);
        double fraction = std::clamp(double(x - pane.horizontalTrack.x - dragScrollAnchor_) / travel, 0.0, 1.0);
        view.leftColumn = static_cast<size_t>(std::llround(fraction * pane.maxColumn));
    } else if (activeDrag_ == DragSplitter::VerticalScroll) {
        int travel = std::max(1, pane.verticalTrack.h - pane.verticalThumb.h);
        double fraction = std::clamp(double(y - pane.verticalTrack.y - dragScrollAnchor_) / travel, 0.0, 1.0);
        view.topLine = static_cast<int>(std::lround(fraction * pane.maxLine));
    } else {
        double fraction = std::clamp(double(y - pane.minimap.y) / std::max(1, pane.minimap.h - 1), 0.0, 1.0);
        view.topLine = static_cast<int>(std::lround(fraction * pane.maxLine));
    }
}

size_t Workbench::mouseToDocOffset(EditorTab& tab, const Rect& textArea, int mx, int my, size_t& outLine, size_t& outCol) const {
    const auto& view = tab.views[focusedPaneIndex()];
    int lineH = editorLineHeight(renderer_);
    int charW = renderer_.fontMetrics(FontRole::Editor).aveCharWidth;
    int visRows = std::max(1, textArea.h / lineH + 1);
    auto visMap = buildVisibleLinesMap(tab, static_cast<size_t>(view.topLine), visRows);

    int row = std::clamp((my - textArea.y) / lineH, 0, std::max(0, static_cast<int>(visMap.size()) - 1));
    outLine = visMap.empty() ? 0 : visMap[static_cast<size_t>(row)];
    int64_t relX = static_cast<int64_t>(view.leftColumn) * charW + mx - textArea.x - CODE_INSET + charW / 2;
    CodeLine line(tab, outLine);
    outCol = line.at(static_cast<size_t>(std::max<int64_t>(0, relX) / charW), true, true).byte;
    return line.start + outCol;
}

void Workbench::onMouseMove(const PlatformEvent& ev) {
    // Switch open top dropdown menu smoothly on hover
    if (openMenuIdx_ >= 0) {
        for (size_t i = 0; i < menus_.size(); ++i) {
            if (menus_[i].headerRect.contains(ev.x, ev.y)) {
                if (openMenuIdx_ != static_cast<int>(i)) {
                    openMenuIdx_ = static_cast<int>(i);
                    menuScrollOffset_ = 0;
                }
                break;
            }
        }
    }

    // Handle active splitter / minimap / text selection drags
    if (activeDrag_ == DragSplitter::LeftSidebar) {
        leftSidebarWidth_ = std::clamp(ev.x - rActivityBar_.w, 150, 600);
        return;
    }
    if (activeDrag_ == DragSplitter::RightAgent) {
        rightAgentWidth_ = std::clamp(renderer_.width() - ev.x, 220, 700);
        return;
    }
    if (activeDrag_ == DragSplitter::BottomPanel) {
        bottomPanelHeight_ = std::clamp(rStatusBar_.y - ev.y, 90, std::max(90, renderer_.height() * 7 / 10));
        return;
    }
    if (activeDrag_ == DragSplitter::MinimapScroll || activeDrag_ == DragSplitter::HorizontalScroll || activeDrag_ == DragSplitter::VerticalScroll) {
        if (EditorTab* tab = activeTab()) dragEditorScrollbar(*tab, focusedPane(), ev.x, ev.y);
        return;
    }
    if (activeDrag_ == DragSplitter::EditorSelection && activeTab() && activeTab()->mode == TabContentMode::Code) {
        size_t l = 0, c = 0;
        size_t off = mouseToDocOffset(*activeTab(), focusedPane().text, ev.x, ev.y, l, c);
        if (boxSelecting_) {
            activeTab()->doc->setBoxCursors(boxStartLine_, boxStartCol_, l, c);
        } else {
            activeTab()->doc->setSingleCursor(off, true);
        }
        return;
    }

    // Update mouse cursor shape over resize splitters or code editor
    if (showLeftSidebar_ && std::abs(ev.x - rLeftSidebar_.right()) <= 4 && ev.y >= rLeftSidebar_.y && ev.y <= rLeftSidebar_.bottom()) {
        platform_.setCursor(CursorShape::SizeWE);
    } else if (showRightAgent_ && std::abs(ev.x - rRightAgent_.x) <= 4 && ev.y >= rRightAgent_.y && ev.y <= rRightAgent_.bottom()) {
        platform_.setCursor(CursorShape::SizeWE);
    } else if (showBottomPanel_ && std::abs(ev.y - rBottomPanel_.y) <= 4 && ev.x >= rBottomPanel_.x && ev.x <= rBottomPanel_.right()) {
        platform_.setCursor(CursorShape::SizeNS);
    } else if (paneIndexAt(ev.x, ev.y) >= 0 && editorPanes_[paneIndexAt(ev.x, ev.y)].text.contains(ev.x, ev.y) &&
               openMenuIdx_ < 0 && paletteMode_ == PaletteMode::Closed) {
        platform_.setCursor(CursorShape::IBeam);
    } else {
        platform_.setCursor(CursorShape::Arrow);
    }
}

void Workbench::onMouseDown(const PlatformEvent& ev) {
    cursorBlinkOn_ = true;

    // 1. Open Dropdown Menu Clicks
    if (openMenuIdx_ >= 0) {
        if (openMenuBox_.contains(ev.x, ev.y)) {
            const TopMenu& menu = menus_[static_cast<size_t>(openMenuIdx_)];
            int curY = openMenuBox_.y + 4 - menuScrollOffset_;
            for (const MenuEntry& e : menu.items) {
                Rect row(openMenuBox_.x + 4, curY, openMenuBox_.w - 8, menuRowHeight(e));
                if (row.contains(ev.x, ev.y)) {
                    if (e.commandId.empty()) {
                        if (ev.button != MouseButton::Left) return;
                        if (uiSizeMinus_.contains(ev.x, ev.y)) setUiScalePercent(uiScalePercent_ - UI_SCALE_STEP);
                        else if (uiSizePlus_.contains(ev.x, ev.y)) setUiScalePercent(uiScalePercent_ + UI_SCALE_STEP);
                        else if (uiSizeReset_.contains(ev.x, ev.y)) setUiScalePercent(100);
                    } else {
                        executeCommand(e.commandId);
                    }
                    return;
                }
                curY += menuRowAdvance(e);
            }
            return;
        }
        openMenuIdx_ = -1;
    }

    if (paletteMode_ != PaletteMode::Closed) {
        if (!rPaletteBox_.contains(ev.x, ev.y)) {
            paletteMode_ = PaletteMode::Closed;
            focus_ = FocusTarget::Editor;
            return;
        }
        int rowY = ev.y - rPaletteBox_.y - 42;
        if (rowY >= 0 && rowY / 26 < paletteRowCount_) {
            paletteSelected_ = rowY / 26;
            PlatformEvent enter;
            enter.type = EventType::KeyDown;
            enter.key = Key_Enter;
            onKeyDown(enter);
        }
        return;
    }

    // 3. Title Bar Buttons & Menus
    if (rTitleBar_.contains(ev.x, ev.y)) {
        if (rCloseBtn_.contains(ev.x, ev.y)) { platform_.closeWindow(); return; }
        if (rMaxBtn_.contains(ev.x, ev.y))   { platform_.toggleMaximizeWindow(); return; }
        if (rMinBtn_.contains(ev.x, ev.y))   { platform_.minimizeWindow(); return; }
        if (rToggleLeftBtn_.contains(ev.x, ev.y))  { executeCommand("view.toggleLeftSidebar"); return; }
        if (rTogglePanelBtn_.contains(ev.x, ev.y)) { executeCommand("view.togglePanel"); return; }
        if (rToggleRightBtn_.contains(ev.x, ev.y)) { executeCommand("view.toggleAgent"); return; }
        if (rGearBtn_.contains(ev.x, ev.y))        { executeCommand("view.commandPalette"); return; }

        for (size_t i = 0; i < menus_.size(); ++i) {
            if (menus_[i].headerRect.contains(ev.x, ev.y)) {
                openMenuIdx_ = static_cast<int>(i);
                menuScrollOffset_ = 0;
                return;
            }
        }
        return;
    }

    // 4. Splitter Resize Handles
    if (showLeftSidebar_ && std::abs(ev.x - rLeftSidebar_.right()) <= 4 && ev.y >= rLeftSidebar_.y && ev.y <= rLeftSidebar_.bottom()) {
        activeDrag_ = DragSplitter::LeftSidebar;
        return;
    }
    if (showRightAgent_ && std::abs(ev.x - rRightAgent_.x) <= 4 && ev.y >= rRightAgent_.y && ev.y <= rRightAgent_.bottom()) {
        activeDrag_ = DragSplitter::RightAgent;
        return;
    }
    if (showBottomPanel_ && std::abs(ev.y - rBottomPanel_.y) <= 4 && ev.x >= rBottomPanel_.x && ev.x <= rBottomPanel_.right()) {
        activeDrag_ = DragSplitter::BottomPanel;
        return;
    }

    // 5. Activity Bar
    if (rActivityBar_.contains(ev.x, ev.y)) {
        int idx = (ev.y - rActivityBar_.y) / ACTIVITY_SLOT_HEIGHT;
        if (idx >= 0 && idx < ACTIVITY_COUNT) {
            if (showLeftSidebar_ && static_cast<int>(activityTab_) == idx) {
                showLeftSidebar_ = false;
            } else {
                showLeftSidebar_ = true;
                activityTab_ = static_cast<ActivityTab>(idx);
                if (activityTab_ == ActivityTab::Search) focus_ = FocusTarget::SidebarSearchInput;
            }
            buildMenus();
        } else if (rActivityBar_.h >= ACTIVITY_SLOT_HEIGHT * (ACTIVITY_COUNT + 1) &&
                   ev.y >= rActivityBar_.bottom() - ACTIVITY_SLOT_HEIGHT) {
            executeCommand("view.commandPalette");
        }
        return;
    }

    // 6. Left Primary Sidebar
    if (showLeftSidebar_ && rLeftSidebar_.contains(ev.x, ev.y)) {
        const Rect& area = rLeftSidebar_;
        if (activityTab_ == ActivityTab::Explorer) {
            if (workspace_.hasFolder()) {
                if (Rect(area.right() - 68, area.y + 6, 20, 20).contains(ev.x, ev.y)) { executeCommand("file.newInWorkspace"); return; }
                if (Rect(area.right() - 46, area.y + 6, 20, 20).contains(ev.x, ev.y)) { executeCommand("file.newFolder"); return; }
                if (Rect(area.right() - 24, area.y + 6, 20, 20).contains(ev.x, ev.y)) { workspace_.refreshTree(); return; }
                if (Rect(area.x + 6, area.y + 32, area.w - 12, 24).contains(ev.x, ev.y)) {
                    explorerExpanded_ = !explorerExpanded_;
                    return;
                }
            } else {
                if (explorerOpenButton(area).contains(ev.x, ev.y)) { executeCommand("file.openFolder"); return; }
                if (!recentFolders_.empty() && explorerRecentButton(area).contains(ev.x, ev.y)) { executeCommand("file.openRecentFolder"); return; }
                if (tabs_.empty()) return;
            }

            int drawerHdrH = 24;
            int bottomDrawersH = drawerHdrH * 2 + (outlineExpanded_ ? 130 : 0) + (timelineExpanded_ ? 110 : 0);
            int treeBottom = std::max(area.y + 72, area.bottom() - bottomDrawersH);

            if (ev.y >= treeBottom) {
                int curY = treeBottom;
                if (Rect(area.x, curY, area.w, drawerHdrH).contains(ev.x, ev.y)) { outlineExpanded_ = !outlineExpanded_; return; }
                curY += drawerHdrH;
                if (outlineExpanded_) {
                    if (ev.y < curY + 130 && activeTab()) {
                        int sIdx = (ev.y - curY) / 20;
                        if (sIdx >= 0 && sIdx < static_cast<int>(activeTab()->cachedSymbols.size())) {
                            openFileInTab(activeTab()->doc->filePath(), static_cast<int>(activeTab()->cachedSymbols[static_cast<size_t>(sIdx)].line), 0);
                        }
                        return;
                    }
                    curY += 130;
                }
                if (Rect(area.x, curY, area.w, drawerHdrH).contains(ev.x, ev.y)) { timelineExpanded_ = !timelineExpanded_; return; }
                curY += drawerHdrH;
                if (timelineExpanded_ && ev.y < curY + 110 && activeTab()) {
                    auto snaps = workspace_.getTimelineForFile(activeTab()->doc->filePath());
                    int tIdx = (ev.y - curY) / 20;
                    if (tIdx >= 0 && tIdx < static_cast<int>(snaps.size())) {
                        openFileInTab(snaps[static_cast<size_t>(tIdx)].snapshotPath);
                    }
                    return;
                }
                return;
            }

            int listY = area.y + 32 + 24;
            if (workspace_.hasFolder() && explorerExpanded_ && ev.y >= listY) {
                int idx = explorerScroll_ + (ev.y - listY) / 22;
                const auto& items = workspace_.flatItems();
                if (idx >= 0 && idx < static_cast<int>(items.size())) {
                    ExplorerNode* n = items[static_cast<size_t>(idx)].node;
                    if (n->isDir) workspace_.toggleDirectory(n);
                    else openFileInTab(n->fullPath);
                }
            }
        } else if (activityTab_ == ActivityTab::Search) {
            Rect sBox(area.x + 10, area.y + 34, area.w - 20, 26);
            Rect rBox(area.x + 10, area.y + 66, area.w - 48, 26);
            Rect repAllBtn(rBox.right() + 4, rBox.y, 24, 26);
            if (sBox.contains(ev.x, ev.y)) {
                if (ev.x >= sBox.right() - 64 && ev.x < sBox.right() - 44) { globalMatchCase_ = !globalMatchCase_; workspace_.startSearchInFiles(globalSearchQuery_, globalMatchCase_, globalWholeWord_, globalUseRegex_); }
                else if (ev.x >= sBox.right() - 43 && ev.x < sBox.right() - 23) { globalWholeWord_ = !globalWholeWord_; workspace_.startSearchInFiles(globalSearchQuery_, globalMatchCase_, globalWholeWord_, globalUseRegex_); }
                else if (ev.x >= sBox.right() - 22) { globalUseRegex_ = !globalUseRegex_; workspace_.startSearchInFiles(globalSearchQuery_, globalMatchCase_, globalWholeWord_, globalUseRegex_); }
                else focus_ = FocusTarget::SidebarSearchInput;
                return;
            }
            if (rBox.contains(ev.x, ev.y)) { focus_ = FocusTarget::SidebarReplaceInput; return; }
            if (repAllBtn.contains(ev.x, ev.y)) {
                int n = workspace_.replaceAllInFiles(globalSearchQuery_, globalReplaceQuery_, globalMatchCase_, globalWholeWord_);
                statusToast_ = "Replaced " + std::to_string(n) + " occurrences across workspace";
                return;
            }
            int listY = area.y + 120;
            if (ev.y >= listY) {
                size_t sc = 0;
                auto hits = workspace_.getSearchResultsSnapshot(sc);
                int idx = searchResultsScroll_ + (ev.y - listY) / 38;
                if (idx >= 0 && idx < static_cast<int>(hits.size())) {
                    const auto& h = hits[static_cast<size_t>(idx)];
                    openFileInTab(h.filePath, static_cast<int>(h.line), static_cast<int>(h.col));
                }
            }
        } else if (activityTab_ == ActivityTab::RunDebug) {
            if (Rect(area.x + 14, area.y + 40, area.w - 28, 30).contains(ev.x, ev.y)) executeCommand("run.activeFile");
            if (Rect(area.x + 14, area.y + 80, area.w - 28, 30).contains(ev.x, ev.y)) executeCommand("run.buildTask");
        } else if (activityTab_ == ActivityTab::Extensions) {
            int y = area.y + 60;
            for (int i = 0; i < 3; ++i) {
                if (Rect(area.x + 10, y, area.w - 20, 26).contains(ev.x, ev.y)) {
                    themeIndex_ = i;
                    theme_ = (i == 1) ? Theme::darkClassicPlus() : (i == 2) ? Theme::lightModern() : Theme::darkModern();
                    renderer_.invalidateAll();
                    saveSettings();
                    return;
                }
                y += 32;
            }
            if (Rect(area.x + 10, y + 6, area.w - 20, 28).contains(ev.x, ev.y)) {
                executeCommand("theme.loadJson");
            }
        }
        return;
    }

    // 7. Right AI Agent Sidebar
    if (showRightAgent_ && rRightAgent_.contains(ev.x, ev.y)) {
        int hdrH = 34;
        if (Rect(rRightAgent_.x + 8, rRightAgent_.y + 6, 22, 22).contains(ev.x, ev.y)) { showAgentHistory_ = !showAgentHistory_; return; }
        if (Rect(rRightAgent_.right() - 88, rRightAgent_.y + 6, 36, 22).contains(ev.x, ev.y)) { executeCommand("agent.setKey"); return; }
        if (Rect(rRightAgent_.right() - 48, rRightAgent_.y + 6, 20, 22).contains(ev.x, ev.y)) { agent_.newConversation(); showAgentHistory_ = false; return; }
        if (Rect(rRightAgent_.right() - 26, rRightAgent_.y + 6, 20, 22).contains(ev.x, ev.y)) { executeCommand("view.toggleAgent"); return; }

        int compH = 92;
        Rect compBox(rRightAgent_.x + 10, rRightAgent_.bottom() - compH - 10, rRightAgent_.w - 20, compH);

        if (showModelPopup_) {
            const auto& presets = AgentPanel::presets();
            int itemH = 26;
            int popH = static_cast<int>(presets.size()) * itemH + 34;
            Rect pop(compBox.x, compBox.y - popH - 4, compBox.w, popH);
            if (pop.contains(ev.x, ev.y)) {
                int idx = (ev.y - (pop.y + 26)) / itemH;
                if (idx >= 0 && idx < static_cast<int>(presets.size())) {
                    agent_.setProviderIndex(idx);
                }
                showModelPopup_ = false;
                return;
            }
            showModelPopup_ = false;
        }

        if (compBox.contains(ev.x, ev.y)) {
            Rect sendBtn(compBox.right() - 32, compBox.bottom() - 30, 24, 24);
            if (sendBtn.contains(ev.x, ev.y)) {
                if (agent_.isBusy()) {
                    agent_.cancelRequest();
                } else if (!agentInput_.empty()) {
                    std::string fn = activeTab() ? activeTab()->doc->displayName() : "";
                    std::string code = activeTab() ? activeTab()->doc->getTextRange(0, std::min<size_t>(activeTab()->doc->totalBytes(), 12000)) : "";
                    agent_.sendPrompt(agentInput_, fn, code);
                    agentInput_.clear();
                    showAgentHistory_ = false;
                }
                return;
            }
            if (rAgentModelButton_.contains(ev.x, ev.y)) {
                showModelPopup_ = !showModelPopup_;
                return;
            }
            focus_ = FocusTarget::AgentInput;
            return;
        }

        Rect chatArea(rRightAgent_.x + 1, rRightAgent_.y + hdrH + 1, rRightAgent_.w - 2, compBox.y - (rRightAgent_.y + hdrH) - 8);
        if (showAgentHistory_ && chatArea.contains(ev.x, ev.y)) {
            if (Rect(chatArea.x + 12, chatArea.y + 10, chatArea.w - 24, 28).contains(ev.x, ev.y)) {
                agent_.newConversation();
                showAgentHistory_ = false;
                return;
            }
            int idx = (ev.y - (chatArea.y + 70)) / 28;
            if (idx >= 0 && idx < agent_.conversationCount()) {
                agent_.setActiveConversation(idx);
                showAgentHistory_ = false;
            }
            return;
        }

        // Check click on [Apply Code to Editor] button in assistant response
        if (!showAgentHistory_ && activeTab() && chatArea.contains(ev.x, ev.y)) {
            auto msgs = agent_.activeMessagesSnapshot();
            for (auto it = msgs.rbegin(); it != msgs.rend(); ++it) {
                if (!it->isUser && !it->proposedCode.empty()) {
                    activeTab()->doc->selectAll();
                    activeTab()->doc->pasteText(it->proposedCode);
                    statusToast_ = "Applied AI code block to " + activeTab()->doc->displayName() + " (Ctrl+Z to undo)";
                    break;
                }
            }
        }
        return;
    }

    // 8. Bottom Panel
    if (showBottomPanel_ && rBottomPanel_.contains(ev.x, ev.y)) {
        int tabH = 32;
        if (ev.y < rBottomPanel_.y + tabH) {
            if (Rect(rBottomPanel_.right() - 28, rBottomPanel_.y + 5, 22, 22).contains(ev.x, ev.y)) { executeCommand("view.togglePanel"); return; }
            if (Rect(rBottomPanel_.right() - 52, rBottomPanel_.y + 5, 22, 22).contains(ev.x, ev.y)) { bottomPanelMaximized_ = !bottomPanelMaximized_; return; }
            if (Rect(rBottomPanel_.right() - 78, rBottomPanel_.y + 5, 22, 22).contains(ev.x, ev.y)) { executeCommand("term.split"); return; }
            if (Rect(rBottomPanel_.right() - 102, rBottomPanel_.y + 5, 22, 22).contains(ev.x, ev.y)) { executeCommand("term.new"); return; }

            const char* tabLabels[5] = {"Problems", "Output", "Debug Console", "Terminal", "Ports"};
            int tx = rBottomPanel_.x + 12;
            for (int i = 0; i < 5; ++i) {
                std::string lbl = tabLabels[i];
                if (i == 0 && !terminals_.diagnostics().empty()) lbl += " (" + std::to_string(terminals_.diagnostics().size()) + ")";
                int tw = renderer_.measureText(FontRole::UI, lbl) + 18;
                if (ev.x >= tx && ev.x < tx + tw) {
                    bottomTab_ = static_cast<BottomPanelTab>(i);
                    if (bottomTab_ == BottomPanelTab::Terminal) focus_ = FocusTarget::Terminal;
                    return;
                }
                tx += tw;
            }
            return;
        }

        if (bottomTab_ == BottomPanelTab::Problems) {
            int idx = (ev.y - (rBottomPanel_.y + tabH)) / 22;
            if (idx >= 0 && idx < static_cast<int>(terminals_.diagnostics().size())) {
                const auto& d = terminals_.diagnostics()[static_cast<size_t>(idx)];
                openFileInTab(d.filePath, static_cast<int>(d.line), static_cast<int>(d.col));
            }
            return;
        }

        if (bottomTab_ == BottomPanelTab::Terminal) {
            int shellListW = (rBottomPanel_.w > 420) ? 130 : 0;
            if (shellListW > 0 && ev.x >= rBottomPanel_.right() - shellListW) {
                int idx = (ev.y - (rBottomPanel_.y + tabH)) / 24;
                if (idx >= 0 && idx < terminals_.count()) {
                    if (ev.x >= rBottomPanel_.right() - 22) terminals_.closeTerminal(idx);
                    else terminals_.setActiveIndex(idx);
                }
            }
            focus_ = FocusTarget::Terminal;
        }
        return;
    }

    // 9. Status Bar Clicks
    if (rStatusBar_.contains(ev.x, ev.y)) {
        if (ev.x < 190) {
            showBottomPanel_ = true;
            bottomTab_ = BottomPanelTab::Problems;
        } else if (activeTab() && ev.x > rStatusBar_.right() - 180) {
            activeTab()->doc->setCrlf(!activeTab()->doc->isCrlf());
        }
        return;
    }

    // 10. Center Editor Area (Find Overlay, Tabs, Gutter Folding, Minimap, Multi-Cursor Click!)
    if (rEditorArea_.contains(ev.x, ev.y)) {
        if (showFindBar_) {
            Rect bar = findOverlayRect(rEditorArea_);
            if (bar.contains(ev.x, ev.y)) {
                Rect fInput(bar.x + 8, bar.y + 6, bar.w - 94, 24);
                Rect caseBtn(fInput.right() + 4, fInput.y + 2, 20, 20);
                Rect nextBtn(caseBtn.right() + 4, fInput.y + 2, 24, 20);
                Rect closeBtn(bar.right() - 24, fInput.y + 2, 20, 20);
                if (closeBtn.contains(ev.x, ev.y)) { showFindBar_ = false; focus_ = FocusTarget::Editor; return; }
                if (caseBtn.contains(ev.x, ev.y))  { findMatchCase_ = !findMatchCase_; return; }
                if (nextBtn.contains(ev.x, ev.y) && activeTab()) {
                    auto ms = activeTab()->doc->findMatches(findQuery_, findMatchCase_, findWholeWord_, findRegex_, 500);
                    if (!ms.empty()) {
                        activeMatchIdx_ = (activeMatchIdx_ + 1) % ms.size();
                        activeTab()->doc->setSingleCursor(ms[activeMatchIdx_].end, false);
                        activeTab()->views[focusedPaneIndex()].topLine = std::max(0, static_cast<int>(ms[activeMatchIdx_].line) - 4);
                        ensureCursorVisible(*activeTab());
                    }
                    return;
                }
                if (fInput.contains(ev.x, ev.y)) { focus_ = FocusTarget::FindInput; return; }
                if (showReplaceRow_) {
                    Rect rInput(bar.x + 8, bar.y + 36, bar.w - 94, 24);
                    Rect repAll(rInput.right() + 6, rInput.y + 1, 68, 22);
                    if (rInput.contains(ev.x, ev.y)) { focus_ = FocusTarget::ReplaceInput; return; }
                    if (repAll.contains(ev.x, ev.y) && activeTab()) {
                        activeTab()->doc->replaceAllMatches(findQuery_, replaceQuery_, findMatchCase_, findWholeWord_, findRegex_);
                        return;
                    }
                }
                return;
            }
        }

        if (tabs_.empty()) {
            if (ev.button != MouseButton::Left) return;
            if (welcomeOpenFolder_.contains(ev.x, ev.y)) executeCommand("file.openFolder");
            else if (welcomeOpenFile_.contains(ev.x, ev.y)) executeCommand("file.open");
            else {
                for (size_t i = 0; i < welcomeRecentRows_.size() && i < recentFolders_.size(); ++i) {
                    if (welcomeRecentRows_[i].contains(ev.x, ev.y)) {
                        openWorkspaceFolder(recentFolders_[i]);
                        break;
                    }
                }
            }
            return;
        }

        int paneIndex = paneIndexAt(ev.x, ev.y);
        if (paneIndex < 0) return;
        secondaryFocused_ = paneIndex == 1;
        EditorPane& pane = focusedPane();
        EditorTab* tab = activeTab();
        if (!tab) return;
        focus_ = FocusTarget::Editor;
        showAutocomplete_ = false;
        updateWindowTitle();

        if (ev.y < pane.bounds.y + TAB_HEIGHT) {
            if (ev.button == MouseButton::Left && pane.splitButton.contains(ev.x, ev.y)) {
                executeCommand("view.splitEditor");
                return;
            }
            if (ev.button == MouseButton::Left && pane.previewButton.contains(ev.x, ev.y)) {
                executeCommand("view.markdownPreview");
                return;
            }
            int limit = pane.bounds.right() - (pane.previewButton.isEmpty() ? 34 : 62);
            if (ev.x >= limit) return;
            for (const auto& [index, rect] : pane.tabHits) {
                if (!rect.contains(ev.x, ev.y) || index >= tabs_.size()) continue;
                Rect closeBox(rect.right() - 25, rect.y + 8, 20, 20);
                if (ev.button == MouseButton::Middle || (ev.button == MouseButton::Left && closeBox.contains(ev.x, ev.y))) {
                    closeTab(static_cast<int>(index));
                } else if (ev.button == MouseButton::Left) {
                    selectedTabIndex() = static_cast<int>(index);
                    updateWindowTitle();
                }
                return;
            }
            return;
        }

        if (ev.button != MouseButton::Left || tab->mode != TabContentMode::Code) return;
        if (pane.horizontalTrack.contains(ev.x, ev.y)) {
            activeDrag_ = DragSplitter::HorizontalScroll;
            dragScrollAnchor_ = pane.horizontalThumb.contains(ev.x, ev.y) ?
                                ev.x - pane.horizontalThumb.x : pane.horizontalThumb.w / 2;
            dragEditorScrollbar(*tab, pane, ev.x, ev.y);
            return;
        }
        if (pane.verticalTrack.contains(ev.x, ev.y)) {
            activeDrag_ = DragSplitter::VerticalScroll;
            dragScrollAnchor_ = pane.verticalThumb.contains(ev.x, ev.y) ?
                                ev.y - pane.verticalThumb.y : pane.verticalThumb.h / 2;
            dragEditorScrollbar(*tab, pane, ev.x, ev.y);
            return;
        }
        if (pane.minimap.contains(ev.x, ev.y)) {
            activeDrag_ = DragSplitter::MinimapScroll;
            dragEditorScrollbar(*tab, pane, ev.x, ev.y);
            return;
        }

        if (pane.gutter.contains(ev.x, ev.y) && ev.x >= pane.gutter.right() - 18) {
            int lineH = editorLineHeight(renderer_);
            auto map = buildVisibleLinesMap(*tab, static_cast<size_t>(tab->views[focusedPaneIndex()].topLine), (pane.text.h + lineH - 1) / lineH);
            size_t row = static_cast<size_t>((ev.y - pane.gutter.y) / lineH);
            if (row < map.size()) {
                size_t line = map[row], end = line;
                if (tab->foldedLines.erase(line)) ++tab->foldVersion;
                else if (SyntaxHighlighter::isFoldableLine(*tab->doc, line, end)) {
                    tab->foldedLines.insert(line);
                    ++tab->foldVersion;
                }
            }
            return;
        }

        if (pane.text.contains(ev.x, ev.y)) {
            size_t line = 0, col = 0;
            size_t offset = mouseToDocOffset(*tab, pane.text, ev.x, ev.y, line, col);
            if ((ev.mods & Mod_Alt) && (ev.mods & Mod_Shift)) {
                boxSelecting_ = true;
                boxStartLine_ = line;
                boxStartCol_ = col;
                tab->doc->setBoxCursors(line, col, line, col);
            } else if (ev.mods & Mod_Alt) {
                boxSelecting_ = false;
                tab->doc->addCursorAt(offset);
            } else {
                boxSelecting_ = false;
                tab->doc->setSingleCursor(offset, (ev.mods & Mod_Shift) != 0);
            }
            activeDrag_ = DragSplitter::EditorSelection;
        }
    }
}

void Workbench::onMouseDoubleClick(const PlatformEvent& ev) {
    if (paletteMode_ != PaletteMode::Closed || openMenuIdx_ >= 0 ||
        (showFindBar_ && findOverlayRect(rEditorArea_).contains(ev.x, ev.y))) return;
    int paneIndex = paneIndexAt(ev.x, ev.y);
    if (paneIndex < 0) return;
    EditorTab* tab = tabInPane(paneIndex);
    const Rect& text = editorPanes_[paneIndex].text;
    if (tab && text.contains(ev.x, ev.y)) {
        secondaryFocused_ = paneIndex == 1;
        size_t line = 0, col = 0;
        tab->doc->selectWordAt(mouseToDocOffset(*tab, text, ev.x, ev.y, line, col));
    }
}

void Workbench::onMouseUp(const PlatformEvent&) {
    if (activeDrag_ == DragSplitter::LeftSidebar || activeDrag_ == DragSplitter::RightAgent || activeDrag_ == DragSplitter::BottomPanel) {
        saveSettings();
    }
    activeDrag_ = DragSplitter::None;
    boxSelecting_ = false;
}

void Workbench::onMouseWheel(const PlatformEvent& ev) {
    if (openMenuIdx_ >= 0) {
        if (openMenuBox_.contains(ev.x, ev.y)) {
            menuScrollOffset_ = std::clamp(menuScrollOffset_ - ev.wheelDeltaY / 2, 0, menuScrollLimit_);
        }
        return;
    }
    if (paletteMode_ != PaletteMode::Closed) return;
    const int vertical = ev.wheelDeltaY;
    const int steps = vertical == 0 ? 0 : -(vertical / 40 == 0 ? (vertical > 0 ? 1 : -1) : vertical / 40);

    if (rLeftSidebar_.contains(ev.x, ev.y)) {
        if (activityTab_ == ActivityTab::Explorer) explorerScroll_ = std::max(0, explorerScroll_ + steps);
        else if (activityTab_ == ActivityTab::Search) searchResultsScroll_ = std::max(0, searchResultsScroll_ + steps);
        return;
    }
    if (rRightAgent_.contains(ev.x, ev.y)) {
        agentScrollY_ = std::max(0, agentScrollY_ + steps * 18);
        return;
    }

    int paneIndex = paneIndexAt(ev.x, ev.y);
    if (paneIndex < 0) return;
    EditorTab* tab = tabInPane(paneIndex);
    if (!tab) return;
    const EditorPane& pane = editorPanes_[paneIndex];
    auto& view = tab->views[paneIndex];

    if (tab->mode == TabContentMode::ImagePreview) {
        if (vertical) tab->imageZoom = std::clamp(tab->imageZoom * (vertical > 0 ? 1.15f : 0.87f), 0.05f, 12.0f);
        return;
    }
    if (tab->mode == TabContentMode::MarkdownPreview) {
        view.topLine = std::clamp(view.topLine + steps, 0, static_cast<int>(tab->doc->lineCount() - 1));
        return;
    }
    if ((ev.mods & Mod_Ctrl) && vertical) {
        setEditorFontSize(codeFontSize_ + (vertical > 0 ? 1 : -1));
        return;
    }

    const bool shift = (ev.mods & Mod_Shift) != 0;
    const int horizontal = ev.wheelDeltaX ? ev.wheelDeltaX : shift ? -vertical : 0;
    if (horizontal) {
        int columns = std::max(1, std::abs(horizontal) / 10) * (horizontal > 0 ? 1 : -1);
        view.leftColumn = static_cast<size_t>(std::clamp<int64_t>(static_cast<int64_t>(view.leftColumn) + columns, 0, pane.maxColumn));
    }
    if (!shift && steps) view.topLine = std::clamp(view.topLine + steps, 0, pane.maxLine);
    showAutocomplete_ = false;
}

bool Workbench::handleGlobalShortcuts(uint16_t key, uint8_t mods) {
    bool ctrl  = (mods & Mod_Ctrl) != 0;
    bool shift = (mods & Mod_Shift) != 0;
    bool alt   = (mods & Mod_Alt) != 0;

    // Two-step Ctrl+K Chord completion (exact VS Code behavior!)
    if (waitingCtrlKChord_) {
        waitingCtrlKChord_ = false;
        if (key == 'O') { executeCommand("file.openFolder"); return true; }
        if (key == 'S' && !ctrl) { executeCommand("file.saveAll"); return true; }
        if (key == 'F' && !ctrl) { executeCommand("file.closeFolder"); return true; }
        if (key == 'V') { executeCommand("view.markdownPreview"); return true; }
        if (ctrl && key == 'C') { executeCommand("edit.lineComment"); return true; }
        return true;
    }

    if (ctrl && !shift && !alt && key == 'K') {
        waitingCtrlKChord_ = true;
        return true;
    }

    if (key == Key_F1 || (ctrl && shift && key == 'P')) { executeCommand("view.commandPalette"); return true; }
    if (ctrl && !shift && !alt && key == 'P') { executeCommand("go.quickOpen"); return true; }
    if (ctrl && !shift && !alt && key == 'G') { executeCommand("go.line"); return true; }
    if (ctrl && !shift && !alt && key == 'N') { executeCommand("file.newText"); return true; }
    if (ctrl && alt && key == 'N')            { executeCommand("file.newInWorkspace"); return true; }
    if (ctrl && !shift && !alt && key == 'O') { executeCommand("file.open"); return true; }
    if (ctrl && shift && !alt && key == 'O')  { executeCommand("file.openRecentFolder"); return true; }
    if (ctrl && !shift && !alt && key == 'S') { executeCommand("file.save"); return true; }
    if (ctrl && shift && !alt && key == 'S')  { executeCommand("file.saveAs"); return true; }
    if ((ctrl && !shift && key == 'W') || (ctrl && key == Key_F4)) { executeCommand("file.closeEditor"); return true; }
    if (ctrl && shift && key == 'T')          { executeCommand("file.reopenClosed"); return true; }
    if (ctrl && key == Key_Tab && !tabs_.empty()) {
        selectedTabIndex() = (selectedTabIndex() + 1) % static_cast<int>(tabs_.size());
        focus_ = FocusTarget::Editor;
        updateWindowTitle();
        return true;
    }

    if (ctrl && !shift && !alt && key == 'B') { executeCommand("view.toggleLeftSidebar"); return true; }
    if (ctrl && alt && key == 'B')            { executeCommand("view.toggleAgent"); return true; }
    if (ctrl && !shift && !alt && key == 'J') { executeCommand("view.togglePanel"); return true; }
    if (ctrl && !shift && key == '`')         { executeCommand("view.togglePanel"); if (showBottomPanel_) { bottomTab_ = BottomPanelTab::Terminal; focus_ = FocusTarget::Terminal; } return true; }
    if (ctrl && shift && key == '`')          { executeCommand("term.new"); return true; }
    if (ctrl && shift && key == '5')          { executeCommand("term.split"); return true; }
    if (ctrl && shift && key == 'B')          { executeCommand("run.buildTask"); return true; }
    if (key == Key_F5)                        { executeCommand("run.activeFile"); return true; }
    if (key == Key_F8)                        { executeCommand("go.nextProblem"); return true; }

    if (ctrl && shift && key == 'E')          { executeCommand("view.explorer"); return true; }
    if (ctrl && shift && (key == 'F' || key == 'H')) { executeCommand("view.search"); return true; }
    if (ctrl && shift && key == 'G')          { executeCommand("view.scm"); return true; }
    if (ctrl && shift && key == 'X')          { executeCommand("view.extensions"); return true; }
    if (ctrl && shift && key == 'V')          { executeCommand("view.markdownPreview"); return true; }
    if (ctrl && key == '\\')                  { executeCommand("view.splitEditor"); return true; }
    if (ctrl && !alt && (key == '=' || key == '+')) { executeCommand("view.zoomIn"); return true; }
    if (ctrl && !alt && key == '-')           { executeCommand("view.zoomOut"); return true; }
    if (ctrl && !alt && !shift && key == '0') { executeCommand("view.zoomReset"); return true; }
    if (alt && !ctrl && !shift && key == Key_Left)  { executeCommand("go.back"); return true; }
    if (alt && !ctrl && !shift && key == Key_Right) { executeCommand("go.forward"); return true; }

    return false;
}

void Workbench::onKeyDown(const PlatformEvent& ev) {
    cursorBlinkOn_ = true;

    if (ev.key == Key_Escape) {
        if (openMenuIdx_ >= 0) { openMenuIdx_ = -1; return; }
        if (showModelPopup_)   { showModelPopup_ = false; return; }
        if (paletteMode_ != PaletteMode::Closed) { paletteMode_ = PaletteMode::Closed; focus_ = FocusTarget::Editor; return; }
        if (showAutocomplete_) { showAutocomplete_ = false; return; }
        if (showFindBar_)      { showFindBar_ = false; focus_ = FocusTarget::Editor; return; }
        if (activeTab() && activeTab()->doc->cursors().size() > 1) {
            activeTab()->doc->setSingleCursor(activeTab()->doc->primaryCursor().head, false);
            return;
        }
    }

    if (handleGlobalShortcuts(ev.key, ev.mods)) return;

    // 1. Command Palette / Modal Prompts Input
    if (paletteMode_ != PaletteMode::Closed) {
        if (ev.key == Key_Backspace && !paletteInput_.empty()) {
            size_t end = paletteInput_.size() - 1;
            while (end > 0 && (static_cast<unsigned char>(paletteInput_[end]) & 0xC0) == 0x80) --end;
            paletteInput_.resize(end);
            paletteSelected_ = 0;
        } else if ((ev.mods & Mod_Ctrl) && ev.key == 'V') {
            paletteInput_ += platform_.getClipboardText();
        } else if (ev.key == Key_Up) {
            paletteSelected_ = std::max(0, paletteSelected_ - 1);
        } else if (ev.key == Key_Down) {
            ++paletteSelected_;
        } else if (ev.key == Key_Enter) {
            PaletteMode mode = paletteMode_;
            std::string val = paletteInput_;
            paletteMode_ = PaletteMode::Closed;
            focus_ = FocusTarget::Editor;

            if (mode == PaletteMode::Commands) {
                std::string q = toLowerAscii(val);
                std::vector<std::string> matchedIds;
                for (const auto& c : commands_) {
                    if (q.empty() || toLowerAscii(c.title).find(q) != std::string::npos) matchedIds.push_back(c.id);
                }
                if (paletteSelected_ >= 0 && paletteSelected_ < static_cast<int>(matchedIds.size())) {
                    executeCommand(matchedIds[static_cast<size_t>(paletteSelected_)]);
                }
            } else if (mode == PaletteMode::QuickOpenFiles) {
                auto files = workspace_.queryQuickOpen(val, 12);
                if (paletteSelected_ >= 0 && paletteSelected_ < static_cast<int>(files.size())) {
                    openFileInTab(files[static_cast<size_t>(paletteSelected_)].fullPath);
                }
            } else if (mode == PaletteMode::RecentFolders) {
                auto matches = matchingRecentFolders(val);
                if (paletteSelected_ >= 0 && paletteSelected_ < static_cast<int>(matches.size())) {
                    openWorkspaceFolder(recentFolders_[matches[static_cast<size_t>(paletteSelected_)]]);
                }
            } else if (mode == PaletteMode::OpenFolderPrompt && !val.empty()) {
                openWorkspaceFolder(val);
            } else if (mode == PaletteMode::GoToLine && activeTab()) {
                int ln = std::max(1, std::atoi(val.c_str())) - 1;
                openFileInTab(activeTab()->doc->filePath(), ln, 0);
                activeTab()->doc->setSingleCursor(activeTab()->doc->posToOffset(static_cast<size_t>(ln), 0), false);
                activeTab()->views[focusedPaneIndex()].topLine = std::max(0, ln - 5);
            } else if (mode == PaletteMode::NewFilePrompt && !val.empty()) {
                if (workspace_.createNewFile(val)) {
                    std::string full = (val.find(':') != std::string::npos || val[0] == '/')
                                           ? val : joinPath(workspace_.rootPath(), val);
                    openFileInTab(full);
                }
            } else if (mode == PaletteMode::NewFolderPrompt && !val.empty()) {
                workspace_.createNewFolder(val);
            } else if (mode == PaletteMode::ApiKeyPrompt) {
                agent_.setApiKey(val);
                statusToast_ = "Saved API Key locally";
            } else if (mode == PaletteMode::ModelNamePrompt && !val.empty()) {
                agent_.setModelName(val);
                agent_.saveConfig();
                statusToast_ = "Active AI Model: " + val;
            }
        }
        return;
    }

    // 2. Terminal Input Focus
    if (focus_ == FocusTarget::Terminal) {
        if ((ev.mods & Mod_Ctrl) && (ev.mods & Mod_Shift) && ev.key == 'V') {
            if (auto* s = terminals_.activeSession()) s->sendText(platform_.getClipboardText());
            return;
        }
        if (auto* s = terminals_.activeSession()) {
            s->sendKey(ev.key, ev.mods);
        }
        return;
    }

    // 3. Find / Replace / Sidebar Search / Agent Input Boxes
    auto editSimpleBox = [&](std::string& str) -> bool {
        if (ev.key == Key_Backspace) {
            if (!str.empty()) str.pop_back();
            return true;
        }
        if ((ev.mods & Mod_Ctrl) && ev.key == 'V') {
            str += platform_.getClipboardText();
            return true;
        }
        if ((ev.mods & Mod_Ctrl) && ev.key == 'A') {
            str.clear();
            return true;
        }
        return false;
    };

    if (focus_ == FocusTarget::FindInput) {
        editSimpleBox(findQuery_);
        if (ev.key == Key_Enter && activeTab()) {
            auto ms = activeTab()->doc->findMatches(findQuery_, findMatchCase_, findWholeWord_, findRegex_, 500);
            if (!ms.empty()) {
                activeMatchIdx_ = (activeMatchIdx_ + 1) % ms.size();
                activeTab()->doc->setSingleCursor(ms[activeMatchIdx_].end, false);
                activeTab()->views[focusedPaneIndex()].topLine = std::max(0, static_cast<int>(ms[activeMatchIdx_].line) - 4);
                ensureCursorVisible(*activeTab());
            }
        } else if (ev.key == Key_Tab && showReplaceRow_) {
            focus_ = FocusTarget::ReplaceInput;
        }
        return;
    }

    if (focus_ == FocusTarget::ReplaceInput) {
        editSimpleBox(replaceQuery_);
        if (ev.key == Key_Enter && activeTab()) {
            auto ms = activeTab()->doc->findMatches(findQuery_, findMatchCase_, findWholeWord_, findRegex_, 500);
            if (!ms.empty()) {
                activeTab()->doc->replaceSingleMatch(ms[0], replaceQuery_);
            }
        }
        return;
    }

    if (focus_ == FocusTarget::SidebarSearchInput) {
        if (editSimpleBox(globalSearchQuery_) || ev.key == Key_Enter) {
            workspace_.startSearchInFiles(globalSearchQuery_, globalMatchCase_, globalWholeWord_, globalUseRegex_);
        } else if (ev.key == Key_Tab) {
            focus_ = FocusTarget::SidebarReplaceInput;
        }
        return;
    }

    if (focus_ == FocusTarget::SidebarReplaceInput) {
        editSimpleBox(globalReplaceQuery_);
        return;
    }

    if (focus_ == FocusTarget::AgentInput) {
        if (ev.key == Key_Enter && !(ev.mods & Mod_Shift)) {
            if (!agentInput_.empty() && !agent_.isBusy()) {
                std::string fn = activeTab() ? activeTab()->doc->displayName() : "";
                std::string code = activeTab() ? activeTab()->doc->getTextRange(0, std::min<size_t>(activeTab()->doc->totalBytes(), 12000)) : "";
                agent_.sendPrompt(agentInput_, fn, code);
                agentInput_.clear();
                showAgentHistory_ = false;
            }
            return;
        }
        if (ev.key == Key_Enter && (ev.mods & Mod_Shift)) {
            agentInput_.push_back('\n');
            return;
        }
        editSimpleBox(agentInput_);
        return;
    }

    // 4. Code Editor Keyboard Editing & Shortcuts
    if (EditorTab* tab = activeTab()) {
        if (tab->mode == TabContentMode::Code) {
            handleEditorKeyDown(*tab, ev.key, ev.mods);
        }
    }
}

void Workbench::handleEditorKeyDown(EditorTab& tab, uint16_t key, uint8_t mods) {
    bool ctrl  = (mods & Mod_Ctrl) != 0;
    bool shift = (mods & Mod_Shift) != 0;
    bool alt   = (mods & Mod_Alt) != 0;

    // Autocomplete popup navigation
    if (showAutocomplete_ && !acItems_.empty()) {
        if (key == Key_Down) { acSelected_ = (acSelected_ + 1) % static_cast<int>(acItems_.size()); return; }
        if (key == Key_Up)   { acSelected_ = (acSelected_ + static_cast<int>(acItems_.size()) - 1) % static_cast<int>(acItems_.size()); return; }
        if (key == Key_Enter || key == Key_Tab) { acceptAutocomplete(tab); return; }
    }

    if (ctrl && key == ' ') {
        updateAutocomplete(tab);
        return;
    }

    // Standard VS Code Editor Shortcuts
    if (ctrl && !shift && !alt) {
        switch (key) {
            case 'Z': executeCommand("edit.undo"); return;
            case 'Y': executeCommand("edit.redo"); return;
            case 'X': executeCommand("edit.cut"); return;
            case 'C': executeCommand("edit.copy"); return;
            case 'V': executeCommand("edit.paste"); return;
            case 'A': executeCommand("sel.all"); return;
            case 'F': executeCommand("edit.find"); return;
            case 'H': executeCommand("edit.replace"); return;
            case 'D': executeCommand("sel.nextOccurrence"); return;
            case '/': executeCommand("edit.lineComment"); return;
            case Key_Enter:
                tab.doc->moveCursors(PieceTreeDocument::MoveDir::End, false, false);
                tab.doc->insertNewlineAutoIndent();
                break;
            default: break;
        }
    } else if (ctrl && shift && !alt) {
        switch (key) {
            case 'Z': executeCommand("edit.redo"); return;
            case 'K': tab.doc->deleteLines(); break;
            case 'L': executeCommand("sel.allOccurrences"); return;
            case Key_Enter:
                tab.doc->moveCursors(PieceTreeDocument::MoveDir::Home, false, false);
                tab.doc->insertNewlineAutoIndent();
                tab.doc->moveCursors(PieceTreeDocument::MoveDir::Up, false, false);
                break;
            default: break;
        }
    } else if (ctrl && alt && !shift) {
        if (key == Key_Up)   { executeCommand("sel.cursorAbove"); return; }
        if (key == Key_Down) { executeCommand("sel.cursorBelow"); return; }
    } else if (!ctrl && alt && shift) {
        if (key == 'A')       { executeCommand("edit.blockComment"); return; }
        if (key == 'I')       { executeCommand("sel.lineEnds"); return; }
        if (key == Key_Up)    { executeCommand("sel.copyLineUp"); return; }
        if (key == Key_Down)  { executeCommand("sel.copyLineDown"); return; }
        if (key == Key_Right) { executeCommand("sel.expand"); return; }
        if (key == Key_Left)  { executeCommand("sel.shrink"); return; }
    } else if (!ctrl && alt && !shift) {
        if (key == Key_Up)   { executeCommand("sel.moveLineUp"); return; }
        if (key == Key_Down) { executeCommand("sel.moveLineDown"); return; }
    }

    int visLines = std::max(1, focusedPane().text.h / editorLineHeight(renderer_));

    switch (key) {
        case Key_Left:
            tab.doc->moveCursors(PieceTreeDocument::MoveDir::Left, shift, ctrl);
            showAutocomplete_ = false;
            break;
        case Key_Right:
            tab.doc->moveCursors(PieceTreeDocument::MoveDir::Right, shift, ctrl);
            showAutocomplete_ = false;
            break;
        case Key_Up:
            if (!alt && !ctrl) tab.doc->moveCursors(PieceTreeDocument::MoveDir::Up, shift, false);
            break;
        case Key_Down:
            if (!alt && !ctrl) tab.doc->moveCursors(PieceTreeDocument::MoveDir::Down, shift, false);
            break;
        case Key_Home:
            tab.doc->moveCursors(ctrl ? PieceTreeDocument::MoveDir::DocStart : PieceTreeDocument::MoveDir::Home, shift, false);
            break;
        case Key_End:
            tab.doc->moveCursors(ctrl ? PieceTreeDocument::MoveDir::DocEnd : PieceTreeDocument::MoveDir::End, shift, false);
            break;
        case Key_PageUp:
            tab.doc->moveCursors(PieceTreeDocument::MoveDir::PageUp, shift, false, visLines);
            break;
        case Key_PageDown:
            tab.doc->moveCursors(PieceTreeDocument::MoveDir::PageDown, shift, false, visLines);
            break;
        case Key_Backspace:
            tab.doc->deleteBackward(ctrl);
            updateAutocomplete(tab);
            break;
        case Key_Delete:
            tab.doc->deleteForward(ctrl);
            showAutocomplete_ = false;
            break;
        case Key_Enter:
            if (!ctrl) {
                tab.doc->insertNewlineAutoIndent();
                showAutocomplete_ = false;
            }
            break;
        case Key_Tab:
            if (!ctrl) {
                tab.doc->indentOrEmmet(shift, tab.langProfile.name);
                showAutocomplete_ = false;
            }
            break;
        default:
            return;
    }

    ensureCursorVisible(tab);
    if (autoSave_ && tab.doc->isDirty() && !tab.doc->filePath().empty()) {
        tab.doc->saveToFile();
    }
    updateWindowTitle();
}

void Workbench::onTextInput(const PlatformEvent& ev) {
    if (ev.text.empty()) return;
    cursorBlinkOn_ = true;

    if (paletteMode_ != PaletteMode::Closed) {
        paletteInput_ += ev.text;
        paletteSelected_ = 0;
        return;
    }
    if (focus_ == FocusTarget::Terminal) {
        if (auto* s = terminals_.activeSession()) s->sendText(ev.text);
        return;
    }
    if (focus_ == FocusTarget::FindInput) {
        findQuery_ += ev.text;
        return;
    }
    if (focus_ == FocusTarget::ReplaceInput) {
        replaceQuery_ += ev.text;
        return;
    }
    if (focus_ == FocusTarget::SidebarSearchInput) {
        globalSearchQuery_ += ev.text;
        workspace_.startSearchInFiles(globalSearchQuery_, globalMatchCase_, globalWholeWord_, globalUseRegex_);
        return;
    }
    if (focus_ == FocusTarget::SidebarReplaceInput) {
        globalReplaceQuery_ += ev.text;
        return;
    }
    if (focus_ == FocusTarget::AgentInput) {
        agentInput_ += ev.text;
        return;
    }

    if (EditorTab* tab = activeTab()) {
        if (tab->mode == TabContentMode::Code) {
            tab->doc->insertText(ev.text, true);
            updateAutocomplete(*tab);
            ensureCursorVisible(*tab);
            if (autoSave_ && tab->doc->isDirty() && !tab->doc->filePath().empty()) {
                tab->doc->saveToFile();
            }
            updateWindowTitle();
        }
    }
}

void Workbench::ensureCursorVisible(EditorTab& tab) {
    auto& view = tab.views[focusedPaneIndex()];
    int visibleLines = std::max(1, focusedPane().text.h / editorLineHeight(renderer_));
    TextPos tp = tab.doc->offsetToPos(tab.doc->primaryCursor().head);
    int ln = static_cast<int>(tp.line);
    if (ln < view.topLine) {
        view.topLine = ln;
    } else if (ln >= view.topLine + visibleLines) {
        view.topLine = std::max(0, ln - visibleLines + 1);
    }

    const int charW = renderer_.fontMetrics(FontRole::Editor).aveCharWidth;
    const size_t currentColumn = CodeLine(tab, tp.line).at(tp.col, false).column;
    const size_t viewColumns = static_cast<size_t>(std::max(1, (focusedPane().text.w - CODE_INSET) / charW));
    if (currentColumn < view.leftColumn) {
        view.leftColumn = currentColumn > 3 ? currentColumn - 3 : 0;
    } else if (currentColumn >= view.leftColumn + viewColumns) {
        view.leftColumn = currentColumn - viewColumns + 1;
    }
}

void Workbench::updateAutocomplete(EditorTab& tab) {
    if (tab.doc->cursors().size() != 1 || tab.doc->primaryCursor().hasSelection()) {
        showAutocomplete_ = false;
        return;
    }
    size_t head = tab.doc->primaryCursor().head;
    TextPos tp = tab.doc->offsetToPos(head);
    std::string line = tab.doc->getLineText(tp.line);
    if (tp.col > line.size()) { showAutocomplete_ = false; return; }

    size_t s = tp.col;
    while (s > 0 && (std::isalnum(static_cast<unsigned char>(line[s - 1])) || line[s - 1] == '_')) {
        --s;
    }
    acPrefix_ = line.substr(s, tp.col - s);
    if (acPrefix_.size() < 2) {
        showAutocomplete_ = false;
        return;
    }
    acItems_ = SyntaxHighlighter::collectCompletions(*tab.doc, tab.langProfile.id, acPrefix_, 8);
    acSelected_ = 0;
    showAutocomplete_ = !acItems_.empty();
}

void Workbench::acceptAutocomplete(EditorTab& tab) {
    if (!showAutocomplete_ || acSelected_ < 0 || acSelected_ >= static_cast<int>(acItems_.size())) return;
    std::string fullWord = acItems_[static_cast<size_t>(acSelected_)];
    if (fullWord.size() > acPrefix_.size()) {
        std::string suffix = fullWord.substr(acPrefix_.size());
        tab.doc->insertText(suffix, false);
    }
    showAutocomplete_ = false;
}

} // namespace tvs
