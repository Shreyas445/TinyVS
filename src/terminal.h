#pragma once
// Tiny VS - Lightweight Native Integrated Terminal (ConPTY / openpty + ANSI TrueColor Grid) & Task Runner
// Bounded ~1.5 MB RAM per terminal session, 0% CPU when shell is idle
// MIT License

#include "common.h"
#include "platform.h"
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tvs {

struct TermCell {
    uint32_t ch = ' ';
    Color fg = Color::hex(0xCCCCCC);
    Color bg = Color(0, 0, 0, 0);
    bool bold = false;
};

struct TermLine {
    std::vector<TermCell> cells;
};

struct DiagnosticItem {
    std::string filePath;
    size_t line = 0; // 0-based
    size_t col  = 0;
    bool isError = true; // false = warning
    std::string message;
};

class TerminalSession {
public:
    static constexpr size_t MAX_SCROLLBACK = 1500;

    TerminalSession(Platform& platform, const std::string& title, const std::string& shellCmd, const std::string& cwd, int cols, int rows);
    ~TerminalSession();

    const std::string& title() const { return title_; }
    bool isAlive() const;

    void sendText(const std::string& utf8);
    void sendKey(uint16_t key, uint8_t mods);
    void resizeGrid(int cols, int rows);
    void clearScreen();

    struct Snapshot {
        std::vector<TermLine> lines;
        int cursorRow = 0; // row index into lines
        int cursorCol = 0;
    };
    Snapshot getSnapshot() const;

    // Drains any newly parsed compiler errors/warnings since last call
    std::vector<DiagnosticItem> popDetectedDiagnostics();

private:
    void readerLoop();
    void feedBytes(const char* data, size_t len);
    void putChar(uint32_t cp);
    void newLine();
    void ensureCursorRowExists();
    void handleCsi(char finalCh, const std::string& params);
    void applySgr(const std::vector<int>& codes);
    void inspectLineForDiagnostics(const std::string& plainLine);
    static Color ansi256Color(int idx);

    Platform& platform_;
    std::string title_;
    std::string cwd_;
    PtyProcess pty_;

    std::atomic<bool> stopFlag_{false};
    std::thread readerThread_;

    mutable std::mutex mutex_;
    int cols_ = 100;
    int rows_ = 24;
    std::vector<TermLine> buffer_;
    int screenTopLine_ = 0;
    int curRow_ = 0; // relative to screenTopLine_
    int curCol_ = 0;

    Color curFg_ = Color::hex(0xCCCCCC);
    Color curBg_ = Color(0, 0, 0, 0);
    bool curBold_ = false;

    enum class EscState : uint8_t { Normal, Esc, Csi, Osc };
    EscState escState_ = EscState::Normal;
    std::string escBuf_;
    std::string currentPlainLine_;
    std::vector<DiagnosticItem> pendingDiags_;
};

class TerminalManager {
public:
    explicit TerminalManager(Platform& platform);
    ~TerminalManager();

    int createTerminal(const std::string& profileName, const std::string& cwd);
    void closeTerminal(int idx);
    int count() const { return static_cast<int>(sessions_.size()); }
    int activeIndex() const { return activeIdx_; }
    void setActiveIndex(int idx);

    bool isSplit() const { return splitView_; }
    void toggleSplit(const std::string& cwd);

    TerminalSession* activeSession();
    TerminalSession* sessionAt(int idx);

    // Run Active File / Build Task in Integrated Terminal
    void runActiveFile(const std::string& filePath, const std::string& workspaceRoot);
    void runBuildTask(const std::string& workspaceRoot);

    // Aggregated Problems & Output logs
    void pollDiagnostics();
    const std::vector<DiagnosticItem>& diagnostics() const { return diagnostics_; }
    void clearDiagnostics() { diagnostics_.clear(); }
    int errorCount() const;
    int warningCount() const;

    void appendOutputLog(const std::string& line);
    const std::vector<std::string>& outputLogs() const { return outputLogs_; }

private:
    Platform& platform_;
    std::vector<TerminalSession*> sessions_;
    int activeIdx_ = -1;
    bool splitView_ = false;
    std::vector<DiagnosticItem> diagnostics_;
    std::vector<std::string> outputLogs_;
};

} // namespace tvs
