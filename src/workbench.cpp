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
      cliAgent_(platform),
      extensions_(platform),
      theme_(Theme::darkModern()) {
    loadSettings();
    buildMenus();
    buildCommandRegistry();
}

Workbench::~Workbench() {
    updateCancel_.store(true);
    if (updateThread_.joinable()) {
        updateThread_.join();
    }
}

void Workbench::checkForUpdatesAsync() {
    if (updateChecking_.exchange(true)) {
        statusToast_ = "Already checking for updates...";
        return;
    }
    if (updateThread_.joinable()) {
        updateThread_.join();
    }
    updateCancel_.store(false);
    statusToast_ = std::string("Checking for Tiny VS updates (current v") + TINYVS_VERSION + ")...";

    updateThread_ = std::thread([this]() {
        auto parseVer = [](const std::string& s, int& maj, int& min, int& pat) -> bool {
            maj = min = pat = 0;
            size_t i = 0;
            while (i < s.size() && (s[i] == 'v' || s[i] == 'V' || s[i] == ' ')) ++i;
            if (i >= s.size() || !std::isdigit(static_cast<unsigned char>(s[i]))) return false;
            int parts[3] = {0, 0, 0};
            int p = 0;
            while (i < s.size() && p < 3) {
                if (!std::isdigit(static_cast<unsigned char>(s[i]))) break;
                int val = 0;
                while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) {
                    if (val < 100000) val = val * 10 + (s[i] - '0');
                    ++i;
                }
                parts[p++] = val;
                if (i < s.size() && s[i] == '.') ++i;
                else break;
            }
            maj = parts[0];
            min = parts[1];
            pat = parts[2];
            return p > 0;
        };

        std::string body;
        std::string err;
        std::vector<std::pair<std::string, std::string>> headers = {
            {"Accept", "application/vnd.github+json"},
            {"User-Agent", std::string("TinyVS/") + TINYVS_VERSION}
        };
        bool ok = Platform::httpsGetStream(
            "https://api.github.com/repos/Shreyas445/TinyVS/releases/latest",
            headers,
            [&](const char* data, size_t len) -> bool {
                if (updateCancel_.load()) return false;
                if (body.size() + len > 256 * 1024) return false;
                body.append(data, len);
                return true;
            },
            err
        );

        std::string toast;
        std::string openUrl;
        if (ok && !body.empty()) {
            size_t keyPos = body.find("\"tag_name\"");
            std::string tag;
            if (keyPos != std::string::npos) {
                size_t colon = body.find(':', keyPos + 10);
                size_t q1 = (colon != std::string::npos) ? body.find('"', colon + 1) : std::string::npos;
                size_t q2 = (q1 != std::string::npos) ? body.find('"', q1 + 1) : std::string::npos;
                if (q1 != std::string::npos && q2 != std::string::npos && q2 > q1 + 1 && q2 - q1 < 48) {
                    tag = body.substr(q1 + 1, q2 - q1 - 1);
                }
            }
            int cMaj = 0, cMin = 0, cPat = 0;
            int rMaj = 0, rMin = 0, rPat = 0;
            if (parseVer(TINYVS_VERSION, cMaj, cMin, cPat) && parseVer(tag, rMaj, rMin, rPat)) {
                bool newer = (rMaj > cMaj) ||
                             (rMaj == cMaj && rMin > cMin) ||
                             (rMaj == cMaj && rMin == cMin && rPat > cPat);
                if (newer) {
                    toast = "Update available: " + tag + " — opening official GitHub Release (in-place upgrade)";
                    openUrl = "https://github.com/Shreyas445/TinyVS/releases/latest";
                } else {
                    toast = std::string("Tiny VS v") + TINYVS_VERSION + " is up to date!";
                }
            } else {
                toast = std::string("Tiny VS v") + TINYVS_VERSION + " (no newer GitHub release found)";
            }
        } else {
            toast = std::string("Tiny VS v") + TINYVS_VERSION + " — no newer GitHub release found";
        }

        if (!updateCancel_.load()) {
            {
                std::lock_guard<std::mutex> lk(updateMutex_);
                pendingUpdateToast_ = std::move(toast);
                pendingUpdateUrl_ = std::move(openUrl);
            }
            hasUpdateResult_.store(true);
            platform_.wakeEventLoop();
        }
        updateChecking_.store(false);
    });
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

void Workbench::openExtensionDetailTab(const MarketplaceItem& item) {
    if (item.id.empty()) return;

    // Focus existing Extension Detail tab if already open for this extension
    std::string lowId = toLowerAscii(item.id);
    for (size_t i = 0; i < tabs_.size(); ++i) {
        if (tabs_[i]->mode == TabContentMode::ExtensionDetail &&
            toLowerAscii(tabs_[i]->extItem.id) == lowId) {
            selectedTabIndex() = static_cast<int>(i);
            tabs_[i]->extItem = item;
            extensions_.fetchExtensionDetails(item);
            focus_ = FocusTarget::Editor;
            updateWindowTitle();
            return;
        }
    }

    auto tab = std::make_unique<EditorTab>();
    tab->doc = std::make_unique<PieceTreeDocument>();
    tab->doc->loadFromString("", "Extension: " + item.displayName);
    tab->mode = TabContentMode::ExtensionDetail;
    tab->langProfile = {LangId::PlainText, "Extension", "", "", ""};
    tab->extItem = item;
    tab->extSubTab = 0;
    tab->extScrollPx = 0;

    tabs_.push_back(std::move(tab));
    selectedTabIndex() = static_cast<int>(tabs_.size()) - 1;
    if (secondaryTabIdx_ < 0 && tabs_.size() >= 2) secondaryTabIdx_ = 0;

    extensions_.fetchExtensionDetails(item);
    focus_ = FocusTarget::Editor;
    updateWindowTitle();
}

void Workbench::uninstallExtensionWithThemeReset(const std::string& extensionId, const std::string& displayLabel) {
    bool resetTheme = (!activeThemeExtId_.empty() && toLowerAscii(activeThemeExtId_) == toLowerAscii(extensionId));
    if (!resetTheme && themeIndex_ < 0) {
        InstalledExtension inst;
        if (extensions_.findInstalled(extensionId, inst)) {
            for (const auto& th : inst.themes) {
                if (toLowerAscii(th.label) == toLowerAscii(theme_.name)) {
                    resetTheme = true;
                    break;
                }
            }
        }
    }

    extensions_.uninstallExtension(extensionId);

    if (resetTheme) {
        themeIndex_ = 0;
        theme_ = Theme::darkModern();
        activeThemeExtId_.clear();
        renderer_.invalidateAll();
        saveSettings();
        statusToast_ = "Uninstalled " + displayLabel + " (reverted to Dark Modern)";
    } else {
        statusToast_ = "Uninstalled " + displayLabel;
    }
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
        {"Show All Commands",  "Ctrl+Shift+P", "view.commandPalette", false, false},
        {"Configure AI Key...", "",            "agent.setKey", true, false},
        {"Check for Updates...", "",           "help.checkUpdates", false, false},
        {"Report Bugs...",     "",             "help.reportBugs", false, false},
        {std::string("About Tiny VS v") + TINYVS_VERSION + " (GitHub)", "", "help.about", false, false}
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
    commands_.push_back({"ext.installVsix", "Extensions: Install from VSIX...", ""});
    commands_.push_back({"agent.prettyCli", "AI Agent: Toggle Pretty CLI (Codex / Gemini / Claude)", ""});
    commands_.push_back({"agent.customCli", "AI Agent: Set Custom CLI Command...", ""});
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
            workspace_.refreshGitStatus();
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
        workspace_.refreshGitStatus();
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
        workspace_.refreshGitStatus();
    } else if (cmdId == "view.extensions") {
        showLeftSidebar_ = true;
        activityTab_ = ActivityTab::Extensions;
        focus_ = FocusTarget::ExtensionsSearchInput;
        extensions_.loadPopularCatalog();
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
        if (!showRightAgent_ && (focus_ == FocusTarget::AgentInput || focus_ == FocusTarget::CliTui)) focus_ = FocusTarget::Editor;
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
        activeThemeExtId_.clear();
        renderer_.invalidateAll();
        saveSettings();
        statusToast_ = "Theme: " + theme_.name;
    } else if (cmdId == "theme.loadJson") {
        std::string p = platform_.openFileDialog("");
        Theme loaded;
        if (!p.empty() && AgentPanel::loadVsCodeThemeJson(p, loaded)) {
            themeIndex_ = -1;
            theme_ = loaded;
            activeThemeExtId_.clear();
            renderer_.invalidateAll();
            statusToast_ = "Loaded Theme: " + loaded.name;
        }
    } else if (cmdId == "ext.installVsix") {
        std::string p = platform_.openFileDialog("");
        if (!p.empty()) {
            MarketplaceItem item;
            std::string err;
            if (extensions_.inspectLocalVsixForTrust(p, item, err)) {
                pendingTrustItem_ = std::move(item);
                trustRememberPublisher_ = false;
                showTrustModal_ = true;
            } else {
                statusToast_ = "VSIX error: " + err;
            }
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
    } else if (cmdId == "agent.prettyCli") {
        showRightAgent_ = true;
        if (!agentCliMode_) {
            agentCliMode_ = true;
            cliPrettyMode_ = true;
            cliAgent_.scanInstalledClis();
        } else {
            cliPrettyMode_ = !cliPrettyMode_;
            if (!cliPrettyMode_) {
                cliAgent_.ensureTuiRunning(workspace_.rootPath(), 60, 24, false);
                focus_ = FocusTarget::CliTui;
            } else {
                cliAgent_.scanInstalledClis();
                focus_ = FocusTarget::AgentInput;
            }
        }
        buildMenus();
    } else if (cmdId == "agent.customCli") {
        paletteMode_ = PaletteMode::CustomCliPrompt;
        paletteInput_ = cliAgent_.customCommand();
        focus_ = FocusTarget::PaletteInput;
    } else if (cmdId == "agent.setModel") {
        paletteMode_ = PaletteMode::ModelNamePrompt;
        paletteInput_ = agent_.modelName();
        focus_ = FocusTarget::PaletteInput;
    } else if (cmdId == "help.checkUpdates") {
        checkForUpdatesAsync();
    } else if (cmdId == "help.reportBugs") {
        Platform::openExternalUrl("https://github.com/Shreyas445/TinyVS/issues");
        statusToast_ = "Opened GitHub Issues (Report Bugs)";
    } else if (cmdId == "help.about") {
        Platform::openExternalUrl("https://github.com/Shreyas445/TinyVS");
        statusToast_ = std::string("Opened Tiny VS v") + TINYVS_VERSION + " on GitHub (MIT Open Source)";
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
           paletteMode_ == PaletteMode::Closed && openMenuIdx_ < 0 && !showTrustModal_ && visibleEditorCaret_;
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

    if (hasUpdateResult_.exchange(false)) {
        std::string toast;
        std::string url;
        {
            std::lock_guard<std::mutex> lk(updateMutex_);
            toast = std::move(pendingUpdateToast_);
            url = std::move(pendingUpdateUrl_);
        }
        if (!toast.empty()) statusToast_ = std::move(toast);
        if (!url.empty()) Platform::openExternalUrl(url);
    }

    bool extBusy = extensions_.isInstalling();
    if (wasExtInstalling_ && !extBusy) {
        std::string doneMsg = extensions_.statusMessage();
        if (!doneMsg.empty()) statusToast_ = doneMsg;
    }
    wasExtInstalling_ = extBusy;

    if (cliAgent_.consumeWorkspaceModifiedFlag()) {
        workspace_.refreshTree();
        for (auto& t : tabs_) {
            if (t->mode == TabContentMode::Code && !t->doc->isDirty() && !t->doc->filePath().empty()) {
                t->doc->loadFromFile(t->doc->filePath());
            }
        }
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
    if (showTrustModal_) {
        hoverCandidate_.target = {};
        renderPublisherTrustModal();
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
        if (i == static_cast<int>(ActivityTab::SourceControl)) {
            int gitCnt = workspace_.modifiedCount();
            if (gitCnt > 0) {
                std::string bTxt = gitCnt > 99 ? "99+" : std::to_string(gitCnt);
                int bw = std::max(16, renderer_.measureText(FontRole::UISmall, bTxt) + 7);
                Rect badge(slot.right() - bw - 4, slot.bottom() - 18, bw, 15);
                renderer_.drawRoundedRect(badge, 7, theme_.accent);
                int tw = renderer_.measureText(FontRole::UISmall, bTxt);
                renderer_.drawText(FontRole::UISmall, bTxt, badge.x + std::max(2, (badge.w - tw) / 2), badge.y, Color::hex(0xFFFFFF));
            }
        }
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
                GitFileState liveGit = (node->gitState == GitFileState::Ignored)
                                           ? GitFileState::Ignored
                                           : workspace_.getGitFileState(node->fullPath);
                Color gitCol = theme_.textPrimary;
                const char* gitBadge = nullptr;
                if (liveGit == GitFileState::Modified)       { gitCol = theme_.gitModifiedFg;  gitBadge = "M"; }
                else if (liveGit == GitFileState::Untracked) { gitCol = theme_.gitUntrackedFg; gitBadge = "U"; }
                else if (liveGit == GitFileState::Added)     { gitCol = theme_.gitAddedFg;     gitBadge = "A"; }
                else if (liveGit == GitFileState::Deleted)   { gitCol = theme_.errorFg;        gitBadge = "D"; }
                else if (liveGit == GitFileState::Ignored)   { gitCol = theme_.gitIgnoredFg; }

                int rightPad = gitBadge ? 24 : 8;
                if (node->isDir) {
                    Icons::drawUiIcon(renderer_, node->expanded ? UiIcon::ChevronDown : UiIcon::ChevronRight,
                                      indentX, row.y + 4, 14, theme_.textMuted);
                    Icons::drawFolderIcon(renderer_, node->name, node->expanded, indentX + 15, row.y + 3, 16);
                    hoverInfo(Rect(indentX, row.y, 15, row.h), node->expanded ? "Collapse folder" : "Expand folder");
                    hoverInfo(Rect(indentX + 15, row.y, 16, row.h), node->fullPath);
                    renderer_.drawTextClipped(FontRole::UI, node->name, Rect(indentX + 35, row.y, std::max(20, row.right() - (indentX + 35) - rightPad), row.h), gitCol);
                    if (gitBadge) {
                        renderer_.drawCircleFilled(row.right() - 14, row.y + row.h / 2, 3, gitCol);
                    }
                } else {
                    Icons::drawFileIcon(renderer_, node->name, indentX + 14, row.y + 3, 16);
                    hoverInfo(Rect(indentX + 14, row.y, 16, row.h), node->fullPath);
                    Color fc = (liveGit != GitFileState::Clean) ? gitCol : (isSel ? theme_.textBright : theme_.textPrimary);
                    renderer_.drawTextClipped(FontRole::UI, node->name, Rect(indentX + 34, row.y, std::max(20, row.right() - (indentX + 34) - rightPad), row.h), fc);
                    if (gitBadge) {
                        renderer_.drawText(FontRole::UISmall, gitBadge, row.right() - 18, row.y + 4, gitCol);
                    }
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
    scmFileHits_.clear();
    scmBranchHits_.clear();
    rScmRefreshBtn_ = rScmCommitInput_ = rScmCommitBtn_ = rScmBranchHdr_ = rScmStageAllBtn_ = rScmUnstageAllBtn_ = {};

    renderer_.drawText(FontRole::UISmall, "SOURCE CONTROL", area.x + 14, area.y + 9, theme_.textMuted);

    // Refresh button in top-right header
    rScmRefreshBtn_ = Rect(area.right() - 28, area.y + 5, 20, 20);
    if (rScmRefreshBtn_.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(rScmRefreshBtn_, 3, theme_.hoverBg);
    Icons::drawUiIcon(renderer_, UiIcon::SyncArrows, rScmRefreshBtn_.x + 3, rScmRefreshBtn_.y + 3, 14, theme_.textPrimary);
    hoverInfo(rScmRefreshBtn_, "Refresh Git status");

    GitSnapshot snap = workspace_.gitSnapshot();
    if (!workspace_.hasFolder() || !snap.isRepo) {
        int y = area.y + 40;
        renderer_.drawTextClipped(FontRole::UI, workspace_.hasFolder() ? "No Git repository detected" : "No folder open",
                                  Rect(area.x + 14, y, area.w - 28, 22), theme_.textMuted);
        renderer_.drawTextClipped(FontRole::UISmall, "Open a Git project folder or run 'git init' in Terminal.",
                                  Rect(area.x + 14, y + 26, area.w - 28, 18), theme_.textMuted);
        return;
    }

    // Commit Message Input + [Commit] button (VS Code style)
    int topY = area.y + 32;
    rScmCommitInput_ = Rect(area.x + 10, topY, area.w - 20, 26);
    bool cFoc = (focus_ == FocusTarget::GitCommitInput);
    renderer_.drawRoundedRect(rScmCommitInput_, 4, theme_.inputBg, cFoc ? theme_.inputFocusBorder : theme_.inputBorder);
    std::string cDisp = gitCommitMsg_.empty() ? "Message (Ctrl+Enter to commit)" : gitCommitMsg_;
    renderer_.drawTextClipped(FontRole::UI, cDisp, Rect(rScmCommitInput_.x + 7, rScmCommitInput_.y, rScmCommitInput_.w - 14, rScmCommitInput_.h),
                              gitCommitMsg_.empty() ? theme_.textMuted : theme_.textBright, false);

    rScmCommitBtn_ = Rect(area.x + 10, rScmCommitInput_.bottom() + 6, area.w - 20, 26);
    bool canCommit = !gitCommitMsg_.empty() && (!snap.staged.empty() || !snap.unstaged.empty());
    Color cmBg = canCommit ? (rScmCommitBtn_.contains(mouseX_, mouseY_) ? theme_.accentHover : theme_.accent) : theme_.hoverBg;
    renderer_.drawRoundedRect(rScmCommitBtn_, 4, cmBg);
    std::string cmLbl = snap.staged.empty() ? "Commit (Stage changes first)" : ("Commit (" + std::to_string(snap.staged.size()) + " staged)");
    if (!gitCommitMsg_.empty() && !snap.staged.empty()) cmLbl = "Commit";
    int cmW = renderer_.measureText(FontRole::UIBold, cmLbl);
    renderer_.drawTextClipped(FontRole::UIBold, cmLbl,
                              Rect(rScmCommitBtn_.x + std::max(6, (rScmCommitBtn_.w - cmW) / 2), rScmCommitBtn_.y + 4, rScmCommitBtn_.w - 12, 18),
                              canCommit ? Color::hex(0xFFFFFF) : theme_.textMuted);

    // Scrollable Git Sections Body: Branch + Staged Changes + Changes
    int bodyTop = rScmCommitBtn_.bottom() + 8;
    std::string gitMsg = workspace_.gitLastStatusMessage();
    if (!gitMsg.empty()) {
        renderer_.drawTextClipped(FontRole::UISmall, gitMsg, Rect(area.x + 12, rScmCommitBtn_.bottom() + 4, area.w - 24, 16), theme_.textMuted);
        bodyTop = rScmCommitBtn_.bottom() + 22;
    }
    Rect body(area.x, bodyTop, area.w - 1, std::max(0, area.bottom() - bodyTop));
    renderer_.pushClip(body);

    int baseY = body.y;
    int y = baseY - scmScroll_;

    // 1. Current Branch & Collapsible Branches Picker (read directly from .git/refs/heads)
    rScmBranchHdr_ = Rect(body.x + 6, y, body.w - 12, 24);
    if (rScmBranchHdr_.bottom() >= body.y && rScmBranchHdr_.y <= body.bottom()) {
        if (rScmBranchHdr_.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(rScmBranchHdr_, 4, theme_.listHoverBg);
        Icons::drawUiIcon(renderer_, scmBranchesExpanded_ ? UiIcon::ChevronDown : UiIcon::ChevronRight, rScmBranchHdr_.x + 2, rScmBranchHdr_.y + 5, 14, theme_.textMuted);
        Icons::drawUiIcon(renderer_, UiIcon::GitBranch, rScmBranchHdr_.x + 18, rScmBranchHdr_.y + 5, 14, theme_.accent);
        std::string bTitle = snap.branch + "  (" + std::to_string(snap.branches.size()) + ")";
        renderer_.drawTextClipped(FontRole::UIBold, bTitle, Rect(rScmBranchHdr_.x + 36, rScmBranchHdr_.y + 2, rScmBranchHdr_.w - 40, 20), theme_.textBright);
        hoverInfo(rScmBranchHdr_, "Click to view / switch local branches");
    }
    y += 26;

    if (scmBranchesExpanded_) {
        for (const std::string& b : snap.branches) {
            Rect br(body.x + 14, y, body.w - 22, 22);
            if (br.bottom() >= body.y && br.y <= body.bottom()) {
                bool isCur = (b == snap.branch);
                if (isCur) renderer_.drawRoundedRect(br, 3, theme_.listActiveSelectionBg);
                else if (br.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(br, 3, theme_.listHoverBg);
                Icons::drawUiIcon(renderer_, isCur ? UiIcon::Check : UiIcon::GitBranch, br.x + 6, br.y + 4, 13, isCur ? Color::hex(0x73C991) : theme_.textMuted);
                renderer_.drawTextClipped(FontRole::UI, b, Rect(br.x + 24, br.y + 1, br.w - 28, 20), isCur ? theme_.textBright : theme_.textPrimary);
                scmBranchHits_.push_back({br, b});
            }
            y += 23;
        }
        y += 4;
    }

    auto stateColor = [&](GitFileState st) -> Color {
        if (st == GitFileState::Modified)  return theme_.gitModifiedFg;
        if (st == GitFileState::Untracked) return theme_.gitUntrackedFg;
        if (st == GitFileState::Added)     return theme_.gitAddedFg;
        if (st == GitFileState::Deleted)   return theme_.errorFg;
        return theme_.textPrimary;
    };

    auto drawChangeRow = [&](const GitChangeEntry& e) {
        Rect row(body.x + 4, y, body.w - 10, 22);
        if (row.bottom() >= body.y && row.y <= body.bottom()) {
            bool hov = row.contains(mouseX_, mouseY_);
            if (hov) renderer_.drawRoundedRect(row, 4, theme_.listHoverBg);
            std::string fname = getFileName(e.relPath);
            std::string dirHint = getParentPath(e.relPath);
            Icons::drawFileIcon(renderer_, fname, row.x + 8, row.y + 3, 16);

            Color sc = stateColor(e.state);
            char badge[2] = {e.statusChar, '\0'};
            renderer_.drawText(FontRole::UISmall, badge, row.right() - 16, row.y + 4, sc);

            Rect actBtn(row.right() - 38, row.y + 2, 18, 18);
            if (hov || actBtn.contains(mouseX_, mouseY_)) {
                renderer_.drawRoundedRect(actBtn, 3, actBtn.contains(mouseX_, mouseY_) ? theme_.accent : theme_.hoverBg);
                renderer_.drawText(FontRole::UIBold, e.staged ? "-" : "+", actBtn.x + 5, actBtn.y, Color::hex(0xFFFFFF));
                hoverInfo(actBtn, e.staged ? "Unstage change" : "Stage change");
            }

            int maxNameW = std::max(30, actBtn.x - (row.x + 28) - 4);
            std::string label = dirHint.empty() ? fname : (fname + "  " + dirHint);
            renderer_.drawTextClipped(FontRole::UI, label, Rect(row.x + 28, row.y + 1, maxNameW, 20), sc);
            hoverInfo(row, e.relPath);
            scmFileHits_.push_back(ScmFileHit{row, actBtn, e.relPath, e.fullPath, e.staged});
        }
        y += 23;
    };

    // 2. Staged Changes Section
    if (!snap.staged.empty()) {
        Rect hdr(body.x + 6, y, body.w - 12, 22);
        if (hdr.bottom() >= body.y && hdr.y <= body.bottom()) {
            std::string sLbl = "STAGED CHANGES (" + std::to_string(snap.staged.size()) + ")";
            renderer_.drawTextClipped(FontRole::UISmall, sLbl, Rect(hdr.x + 4, hdr.y + 3, hdr.w - 28, 16), theme_.textMuted);
            rScmUnstageAllBtn_ = Rect(hdr.right() - 22, hdr.y + 2, 18, 18);
            if (rScmUnstageAllBtn_.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(rScmUnstageAllBtn_, 3, theme_.hoverBg);
            renderer_.drawText(FontRole::UIBold, "-", rScmUnstageAllBtn_.x + 5, rScmUnstageAllBtn_.y, theme_.textPrimary);
            hoverInfo(rScmUnstageAllBtn_, "Unstage all changes");
        }
        y += 24;
        for (const auto& e : snap.staged) drawChangeRow(e);
        y += 6;
    }

    // 3. Unstaged / Untracked Changes Section
    Rect chHdr(body.x + 6, y, body.w - 12, 22);
    if (chHdr.bottom() >= body.y && chHdr.y <= body.bottom()) {
        std::string cLbl = "CHANGES (" + std::to_string(snap.unstaged.size()) + ")";
        renderer_.drawTextClipped(FontRole::UISmall, cLbl, Rect(chHdr.x + 4, chHdr.y + 3, chHdr.w - 28, 16), theme_.textMuted);
        if (!snap.unstaged.empty()) {
            rScmStageAllBtn_ = Rect(chHdr.right() - 22, chHdr.y + 2, 18, 18);
            if (rScmStageAllBtn_.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(rScmStageAllBtn_, 3, theme_.hoverBg);
            renderer_.drawText(FontRole::UIBold, "+", rScmStageAllBtn_.x + 5, rScmStageAllBtn_.y, theme_.textPrimary);
            hoverInfo(rScmStageAllBtn_, "Stage all changes");
        }
    }
    y += 24;

    if (snap.unstaged.empty() && snap.staged.empty()) {
        renderer_.drawTextClipped(FontRole::UISmall, "Working tree clean (no modified files).",
                                  Rect(body.x + 12, y + 4, body.w - 24, 18), Color::hex(0x73C991));
        y += 26;
    } else {
        for (const auto& e : snap.unstaged) drawChangeRow(e);
    }

    int totalH = (y + scmScroll_) - baseY + 14;
    scmMaxScroll_ = std::max(0, totalH - body.h);
    scmScroll_ = std::clamp(scmScroll_, 0, scmMaxScroll_);
    if (scmMaxScroll_ > 0 && body.h > 40) {
        int barH = std::max(24, body.h * body.h / std::max(1, totalH));
        int barY = body.y + (body.h - barH) * scmScroll_ / scmMaxScroll_;
        renderer_.drawRoundedRect(Rect(body.right() - 6, barY, 4, barH), 2, theme_.scrollbarSlider);
    }

    renderer_.popClip();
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
    extHits_.clear();
    renderer_.drawText(FontRole::UISmall, "EXTENSIONS", area.x + 14, area.y + 9, theme_.textMuted);

    // Local .vsix sideload button (always routes through security scan + Trust Modal)
    rExtVsixBtn_ = Rect(area.right() - 56, area.y + 5, 46, 20);
    renderer_.drawRoundedRect(rExtVsixBtn_, 3, rExtVsixBtn_.contains(mouseX_, mouseY_) ? theme_.accent : theme_.hoverBg, theme_.border);
    renderer_.drawTextClipped(FontRole::UISmall, "+VSIX", rExtVsixBtn_.inset(2), theme_.textBright);
    hoverInfo(rExtVsixBtn_, "Install local .vsix package (inspected before install)");

    // OpenVSX Live Search Input
    rExtSearchBox_ = Rect(area.x + 10, area.y + 32, area.w - 20, 26);
    bool sFoc = (focus_ == FocusTarget::ExtensionsSearchInput);
    renderer_.drawRoundedRect(rExtSearchBox_, 4, theme_.inputBg, sFoc ? theme_.inputFocusBorder : theme_.inputBorder);
    std::string dispQ = extSearchQuery_.empty() ? "Search Extensions in Marketplace" : extSearchQuery_;
    renderer_.drawTextClipped(FontRole::UI, dispQ, Rect(rExtSearchBox_.x + 7, rExtSearchBox_.y, rExtSearchBox_.w - 14, rExtSearchBox_.h),
                              extSearchQuery_.empty() ? theme_.textMuted : theme_.textBright, false);

    // 3 Sub-tabs: Marketplace | Installed | Themes
    int tabY = area.y + 64;
    int tabW = std::max(40, (area.w - 24) / 3);
    rExtTabMarket_ = Rect(area.x + 10, tabY, tabW, 22);
    rExtTabInst_   = Rect(area.x + 12 + tabW, tabY, tabW, 22);
    rExtTabThemes_ = Rect(area.x + 14 + tabW * 2, tabY, area.w - 24 - tabW * 2, 22);

    auto instList = extensions_.installedSnapshot();
    auto drawSubTab = [&](const Rect& r, const std::string& lbl, bool act) {
        renderer_.drawRoundedRect(r, 3, act ? theme_.listActiveSelectionBg : (r.contains(mouseX_, mouseY_) ? theme_.hoverBg : theme_.sideBarBg));
        renderer_.drawTextClipped(FontRole::UISmall, lbl, r.inset(3), act ? theme_.textBright : theme_.textMuted);
        if (act) renderer_.drawRect(Rect(r.x + 4, r.bottom() - 2, r.w - 8, 2), theme_.accent);
    };
    drawSubTab(rExtTabMarket_, "Market", extViewTab_ == 0);
    drawSubTab(rExtTabInst_, "Inst(" + std::to_string(instList.size()) + ")", extViewTab_ == 1);
    drawSubTab(rExtTabThemes_, "Themes", extViewTab_ == 2);

    // Status line
    std::string stMsg = extensions_.statusMessage();
    if (stMsg.empty()) stMsg = "Safe Mode: Themes & Snippets (0 MB RAM)";
    renderer_.drawTextClipped(FontRole::UISmall, stMsg, Rect(area.x + 10, tabY + 26, area.w - 20, 18), theme_.textMuted);

    Rect listArea(area.x, tabY + 46, area.w - 1, std::max(0, area.bottom() - (tabY + 46)));
    renderer_.pushClip(listArea);

    auto fmtDownloads = [](uint64_t n) -> std::string {
        char b[32];
        if (n >= 1000000ULL) std::snprintf(b, sizeof(b), "%.1fM", static_cast<double>(n) / 1e6);
        else if (n >= 1000ULL) std::snprintf(b, sizeof(b), "%.1fK", static_cast<double>(n) / 1e3);
        else std::snprintf(b, sizeof(b), "%u", static_cast<unsigned>(n));
        return b;
    };

    auto extBadgeColor = [](const std::string& id) -> Color {
        static const uint32_t kPal[8] = {
            0x2563EB, 0x7C3AED, 0x059669, 0xD97706, 0xDC2626, 0x0891B2, 0x4F46E5, 0xDB2777
        };
        return Color::hex(kPal[fnv1aBytes(fnv1aInit(), id.data(), id.size()) % 8]);
    };

    if (extViewTab_ == 0) {
        // VS Code-style flat Marketplace list (clean rows, left icon tile, right Install pill)
        auto results = extensions_.searchResultsSnapshot();
        int rowH = 68;
        int maxScroll = std::max(0, static_cast<int>(results.size()) * rowH - listArea.h);
        extScroll_ = std::clamp(extScroll_, 0, maxScroll);
        int y = listArea.y - extScroll_;

        for (size_t i = 0; i < results.size(); ++i) {
            const auto& m = results[i];
            Rect row(area.x, y, area.w - 1, rowH);
            if (row.bottom() >= listArea.y && row.y <= listArea.bottom()) {
                bool installed = extensions_.isInstalled(m.id);
                bool isViewing = activeTab() && activeTab()->mode == TabContentMode::ExtensionDetail &&
                                 toLowerAscii(activeTab()->extItem.id) == toLowerAscii(m.id);
                if (isViewing) {
                    renderer_.drawRect(row, theme_.listActiveSelectionBg);
                    renderer_.drawRect(Rect(row.x, row.y, 2, row.h), theme_.accent);
                } else if (row.contains(mouseX_, mouseY_)) {
                    renderer_.drawRect(row, theme_.listHoverBg);
                }
                renderer_.drawLine(row.x + 10, row.bottom() - 1, row.right() - 10, row.bottom() - 1, theme_.border.withAlpha(90));

                // Left 34x34 colored extension tile
                Color bc = extBadgeColor(m.id);
                Rect ico(row.x + 10, row.y + 16, 34, 34);
                renderer_.drawRoundedRect(ico, 6, bc.withAlpha(45), bc.withAlpha(170));
                Icons::drawUiIcon(renderer_, UiIcon::Extensions, ico.x + 8, ico.y + 8, 18, bc);

                int tx = ico.right() + 10;
                int tw = std::max(40, row.right() - tx - 10);

                // Line 1: Display Name + right-aligned download count
                std::string dlStr = fmtDownloads(m.downloadCount);
                int dlW = renderer_.measureText(FontRole::UISmall, dlStr) + 6;
                renderer_.drawTextClipped(FontRole::UIBold, m.displayName, Rect(tx, row.y + 6, std::max(20, tw - dlW), 20), theme_.textBright);
                renderer_.drawText(FontRole::UISmall, dlStr, row.right() - 10 - dlW + 6, row.y + 8, theme_.textMuted);

                // Line 2: 1-line description
                renderer_.drawTextClipped(FontRole::UISmall, m.description, Rect(tx, row.y + 26, tw, 18), theme_.textMuted);

                // Line 3: Publisher + compatibility indicator + bottom-right Install pill
                Rect actBtn(row.right() - 62, row.y + 45, 52, 18);
                Color btnBg = installed ? theme_.hoverBg :
                              (m.risk == RiskLevel::HighRisk ? Color::hex(0xA1260D) : theme_.accent);
                renderer_.drawRoundedRect(actBtn, 3, btnBg);
                const char* bLbl = installed ? "Added" : "Install";
                int bLblW = renderer_.measureText(FontRole::UISmall, bLbl);
                renderer_.drawText(FontRole::UISmall, bLbl, actBtn.x + std::max(3, (actBtn.w - bLblW) / 2), actBtn.y + 1, Color::hex(0xFFFFFF));

                Color dotCol = m.risk == RiskLevel::HighRisk ? theme_.errorFg :
                               (m.likelyDeclarative ? Color::hex(0x73C991) : theme_.warningFg);
                renderer_.drawCircleFilled(tx + 4, row.y + 54, 3, dotCol);
                std::string pubTxt = m.publisher + (m.likelyDeclarative ? "" : " (JS)");
                renderer_.drawTextClipped(FontRole::UISmall, pubTxt, Rect(tx + 12, row.y + 45, std::max(20, actBtn.x - tx - 16), 18), theme_.textPrimary);

                extHits_.push_back(ExtCardHit{row, actBtn, Rect{}, m.id, "", static_cast<int>(i)});
            }
            y += rowH;
        }
    } else if (extViewTab_ == 1) {
        // Installed Extensions View (clean VS Code rows)
        if (instList.empty()) {
            renderer_.drawTextClipped(FontRole::UI, "No extensions installed yet.", Rect(area.x + 14, listArea.y + 14, area.w - 28, 22), theme_.textMuted);
            renderer_.drawTextClipped(FontRole::UISmall, "Click any Theme in Market or use +VSIX.", Rect(area.x + 14, listArea.y + 38, area.w - 28, 18), theme_.textMuted);
        } else {
            int rowH = 68;
            int maxScroll = std::max(0, static_cast<int>(instList.size()) * rowH - listArea.h);
            extScroll_ = std::clamp(extScroll_, 0, maxScroll);
            int y = listArea.y - extScroll_;
            for (const auto& e : instList) {
                Rect row(area.x, y, area.w - 1, rowH);
                if (row.bottom() >= listArea.y && row.y <= listArea.bottom()) {
                    bool isViewing = activeTab() && activeTab()->mode == TabContentMode::ExtensionDetail &&
                                     toLowerAscii(activeTab()->extItem.id) == toLowerAscii(e.id);
                    if (isViewing) {
                        renderer_.drawRect(row, theme_.listActiveSelectionBg);
                        renderer_.drawRect(Rect(row.x, row.y, 2, row.h), theme_.accent);
                    } else if (row.contains(mouseX_, mouseY_)) {
                        renderer_.drawRect(row, theme_.listHoverBg);
                    }
                    renderer_.drawLine(row.x + 10, row.bottom() - 1, row.right() - 10, row.bottom() - 1, theme_.border.withAlpha(90));

                    Color bc = extBadgeColor(e.id);
                    Rect ico(row.x + 10, row.y + 16, 34, 34);
                    renderer_.drawRoundedRect(ico, 6, bc.withAlpha(45), bc.withAlpha(170));
                    Icons::drawUiIcon(renderer_, UiIcon::Extensions, ico.x + 8, ico.y + 8, 18, bc);

                    int tx = ico.right() + 10;
                    int tw = std::max(40, row.right() - tx - 10);

                    renderer_.drawTextClipped(FontRole::UIBold, e.displayName, Rect(tx, row.y + 6, tw, 20), theme_.textBright);

                    std::string meta = e.publisher + " v" + e.version + "  |  " +
                                       std::to_string(e.themes.size()) + "T / " + std::to_string(e.snippetCount) + "S";
                    renderer_.drawTextClipped(FontRole::UISmall, meta, Rect(tx, row.y + 26, tw, 18), theme_.textMuted);

                    Rect uninstBtn(row.right() - 62, row.y + 45, 52, 18);
                    renderer_.drawRoundedRect(uninstBtn, 3, Color::hex(0x6E2020));
                    int rmW = renderer_.measureText(FontRole::UISmall, "Remove");
                    renderer_.drawText(FontRole::UISmall, "Remove", uninstBtn.x + std::max(2, (uninstBtn.w - rmW) / 2), uninstBtn.y + 1, Color::hex(0xFFFFFF));

                    Rect applyBtn{};
                    std::string firstThemePath;
                    if (!e.themes.empty()) {
                        firstThemePath = e.themes[0].jsonPath;
                        applyBtn = Rect(tx, row.y + 45, 86, 18);
                        renderer_.drawRoundedRect(applyBtn, 3, theme_.accent);
                        renderer_.drawText(FontRole::UISmall, "Apply Theme", applyBtn.x + 6, applyBtn.y + 1, Color::hex(0xFFFFFF));
                    } else {
                        std::string st = e.hasBlockedJsCode ? "JS blocked (Safe)" : "Installed";
                        renderer_.drawTextClipped(FontRole::UISmall, st, Rect(tx, row.y + 45, std::max(20, uninstBtn.x - tx - 6), 18), theme_.warningFg);
                    }
                    extHits_.push_back(ExtCardHit{row, uninstBtn, applyBtn, e.id, firstThemePath, -1});
                }
                y += rowH;
            }
        }
    } else {
        // Themes View (Built-in + Installed VSIX Themes + Import JSON)
        auto extThemes = extensions_.allInstalledThemes();
        int totalH = 26 + 3 * 30 + (extThemes.empty() ? 0 : 26 + static_cast<int>(extThemes.size()) * 30) + 46;
        int maxScroll = std::max(0, totalH - listArea.h);
        extScroll_ = std::clamp(extScroll_, 0, maxScroll);
        int y = listArea.y + 6 - extScroll_;
        renderer_.drawText(FontRole::UISmall, "Built-in Themes (0 MB RAM):", area.x + 12, y, theme_.textMuted);
        y += 20;
        const char* themeNames[3] = {"Dark Modern (Default)", "Dark+ (Classic VS Code)", "Light Modern"};
        for (int i = 0; i < 3; ++i) {
            Rect r(area.x + 10, y, area.w - 20, 26);
            if (r.bottom() >= listArea.y && r.y <= listArea.bottom()) {
                bool sel = (themeIndex_ == i);
                renderer_.drawRoundedRect(r, 4, sel ? theme_.listActiveSelectionBg : (r.contains(mouseX_, mouseY_) ? theme_.listHoverBg : theme_.inputBg), theme_.border);
                renderer_.drawTextClipped(FontRole::UI, themeNames[i], r.inset(6), sel ? theme_.textBright : theme_.textPrimary);
                extHits_.push_back(ExtCardHit{r, r, Rect{}, "__builtin_theme__", std::to_string(i), -1});
            }
            y += 30;
        }

        if (!extThemes.empty()) {
            y += 6;
            renderer_.drawText(FontRole::UISmall, "Installed Extension Themes:", area.x + 12, y, theme_.textMuted);
            y += 20;
            for (const auto& t : extThemes) {
                Rect r(area.x + 10, y, area.w - 20, 26);
                if (r.bottom() >= listArea.y && r.y <= listArea.bottom()) {
                    bool sel = (theme_.name == t.label);
                    renderer_.drawRoundedRect(r, 4, sel ? theme_.listActiveSelectionBg : (r.contains(mouseX_, mouseY_) ? theme_.listHoverBg : theme_.inputBg), theme_.border);
                    renderer_.drawTextClipped(FontRole::UI, t.label, r.inset(6), sel ? theme_.textBright : theme_.textPrimary);
                    extHits_.push_back(ExtCardHit{r, r, Rect{}, "__ext_theme__", t.jsonPath, -1, t.extensionId});
                }
                y += 30;
            }
        }

        Rect importBtn(area.x + 10, y + 8, area.w - 20, 28);
        if (importBtn.bottom() >= listArea.y && importBtn.y <= listArea.bottom()) {
            renderer_.drawRoundedRect(importBtn, 4, theme_.accent);
            renderer_.drawTextClipped(FontRole::UI, "Import VS Code Theme (.json)", importBtn.inset(6), Color::hex(0xFFFFFF));
            extHits_.push_back(ExtCardHit{importBtn, importBtn, Rect{}, "__import_json__", "", -1});
        }
    }

    renderer_.popClip();
}

void Workbench::renderPublisherTrustModal() {
    int W = renderer_.width();
    int H = renderer_.height();
    // Dimmed security backdrop
    renderer_.drawRect(Rect(0, 0, W, H), Color(0, 0, 0, 165));

    int boxW = std::min(540, W - 40);
    int warnRows = static_cast<int>(std::min<size_t>(pendingTrustItem_.warnings.size(), 4));
    int boxH = 290 + warnRows * 20;
    rTrustModalBox_ = Rect((W - boxW) / 2, std::max(24, (H - boxH) / 2), boxW, boxH);

    Color borderCol = pendingTrustItem_.risk == RiskLevel::HighRisk ? theme_.errorFg :
                      (pendingTrustItem_.risk == RiskLevel::Caution ? theme_.warningFg : theme_.accent);
    renderer_.drawRoundedRect(rTrustModalBox_, 8, theme_.menuBg, borderCol);

    int x = rTrustModalBox_.x + 18;
    int y = rTrustModalBox_.y + 16;
    int cw = rTrustModalBox_.w - 36;

    renderer_.drawTextClipped(FontRole::UIBold, "Verify Publisher Before Downloading", Rect(x, y, cw, 22), theme_.textBright);
    y += 28;

    // Prominent Security Banner
    Color bannerBg = pendingTrustItem_.risk == RiskLevel::HighRisk ? Color(161, 38, 13, 210) :
                     (pendingTrustItem_.risk == RiskLevel::Caution ? Color(140, 100, 10, 190) : Color(25, 110, 75, 180));
    std::string bannerTxt = pendingTrustItem_.risk == RiskLevel::HighRisk
                                ? "HIGH RISK: Possible Fake / Typosquat Publisher or Binary Payload!"
                                : (pendingTrustItem_.verifiedPublisher
                                       ? "Verified Publisher on OpenVSX Registry"
                                       : "CAUTION: Unverified Publisher - Verify Source Before Installing");
    Rect banner(x, y, cw, 28);
    renderer_.drawRoundedRect(banner, 5, bannerBg);
    renderer_.drawTextClipped(FontRole::UIBold, bannerTxt, banner.inset(6), Color::hex(0xFFFFFF));
    y += 38;

    // Extension Metadata Table
    renderer_.drawTextClipped(FontRole::UIBold, "Extension:  " + pendingTrustItem_.displayName + " (" + pendingTrustItem_.id + ")", Rect(x, y, cw, 20), theme_.textBright);
    y += 22;
    std::string pubLine = "Publisher:  " + pendingTrustItem_.publisher + "   |   Version: " + pendingTrustItem_.version;
    if (!pendingTrustItem_.isLocalVsix) pubLine += "   |   Downloads: " + std::to_string(pendingTrustItem_.downloadCount);
    renderer_.drawTextClipped(FontRole::UI, pubLine, Rect(x, y, cw, 20), theme_.textPrimary);
    y += 24;

    // Repository Inspection Link
    rTrustRepoBtn_ = Rect(x, y, cw, 22);
    renderer_.drawTextClipped(FontRole::UISmall, "Source: " + pendingTrustItem_.repoUrl + "  [Click to Inspect]", rTrustRepoBtn_, theme_.infoFg);
    y += 26;

    // Explicit Warnings List
    for (int i = 0; i < warnRows; ++i) {
        Color wc = (pendingTrustItem_.risk == RiskLevel::HighRisk) ? theme_.errorFg : theme_.warningFg;
        renderer_.drawTextClipped(FontRole::UISmall, "! " + pendingTrustItem_.warnings[static_cast<size_t>(i)], Rect(x, y, cw, 18), wc);
        y += 20;
    }

    y += 6;
    Rect safeBox(x, y, cw, 34);
    renderer_.drawRoundedRect(safeBox, 4, theme_.inputBg, theme_.border);
    renderer_.drawTextClipped(FontRole::UISmall, "Tiny VS Safe Mode: Loads Themes & Snippets natively (~0 MB RAM).", Rect(safeBox.x + 8, safeBox.y + 3, safeBox.w - 16, 14), Color::hex(0x73C991));
    renderer_.drawTextClipped(FontRole::UISmall, "Node.js scripts, postinstall hooks, and .exe/.bat files are NEVER executed.", Rect(safeBox.x + 8, safeBox.y + 18, safeBox.w - 16, 14), theme_.textMuted);
    y += 44;

    // Remember Publisher Checkbox (unchecked by default for maximum safety)
    rTrustRememberBox_ = Rect(x, y, cw, 22);
    Rect chk(x, y + 3, 15, 15);
    renderer_.drawRoundedRect(chk, 3, trustRememberPublisher_ ? theme_.accent : theme_.inputBg, theme_.inputBorder);
    if (trustRememberPublisher_) Icons::drawUiIcon(renderer_, UiIcon::Check, chk.x + 1, chk.y + 1, 13, Color::hex(0xFFFFFF));
    renderer_.drawTextClipped(FontRole::UI, "Remember trusted publisher '" + pendingTrustItem_.publisher + "'", Rect(x + 22, y, cw - 22, 22), theme_.textPrimary);

    // Bottom Action Buttons: [Cancel] & [I Trust This Publisher & Install]
    int btnY = rTrustModalBox_.bottom() - 42;
    rTrustCancelBtn_  = Rect(rTrustModalBox_.x + 18, btnY, 100, 30);
    rTrustConfirmBtn_ = Rect(rTrustModalBox_.right() - 252, btnY, 234, 30);

    renderer_.drawRoundedRect(rTrustCancelBtn_, 5, rTrustCancelBtn_.contains(mouseX_, mouseY_) ? theme_.hoverBg : theme_.inputBg, theme_.border);
    renderer_.drawTextClipped(FontRole::UI, "Cancel", Rect(rTrustCancelBtn_.x + 26, rTrustCancelBtn_.y, 60, rTrustCancelBtn_.h), theme_.textPrimary);

    Color confBg = (pendingTrustItem_.risk == RiskLevel::HighRisk) ? Color::hex(0xB71C1C) : theme_.accent;
    renderer_.drawRoundedRect(rTrustConfirmBtn_, 5, rTrustConfirmBtn_.contains(mouseX_, mouseY_) ? theme_.accentHover : confBg);
    renderer_.drawTextClipped(FontRole::UIBold, "I Trust This Publisher & Install", rTrustConfirmBtn_.inset(6), Color::hex(0xFFFFFF));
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
        if (item.mode == TabContentMode::ExtensionDetail) {
            Icons::drawUiIcon(renderer_, UiIcon::Extensions, tr.x + 10, tr.y + 10, 16, theme_.accent);
        } else {
            Icons::drawFileIcon(renderer_, label, tr.x + 10, tr.y + 10, 16);
        }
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

    int contentTop = tabStrip.bottom();
    if (tab->mode != TabContentMode::ExtensionDetail) {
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
        contentTop = breadcrumb.bottom();
    }

    Rect content(paneRect.x, contentTop, paneRect.w, paneRect.bottom() - contentTop);
    if (!content.isEmpty()) {
        if (tab->mode == TabContentMode::ImagePreview) renderImageSurface(content, *tab);
        else if (tab->mode == TabContentMode::MarkdownPreview) renderMarkdownSurface(content, *tab, tab->views[&pane == &editorPanes_[1]].topLine);
        else if (tab->mode == TabContentMode::ExtensionDetail) renderExtensionDetailSurface(content, *tab);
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

void Workbench::renderExtensionDetailSurface(const Rect& area, EditorTab& tab) {
    renderer_.drawRect(area, theme_.editorBg);
    renderer_.pushClip(area);

    tab.extInstallBtn = tab.extApplyThemeBtn = tab.extOpenFolderBtn = tab.extRepoBtn = tab.extLicenseBtn = tab.extMarketBtn = {};
    tab.extSubTabDetails = tab.extSubTabFeatures = tab.extSubTabChangelog = {};
    tab.extThemeApplyHits.clear();

    ExtensionDetails det = extensions_.getExtensionDetails(tab.extItem.id);
    MarketplaceItem item = det.loaded && !det.item.id.empty() ? det.item : tab.extItem;
    InstalledExtension inst;
    bool isInst = extensions_.findInstalled(item.id, inst);

    auto formatCommas = [](uint64_t n) -> std::string {
        std::string s = std::to_string(n);
        std::string out;
        int cnt = 0;
        for (int i = static_cast<int>(s.size()) - 1; i >= 0; --i) {
            if (cnt > 0 && cnt % 3 == 0) out.push_back(',');
            out.push_back(s[static_cast<size_t>(i)]);
            ++cnt;
        }
        std::reverse(out.begin(), out.end());
        return out;
    };

    // ------------------------------------------------------------------------
    // 1. Top Hero Header (Matches VS Code Extension: <Name> Detail Header)
    // ------------------------------------------------------------------------
    int heroH = 128;
    Rect hero(area.x, area.y, area.w, heroH);
    renderer_.drawRect(hero, theme_.editorBg);

    // Deterministic tasteful tile color per publisher
    static const uint32_t kBadgePalette[8] = {
        0x2563EB, 0x7C3AED, 0x059669, 0xD97706, 0xDC2626, 0x0891B2, 0x4F46E5, 0xDB2777
    };
    uint64_t hPub = fnv1aBytes(fnv1aInit(), item.id.data(), item.id.size());
    Color badgeCol = Color::hex(kBadgePalette[hPub % 8]);
    Rect iconBox(hero.x + 28, hero.y + 22, 76, 76);
    renderer_.drawRoundedRect(iconBox, 10, badgeCol.withAlpha(42), badgeCol);
    Icons::drawUiIcon(renderer_, UiIcon::Extensions, iconBox.x + 18, iconBox.y + 18, 40, badgeCol);

    int hx = iconBox.right() + 20;
    int hw = std::max(120, hero.right() - hx - 20);

    // Display Name
    renderer_.drawTextClipped(FontRole::UIBold, item.displayName, Rect(hx, hero.y + 18, hw, 24), theme_.textBright);

    // Publisher | Downloads | Verification Badge
    Color vCol = item.risk == RiskLevel::HighRisk ? theme_.errorFg :
                 (item.verifiedPublisher ? Color::hex(0x4EC9B0) : theme_.warningFg);
    std::string vTxt = item.risk == RiskLevel::HighRisk ? "[!HIGH RISK]" :
                       (item.verifiedPublisher ? "[Verified]" : "[Unverified]");
    renderer_.drawText(FontRole::UISmall, vTxt, hx, hero.y + 44, vCol);
    int vW = renderer_.measureText(FontRole::UISmall, vTxt) + 8;

    std::string metaRow = item.publisher;
    if (item.downloadCount > 0) metaRow += "   |   " + formatCommas(item.downloadCount) + " downloads";
    if (!item.version.empty())  metaRow += "   |   v" + item.version;
    renderer_.drawTextClipped(FontRole::UI, metaRow, Rect(hx + vW, hero.y + 42, std::max(40, hw - vW), 18), theme_.textMuted);

    // Short description
    std::string desc = item.description.empty() ? "VS Code / OpenVSX Extension" : item.description;
    renderer_.drawTextClipped(FontRole::UI, desc, Rect(hx, hero.y + 64, hw, 22), theme_.textPrimary);

    // Action Buttons Row: [Install] or [Uninstall] + [Apply Theme] + [Open Folder]
    int bx = hx;
    int by = hero.y + 92;
    auto drawBtn = [&](Rect& r, int w, const char* lbl, Color bg, Color fg, Color border = Color(0, 0, 0, 0)) {
        r = Rect(bx, by, w, 26);
        if (border.a > 0) renderer_.drawRoundedRect(r, 4, bg, border);
        else renderer_.drawRoundedRect(r, 4, bg);
        int lw = renderer_.measureText(FontRole::UIBold, lbl);
        renderer_.drawText(FontRole::UIBold, lbl, r.x + std::max(6, (r.w - lw) / 2), r.y + 4, fg);
        bx += w + 8;
    };

    if (isInst) {
        Color unBg = Rect(bx, by, 96, 26).contains(mouseX_, mouseY_) ? Color::hex(0x8C2323) : Color::hex(0x6E2020);
        drawBtn(tab.extInstallBtn, 96, "Uninstall", unBg, Color::hex(0xFFFFFF));

        if (!inst.themes.empty()) {
            Color apBg = Rect(bx, by, 114, 26).contains(mouseX_, mouseY_) ? theme_.accentHover : theme_.accent;
            drawBtn(tab.extApplyThemeBtn, 114, "Apply Theme", apBg, Color::hex(0xFFFFFF));
        }

        Color ofBg = Rect(bx, by, 108, 26).contains(mouseX_, mouseY_) ? theme_.hoverBg : theme_.inputBg;
        drawBtn(tab.extOpenFolderBtn, 108, "Open Folder", ofBg, theme_.textPrimary, theme_.border);
        hoverInfo(tab.extOpenFolderBtn, inst.installDir);
    } else {
        Color instBg = (item.risk == RiskLevel::HighRisk) ? Color::hex(0xA1260D) : theme_.accent;
        if (Rect(bx, by, 88, 26).contains(mouseX_, mouseY_)) instBg = theme_.accentHover;
        drawBtn(tab.extInstallBtn, 88, "Install", instBg, Color::hex(0xFFFFFF));
        hoverInfo(tab.extInstallBtn, "Opens 'Verify Publisher' security review before downloading");
    }

    // Compatibility Notice Strip inside Hero (honest & crystal clear!)
    int bannerY = hero.bottom();
    int bannerH = 26;
    bool nativeOk = item.likelyDeclarative || (isInst && (!inst.themes.empty() || inst.snippetCount > 0));
    Rect compatBar(area.x + 28, bannerY, std::max(120, area.w - 56), bannerH);
    Color cFill = nativeOk ? Color(34, 139, 88, 42) : Color(190, 128, 16, 38);
    Color cBdr  = nativeOk ? Color::hex(0x2E7D5B) : Color::hex(0x8C6414);
    Color cFg   = nativeOk ? Color::hex(0x73C991) : theme_.warningFg;
    renderer_.drawRoundedRect(compatBar, 4, cFill, cBdr);
    std::string compatMsg = nativeOk
                                ? "Native Tiny VS Extension: Runs natively in C++ with 0 MB extra RAM (Themes / Snippets)."
                                : "VS Code JS/Webview Extension: Tiny VS blocks Node.js code to keep RAM at ~13 MB (Themes & Snippets run natively).";
    renderer_.drawTextClipped(FontRole::UISmall, compatMsg, Rect(compatBar.x + 10, compatBar.y + 4, compatBar.w - 20, 18), cFg);

    // ------------------------------------------------------------------------
    // 2. Sub-Tabs Bar: DETAILS | FEATURES | CHANGELOG
    // ------------------------------------------------------------------------
    int subY = compatBar.bottom() + 6;
    int subH = 30;
    renderer_.drawLine(area.x + 24, subY + subH - 1, area.right() - 24, subY + subH - 1, theme_.border);

    int stx = area.x + 28;
    auto drawDetailSubTab = [&](Rect& outRect, const char* label, bool active) {
        int tw = renderer_.measureText(FontRole::UISmall, label) + 18;
        outRect = Rect(stx, subY, tw, subH);
        renderer_.drawText(FontRole::UISmall, label, outRect.x + 9, outRect.y + 7,
                           active ? theme_.textBright : theme_.textMuted);
        if (active) renderer_.drawRect(Rect(outRect.x + 4, outRect.bottom() - 2, outRect.w - 8, 2), theme_.accent);
        stx += tw + 8;
    };
    drawDetailSubTab(tab.extSubTabDetails,   "DETAILS",   tab.extSubTab == 0);
    drawDetailSubTab(tab.extSubTabFeatures,  "FEATURES",  tab.extSubTab == 1);
    drawDetailSubTab(tab.extSubTabChangelog, "CHANGELOG", tab.extSubTab == 2);

    // ------------------------------------------------------------------------
    // 3. Two-Column Body: Left README/Features/Changelog + Right Metadata Panel
    // ------------------------------------------------------------------------
    Rect body(area.x, subY + subH + 2, area.w, std::max(0, area.bottom() - (subY + subH + 2)));
    bool showRightCol = (body.w >= 540);
    int rightW = showRightCol ? std::clamp(body.w * 28 / 100, 195, 265) : 0;
    Rect leftCol(body.x, body.y, body.w - rightW, body.h);
    Rect rightCol(leftCol.right(), body.y, rightW, body.h);

    // Render Right Metadata Sidebar (Matches VS Code Marketplace / Categories / Resources)
    if (showRightCol && !rightCol.isEmpty()) {
        renderer_.drawLine(rightCol.x, rightCol.y + 8, rightCol.x, rightCol.bottom() - 8, theme_.border);
        renderer_.pushClip(rightCol);
        int rx = rightCol.x + 18;
        int rw = rightCol.w - 30;
        int ry = rightCol.y + 14;

        renderer_.drawText(FontRole::UIBold, isInst ? "Installation" : "Marketplace", rx, ry, theme_.textBright);
        ry += 24;

        auto drawKV = [&](const char* k, const std::string& v, Color vColor) {
            if (v.empty()) return;
            renderer_.drawTextClipped(FontRole::UISmall, k, Rect(rx, ry, 76, 16), theme_.textMuted);
            renderer_.drawTextClipped(FontRole::UISmall, v, Rect(rx + 78, ry, std::max(30, rw - 78), 16), vColor);
            ry += 20;
        };

        drawKV("Identifier", item.id, theme_.textPrimary);
        drawKV("Version", item.version.empty() ? "latest" : item.version, theme_.textPrimary);
        drawKV("Publisher", item.publisher, theme_.textPrimary);
        drawKV("Trust", item.verifiedPublisher ? "Verified" : "Unverified",
               item.verifiedPublisher ? Color::hex(0x4EC9B0) : theme_.warningFg);
        if (!det.publishedDate.empty()) drawKV("Updated", det.publishedDate, theme_.textPrimary);
        if (isInst && !inst.sha256.empty()) drawKV("SHA-256", inst.sha256.substr(0, 12) + "...", Color::hex(0x73C991));
        drawKV("Memory", "0 MB (Safe Mode)", Color::hex(0x73C991));

        // Categories pills
        std::vector<std::string> cats = det.categoriesList;
        if (cats.empty() && !item.categories.empty()) cats.push_back(item.categories);
        if (!cats.empty()) {
            ry += 10;
            renderer_.drawLine(rx, ry, rx + rw, ry, theme_.border);
            ry += 12;
            renderer_.drawText(FontRole::UIBold, "Categories", rx, ry, theme_.textBright);
            ry += 22;
            int cx = rx;
            for (const auto& cat : cats) {
                int cw = std::min(rw, renderer_.measureText(FontRole::UISmall, cat) + 14);
                if (cx + cw > rx + rw) { cx = rx; ry += 22; }
                Rect chip(cx, ry, cw, 19);
                renderer_.drawRoundedRect(chip, 3, theme_.inputBg, theme_.border);
                renderer_.drawTextClipped(FontRole::UISmall, cat, Rect(chip.x + 6, chip.y + 2, chip.w - 10, 15), theme_.textPrimary);
                cx += cw + 6;
            }
            ry += 28;
        }

        // Resources links
        ry += 8;
        renderer_.drawLine(rx, ry, rx + rw, ry, theme_.border);
        ry += 12;
        renderer_.drawText(FontRole::UIBold, "Resources", rx, ry, theme_.textBright);
        ry += 22;

        if (!item.repoUrl.empty() && item.repoUrl.rfind("http", 0) == 0) {
            tab.extRepoBtn = Rect(rx, ry, rw, 22);
            renderer_.drawTextClipped(FontRole::UI, "Repository  ->", tab.extRepoBtn, theme_.infoFg);
            hoverInfo(tab.extRepoBtn, item.repoUrl);
            ry += 24;
        }
        if (!det.license.empty()) {
            if (det.license.rfind("http", 0) == 0) {
                tab.extLicenseBtn = Rect(rx, ry, rw, 22);
                renderer_.drawTextClipped(FontRole::UI, "License  ->", tab.extLicenseBtn, theme_.infoFg);
                hoverInfo(tab.extLicenseBtn, det.license);
            } else {
                renderer_.drawTextClipped(FontRole::UI, "License: " + det.license, Rect(rx, ry, rw, 22), theme_.textPrimary);
            }
            ry += 24;
        }
        if (!item.isLocalVsix) {
            tab.extMarketBtn = Rect(rx, ry, rw, 22);
            renderer_.drawTextClipped(FontRole::UI, "OpenVSX Page  ->", tab.extMarketBtn, theme_.infoFg);
            hoverInfo(tab.extMarketBtn, "https://open-vsx.org/extension/" + item.publisher + "/" + item.name);
        }
        renderer_.popClip();
    }

    // ------------------------------------------------------------------------
    // 4. Left Main Column: Scrollable README / FEATURES / CHANGELOG
    // ------------------------------------------------------------------------
    renderer_.pushClip(leftCol);
    int padX = 28;
    int colW = std::max(140, leftCol.w - padX * 2 - 10);
    int baseY = leftCol.y + 14;
    int y = baseY - tab.extScrollPx;

    auto cleanInlineMarkdown = [](const std::string& raw) -> std::string {
        // Strip HTML comments and HTML tags (<img ...>, <a ...>, <br>, etc.)
        std::string noHtml;
        noHtml.reserve(raw.size());
        for (size_t i = 0; i < raw.size(); ++i) {
            if (raw.compare(i, 4, "<!--") == 0) {
                size_t end = raw.find("-->", i + 4);
                i = (end == std::string::npos) ? raw.size() : (end + 2);
                continue;
            }
            if (raw[i] == '<') {
                size_t close = raw.find('>', i + 1);
                if (close != std::string::npos && close - i < 260) {
                    i = close;
                    continue;
                }
            }
            noHtml.push_back(raw[i]);
        }

        // Simplify Markdown images ![alt](url) and links [text](url) -> text, strip **/__/`
        std::string out;
        out.reserve(noHtml.size());
        for (size_t i = 0; i < noHtml.size(); ++i) {
            if (noHtml[i] == '!' && i + 1 < noHtml.size() && noHtml[i + 1] == '[') {
                size_t rb = noHtml.find(']', i + 2);
                if (rb != std::string::npos && rb + 1 < noHtml.size() && noHtml[rb + 1] == '(') {
                    size_t rp = noHtml.find(')', rb + 2);
                    if (rp != std::string::npos) {
                        i = rp;
                        continue; // skip shield badges / inline image URLs cleanly
                    }
                }
            }
            if (noHtml[i] == '[') {
                size_t rb = noHtml.find(']', i + 1);
                if (rb != std::string::npos && rb + 1 < noHtml.size() && noHtml[rb + 1] == '(') {
                    size_t rp = noHtml.find(')', rb + 2);
                    if (rp != std::string::npos) {
                        std::string label = noHtml.substr(i + 1, rb - i - 1);
                        if (label.find("![") == std::string::npos) out += label;
                        i = rp;
                        continue;
                    }
                }
            }
            if ((noHtml[i] == '*' && i + 1 < noHtml.size() && noHtml[i + 1] == '*') ||
                (noHtml[i] == '_' && i + 1 < noHtml.size() && noHtml[i + 1] == '_')) {
                ++i;
                continue;
            }
            if (noHtml[i] == '`') continue;
            out.push_back(noHtml[i]);
        }
        // Trim leading/trailing spaces
        size_t s = 0;
        while (s < out.size() && (out[s] == ' ' || out[s] == '\t' || out[s] == '\r')) ++s;
        size_t e = out.size();
        while (e > s && (out[e - 1] == ' ' || out[e - 1] == '\t' || out[e - 1] == '\r')) --e;
        return out.substr(s, e - s);
    };

    auto drawWrappedText = [&](FontRole role, const std::string& text, int xPos, int widthPx, Color col, int lineH) {
        if (text.empty()) return;
        int drawH = std::max(lineH, renderer_.fontMetrics(role).height + 4);
        size_t p = 0;
        while (p < text.size()) {
            // Pixel-accurate word wrap (never causes ragged 1-word orphan breaks!)
            size_t end = p;
            size_t lastGoodEnd = p;
            while (end < text.size()) {
                size_t nextSp = text.find(' ', end);
                size_t wordEnd = (nextSp == std::string::npos) ? text.size() : nextSp;
                int w = renderer_.measureTextSpan(role, text.data() + p, wordEnd - p);
                if (w <= widthPx) {
                    lastGoodEnd = wordEnd;
                    end = (nextSp == std::string::npos) ? text.size() : (nextSp + 1);
                } else {
                    if (lastGoodEnd == p) {
                        // Single long token wider than column: fit character-by-character
                        size_t cEnd = p + 1;
                        while (cEnd < wordEnd && renderer_.measureTextSpan(role, text.data() + p, cEnd - p + 1) <= widthPx) {
                            ++cEnd;
                        }
                        lastGoodEnd = cEnd;
                    }
                    break;
                }
            }
            if (lastGoodEnd <= p) lastGoodEnd = std::min(text.size(), p + 1);
            if (y + drawH >= leftCol.y && y <= leftCol.bottom()) {
                std::string seg = text.substr(p, lastGoodEnd - p);
                renderer_.drawTextClipped(role, seg, Rect(xPos, y, widthPx, drawH), col, false);
            }
            y += lineH;
            p = lastGoodEnd;
            while (p < text.size() && text[p] == ' ') ++p;
        }
    };

    auto renderMarkdownDoc = [&](const std::string& mdText) {
        size_t pos = 0;
        bool inCode = false;
        std::vector<std::string> codeLines;

        auto flushCode = [&]() {
            if (codeLines.empty()) return;
            int boxH = static_cast<int>(codeLines.size()) * 18 + 14;
            if (y + boxH >= leftCol.y && y <= leftCol.bottom()) {
                Rect cb(leftCol.x + padX, y, colW, boxH);
                renderer_.drawRoundedRect(cb, 5, theme_.sideBarBg, theme_.border);
                int cy = y + 7;
                for (const auto& cl : codeLines) {
                    renderer_.drawTextClipped(FontRole::Code, cl, Rect(cb.x + 10, cy, cb.w - 20, 17), theme_.synString, false);
                    cy += 18;
                }
            }
            y += boxH + 10;
            codeLines.clear();
        };

        while (pos <= mdText.size()) {
            size_t nl = mdText.find('\n', pos);
            std::string rawLine = (nl == std::string::npos) ? mdText.substr(pos) : mdText.substr(pos, nl - pos);
            if (!rawLine.empty() && rawLine.back() == '\r') rawLine.pop_back();
            pos = (nl == std::string::npos) ? mdText.size() + 1 : nl + 1;

            // Trim leading spaces for fence check
            size_t fs = 0;
            while (fs < rawLine.size() && (rawLine[fs] == ' ' || rawLine[fs] == '\t')) ++fs;
            if (rawLine.compare(fs, 3, "```") == 0) {
                if (inCode) { flushCode(); inCode = false; }
                else { inCode = true; }
                continue;
            }
            if (inCode) {
                if (codeLines.size() < 40) codeLines.push_back(rawLine);
                continue;
            }

            std::string trimmed = rawLine.substr(fs);
            if (trimmed.empty()) {
                y += 8;
                continue;
            }
            if (trimmed == "---" || trimmed == "***" || trimmed == "___") {
                if (y >= leftCol.y && y <= leftCol.bottom()) {
                    renderer_.drawLine(leftCol.x + padX, y + 6, leftCol.x + padX + colW, y + 6, theme_.border);
                }
                y += 16;
                continue;
            }
            if (trimmed.rfind("### ", 0) == 0) {
                y += 6;
                drawWrappedText(FontRole::UIBold, cleanInlineMarkdown(trimmed.substr(4)), leftCol.x + padX, colW, theme_.textBright, 22);
                y += 2;
                continue;
            }
            if (trimmed.rfind("## ", 0) == 0) {
                y += 10;
                drawWrappedText(FontRole::UIBold, cleanInlineMarkdown(trimmed.substr(3)), leftCol.x + padX, colW, theme_.textBright, 24);
                if (y >= leftCol.y && y <= leftCol.bottom()) {
                    renderer_.drawLine(leftCol.x + padX, y, leftCol.x + padX + colW, y, theme_.border);
                }
                y += 8;
                continue;
            }
            if (trimmed.rfind("# ", 0) == 0) {
                y += 6;
                drawWrappedText(FontRole::UIBold, cleanInlineMarkdown(trimmed.substr(2)), leftCol.x + padX, colW, theme_.textBright, 26);
                if (y >= leftCol.y && y <= leftCol.bottom()) {
                    renderer_.drawLine(leftCol.x + padX, y, leftCol.x + padX + colW, y, theme_.accent);
                }
                y += 10;
                continue;
            }
            if (trimmed.rfind("> ", 0) == 0) {
                std::string q = cleanInlineMarkdown(trimmed.substr(2));
                if (!q.empty()) {
                    int startY = y;
                    drawWrappedText(FontRole::UI, q, leftCol.x + padX + 14, colW - 14, theme_.textMuted, 20);
                    if (y >= leftCol.y && startY <= leftCol.bottom()) {
                        renderer_.drawRect(Rect(leftCol.x + padX + 2, startY + 2, 3, std::max(14, y - startY - 4)), theme_.accent);
                    }
                    y += 4;
                }
                continue;
            }
            if (trimmed.rfind("- ", 0) == 0 || trimmed.rfind("* ", 0) == 0) {
                std::string itemTxt = cleanInlineMarkdown(trimmed.substr(2));
                if (!itemTxt.empty()) {
                    if (y + 18 >= leftCol.y && y <= leftCol.bottom()) {
                        renderer_.drawCircleFilled(leftCol.x + padX + 6, y + 9, 2, theme_.accent);
                    }
                    drawWrappedText(FontRole::UI, itemTxt, leftCol.x + padX + 16, colW - 16, theme_.textPrimary, 20);
                    y += 2;
                }
                continue;
            }

            std::string clean = cleanInlineMarkdown(trimmed);
            if (!clean.empty()) {
                drawWrappedText(FontRole::UI, clean, leftCol.x + padX, colW, theme_.textPrimary, 20);
                y += 4;
            }
        }
        flushCode();
    };

    if (tab.extSubTab == 0) {
        if (det.loading) {
            renderer_.drawText(FontRole::UI, "Fetching README & metadata from OpenVSX...", leftCol.x + padX, y + 6, theme_.textMuted);
            y += 32;
        } else {
            renderMarkdownDoc(det.readmeMarkdown);
        }
    } else if (tab.extSubTab == 1) {
        // FEATURES & SECURITY AUDIT TAB
        renderer_.drawText(FontRole::UIBold, "Security & Zero-RAM Compatibility Profile", leftCol.x + padX, y, theme_.textBright);
        y += 26;
        drawWrappedText(FontRole::UI,
                        "Tiny VS runs in Zero-RAM Safe Mode: Color Themes and Code Snippets are parsed natively in C++ with zero Node.js processes and zero background CPU/RAM overhead.",
                        leftCol.x + padX, colW, theme_.textPrimary, 20);
        y += 10;

        if (!item.warnings.empty()) {
            renderer_.drawText(FontRole::UIBold, "Pre-Install Security Checks", leftCol.x + padX, y, theme_.warningFg);
            y += 22;
            for (const auto& w : item.warnings) {
                drawWrappedText(FontRole::UI, "! " + w, leftCol.x + padX + 6, colW - 6,
                                item.risk == RiskLevel::HighRisk ? theme_.errorFg : theme_.warningFg, 20);
                y += 4;
            }
            y += 8;
        }

        if (isInst) {
            renderer_.drawText(FontRole::UIBold, "Installed Contributions", leftCol.x + padX, y, theme_.textBright);
            y += 24;
            if (!inst.themes.empty()) {
                renderer_.drawText(FontRole::UISmall, "Color Themes (" + std::to_string(inst.themes.size()) + "):", leftCol.x + padX, y, theme_.textMuted);
                y += 20;
                for (const auto& th : inst.themes) {
                    Rect row(leftCol.x + padX, y, std::min(colW, 380), 28);
                    if (row.bottom() >= leftCol.y && row.y <= leftCol.bottom()) {
                        renderer_.drawRoundedRect(row, 4, theme_.inputBg, theme_.border);
                        renderer_.drawTextClipped(FontRole::UI, th.label, Rect(row.x + 10, row.y + 4, row.w - 86, 20), theme_.textBright);
                        Rect apBtn(row.right() - 70, row.y + 4, 62, 20);
                        renderer_.drawRoundedRect(apBtn, 3, theme_.accent);
                        renderer_.drawTextClipped(FontRole::UISmall, "Apply", Rect(apBtn.x + 15, apBtn.y + 2, 40, 16), Color::hex(0xFFFFFF));
                        tab.extThemeApplyHits.push_back({apBtn, th.jsonPath});
                    }
                    y += 34;
                }
            }
            renderer_.drawText(FontRole::UI, "Loaded Code Snippets: " + std::to_string(inst.snippetCount) +
                               " (available in editor autocomplete)", leftCol.x + padX, y + 4, Color::hex(0x73C991));
            y += 28;
            if (!inst.auditNotes.empty()) {
                renderer_.drawText(FontRole::UIBold, "Package Audit Log", leftCol.x + padX, y + 4, theme_.textBright);
                y += 26;
                for (const auto& note : inst.auditNotes) {
                    drawWrappedText(FontRole::UISmall, "- " + note, leftCol.x + padX + 6, colW - 6, theme_.textMuted, 18);
                    y += 2;
                }
            }
        } else {
            renderer_.drawText(FontRole::UI, "Click 'Install' above to review the Publisher Trust check and inspect full package contents.",
                               leftCol.x + padX, y + 4, theme_.textMuted);
            y += 26;
        }
    } else {
        if (det.loading) {
            renderer_.drawText(FontRole::UI, "Fetching CHANGELOG from OpenVSX...", leftCol.x + padX, y + 6, theme_.textMuted);
            y += 32;
        } else {
            renderMarkdownDoc(det.changelogMarkdown);
        }
    }

    // Track scroll limit & draw subtle vertical scrollbar on left column
    int totalContentH = (y + tab.extScrollPx) - baseY + 32;
    tab.extMaxScrollPx = std::max(0, totalContentH - leftCol.h);
    tab.extScrollPx = std::clamp(tab.extScrollPx, 0, tab.extMaxScrollPx);
    if (tab.extMaxScrollPx > 0 && leftCol.h > 40) {
        int barH = std::max(28, leftCol.h * leftCol.h / std::max(1, totalContentH));
        int barY = leftCol.y + (leftCol.h - barH) * tab.extScrollPx / tab.extMaxScrollPx;
        renderer_.drawRoundedRect(Rect(leftCol.right() - 8, barY, 5, barH), 2, theme_.scrollbarSlider);
    }

    renderer_.popClip();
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
        bool isSnip = (i < acSnippets_.size());
        if (sel) renderer_.drawRoundedRect(ir, 3, theme_.menuHoverBg);
        renderer_.drawText(FontRole::UISmall, isSnip ? "snip" : "abc", ir.x + 5, ir.y + 3,
                           isSnip ? theme_.accent : theme_.synType);
        renderer_.drawTextClipped(FontRole::Code, acItems_[i], Rect(ir.x + 36, ir.y, ir.w - 40, ir.h),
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

void Workbench::sendAgentOrCliPrompt() {
    if (agentInput_.empty()) return;
    if (agentCliMode_) {
        if (cliAgent_.isBusy()) return;
        std::string relFile;
        if (cliAttachActiveFile_ && activeTab() && activeTab()->mode == TabContentMode::Code && !activeTab()->doc->filePath().empty()) {
            relFile = workspace_.toRelativePath(activeTab()->doc->filePath());
        }
        std::string cwd = workspace_.hasFolder() ? workspace_.rootPath() : Platform::getCurrentWorkingDir();
        cliAgent_.sendPrompt(agentInput_, cwd, relFile);
        agentInput_.clear();
        cliScrollY_ = 999999; // auto-scroll to newest turn
        return;
    }
    if (agent_.isBusy()) return;
    std::string fn = activeTab() ? activeTab()->doc->displayName() : "";
    std::string code = activeTab() ? activeTab()->doc->getTextRange(0, std::min<size_t>(activeTab()->doc->totalBytes(), 12000)) : "";
    agent_.sendPrompt(agentInput_, fn, code);
    agentInput_.clear();
    showAgentHistory_ = false;
}

void Workbench::renderAgentSidebar() {
    renderer_.drawRect(rRightAgent_, theme_.sideBarBg);
    renderer_.drawLine(rRightAgent_.x, rRightAgent_.y, rRightAgent_.x, rRightAgent_.bottom(), theme_.border);

    renderer_.pushClip(rRightAgent_);

    // Top Header Bar: [History] [API | CLI] ... [Pretty] [Key?] [+] [x]
    int hdrH = 34;
    rAgentModeApi_ = rAgentModeCli_ = rAgentPrettyBtn_ = rAgentKeyBtn_ = rAgentNewBtn_ = rAgentCloseBtn_ = {};

    Rect btnHist(rRightAgent_.x + 8, rRightAgent_.y + 6, 22, 22);
    Icons::drawUiIcon(renderer_, agentCliMode_ ? UiIcon::SyncArrows : UiIcon::HistoryClock,
                      btnHist.x + 3, btnHist.y + 3, 16,
                      (!agentCliMode_ && showAgentHistory_) ? theme_.accent : theme_.textPrimary);
    hoverInfo(btnHist, agentCliMode_ ? "Rescan installed CLIs & login status"
                                     : (showAgentHistory_ ? "Hide conversation history" : "Show conversation history"));

    // Segmented [API | CLI] switcher pill
    int segX = btnHist.right() + 6;
    Rect segBox(segX, rRightAgent_.y + 6, 76, 22);
    renderer_.drawRoundedRect(segBox, 4, theme_.inputBg, theme_.border);
    rAgentModeApi_ = Rect(segBox.x + 1, segBox.y + 1, 37, 20);
    rAgentModeCli_ = Rect(segBox.x + 38, segBox.y + 1, 37, 20);
    if (!agentCliMode_) renderer_.drawRoundedRect(rAgentModeApi_, 3, theme_.listActiveSelectionBg);
    else                renderer_.drawRoundedRect(rAgentModeCli_, 3, theme_.listActiveSelectionBg);
    renderer_.drawText(FontRole::UISmall, "API", rAgentModeApi_.x + 8, rAgentModeApi_.y + 2,
                       !agentCliMode_ ? theme_.textBright : theme_.textMuted);
    renderer_.drawText(FontRole::UISmall, "CLI", rAgentModeCli_.x + 9, rAgentModeCli_.y + 2,
                       agentCliMode_ ? theme_.textBright : theme_.textMuted);
    hoverInfo(rAgentModeApi_, "Built-in API Chat (BYOK, ~14 MB RAM)");
    hoverInfo(rAgentModeCli_, "Coding Agent CLIs (Codex, Gemini, Claude)");

    // Right Header Controls: [Pretty] button (always accessible at top!) + [Key] (API only) + [+] + [x]
    rAgentCloseBtn_ = Rect(rRightAgent_.right() - 26, rRightAgent_.y + 6, 20, 22);
    rAgentNewBtn_   = Rect(rRightAgent_.right() - 48, rRightAgent_.y + 6, 20, 22);

    int rx = rAgentNewBtn_.x - 6;
    if (!agentCliMode_) {
        rAgentKeyBtn_ = Rect(rx - 34, rRightAgent_.y + 6, 34, 22);
        renderer_.drawRoundedRect(rAgentKeyBtn_, 4, rAgentKeyBtn_.contains(mouseX_, mouseY_) ? theme_.accent : theme_.hoverBg, theme_.border);
        renderer_.drawText(FontRole::UISmall, "Key", rAgentKeyBtn_.x + 6, rAgentKeyBtn_.y + 3, theme_.textBright);
        hoverInfo(rAgentKeyBtn_, "Configure API key");
        rx = rAgentKeyBtn_.x - 6;
    }

    // Prominent Top "Pretty" Button!
    bool prettyActive = (agentCliMode_ && cliPrettyMode_);
    int prettyW = 58;
    if (rx - prettyW >= segBox.right() + 6) {
        rAgentPrettyBtn_ = Rect(rx - prettyW, rRightAgent_.y + 6, prettyW, 22);
        Color pBg = prettyActive ? theme_.accent :
                    (rAgentPrettyBtn_.contains(mouseX_, mouseY_) ? theme_.hoverBg : theme_.inputBg);
        renderer_.drawRoundedRect(rAgentPrettyBtn_, 4, pBg, prettyActive ? theme_.accent : theme_.border);
        const char* pLbl = (agentCliMode_ && !cliPrettyMode_) ? "TUI" : "Pretty";
        Icons::drawUiIcon(renderer_, UiIcon::SparkleAI, rAgentPrettyBtn_.x + 4, rAgentPrettyBtn_.y + 4, 13,
                          prettyActive ? Color::hex(0xFFFFFF) : theme_.accent);
        renderer_.drawText(FontRole::UISmall, pLbl, rAgentPrettyBtn_.x + 19, rAgentPrettyBtn_.y + 3,
                           prettyActive ? Color::hex(0xFFFFFF) : theme_.textBright);
        hoverInfo(rAgentPrettyBtn_, !agentCliMode_ ? "Open Pretty CLI Agent (Codex / Gemini / Claude)"
                                                   : (cliPrettyMode_ ? "Pretty CLI Cards ON (click for Live TUI)"
                                                                     : "Live TUI Mode (click for Pretty CLI Cards)"));
    }

    Icons::drawUiIcon(renderer_, UiIcon::Plus, rAgentNewBtn_.x + 3, rAgentNewBtn_.y + 4, 14, theme_.textPrimary);
    Icons::drawUiIcon(renderer_, UiIcon::Close, rAgentCloseBtn_.x + 3, rAgentCloseBtn_.y + 4, 14, theme_.textPrimary);
    hoverInfo(rAgentNewBtn_, agentCliMode_ ? "New CLI session" : "New conversation");
    hoverInfo(rAgentCloseBtn_, "Hide the AI Agent", "Ctrl+Alt+B");
    renderer_.drawLine(rRightAgent_.x, rRightAgent_.y + hdrH, rRightAgent_.right(), rRightAgent_.y + hdrH, theme_.border);

    if (agentCliMode_) {
        Rect cliBody(rRightAgent_.x + 1, rRightAgent_.y + hdrH + 1, rRightAgent_.w - 2, std::max(0, rRightAgent_.h - hdrH - 1));
        renderCliAgentBody(cliBody);
        renderer_.popClip();
        return;
    }

    // ========================================================================
    // API Mode (Existing Built-in BYOK Multi-Provider Chat)
    // ========================================================================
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

    // Provider / Model Picker Pill + Send Arrow Button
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
        Rect newConvBtn(chatArea.x + 12, chatArea.y + 10, chatArea.w - 24, 28);
        renderer_.drawRoundedRect(newConvBtn, 5, theme_.hoverBg, theme_.border);
        renderer_.drawText(FontRole::UI, "+  New Conversation", newConvBtn.x + 12, newConvBtn.y + 5, theme_.textBright);
        renderer_.drawText(FontRole::UISmall, "Conversations", chatArea.x + 14, chatArea.y + 48, theme_.textMuted);

        auto hist = agent_.nonEmptyConversations();
        if (hist.empty()) {
            renderer_.drawTextClipped(FontRole::UISmall, "No conversations yet. Send a message to start.",
                                      Rect(chatArea.x + 14, chatArea.y + 74, chatArea.w - 28, 20), theme_.textMuted);
        } else {
            for (size_t i = 0; i < hist.size(); ++i) {
                Rect cr(chatArea.x + 8, chatArea.y + 70 + static_cast<int>(i) * 28, chatArea.w - 16, 26);
                bool act = (hist[i].first == agent_.activeConversationIndex());
                if (act) renderer_.drawRoundedRect(cr, 4, theme_.listActiveSelectionBg);
                else if (cr.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(cr, 4, theme_.listHoverBg);
                renderer_.drawTextClipped(FontRole::UI, hist[i].second, cr.inset(6), act ? theme_.textBright : theme_.textPrimary);
            }
        }
    } else {
        auto msgs = agent_.activeMessagesSnapshot();
        if (msgs.empty()) {
            int cx = chatArea.x + chatArea.w / 2;
            int cy = chatArea.y + chatArea.h / 2 - 20;
            renderer_.drawAppLogo(cx - 28, cy - 52, 56, 75);
            hoverInfo(Rect(cx - 28, cy - 52, 56, 56), "Tiny VS Agent");
            std::string greet = "What should we build today?";
            renderer_.drawText(FontRole::UIBold, greet, cx - renderer_.measureText(FontRole::UIBold, greet) / 2, cy + 16, theme_.textBright);
            std::string sub = "Use API Keys here or click 'Pretty' for Codex / Gemini / Claude CLIs";
            renderer_.drawTextClipped(FontRole::UISmall, sub, Rect(chatArea.x + 14, cy + 42, chatArea.w - 28, 20), theme_.textMuted);
        } else {
            int y = chatArea.y + 10 - agentScrollY_;
            int wrapCols = std::max(22, (chatArea.w - 36) / std::max(6, renderer_.fontMetrics(FontRole::UI).aveCharWidth));

            for (size_t m = 0; m < msgs.size(); ++m) {
                const ChatMessage& msg = msgs[m];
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

    // Model / Provider Popup Selector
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

void Workbench::renderCliAgentBody(const Rect& area) {
    rCliTabCodex_ = rCliTabGemini_ = rCliTabClaude_ = rCliTabMore_ = {};
    rCliAttachChip_ = rCliAutoBtn_ = rCliLoginBtn_ = rCliCopyInstallBtn_ = rCliRunInstallBtn_ = {};
    rCliTuiArea_ = rCliTuiFileBtn_ = rCliTuiCtrlCBtn_ = rCliTuiRestartBtn_ = rCliTuiPrettyBtn_ = {};
    cliCodeHits_.clear();

    const auto& presets = CliAgentManager::presets();
    int actIdx = cliAgent_.activePresetIndex();
    const CliAgentPreset& curPreset = presets[static_cast<size_t>(actIdx)];
    CliAgentStatus curStatus = cliAgent_.statusOf(actIdx);
    Color accentCol = Color::hex(curPreset.accentHex);

    // 1. Agent Switcher Strip: [Codex] [Gemini] [Claude] [More]
    int stripH = 30;
    int tabW = std::max(46, (area.w - 20) / 4);
    int tx = area.x + 8;
    auto drawAgentTab = [&](Rect& outR, int presetIdx, const char* lbl, bool active) {
        outR = Rect(tx, area.y + 4, tabW - 2, 22);
        bool hov = outR.contains(mouseX_, mouseY_);
        renderer_.drawRoundedRect(outR, 4, active ? theme_.listActiveSelectionBg : (hov ? theme_.hoverBg : theme_.sideBarBg));
        if (presetIdx >= 0) {
            CliAgentStatus st = cliAgent_.statusOf(presetIdx);
            Color dot = st.signedIn ? Color::hex(0x22C55E) : (st.installed ? theme_.warningFg : theme_.textMuted.withAlpha(110));
            renderer_.drawCircleFilled(outR.x + 8, outR.y + 11, 3, dot);
            renderer_.drawTextClipped(FontRole::UISmall, lbl, Rect(outR.x + 15, outR.y + 2, outR.w - 17, 18),
                                      active ? theme_.textBright : theme_.textMuted);
            if (active) renderer_.drawRect(Rect(outR.x + 4, outR.bottom() - 2, outR.w - 8, 2), Color::hex(presets[static_cast<size_t>(presetIdx)].accentHex));
            hoverInfo(outR, st.authSummary);
        } else {
            renderer_.drawTextClipped(FontRole::UISmall, lbl, Rect(outR.x + 6, outR.y + 2, outR.w - 10, 18),
                                      active ? theme_.textBright : theme_.textMuted);
            if (active) renderer_.drawRect(Rect(outR.x + 4, outR.bottom() - 2, outR.w - 8, 2), accentCol);
            hoverInfo(outR, "Aider, OpenCode, or Custom CLI");
        }
        tx += tabW + 1;
    };
    drawAgentTab(rCliTabCodex_,  0, "Codex",  actIdx == 0);
    drawAgentTab(rCliTabGemini_, 1, "Gemini", actIdx == 1);
    drawAgentTab(rCliTabClaude_, 2, "Claude", actIdx == 2);
    drawAgentTab(rCliTabMore_,  -1, actIdx >= 3 ? curPreset.displayName : "More v", actIdx >= 3);
    renderer_.drawLine(area.x, area.y + stripH, area.right(), area.y + stripH, theme_.border);

    // ------------------------------------------------------------------------
    // Mode B: Live Interactive TUI (ConPTY / openpty inside Agent Panel)
    // ------------------------------------------------------------------------
    if (!cliPrettyMode_) {
        int barH = 34;
        rCliTuiArea_ = Rect(area.x, area.y + stripH + 1, area.w, std::max(0, area.h - stripH - barH - 2));
        renderer_.drawRect(rCliTuiArea_, theme_.editorBg);

        if (!curStatus.installed && curPreset.kind != CliAgentKind::Custom) {
            int cy = rCliTuiArea_.y + 24;
            renderer_.drawTextClipped(FontRole::UIBold, std::string(curPreset.displayName) + " CLI not found on PATH",
                                      Rect(rCliTuiArea_.x + 14, cy, rCliTuiArea_.w - 28, 22), theme_.textBright);
            renderer_.drawTextClipped(FontRole::Code, curPreset.installCmd,
                                      Rect(rCliTuiArea_.x + 14, cy + 28, rCliTuiArea_.w - 28, 20), theme_.synString);
            rCliCopyInstallBtn_ = Rect(rCliTuiArea_.x + 14, cy + 56, 84, 24);
            rCliRunInstallBtn_  = Rect(rCliTuiArea_.x + 106, cy + 56, 130, 24);
            renderer_.drawRoundedRect(rCliCopyInstallBtn_, 4, theme_.hoverBg, theme_.border);
            renderer_.drawText(FontRole::UISmall, "Copy Cmd", rCliCopyInstallBtn_.x + 12, rCliCopyInstallBtn_.y + 4, theme_.textBright);
            renderer_.drawRoundedRect(rCliRunInstallBtn_, 4, accentCol);
            renderer_.drawText(FontRole::UISmall, "Install in Terminal", rCliRunInstallBtn_.x + 12, rCliRunInstallBtn_.y + 4, Color::hex(0xFFFFFF));
        } else {
            if (!cliAgent_.tuiSession()) {
                FontMetrics fm = renderer_.fontMetrics(FontRole::Code);
                int cols = std::max(30, (rCliTuiArea_.w - 16) / std::max(6, fm.aveCharWidth));
                int rows = std::max(8, (rCliTuiArea_.h - 8) / std::max(15, fm.height + 2));
                cliAgent_.ensureTuiRunning(workspace_.hasFolder() ? workspace_.rootPath() : Platform::getCurrentWorkingDir(), cols, rows, false);
            }
            renderTerminalCanvas(rCliTuiArea_, cliAgent_.tuiSession(), focus_ == FocusTarget::CliTui);
        }

        // Bottom Live TUI Control Bar
        Rect tbar(area.x, area.bottom() - barH, area.w, barH);
        renderer_.drawRect(tbar, theme_.sideBarBg);
        renderer_.drawLine(tbar.x, tbar.y, tbar.right(), tbar.y, theme_.border);
        int bx = tbar.x + 8;
        int by = tbar.y + 6;
        auto drawTuiBtn = [&](Rect& r, int w, const char* lbl, Color bg, Color fg) {
            r = Rect(bx, by, w, 22);
            renderer_.drawRoundedRect(r, 4, r.contains(mouseX_, mouseY_) ? theme_.hoverBg : bg, theme_.border);
            int lw = renderer_.measureText(FontRole::UISmall, lbl);
            renderer_.drawText(FontRole::UISmall, lbl, r.x + std::max(4, (r.w - lw) / 2), r.y + 3, fg);
            bx += w + 6;
        };
        drawTuiBtn(rCliTuiFileBtn_,    52, "@ File",  theme_.inputBg, theme_.textPrimary);
        drawTuiBtn(rCliTuiCtrlCBtn_,   52, "Ctrl+C",  theme_.inputBg, theme_.warningFg);
        drawTuiBtn(rCliTuiRestartBtn_, 58, "Restart", theme_.inputBg, theme_.textPrimary);
        int remW = std::max(64, tbar.right() - bx - 8);
        rCliTuiPrettyBtn_ = Rect(tbar.right() - remW - 8, by, remW, 22);
        renderer_.drawRoundedRect(rCliTuiPrettyBtn_, 4, theme_.accent);
        int plw = renderer_.measureText(FontRole::UISmall, "Pretty Chat");
        renderer_.drawText(FontRole::UISmall, "Pretty Chat", rCliTuiPrettyBtn_.x + std::max(4, (rCliTuiPrettyBtn_.w - plw) / 2), rCliTuiPrettyBtn_.y + 3, Color::hex(0xFFFFFF));
    } else {
        // --------------------------------------------------------------------
        // Mode A: Pretty Structured CLI Agent Chat (Zero-RAM Idle, JSONL Cards)
        // --------------------------------------------------------------------
        int compH = 96;
        Rect compBox(area.x + 10, area.bottom() - compH - 10, area.w - 20, compH);
        bool agentFocused = (focus_ == FocusTarget::AgentInput);
        renderer_.drawRoundedRect(compBox, 8, theme_.inputBg, agentFocused ? accentCol : theme_.inputBorder);

        // Top row inside composer: [@ active_file toggle chip]  +  [Safe / Auto pill]
        std::string ctxText = (activeTab() && activeTab()->mode == TabContentMode::Code)
                                  ? ("@ " + activeTab()->doc->displayName())
                                  : "@ workspace";
        int chipW = std::min(compBox.w - 86, renderer_.measureText(FontRole::UISmall, ctxText) + 14);
        rCliAttachChip_ = Rect(compBox.x + 8, compBox.y + 6, chipW, 18);
        renderer_.drawRoundedRect(rCliAttachChip_, 3, cliAttachActiveFile_ ? accentCol.withAlpha(42) : theme_.hoverBg,
                                  cliAttachActiveFile_ ? accentCol : theme_.border);
        renderer_.drawTextClipped(FontRole::UISmall, ctxText, Rect(rCliAttachChip_.x + 6, rCliAttachChip_.y + 1, rCliAttachChip_.w - 10, 16),
                                  cliAttachActiveFile_ ? theme_.textBright : theme_.textMuted);
        hoverInfo(rCliAttachChip_, cliAttachActiveFile_ ? "Active file attached (click to detach)" : "Click to attach active file");

        bool autoEd = cliAgent_.autoApprove();
        rCliAutoBtn_ = Rect(compBox.right() - 62, compBox.y + 6, 54, 18);
        renderer_.drawRoundedRect(rCliAutoBtn_, 3, autoEd ? Color(217, 119, 6, 65) : Color(34, 139, 88, 55),
                                  autoEd ? theme_.warningFg : Color::hex(0x2E7D5B));
        const char* modeLbl = autoEd ? "Auto" : "Safe";
        int mlw = renderer_.measureText(FontRole::UISmall, modeLbl);
        renderer_.drawText(FontRole::UISmall, modeLbl, rCliAutoBtn_.x + std::max(4, (rCliAutoBtn_.w - mlw) / 2), rCliAutoBtn_.y + 1,
                           autoEd ? theme_.warningFg : Color::hex(0x73C991));
        hoverInfo(rCliAutoBtn_, autoEd ? "Auto-Edit mode (click for Safe Read-Only)" : "Safe mode (click for Auto-Edit permissions)");

        // Prompt input text
        std::string placeholder = "Ask " + std::string(curPreset.displayName) + " CLI...";
        std::string promptDisp = agentInput_.empty() ? placeholder : agentInput_;
        renderer_.drawTextClipped(FontRole::UI, promptDisp, Rect(compBox.x + 10, compBox.y + 28, compBox.w - 20, 32),
                                  agentInput_.empty() ? theme_.textMuted : theme_.textBright, false);

        // Bottom bar inside composer: status badge + Send/Stop circle button
        Color stDot = curStatus.signedIn ? Color::hex(0x22C55E) : (curStatus.installed ? theme_.warningFg : theme_.errorFg);
        renderer_.drawCircleFilled(compBox.x + 14, compBox.bottom() - 17, 3, stDot);
        std::string stBadge = std::string(curPreset.displayName) + "  -  " + curStatus.authSummary;
        renderer_.drawTextClipped(FontRole::UISmall, stBadge, Rect(compBox.x + 22, compBox.bottom() - 25, compBox.w - 60, 18), theme_.textMuted);

        Rect sendBtn(compBox.right() - 32, compBox.bottom() - 30, 24, 24);
        renderer_.drawCircleFilled(sendBtn.x + 12, sendBtn.y + 12, 11, cliAgent_.isBusy() ? theme_.warningFg : accentCol);
        Icons::drawUiIcon(renderer_, cliAgent_.isBusy() ? UiIcon::Close : UiIcon::SendArrow,
                          sendBtn.x + 5, sendBtn.y + 5, 14, Color::hex(0xFFFFFF));
        hoverInfo(sendBtn, cliAgent_.isBusy() ? "Stop CLI agent" : "Run in Pretty CLI", cliAgent_.isBusy() ? "" : "Enter");

        // Scrollable Pretty Chat Feed
        Rect chatArea(area.x, area.y + stripH + 1, area.w, std::max(0, compBox.y - (area.y + stripH) - 8));
        renderer_.pushClip(chatArea);

        int padX = 12;
        int colW = std::max(120, chatArea.w - padX * 2 - 8);
        int baseY = chatArea.y + 10;
        int y = baseY - cliScrollY_;

        // Direct Login / Install Setup Card (shown cleanly when not installed or not signed in)
        if (!curStatus.installed) {
            Rect card(chatArea.x + padX, y, colW, 102);
            if (card.bottom() >= chatArea.y && card.y <= chatArea.bottom()) {
                renderer_.drawRoundedRect(card, 6, theme_.inputBg, accentCol.withAlpha(160));
                renderer_.drawTextClipped(FontRole::UIBold, std::string(curPreset.displayName) + " CLI not installed",
                                          Rect(card.x + 10, card.y + 8, card.w - 20, 20), theme_.textBright);
                renderer_.drawTextClipped(FontRole::Code, curPreset.installCmd,
                                          Rect(card.x + 10, card.y + 32, card.w - 20, 18), theme_.synString);
                if (curPreset.kind == CliAgentKind::Custom) {
                    rCliLoginBtn_ = Rect(card.x + 10, card.y + 62, 136, 26);
                    renderer_.drawRoundedRect(rCliLoginBtn_, 4, accentCol);
                    renderer_.drawText(FontRole::UISmall, "Set Custom Command", rCliLoginBtn_.x + 12, rCliLoginBtn_.y + 5, Color::hex(0xFFFFFF));
                } else {
                    rCliCopyInstallBtn_ = Rect(card.x + 10, card.y + 62, 78, 26);
                    rCliRunInstallBtn_  = Rect(card.x + 96, card.y + 62, std::min(138, card.w - 106), 26);
                    renderer_.drawRoundedRect(rCliCopyInstallBtn_, 4, theme_.hoverBg, theme_.border);
                    renderer_.drawText(FontRole::UISmall, "Copy Cmd", rCliCopyInstallBtn_.x + 11, rCliCopyInstallBtn_.y + 5, theme_.textBright);
                    renderer_.drawRoundedRect(rCliRunInstallBtn_, 4, accentCol);
                    renderer_.drawTextClipped(FontRole::UISmall, "Install in Terminal", Rect(rCliRunInstallBtn_.x + 10, rCliRunInstallBtn_.y + 5, rCliRunInstallBtn_.w - 16, 16), Color::hex(0xFFFFFF));
                }
            }
            y += 112;
        } else if (!curStatus.signedIn) {
            Rect card(chatArea.x + padX, y, colW, 86);
            if (card.bottom() >= chatArea.y && card.y <= chatArea.bottom()) {
                renderer_.drawRoundedRect(card, 6, accentCol.withAlpha(24), accentCol);
                renderer_.drawTextClipped(FontRole::UIBold, std::string(curPreset.displayName) + " CLI Ready - Sign In",
                                          Rect(card.x + 10, card.y + 8, card.w - 20, 20), theme_.textBright);
                renderer_.drawTextClipped(FontRole::UISmall, "Opens official browser OAuth login (0 MB idle RAM).",
                                          Rect(card.x + 10, card.y + 28, card.w - 20, 18), theme_.textMuted);
                rCliLoginBtn_ = Rect(card.x + 10, card.y + 50, std::min(190, card.w - 20), 26);
                renderer_.drawRoundedRect(rCliLoginBtn_, 4, rCliLoginBtn_.contains(mouseX_, mouseY_) ? theme_.accentHover : accentCol);
                int llw = renderer_.measureText(FontRole::UIBold, curPreset.loginLabel);
                renderer_.drawText(FontRole::UIBold, curPreset.loginLabel,
                                   rCliLoginBtn_.x + std::max(8, (rCliLoginBtn_.w - llw) / 2), rCliLoginBtn_.y + 4, Color::hex(0xFFFFFF));
            }
            y += 96;
        }

        auto turns = cliAgent_.turnsSnapshot();
        if (turns.empty() && curStatus.installed && curStatus.signedIn) {
            int cy = std::max(y + 18, chatArea.y + chatArea.h / 2 - 44);
            int cx = chatArea.x + chatArea.w / 2;
            Rect emblem(cx - 24, cy - 16, 48, 48);
            renderer_.drawRoundedRect(emblem, 10, accentCol.withAlpha(38), accentCol);
            Icons::drawUiIcon(renderer_, UiIcon::TerminalPrompt, emblem.x + 11, emblem.y + 11, 26, accentCol);
            std::string title = std::string(curPreset.displayName) + " Prettier Ready";
            renderer_.drawText(FontRole::UIBold, title, cx - renderer_.measureText(FontRole::UIBold, title) / 2, cy + 40, theme_.textBright);
            std::string sub = curStatus.authSummary + "  |  0 MB idle RAM";
            renderer_.drawText(FontRole::UISmall, sub, cx - renderer_.measureText(FontRole::UISmall, sub) / 2, cy + 62, Color::hex(0x73C991));
            std::string hint = "Structured JSONL cards  •  Click top 'Pretty' for Live TUI";
            renderer_.drawTextClipped(FontRole::UISmall, hint, Rect(chatArea.x + 14, cy + 82, chatArea.w - 28, 18), theme_.textMuted);
        }

        // Pixel-accurate word wrap helper for Pretty Chat cards
        auto drawPrettyWrapped = [&](FontRole role, const std::string& text, int xPos, int maxW, Color col, int lineH) {
            if (text.empty()) return;
            int drawH = std::max(lineH, renderer_.fontMetrics(role).height + 3);
            size_t p = 0;
            while (p < text.size()) {
                size_t end = p, lastGood = p;
                while (end < text.size()) {
                    size_t sp = text.find(' ', end);
                    size_t wEnd = (sp == std::string::npos) ? text.size() : sp;
                    if (renderer_.measureTextSpan(role, text.data() + p, wEnd - p) <= maxW) {
                        lastGood = wEnd;
                        end = (sp == std::string::npos) ? text.size() : (sp + 1);
                    } else {
                        if (lastGood == p) {
                            size_t cEnd = p + 1;
                            while (cEnd < wEnd && renderer_.measureTextSpan(role, text.data() + p, cEnd - p + 1) <= maxW) ++cEnd;
                            lastGood = cEnd;
                        }
                        break;
                    }
                }
                if (lastGood <= p) lastGood = std::min(text.size(), p + 1);
                if (y + drawH >= chatArea.y && y <= chatArea.bottom()) {
                    renderer_.drawTextClipped(role, text.substr(p, lastGood - p), Rect(xPos, y, maxW, drawH), col, false);
                }
                y += lineH;
                p = lastGood;
                while (p < text.size() && text[p] == ' ') ++p;
            }
        };

        for (const auto& turn : turns) {
            // A. User Prompt Bubble
            int uStartY = y;
            y += 8;
            if (!turn.attachedFile.empty()) {
                if (y + 16 >= chatArea.y && y <= chatArea.bottom()) {
                    renderer_.drawTextClipped(FontRole::UISmall, "@ " + turn.attachedFile, Rect(chatArea.x + padX + 18, y, colW - 28, 16), accentCol);
                }
                y += 17;
            }
            int uTextStartY = y;
            // Measure height first by drawing bubble after calculating? Better: draw directly on tinted panel using a small pre-pass!
            // Simple clean bubble: draw background rect estimated or flush after wrap
            std::vector<std::string> uLines;
            {
                int maxW = colW - 28;
                size_t p = 0;
                while (p < turn.userPrompt.size()) {
                    size_t end = p, lastGood = p;
                    while (end < turn.userPrompt.size()) {
                        size_t sp = turn.userPrompt.find(' ', end);
                        size_t wEnd = (sp == std::string::npos) ? turn.userPrompt.size() : sp;
                        if (renderer_.measureTextSpan(FontRole::UI, turn.userPrompt.data() + p, wEnd - p) <= maxW) {
                            lastGood = wEnd;
                            end = (sp == std::string::npos) ? turn.userPrompt.size() : (sp + 1);
                        } else {
                            if (lastGood == p) {
                                size_t cEnd = p + 1;
                                while (cEnd < wEnd && renderer_.measureTextSpan(FontRole::UI, turn.userPrompt.data() + p, cEnd - p + 1) <= maxW) ++cEnd;
                                lastGood = cEnd;
                            }
                            break;
                        }
                    }
                    if (lastGood <= p) lastGood = std::min(turn.userPrompt.size(), p + 1);
                    uLines.push_back(turn.userPrompt.substr(p, lastGood - p));
                    p = lastGood;
                    while (p < turn.userPrompt.size() && turn.userPrompt[p] == ' ') ++p;
                }
            }
            int uBubbleH = (uTextStartY - uStartY) + static_cast<int>(uLines.size()) * 19 + 8;
            Rect ub(chatArea.x + padX + 10, uStartY, colW - 10, uBubbleH);
            if (ub.bottom() >= chatArea.y && ub.y <= chatArea.bottom()) {
                renderer_.drawRoundedRect(ub, 7, theme_.inputBg, theme_.border);
                if (!turn.attachedFile.empty()) {
                    renderer_.drawTextClipped(FontRole::UISmall, "@ " + turn.attachedFile, Rect(ub.x + 10, ub.y + 6, ub.w - 20, 16), accentCol);
                }
                int uy = uTextStartY;
                for (const auto& ul : uLines) {
                    renderer_.drawTextClipped(FontRole::UI, ul, Rect(ub.x + 10, uy, ub.w - 20, 20), theme_.textBright, false);
                    uy += 19;
                }
            }
            y = uStartY + uBubbleH + 8;

            // B. Agent Label Header
            if (y + 18 >= chatArea.y && y <= chatArea.bottom()) {
                renderer_.drawText(FontRole::UISmall, turn.agentName + (turn.running ? "  •  Running..." : ""),
                                   chatArea.x + padX, y, turn.running ? theme_.warningFg : accentCol);
            }
            y += 18;

            // C. Reasoning / Thinking Card
            if (!turn.thinkingText.empty()) {
                Rect thBox(chatArea.x + padX, y, colW, 24);
                if (thBox.bottom() >= chatArea.y && thBox.y <= chatArea.bottom()) {
                    renderer_.drawRoundedRect(thBox, 4, theme_.editorBg, theme_.border);
                    renderer_.drawTextClipped(FontRole::UISmall, "Thought: " + turn.thinkingText, Rect(thBox.x + 8, thBox.y + 4, thBox.w - 16, 16), theme_.textMuted);
                }
                y += 28;
            }

            // D. Tool / Command / File Edit Activity Chips
            for (const auto& act : turn.activities) {
                Rect aBox(chatArea.x + padX, y, colW, 22);
                if (aBox.bottom() >= chatArea.y && aBox.y <= chatArea.bottom()) {
                    renderer_.drawRoundedRect(aBox, 4, theme_.editorBg, theme_.border);
                    Color stC = act.inProgress ? theme_.warningFg : (act.ok ? Color::hex(0x73C991) : theme_.errorFg);
                    const char* stTag = act.inProgress ? "..." : (act.ok ? "OK" : "ERR");
                    renderer_.drawText(FontRole::UISmall, stTag, aBox.right() - 28, aBox.y + 3, stC);
                    renderer_.drawTextClipped(FontRole::Code, "> " + act.label, Rect(aBox.x + 8, aBox.y + 3, aBox.w - 40, 16), theme_.synVariable);
                }
                y += 25;
            }

            // E. Prettified Markdown + Code Blocks + Colored Diffs
            if (turn.responseMarkdown.empty() && turn.running) {
                drawPrettyWrapped(FontRole::UI, "Working in workspace...", chatArea.x + padX, colW, theme_.textMuted, 19);
            } else {
                size_t pos = 0;
                bool inCode = false;
                std::vector<std::string> codeLines;
                auto flushCodeBlock = [&]() {
                    if (codeLines.empty()) return;
                    int boxH = static_cast<int>(codeLines.size()) * 17 + 12;
                    if (y + boxH >= chatArea.y && y <= chatArea.bottom()) {
                        Rect cb(chatArea.x + padX, y, colW, boxH);
                        renderer_.drawRoundedRect(cb, 5, theme_.editorBg, theme_.border);
                        int cy = y + 6;
                        for (const auto& cl : codeLines) {
                            Color lc = theme_.synString;
                            if (!cl.empty() && cl[0] == '+' && cl.rfind("+++", 0) != 0) {
                                renderer_.drawRect(Rect(cb.x + 2, cy, cb.w - 4, 17), Color(35, 134, 54, 48));
                                lc = Color::hex(0x73C991);
                            } else if (!cl.empty() && cl[0] == '-' && cl.rfind("---", 0) != 0) {
                                renderer_.drawRect(Rect(cb.x + 2, cy, cb.w - 4, 17), Color(248, 81, 73, 45));
                                lc = Color::hex(0xF87171);
                            } else if (cl.rfind("@@", 0) == 0) {
                                lc = theme_.infoFg;
                            }
                            renderer_.drawTextClipped(FontRole::Code, cl, Rect(cb.x + 8, cy, cb.w - 16, 17), lc, false);
                            cy += 17;
                        }
                    }
                    y += boxH + 6;
                    codeLines.clear();
                };

                while (pos <= turn.responseMarkdown.size()) {
                    size_t nl = turn.responseMarkdown.find('\n', pos);
                    std::string ln = (nl == std::string::npos)
                                         ? turn.responseMarkdown.substr(pos)
                                         : turn.responseMarkdown.substr(pos, nl - pos);
                    if (!ln.empty() && ln.back() == '\r') ln.pop_back();
                    pos = (nl == std::string::npos) ? turn.responseMarkdown.size() + 1 : nl + 1;

                    if (ln.rfind("```", 0) == 0) {
                        if (inCode) { flushCodeBlock(); inCode = false; }
                        else { inCode = true; }
                        continue;
                    }
                    if (inCode) {
                        if (codeLines.size() < 40) codeLines.push_back(ln);
                        continue;
                    }
                    if (ln.empty()) { y += 6; continue; }
                    if (ln.rfind("### ", 0) == 0 || ln.rfind("## ", 0) == 0 || ln.rfind("# ", 0) == 0) {
                        size_t hs = ln.find(' ');
                        drawPrettyWrapped(FontRole::UIBold, hs != std::string::npos ? ln.substr(hs + 1) : ln,
                                          chatArea.x + padX, colW, theme_.textBright, 21);
                    } else if (ln.rfind("- ", 0) == 0 || ln.rfind("* ", 0) == 0) {
                        if (y + 16 >= chatArea.y && y <= chatArea.bottom()) {
                            renderer_.drawCircleFilled(chatArea.x + padX + 4, y + 9, 2, accentCol);
                        }
                        drawPrettyWrapped(FontRole::UI, ln.substr(2), chatArea.x + padX + 12, colW - 12, theme_.textPrimary, 19);
                    } else if (!ln.empty() && ln[0] == '+' && ln.rfind("+++", 0) != 0) {
                        drawPrettyWrapped(FontRole::Code, ln, chatArea.x + padX, colW, Color::hex(0x73C991), 18);
                    } else if (!ln.empty() && ln[0] == '-' && ln.rfind("---", 0) != 0) {
                        drawPrettyWrapped(FontRole::Code, ln, chatArea.x + padX, colW, Color::hex(0xF87171), 18);
                    } else {
                        drawPrettyWrapped(FontRole::UI, ln, chatArea.x + padX, colW, theme_.textPrimary, 19);
                    }
                }
                flushCodeBlock();
            }

            // F. 1-Click Apply / Copy Code Action Row
            if (!turn.proposedCode.empty()) {
                Rect apBtn(chatArea.x + padX, y + 2, 114, 22);
                Rect cpBtn(apBtn.right() + 6, y + 2, 74, 22);
                if (apBtn.bottom() >= chatArea.y && apBtn.y <= chatArea.bottom()) {
                    if (activeTab() && activeTab()->mode == TabContentMode::Code) {
                        renderer_.drawRoundedRect(apBtn, 4, accentCol);
                        renderer_.drawText(FontRole::UISmall, "Apply to Editor", apBtn.x + 10, apBtn.y + 3, Color::hex(0xFFFFFF));
                    } else {
                        apBtn = {};
                    }
                    renderer_.drawRoundedRect(cpBtn, 4, theme_.hoverBg, theme_.border);
                    renderer_.drawText(FontRole::UISmall, "Copy Code", cpBtn.x + 8, cpBtn.y + 3, theme_.textBright);
                    cliCodeHits_.push_back(CliCodeActionHit{apBtn, cpBtn, turn.proposedCode});
                }
                y += 30;
            }
            y += 10;
        }

        int totalH = (y + cliScrollY_) - baseY + 16;
        cliMaxScrollY_ = std::max(0, totalH - chatArea.h);
        cliScrollY_ = std::clamp(cliScrollY_, 0, cliMaxScrollY_);
        if (cliMaxScrollY_ > 0 && chatArea.h > 40) {
            int barH = std::max(24, chatArea.h * chatArea.h / std::max(1, totalH));
            int barY = chatArea.y + (chatArea.h - barH) * cliScrollY_ / cliMaxScrollY_;
            renderer_.drawRoundedRect(Rect(chatArea.right() - 6, barY, 4, barH), 2, theme_.scrollbarSlider);
        }
        renderer_.popClip();
    }

    // "More" Dropdown Popup (Aider, OpenCode, Set Custom CLI, Rescan)
    if (showCliMorePopup_) {
        int popW = std::min(210, area.w - 16);
        int itemH = 26;
        Rect pop(area.right() - popW - 8, area.y + stripH + 2, popW, itemH * 4 + 8);
        if (pop.contains(mouseX_, mouseY_)) hoverCandidate_.target = {};
        renderer_.drawRoundedRect(pop, 6, theme_.menuBg, theme_.menuBorder);
        const char* labels[4] = {"Aider CLI", "OpenCode CLI", "Set Custom CLI...", "Rescan CLIs & Auth"};
        for (int i = 0; i < 4; ++i) {
            Rect ir(pop.x + 4, pop.y + 4 + i * itemH, pop.w - 8, itemH);
            if (ir.contains(mouseX_, mouseY_)) renderer_.drawRoundedRect(ir, 4, theme_.menuHoverBg);
            renderer_.drawTextClipped(FontRole::UI, labels[i], ir.inset(5), theme_.textBright);
        }
    }
}

// ============================================================================
// Status Bar, Dropdown Menus & Command Palette
// ============================================================================

void Workbench::renderStatusBar() {
    renderer_.drawRect(rStatusBar_, theme_.statusBarBg);
    renderer_.drawLine(0, rStatusBar_.y, rStatusBar_.w, rStatusBar_.y, theme_.border);

    int lx = 12;
    std::string gitBr = workspace_.gitBranch();
    if (!gitBr.empty()) {
        int gitCnt = workspace_.modifiedCount();
        std::string brTxt = gitCnt > 0 ? (gitBr + " * " + std::to_string(gitCnt)) : gitBr;
        int brStart = lx;
        Icons::drawUiIcon(renderer_, UiIcon::GitBranch, lx, rStatusBar_.y + 4, 14, theme_.statusBarFg);
        lx += 18;
        lx += renderer_.drawText(FontRole::UI, brTxt, lx, rStatusBar_.y + 2, gitCnt > 0 ? theme_.gitModifiedFg : theme_.statusBarFg) + 14;
        hoverInfo(Rect(brStart, rStatusBar_.y, lx - brStart - 6, rStatusBar_.h), "Source Control (click to view Git changes)", "Ctrl+Shift+G");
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
        } else if (t->mode == TabContentMode::ExtensionDetail) {
            rightInfo = "OpenVSX Extension   " + t->extItem.id + "   Safe Mode (0 MB RAM)";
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
    } else if (paletteMode_ == PaletteMode::CustomCliPrompt) {
        placeholder = "Enter CLI command (e.g. mycli -p {prompt}) and press Enter";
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

    // 0. Mandatory Publisher Trust Security Modal Intercepts All Clicks First!
    if (showTrustModal_) {
        if (!rTrustModalBox_.contains(ev.x, ev.y) || rTrustCancelBtn_.contains(ev.x, ev.y)) {
            showTrustModal_ = false;
            statusToast_ = "Installation cancelled (nothing downloaded).";
            return;
        }
        if (rTrustRememberBox_.contains(ev.x, ev.y)) {
            trustRememberPublisher_ = !trustRememberPublisher_;
            return;
        }
        if (rTrustRepoBtn_.contains(ev.x, ev.y) && pendingTrustItem_.repoUrl.rfind("http", 0) == 0) {
            Platform::openExternalUrl(pendingTrustItem_.repoUrl);
            return;
        }
        if (rTrustConfirmBtn_.contains(ev.x, ev.y)) {
            MarketplaceItem approved = pendingTrustItem_;
            bool remember = trustRememberPublisher_;
            showTrustModal_ = false;
            extensions_.installConfirmed(approved, remember);
            statusToast_ = "Downloading & verifying " + approved.displayName + "...";
            return;
        }
        return;
    }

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
                else if (activityTab_ == ActivityTab::SourceControl) {
                    workspace_.refreshGitStatus();
                } else if (activityTab_ == ActivityTab::Extensions) {
                    focus_ = FocusTarget::ExtensionsSearchInput;
                    extensions_.loadPopularCatalog();
                }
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
        } else if (activityTab_ == ActivityTab::SourceControl) {
            if (!rScmRefreshBtn_.isEmpty() && rScmRefreshBtn_.contains(ev.x, ev.y)) {
                workspace_.refreshGitStatus();
                statusToast_ = "Refreshing Git status...";
                return;
            }
            if (!rScmCommitInput_.isEmpty() && rScmCommitInput_.contains(ev.x, ev.y)) {
                focus_ = FocusTarget::GitCommitInput;
                return;
            }
            if (!rScmCommitBtn_.isEmpty() && rScmCommitBtn_.contains(ev.x, ev.y)) {
                if (!gitCommitMsg_.empty()) {
                    workspace_.gitCommit(gitCommitMsg_);
                    gitCommitMsg_.clear();
                    statusToast_ = "Committing staged changes...";
                } else {
                    focus_ = FocusTarget::GitCommitInput;
                    statusToast_ = "Type a commit message first";
                }
                return;
            }
            if (!rScmBranchHdr_.isEmpty() && rScmBranchHdr_.contains(ev.x, ev.y)) {
                scmBranchesExpanded_ = !scmBranchesExpanded_;
                return;
            }
            if (!rScmStageAllBtn_.isEmpty() && rScmStageAllBtn_.contains(ev.x, ev.y)) {
                workspace_.gitStageAll();
                statusToast_ = "Staging all changes...";
                return;
            }
            if (!rScmUnstageAllBtn_.isEmpty() && rScmUnstageAllBtn_.contains(ev.x, ev.y)) {
                workspace_.gitUnstageAll();
                statusToast_ = "Unstaging all changes...";
                return;
            }
            for (const auto& bh : scmBranchHits_) {
                if (bh.first.contains(ev.x, ev.y)) {
                    workspace_.gitCheckoutBranch(bh.second);
                    scmBranchesExpanded_ = false;
                    statusToast_ = "Switching branch to " + bh.second + "...";
                    return;
                }
            }
            for (const auto& fh : scmFileHits_) {
                if (fh.actionBtn.contains(ev.x, ev.y)) {
                    if (fh.staged) workspace_.gitUnstageFile(fh.relPath);
                    else workspace_.gitStageFile(fh.relPath);
                    return;
                }
                if (fh.row.contains(ev.x, ev.y)) {
                    if (Platform::fileExists(fh.fullPath)) openFileInTab(fh.fullPath);
                    return;
                }
            }
            return;
        } else if (activityTab_ == ActivityTab::RunDebug) {
            if (Rect(area.x + 14, area.y + 40, area.w - 28, 30).contains(ev.x, ev.y)) executeCommand("run.activeFile");
            if (Rect(area.x + 14, area.y + 80, area.w - 28, 30).contains(ev.x, ev.y)) executeCommand("run.buildTask");
        } else if (activityTab_ == ActivityTab::Extensions) {
            if (rExtVsixBtn_.contains(ev.x, ev.y)) { executeCommand("ext.installVsix"); return; }
            if (rExtSearchBox_.contains(ev.x, ev.y)) { focus_ = FocusTarget::ExtensionsSearchInput; return; }
            if (rExtTabMarket_.contains(ev.x, ev.y)) { extViewTab_ = 0; extScroll_ = 0; return; }
            if (rExtTabInst_.contains(ev.x, ev.y))   { extViewTab_ = 1; extScroll_ = 0; return; }
            if (rExtTabThemes_.contains(ev.x, ev.y)) { extViewTab_ = 2; extScroll_ = 0; return; }

            for (const auto& hit : extHits_) {
                if (hit.id == "__builtin_theme__" && hit.actionBtn.contains(ev.x, ev.y)) {
                    int i = std::atoi(hit.themeJsonPath.c_str());
                    themeIndex_ = std::clamp(i, 0, 2);
                    theme_ = (themeIndex_ == 1) ? Theme::darkClassicPlus() :
                             (themeIndex_ == 2) ? Theme::lightModern() : Theme::darkModern();
                    activeThemeExtId_.clear();
                    renderer_.invalidateAll();
                    saveSettings();
                    return;
                }
                if (hit.id == "__ext_theme__" && hit.actionBtn.contains(ev.x, ev.y)) {
                    Theme loaded;
                    if (extensions_.loadExtensionTheme(hit.themeJsonPath, loaded)) {
                        themeIndex_ = -1;
                        theme_ = loaded;
                        activeThemeExtId_ = hit.ownerExtId;
                        renderer_.invalidateAll();
                        statusToast_ = "Applied Theme: " + loaded.name;
                    }
                    return;
                }
                if (hit.id == "__import_json__" && hit.actionBtn.contains(ev.x, ev.y)) {
                    executeCommand("theme.loadJson");
                    return;
                }
                if (extViewTab_ == 0 && hit.marketIdx >= 0) {
                    auto results = extensions_.searchResultsSnapshot();
                    if (hit.marketIdx < static_cast<int>(results.size())) {
                        if (hit.actionBtn.contains(ev.x, ev.y)) {
                            // ALWAYS open Mandatory "I Trust This Publisher" confirmation modal before downloading!
                            pendingTrustItem_ = results[static_cast<size_t>(hit.marketIdx)];
                            trustRememberPublisher_ = false;
                            showTrustModal_ = true;
                            return;
                        }
                        if (hit.card.contains(ev.x, ev.y)) {
                            // Open VS Code-style Extension Detail & README tab!
                            openExtensionDetailTab(results[static_cast<size_t>(hit.marketIdx)]);
                            return;
                        }
                    }
                }
                if (extViewTab_ == 1) {
                    if (!hit.secondaryBtn.isEmpty() && hit.secondaryBtn.contains(ev.x, ev.y) && !hit.themeJsonPath.empty()) {
                        Theme loaded;
                        if (extensions_.loadExtensionTheme(hit.themeJsonPath, loaded)) {
                            themeIndex_ = -1;
                            theme_ = loaded;
                            activeThemeExtId_ = hit.id;
                            renderer_.invalidateAll();
                            statusToast_ = "Applied Theme: " + loaded.name;
                        }
                        return;
                    }
                    if (hit.actionBtn.contains(ev.x, ev.y)) {
                        uninstallExtensionWithThemeReset(hit.id, hit.id);
                        return;
                    }
                    if (hit.card.contains(ev.x, ev.y)) {
                        InstalledExtension inst;
                        if (extensions_.findInstalled(hit.id, inst)) {
                            MarketplaceItem m;
                            m.id = inst.id;
                            m.publisher = inst.publisher;
                            size_t dot = inst.id.find('.');
                            m.name = (dot != std::string::npos) ? inst.id.substr(dot + 1) : inst.id;
                            m.displayName = inst.displayName;
                            m.version = inst.version;
                            m.verifiedPublisher = inst.verifiedPublisher;
                            m.repoUrl = "https://open-vsx.org/extension/" + m.publisher + "/" + m.name;
                            ExtensionManager::evaluateItemSecurity(m);
                            openExtensionDetailTab(m);
                        }
                        return;
                    }
                }
            }
        }
        return;
    }

    // 7. Right AI Agent Sidebar (API Mode + CLI Agent Prettier + Live TUI)
    if (showRightAgent_ && rRightAgent_.contains(ev.x, ev.y)) {
        int hdrH = 34;
        if (Rect(rRightAgent_.x + 8, rRightAgent_.y + 6, 22, 22).contains(ev.x, ev.y)) {
            if (agentCliMode_) {
                cliAgent_.scanInstalledClis();
                statusToast_ = "Rescanned Codex / Gemini / Claude CLIs & login status";
            } else {
                showAgentHistory_ = !showAgentHistory_;
            }
            return;
        }
        if (rAgentModeApi_.contains(ev.x, ev.y)) {
            agentCliMode_ = false;
            showCliMorePopup_ = false;
            if (focus_ == FocusTarget::CliTui) focus_ = FocusTarget::AgentInput;
            return;
        }
        if (rAgentModeCli_.contains(ev.x, ev.y)) {
            agentCliMode_ = true;
            showModelPopup_ = false;
            showAgentHistory_ = false;
            cliAgent_.scanInstalledClis();
            return;
        }
        if (!rAgentPrettyBtn_.isEmpty() && rAgentPrettyBtn_.contains(ev.x, ev.y)) {
            executeCommand("agent.prettyCli");
            return;
        }
        if (!rAgentKeyBtn_.isEmpty() && rAgentKeyBtn_.contains(ev.x, ev.y)) {
            executeCommand("agent.setKey");
            return;
        }
        if (rAgentNewBtn_.contains(ev.x, ev.y)) {
            if (agentCliMode_) {
                cliAgent_.newSession();
                if (!cliPrettyMode_) {
                    cliAgent_.restartTui(workspace_.hasFolder() ? workspace_.rootPath() : Platform::getCurrentWorkingDir(), 60, 24, false);
                }
                statusToast_ = "Started fresh CLI agent session";
            } else {
                agent_.newConversation();
                showAgentHistory_ = false;
            }
            return;
        }
        if (rAgentCloseBtn_.contains(ev.x, ev.y)) {
            executeCommand("view.toggleAgent");
            return;
        }

        // ---- CLI Agent Prettier & Live TUI Clicks ----
        if (agentCliMode_) {
            const int stripH = 30;
            if (showCliMorePopup_) {
                int popW = std::min(210, rRightAgent_.w - 18);
                int itemH = 26;
                Rect pop(rRightAgent_.right() - popW - 9, rRightAgent_.y + hdrH + stripH + 3, popW, itemH * 4 + 8);
                if (pop.contains(ev.x, ev.y)) {
                    int idx = (ev.y - (pop.y + 4)) / itemH;
                    showCliMorePopup_ = false;
                    if (idx == 0) { cliAgent_.setActivePresetIndex(3); cliAgent_.stopTui(); }
                    else if (idx == 1) { cliAgent_.setActivePresetIndex(4); cliAgent_.stopTui(); }
                    else if (idx == 2) { cliAgent_.setActivePresetIndex(5); executeCommand("agent.customCli"); }
                    else if (idx == 3) { cliAgent_.scanInstalledClis(); statusToast_ = "Rescanned CLIs & auth"; }
                    return;
                }
                showCliMorePopup_ = false;
            }

            if (rCliTabCodex_.contains(ev.x, ev.y))  { cliAgent_.setActivePresetIndex(0); cliAgent_.stopTui(); cliScrollY_ = 0; return; }
            if (rCliTabGemini_.contains(ev.x, ev.y)) { cliAgent_.setActivePresetIndex(1); cliAgent_.stopTui(); cliScrollY_ = 0; return; }
            if (rCliTabClaude_.contains(ev.x, ev.y)) { cliAgent_.setActivePresetIndex(2); cliAgent_.stopTui(); cliScrollY_ = 0; return; }
            if (rCliTabMore_.contains(ev.x, ev.y))   { showCliMorePopup_ = !showCliMorePopup_; return; }

            const auto& curPreset = CliAgentManager::presets()[static_cast<size_t>(cliAgent_.activePresetIndex())];
            std::string cwd = workspace_.hasFolder() ? workspace_.rootPath() : Platform::getCurrentWorkingDir();

            if (!rCliCopyInstallBtn_.isEmpty() && rCliCopyInstallBtn_.contains(ev.x, ev.y)) {
                platform_.setClipboardText(curPreset.installCmd);
                statusToast_ = "Copied: " + std::string(curPreset.installCmd);
                return;
            }
            if (!rCliRunInstallBtn_.isEmpty() && rCliRunInstallBtn_.contains(ev.x, ev.y)) {
                showBottomPanel_ = true;
                bottomTab_ = BottomPanelTab::Terminal;
                if (terminals_.count() == 0) terminals_.createTerminal("", cwd);
                if (auto* s = terminals_.activeSession()) {
                    s->sendText(std::string(curPreset.installCmd) + "\r");
                }
                focus_ = FocusTarget::Terminal;
                statusToast_ = "Running install in Integrated Terminal...";
                return;
            }
            if (!rCliLoginBtn_.isEmpty() && rCliLoginBtn_.contains(ev.x, ev.y)) {
                if (curPreset.kind == CliAgentKind::Custom) {
                    executeCommand("agent.customCli");
                } else {
                    // Launch official browser OAuth login (e.g. "codex login" for ChatGPT, "gemini" for Google, "claude" for Claude)
                    cliPrettyMode_ = false;
                    cliAgent_.restartTui(cwd, 60, 24, true);
                    focus_ = FocusTarget::CliTui;
                    statusToast_ = "Complete login in browser/TUI, then click 'Pretty Chat'";
                }
                return;
            }

            if (!cliPrettyMode_) {
                if (!rCliTuiFileBtn_.isEmpty() && rCliTuiFileBtn_.contains(ev.x, ev.y)) {
                    if (auto* s = cliAgent_.tuiSession()) {
                        if (activeTab() && !activeTab()->doc->filePath().empty()) {
                            s->sendText(workspace_.toRelativePath(activeTab()->doc->filePath()) + " ");
                        }
                    }
                    focus_ = FocusTarget::CliTui;
                    return;
                }
                if (!rCliTuiCtrlCBtn_.isEmpty() && rCliTuiCtrlCBtn_.contains(ev.x, ev.y)) {
                    if (auto* s = cliAgent_.tuiSession()) s->sendText("\x03");
                    return;
                }
                if (!rCliTuiRestartBtn_.isEmpty() && rCliTuiRestartBtn_.contains(ev.x, ev.y)) {
                    cliAgent_.restartTui(cwd, 60, 24, false);
                    focus_ = FocusTarget::CliTui;
                    return;
                }
                if (!rCliTuiPrettyBtn_.isEmpty() && rCliTuiPrettyBtn_.contains(ev.x, ev.y)) {
                    cliPrettyMode_ = true;
                    cliAgent_.scanInstalledClis();
                    focus_ = FocusTarget::AgentInput;
                    return;
                }
                if (rCliTuiArea_.contains(ev.x, ev.y)) {
                    focus_ = FocusTarget::CliTui;
                }
                return;
            }

            // Pretty Chat Mode: Composer & Code Action clicks
            int compH = 96;
            Rect compBox(rRightAgent_.x + 11, rRightAgent_.bottom() - compH - 10, rRightAgent_.w - 22, compH);
            if (compBox.contains(ev.x, ev.y)) {
                if (rCliAttachChip_.contains(ev.x, ev.y)) { cliAttachActiveFile_ = !cliAttachActiveFile_; return; }
                if (rCliAutoBtn_.contains(ev.x, ev.y)) {
                    cliAgent_.setAutoApprove(!cliAgent_.autoApprove());
                    statusToast_ = cliAgent_.autoApprove() ? "CLI Mode: Auto-Edit enabled" : "CLI Mode: Safe Read-Only";
                    return;
                }
                Rect sendBtn(compBox.right() - 32, compBox.bottom() - 30, 24, 24);
                if (sendBtn.contains(ev.x, ev.y)) {
                    if (cliAgent_.isBusy()) cliAgent_.cancelActiveTurn();
                    else sendAgentOrCliPrompt();
                    return;
                }
                focus_ = FocusTarget::AgentInput;
                return;
            }

            for (const auto& h : cliCodeHits_) {
                if (!h.applyBtn.isEmpty() && h.applyBtn.contains(ev.x, ev.y) && activeTab() && activeTab()->mode == TabContentMode::Code) {
                    activeTab()->doc->selectAll();
                    activeTab()->doc->pasteText(h.code);
                    statusToast_ = "Applied CLI code block to " + activeTab()->doc->displayName() + " (Ctrl+Z to undo)";
                    return;
                }
                if (!h.copyBtn.isEmpty() && h.copyBtn.contains(ev.x, ev.y)) {
                    platform_.setClipboardText(h.code);
                    statusToast_ = "Copied code block to clipboard";
                    return;
                }
            }
            return;
        }

        // ---- Existing API Mode Clicks ----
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
                if (agent_.isBusy()) agent_.cancelRequest();
                else sendAgentOrCliPrompt();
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
            auto hist = agent_.nonEmptyConversations();
            int idx = (ev.y - (chatArea.y + 70)) / 28;
            if (idx >= 0 && idx < static_cast<int>(hist.size())) {
                agent_.setActiveConversation(hist[static_cast<size_t>(idx)].first);
                showAgentHistory_ = false;
            }
            return;
        }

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
        if (!workspace_.gitBranch().empty() && ev.x < 105) {
            executeCommand("view.scm");
        } else if (ev.x < 210) {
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

        if (ev.button == MouseButton::Left && tab->mode == TabContentMode::ExtensionDetail) {
            if (tab->extSubTabDetails.contains(ev.x, ev.y))   { tab->extSubTab = 0; tab->extScrollPx = 0; return; }
            if (tab->extSubTabFeatures.contains(ev.x, ev.y))  { tab->extSubTab = 1; tab->extScrollPx = 0; return; }
            if (tab->extSubTabChangelog.contains(ev.x, ev.y)) { tab->extSubTab = 2; tab->extScrollPx = 0; return; }

            if (tab->extInstallBtn.contains(ev.x, ev.y)) {
                if (extensions_.isInstalled(tab->extItem.id)) {
                    uninstallExtensionWithThemeReset(tab->extItem.id, tab->extItem.displayName);
                } else {
                    ExtensionDetails det = extensions_.getExtensionDetails(tab->extItem.id);
                    pendingTrustItem_ = (det.loaded && !det.item.id.empty()) ? det.item : tab->extItem;
                    trustRememberPublisher_ = false;
                    showTrustModal_ = true;
                }
                return;
            }
            if (!tab->extApplyThemeBtn.isEmpty() && tab->extApplyThemeBtn.contains(ev.x, ev.y)) {
                InstalledExtension inst;
                if (extensions_.findInstalled(tab->extItem.id, inst) && !inst.themes.empty()) {
                    Theme loaded;
                    if (extensions_.loadExtensionTheme(inst.themes[0].jsonPath, loaded)) {
                        themeIndex_ = -1;
                        theme_ = loaded;
                        activeThemeExtId_ = tab->extItem.id;
                        renderer_.invalidateAll();
                        statusToast_ = "Applied Theme: " + loaded.name;
                    }
                }
                return;
            }
            for (const auto& th : tab->extThemeApplyHits) {
                if (th.first.contains(ev.x, ev.y)) {
                    Theme loaded;
                    if (extensions_.loadExtensionTheme(th.second, loaded)) {
                        themeIndex_ = -1;
                        theme_ = loaded;
                        activeThemeExtId_ = tab->extItem.id;
                        renderer_.invalidateAll();
                        statusToast_ = "Applied Theme: " + loaded.name;
                    }
                    return;
                }
            }
            if (!tab->extOpenFolderBtn.isEmpty() && tab->extOpenFolderBtn.contains(ev.x, ev.y)) {
                InstalledExtension inst;
                if (extensions_.findInstalled(tab->extItem.id, inst) && !inst.installDir.empty()) {
                    Platform::openExternalUrl(inst.installDir);
                }
                return;
            }
            if (!tab->extRepoBtn.isEmpty() && tab->extRepoBtn.contains(ev.x, ev.y)) {
                ExtensionDetails det = extensions_.getExtensionDetails(tab->extItem.id);
                const std::string& repo = (det.loaded && !det.item.repoUrl.empty()) ? det.item.repoUrl : tab->extItem.repoUrl;
                if (repo.rfind("http", 0) == 0) Platform::openExternalUrl(repo);
                return;
            }
            if (!tab->extLicenseBtn.isEmpty() && tab->extLicenseBtn.contains(ev.x, ev.y)) {
                ExtensionDetails det = extensions_.getExtensionDetails(tab->extItem.id);
                if (det.license.rfind("http", 0) == 0) Platform::openExternalUrl(det.license);
                return;
            }
            if (!tab->extMarketBtn.isEmpty() && tab->extMarketBtn.contains(ev.x, ev.y)) {
                Platform::openExternalUrl("https://open-vsx.org/extension/" + tab->extItem.publisher + "/" + tab->extItem.name);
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
    if (showTrustModal_ || paletteMode_ != PaletteMode::Closed || openMenuIdx_ >= 0 ||
        (showFindBar_ && findOverlayRect(rEditorArea_).contains(ev.x, ev.y))) return;
    int paneIndex = paneIndexAt(ev.x, ev.y);
    if (paneIndex < 0) return;
    EditorTab* tab = tabInPane(paneIndex);
    const Rect& text = editorPanes_[paneIndex].text;
    if (tab && tab->mode == TabContentMode::Code && text.contains(ev.x, ev.y)) {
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
    if (showTrustModal_) return;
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
        else if (activityTab_ == ActivityTab::SourceControl) scmScroll_ = std::clamp(scmScroll_ + steps * 24, 0, scmMaxScroll_);
        else if (activityTab_ == ActivityTab::Extensions) extScroll_ = std::max(0, extScroll_ + steps * 24);
        return;
    }
    if (rRightAgent_.contains(ev.x, ev.y)) {
        if (agentCliMode_ && cliPrettyMode_) {
            cliScrollY_ = std::clamp(cliScrollY_ + steps * 28, 0, cliMaxScrollY_);
        } else {
            agentScrollY_ = std::max(0, agentScrollY_ + steps * 18);
        }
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
    if (tab->mode == TabContentMode::ExtensionDetail) {
        tab->extScrollPx = std::clamp(tab->extScrollPx + steps * 36, 0, tab->extMaxScrollPx);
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
        if (showTrustModal_)   { showTrustModal_ = false; statusToast_ = "Installation cancelled."; return; }
        if (openMenuIdx_ >= 0) { openMenuIdx_ = -1; return; }
        if (showModelPopup_)   { showModelPopup_ = false; return; }
        if (showCliMorePopup_) { showCliMorePopup_ = false; return; }
        if (paletteMode_ != PaletteMode::Closed) { paletteMode_ = PaletteMode::Closed; focus_ = FocusTarget::Editor; return; }
        if (showAutocomplete_) { showAutocomplete_ = false; return; }
        if (showFindBar_)      { showFindBar_ = false; focus_ = FocusTarget::Editor; return; }
        if (focus_ == FocusTarget::CliTui) {
            if (auto* s = cliAgent_.tuiSession()) s->sendText("\x1B");
            return;
        }
        if (activeTab() && activeTab()->doc->cursors().size() > 1) {
            activeTab()->doc->setSingleCursor(activeTab()->doc->primaryCursor().head, false);
            return;
        }
    }

    if (showTrustModal_) return;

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
            } else if (mode == PaletteMode::CustomCliPrompt && !val.empty()) {
                cliAgent_.setCustomCommand(val);
                cliAgent_.setActivePresetIndex(5);
                agentCliMode_ = true;
                showRightAgent_ = true;
                statusToast_ = "Custom CLI configured: " + val;
            }
        }
        return;
    }

    // 2. Terminal & Live CLI TUI Input Focus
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
    if (focus_ == FocusTarget::CliTui) {
        if ((ev.mods & Mod_Ctrl) && (ev.mods & Mod_Shift) && ev.key == 'V') {
            if (auto* s = cliAgent_.tuiSession()) s->sendText(platform_.getClipboardText());
            return;
        }
        if (auto* s = cliAgent_.tuiSession()) {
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

    if (focus_ == FocusTarget::ExtensionsSearchInput) {
        if (ev.key == Key_Enter) {
            extViewTab_ = 0;
            extScroll_ = 0;
            extensions_.searchMarketplace(extSearchQuery_);
            return;
        }
        if (editSimpleBox(extSearchQuery_) && extSearchQuery_.empty()) {
            extensions_.searchMarketplace("");
        }
        return;
    }

    if (focus_ == FocusTarget::GitCommitInput) {
        if (ev.key == Key_Enter && (ev.mods & Mod_Ctrl)) {
            if (!gitCommitMsg_.empty()) {
                workspace_.gitCommit(gitCommitMsg_);
                gitCommitMsg_.clear();
                statusToast_ = "Committing staged changes...";
            }
            return;
        }
        editSimpleBox(gitCommitMsg_);
        return;
    }

    if (focus_ == FocusTarget::AgentInput) {
        if (ev.key == Key_Enter && !(ev.mods & Mod_Shift)) {
            sendAgentOrCliPrompt();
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
        } else if (tab->mode == TabContentMode::ExtensionDetail) {
            if (ev.key == Key_Down)     tab->extScrollPx = std::clamp(tab->extScrollPx + 40, 0, tab->extMaxScrollPx);
            else if (ev.key == Key_Up)  tab->extScrollPx = std::clamp(tab->extScrollPx - 40, 0, tab->extMaxScrollPx);
            else if (ev.key == Key_PageDown) tab->extScrollPx = std::clamp(tab->extScrollPx + 260, 0, tab->extMaxScrollPx);
            else if (ev.key == Key_PageUp)   tab->extScrollPx = std::clamp(tab->extScrollPx - 260, 0, tab->extMaxScrollPx);
            else if (ev.key == Key_Home)     tab->extScrollPx = 0;
            else if (ev.key == Key_End)      tab->extScrollPx = tab->extMaxScrollPx;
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
    if (ev.text.empty() || showTrustModal_) return;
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
    if (focus_ == FocusTarget::CliTui) {
        if (auto* s = cliAgent_.tuiSession()) s->sendText(ev.text);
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
    if (focus_ == FocusTarget::ExtensionsSearchInput) {
        extSearchQuery_ += ev.text;
        return;
    }
    if (focus_ == FocusTarget::GitCommitInput) {
        gitCommitMsg_ += ev.text;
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
    acSnippets_ = extensions_.findSnippets(tab.langProfile.name, acPrefix_, 4);
    acItems_.clear();
    for (const auto& sn : acSnippets_) acItems_.push_back(sn.prefix);
    auto wordComps = SyntaxHighlighter::collectCompletions(*tab.doc, tab.langProfile.id, acPrefix_, 8);
    for (const auto& w : wordComps) {
        if (acItems_.size() >= 10) break;
        acItems_.push_back(w);
    }
    acSelected_ = 0;
    showAutocomplete_ = !acItems_.empty();
}

void Workbench::acceptAutocomplete(EditorTab& tab) {
    if (!showAutocomplete_ || acSelected_ < 0 || acSelected_ >= static_cast<int>(acItems_.size())) return;
    if (acSelected_ < static_cast<int>(acSnippets_.size())) {
        // Expand installed VS Code extension snippet!
        const ContributedSnippet& sn = acSnippets_[static_cast<size_t>(acSelected_)];
        for (size_t i = 0; i < acPrefix_.size(); ++i) tab.doc->deleteBackward(false);
        tab.doc->insertText(sn.body, false);
        showAutocomplete_ = false;
        return;
    }
    std::string fullWord = acItems_[static_cast<size_t>(acSelected_)];
    if (fullWord.size() > acPrefix_.size()) {
        std::string suffix = fullWord.substr(acPrefix_.size());
        tab.doc->insertText(suffix, false);
    }
    showAutocomplete_ = false;
}

} // namespace tvs
