#include "terminal.h"
#include <chrono>

namespace tvs {

namespace {

static const Color kAnsi16[16] = {
    Color::hex(0x1E1E1E), // 0 Black
    Color::hex(0xCD3131), // 1 Red
    Color::hex(0x0DBC79), // 2 Green
    Color::hex(0xE5E510), // 3 Yellow
    Color::hex(0x2472C8), // 4 Blue
    Color::hex(0xBC3FBC), // 5 Magenta
    Color::hex(0x11A8CD), // 6 Cyan
    Color::hex(0xE5E5E5), // 7 White
    Color::hex(0x666666), // 8 Bright Black
    Color::hex(0xF14C4C), // 9 Bright Red
    Color::hex(0x23D18B), // 10 Bright Green
    Color::hex(0xF5F543), // 11 Bright Yellow
    Color::hex(0x3B8EEA), // 12 Bright Blue
    Color::hex(0xD670D6), // 13 Bright Magenta
    Color::hex(0x29B8DB), // 14 Bright Cyan
    Color::hex(0xFFFFFF)  // 15 Bright White
};

} // namespace

Color TerminalSession::ansi256Color(int idx) {
    idx = std::clamp(idx, 0, 255);
    if (idx < 16) return kAnsi16[idx];
    if (idx >= 232) {
        uint8_t g = static_cast<uint8_t>(8 + (idx - 232) * 10);
        return Color(g, g, g);
    }
    int c = idx - 16;
    int r = (c / 36) % 6;
    int g = (c / 6) % 6;
    int b = c % 6;
    auto map6 = [](int v) -> uint8_t { return v == 0 ? 0 : static_cast<uint8_t>(55 + v * 40); };
    return Color(map6(r), map6(g), map6(b));
}

TerminalSession::TerminalSession(
    Platform& platform,
    const std::string& title,
    const std::string& shellCmd,
    const std::string& cwd,
    int cols,
    int rows
) : platform_(platform), title_(title), cwd_(cwd), cols_(std::max(20, cols)), rows_(std::max(5, rows)) {
    buffer_.push_back(TermLine{});
    pty_.start(shellCmd, cwd, cols_, rows_);
    readerThread_ = std::thread([this]() { readerLoop(); });
}

TerminalSession::~TerminalSession() {
    stopFlag_.store(true);
    pty_.stop();
    if (readerThread_.joinable()) {
        readerThread_.join();
    }
}

bool TerminalSession::isAlive() const {
    return pty_.isRunning();
}

void TerminalSession::readerLoop() {
    Platform::setBackgroundThreadPriority();
    char buf[4096];
    while (!stopFlag_.load()) {
        int n = pty_.readAvailable(buf, sizeof(buf));
        if (n > 0) {
            {
                std::lock_guard<std::mutex> lk(mutex_);
                feedBytes(buf, static_cast<size_t>(n));
            }
            platform_.wakeEventLoop();
        } else if (n == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        } else {
            // Process exited
            break;
        }
    }
}

void TerminalSession::ensureCursorRowExists() {
    int absRow = screenTopLine_ + curRow_;
    while (static_cast<int>(buffer_.size()) <= absRow) {
        buffer_.push_back(TermLine{});
    }
    if (buffer_.size() > MAX_SCROLLBACK) {
        size_t excess = buffer_.size() - MAX_SCROLLBACK;
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<ptrdiff_t>(excess));
        screenTopLine_ = std::max(0, screenTopLine_ - static_cast<int>(excess));
    }
}

void TerminalSession::newLine() {
    if (!currentPlainLine_.empty()) {
        inspectLineForDiagnostics(currentPlainLine_);
        currentPlainLine_.clear();
    }
    ++curRow_;
    if (curRow_ >= rows_) {
        curRow_ = rows_ - 1;
        ++screenTopLine_;
    }
    ensureCursorRowExists();
}

void TerminalSession::putChar(uint32_t cp) {
    if (curCol_ >= cols_) {
        curCol_ = 0;
        newLine();
    }
    ensureCursorRowExists();
    TermLine& line = buffer_[static_cast<size_t>(screenTopLine_ + curRow_)];
    if (static_cast<int>(line.cells.size()) <= curCol_) {
        line.cells.resize(static_cast<size_t>(curCol_ + 1));
    }
    line.cells[static_cast<size_t>(curCol_)] = TermCell{cp, curFg_, curBg_, curBold_};
    ++curCol_;
    if (cp >= 32 && cp < 127 && currentPlainLine_.size() < 512) {
        currentPlainLine_.push_back(static_cast<char>(cp));
    }
}

void TerminalSession::applySgr(const std::vector<int>& codes) {
    if (codes.empty()) {
        curFg_ = Color::hex(0xCCCCCC);
        curBg_ = Color(0, 0, 0, 0);
        curBold_ = false;
        return;
    }
    for (size_t i = 0; i < codes.size(); ++i) {
        int c = codes[i];
        if (c == 0) {
            curFg_ = Color::hex(0xCCCCCC);
            curBg_ = Color(0, 0, 0, 0);
            curBold_ = false;
        } else if (c == 1) {
            curBold_ = true;
        } else if (c == 22) {
            curBold_ = false;
        } else if (c >= 30 && c <= 37) {
            curFg_ = kAnsi16[(c - 30) + (curBold_ ? 8 : 0)];
        } else if (c == 39) {
            curFg_ = Color::hex(0xCCCCCC);
        } else if (c >= 40 && c <= 47) {
            curBg_ = kAnsi16[c - 40];
        } else if (c == 49) {
            curBg_ = Color(0, 0, 0, 0);
        } else if (c >= 90 && c <= 97) {
            curFg_ = kAnsi16[8 + (c - 90)];
        } else if (c >= 100 && c <= 107) {
            curBg_ = kAnsi16[8 + (c - 100)];
        } else if ((c == 38 || c == 48) && i + 1 < codes.size()) {
            bool isFg = (c == 38);
            if (codes[i + 1] == 5 && i + 2 < codes.size()) {
                Color col = ansi256Color(codes[i + 2]);
                if (isFg) curFg_ = col; else curBg_ = col;
                i += 2;
            } else if (codes[i + 1] == 2 && i + 4 < codes.size()) {
                Color col(
                    static_cast<uint8_t>(std::clamp(codes[i + 2], 0, 255)),
                    static_cast<uint8_t>(std::clamp(codes[i + 3], 0, 255)),
                    static_cast<uint8_t>(std::clamp(codes[i + 4], 0, 255))
                );
                if (isFg) curFg_ = col; else curBg_ = col;
                i += 4;
            }
        }
    }
}

void TerminalSession::handleCsi(char finalCh, const std::string& params) {
    std::vector<int> nums;
    size_t pos = (!params.empty() && (params[0] == '?' || params[0] == '>')) ? 1 : 0;
    while (pos <= params.size()) {
        size_t semi = params.find(';', pos);
        std::string sub = (semi == std::string::npos) ? params.substr(pos) : params.substr(pos, semi - pos);
        nums.push_back(sub.empty() ? 0 : std::atoi(sub.c_str()));
        if (semi == std::string::npos) break;
        pos = semi + 1;
    }
    int n0 = nums.empty() ? 0 : nums[0];

    switch (finalCh) {
        case 'm': applySgr(nums); break;
        case 'A': curRow_ = std::max(0, curRow_ - std::max(1, n0)); break;
        case 'B': curRow_ = std::min(rows_ - 1, curRow_ + std::max(1, n0)); ensureCursorRowExists(); break;
        case 'C': curCol_ = std::min(cols_ - 1, curCol_ + std::max(1, n0)); break;
        case 'D': curCol_ = std::max(0, curCol_ - std::max(1, n0)); break;
        case 'G': curCol_ = std::clamp(std::max(1, n0) - 1, 0, cols_ - 1); break;
        case 'H':
        case 'f': {
            int r = (nums.size() >= 1 && nums[0] > 0) ? (nums[0] - 1) : 0;
            int c = (nums.size() >= 2 && nums[1] > 0) ? (nums[1] - 1) : 0;
            curRow_ = std::clamp(r, 0, rows_ - 1);
            curCol_ = std::clamp(c, 0, cols_ - 1);
            ensureCursorRowExists();
            break;
        }
        case 'K': {
            ensureCursorRowExists();
            TermLine& line = buffer_[static_cast<size_t>(screenTopLine_ + curRow_)];
            if (n0 == 0 && curCol_ < static_cast<int>(line.cells.size())) {
                line.cells.resize(static_cast<size_t>(curCol_));
            } else if (n0 == 2) {
                line.cells.clear();
            }
            break;
        }
        case 'J': {
            if (n0 == 2 || n0 == 3) {
                buffer_.clear();
                buffer_.push_back(TermLine{});
                screenTopLine_ = 0;
                curRow_ = 0;
                curCol_ = 0;
            }
            break;
        }
        default: break;
    }
}

void TerminalSession::feedBytes(const char* data, size_t len) {
    size_t i = 0;
    while (i < len) {
        char c = data[i];
        if (escState_ == EscState::Normal) {
            if (c == '\x1b') {
                escState_ = EscState::Esc;
                escBuf_.clear();
                ++i;
            } else if (c == '\r') {
                curCol_ = 0;
                ++i;
            } else if (c == '\n') {
                curCol_ = 0;
                newLine();
                ++i;
            } else if (c == '\b') {
                if (curCol_ > 0) --curCol_;
                ++i;
            } else if (c == '\t') {
                int nextStop = ((curCol_ / 4) + 1) * 4;
                while (curCol_ < nextStop && curCol_ < cols_) putChar(' ');
                ++i;
            } else if (static_cast<unsigned char>(c) < 32) {
                ++i;
            } else {
                uint32_t cp = utf8Next(data, len, i);
                putChar(cp);
            }
        } else if (escState_ == EscState::Esc) {
            ++i;
            if (c == '[') {
                escState_ = EscState::Csi;
                escBuf_.clear();
            } else if (c == ']') {
                escState_ = EscState::Osc;
                escBuf_.clear();
            } else {
                escState_ = EscState::Normal;
            }
        } else if (escState_ == EscState::Csi) {
            ++i;
            if (static_cast<unsigned char>(c) >= 0x40 && static_cast<unsigned char>(c) <= 0x7E) {
                handleCsi(c, escBuf_);
                escState_ = EscState::Normal;
            } else if (escBuf_.size() < 64) {
                escBuf_.push_back(c);
            } else {
                escState_ = EscState::Normal;
            }
        } else if (escState_ == EscState::Osc) {
            ++i;
            if (c == '\x07') {
                escState_ = EscState::Normal;
            } else if (c == '\\' && !escBuf_.empty() && escBuf_.back() == '\x1b') {
                escState_ = EscState::Normal;
            } else if (escBuf_.size() < 256) {
                escBuf_.push_back(c);
            }
        }
    }
}

void TerminalSession::inspectLineForDiagnostics(const std::string& s) {
    // Detect standard GCC / Clang / TypeScript / Rust pattern: path:line:col: error|warning: msg
    size_t errPos = s.find(": error:");
    bool isErr = true;
    if (errPos == std::string::npos) {
        errPos = s.find(": warning:");
        isErr = false;
    }
    if (errPos == std::string::npos || errPos < 3) return;

    std::string left = s.substr(0, errPos);
    size_t lastColon = left.rfind(':');
    if (lastColon == std::string::npos || lastColon == 0) return;
    size_t prevColon = left.rfind(':', lastColon - 1);
    if (prevColon == std::string::npos || prevColon <= 1) return;

    std::string fpath = left.substr(0, prevColon);
    int lineNum = std::atoi(left.substr(prevColon + 1, lastColon - prevColon - 1).c_str());
    int colNum  = std::atoi(left.substr(lastColon + 1).c_str());
    if (lineNum <= 0) return;

    std::string msg = s.substr(errPos + (isErr ? 8 : 10));
    if (!fpath.empty() && fpath.find(':') == std::string::npos && fpath[0] != '/' && !cwd_.empty()) {
        fpath = joinPath(cwd_, fpath);
    }
    if (pendingDiags_.size() < 100) {
        pendingDiags_.push_back(DiagnosticItem{
            fpath, static_cast<size_t>(lineNum - 1), static_cast<size_t>(std::max(0, colNum - 1)), isErr, msg
        });
    }
}

std::vector<DiagnosticItem> TerminalSession::popDetectedDiagnostics() {
    std::lock_guard<std::mutex> lk(mutex_);
    std::vector<DiagnosticItem> out = std::move(pendingDiags_);
    pendingDiags_.clear();
    return out;
}

void TerminalSession::sendText(const std::string& utf8) {
    if (!utf8.empty()) pty_.writeInput(utf8.data(), static_cast<int>(utf8.size()));
}

void TerminalSession::sendKey(uint16_t key, uint8_t mods) {
    if ((mods & Mod_Ctrl) && key == 'C') {
        const char intr = '\x03';
        pty_.writeInput(&intr, 1);
        return;
    }
    if ((mods & Mod_Ctrl) && key == 'L') {
        clearScreen();
        const char ff = '\x0c';
        pty_.writeInput(&ff, 1);
        return;
    }
    switch (key) {
        case Key_Enter:     sendText("\r"); break;
        case Key_Backspace: sendText("\x7f"); break;
        case Key_Tab:       sendText("\t"); break;
        case Key_Escape:    sendText("\x1b"); break;
        case Key_Up:        sendText("\x1b[A"); break;
        case Key_Down:      sendText("\x1b[B"); break;
        case Key_Right:     sendText("\x1b[C"); break;
        case Key_Left:      sendText("\x1b[D"); break;
        case Key_Home:      sendText("\x1b[H"); break;
        case Key_End:       sendText("\x1b[F"); break;
        case Key_Delete:    sendText("\x1b[3~"); break;
        default: break;
    }
}

void TerminalSession::resizeGrid(int cols, int rows) {
    cols = std::max(20, cols);
    rows = std::max(4, rows);
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (cols == cols_ && rows == rows_) return;
        cols_ = cols;
        rows_ = rows;
    }
    pty_.resize(cols, rows);
}

void TerminalSession::clearScreen() {
    std::lock_guard<std::mutex> lk(mutex_);
    buffer_.clear();
    buffer_.push_back(TermLine{});
    screenTopLine_ = 0;
    curRow_ = 0;
    curCol_ = 0;
}

TerminalSession::Snapshot TerminalSession::getSnapshot() const {
    std::lock_guard<std::mutex> lk(mutex_);
    Snapshot s;
    s.lines = buffer_;
    s.cursorRow = screenTopLine_ + curRow_;
    s.cursorCol = curCol_;
    return s;
}

// ============================================================================
// TerminalManager
// ============================================================================

TerminalManager::TerminalManager(Platform& platform) : platform_(platform) {}

TerminalManager::~TerminalManager() {
    for (TerminalSession* s : sessions_) delete s;
    sessions_.clear();
}

int TerminalManager::createTerminal(const std::string& profileName, const std::string& cwd) {
    std::string title = profileName;
    std::string cmd = profileName;
#ifdef _WIN32
    if (profileName.empty() || profileName == "powershell") {
        // Locate full system path so it works even if PowerShell is missing from %PATH%!
        std::string sysPs = "C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe";
        if (Platform::fileExists(sysPs)) {
            title = "powershell";
            cmd = "\"" + sysPs + "\" -NoLogo";
        } else {
            title = "cmd";
            cmd = "C:\\Windows\\System32\\cmd.exe";
        }
    } else if (profileName == "cmd") {
        title = "cmd";
        cmd = "C:\\Windows\\System32\\cmd.exe";
    }
#else
    if (profileName.empty() || profileName == "bash") {
        title = "bash";
        cmd = "/bin/bash";
    }
#endif
    std::string dir = cwd.empty() ? Platform::getCurrentWorkingDir() : cwd;
    auto* sess = new TerminalSession(platform_, title, cmd, dir, 100, 20);
    sessions_.push_back(sess);
    activeIdx_ = static_cast<int>(sessions_.size()) - 1;
    return activeIdx_;
}

void TerminalManager::closeTerminal(int idx) {
    if (idx < 0 || idx >= static_cast<int>(sessions_.size())) return;
    delete sessions_[static_cast<size_t>(idx)];
    sessions_.erase(sessions_.begin() + idx);
    if (sessions_.empty()) {
        activeIdx_ = -1;
        splitView_ = false;
    } else if (activeIdx_ >= static_cast<int>(sessions_.size())) {
        activeIdx_ = static_cast<int>(sessions_.size()) - 1;
    }
}

void TerminalManager::setActiveIndex(int idx) {
    if (idx >= 0 && idx < static_cast<int>(sessions_.size())) activeIdx_ = idx;
}

void TerminalManager::toggleSplit(const std::string& cwd) {
    if (!splitView_) {
        if (sessions_.size() < 2) createTerminal("", cwd);
        splitView_ = sessions_.size() >= 2;
    } else {
        splitView_ = false;
    }
}

TerminalSession* TerminalManager::activeSession() {
    return sessionAt(activeIdx_);
}

TerminalSession* TerminalManager::sessionAt(int idx) {
    if (idx < 0 || idx >= static_cast<int>(sessions_.size())) return nullptr;
    return sessions_[static_cast<size_t>(idx)];
}

void TerminalManager::runActiveFile(const std::string& filePath, const std::string& workspaceRoot) {
    if (filePath.empty()) return;
    for (unsigned char c : filePath) {
        if (c < 0x20 || c == 0x7F) {
            appendOutputLog("[Security] Rejected file path containing control characters.");
            return;
        }
    }
    std::string ext = getExtensionLower(filePath);
    if (ext == "html" || ext == "htm") {
        Platform::openExternalUrl(filePath);
        appendOutputLog("[Run] Opened HTML in default browser: " + filePath);
        return;
    }

    if (sessions_.empty()) {
        createTerminal("", workspaceRoot.empty() ? getParentPath(filePath) : workspaceRoot);
    }
    TerminalSession* s = activeSession();
    if (!s) return;

    auto safeSingleQuote = [](const std::string& p) -> std::string {
        std::string q = "'";
        for (char c : p) {
#ifdef _WIN32
            if (c == '\'') q += "''"; // PowerShell single-quote literal escaping (no $() or backtick expansion!)
            else q.push_back(c);
#else
            if (c == '\'') q += "'\\''"; // POSIX single-quote literal escaping
            else q.push_back(c);
#endif
        }
        q.push_back('\'');
        return q;
    };

    diagnostics_.clear();
    std::string qp = safeSingleQuote(filePath);
    std::string runCmd;
    if (ext == "py") {
        runCmd = "python " + qp + "\r";
    } else if (ext == "js" || ext == "mjs") {
        runCmd = "node " + qp + "\r";
    } else if (ext == "ts") {
        runCmd = "npx tsx " + qp + "\r";
    } else if (ext == "cpp" || ext == "cc" || ext == "c") {
        std::string outBin = getParentPath(filePath) +
#ifdef _WIN32
            "\\a_run.exe";
        std::string qb = safeSingleQuote(outBin);
        runCmd = "g++ -std=c++17 -O2 " + qp + " -o " + qb + "; if ($?) { & " + qb + " }\r";
#else
            "/a_run";
        std::string qb = safeSingleQuote(outBin);
        runCmd = "g++ -std=c++17 -O2 " + qp + " -o " + qb + " && " + qb + "\r";
#endif
    } else if (ext == "bat" || ext == "cmd" || ext == "ps1" || ext == "sh") {
#ifdef _WIN32
        runCmd = "& " + qp + "\r";
#else
        runCmd = qp + "\r";
#endif
    } else if (ext == "go") {
        runCmd = "go run " + qp + "\r";
    } else if (ext == "rs") {
        runCmd = "cargo run\r";
    } else {
        appendOutputLog("[Run] No automatic runner configured for ." + ext);
        return;
    }
    appendOutputLog("[Run] Executing: " + filePath);
    s->sendText(runCmd);
}

void TerminalManager::runBuildTask(const std::string& workspaceRoot) {
    if (sessions_.empty()) createTerminal("", workspaceRoot);
    TerminalSession* s = activeSession();
    if (!s) return;
    diagnostics_.clear();

    if (Platform::fileExists(joinPath(workspaceRoot, "build.bat"))) {
        s->sendText(".\\build.bat\r");
    } else if (Platform::fileExists(joinPath(workspaceRoot, "package.json"))) {
        s->sendText("npm run build\r");
    } else if (Platform::fileExists(joinPath(workspaceRoot, "Makefile"))) {
        s->sendText("make\r");
    } else if (Platform::fileExists(joinPath(workspaceRoot, "CMakeLists.txt"))) {
        s->sendText("cmake -B build && cmake --build build\r");
    } else {
        appendOutputLog("[Build] No build.bat / package.json / Makefile / CMakeLists.txt found in workspace.");
    }
}

void TerminalManager::pollDiagnostics() {
    for (TerminalSession* s : sessions_) {
        auto fresh = s->popDetectedDiagnostics();
        for (auto& d : fresh) {
            if (diagnostics_.size() < 200) diagnostics_.push_back(std::move(d));
        }
    }
}

int TerminalManager::errorCount() const {
    int c = 0;
    for (const auto& d : diagnostics_) if (d.isError) ++c;
    return c;
}

int TerminalManager::warningCount() const {
    int c = 0;
    for (const auto& d : diagnostics_) if (!d.isError) ++c;
    return c;
}

void TerminalManager::appendOutputLog(const std::string& line) {
    if (outputLogs_.size() >= 500) outputLogs_.erase(outputLogs_.begin());
    outputLogs_.push_back(line);
}

} // namespace tvs
