#pragma once
// Tiny VS - Native Coding Agent CLI Prettier & Interactive TUI Bridge
// Wraps OpenAI Codex, Google Gemini CLI, Claude Code, Aider, OpenCode, and Custom CLIs
// Zero idle RAM (0 MB between turns), structured JSONL event cards, and official browser OAuth login.
// MIT License

#include "common.h"
#include "platform.h"
#include "terminal.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tvs {

enum class CliAgentKind : uint8_t {
    Codex = 0,
    Gemini = 1,
    Claude = 2,
    Aider = 3,
    OpenCode = 4,
    Custom = 5
};

struct CliAgentPreset {
    CliAgentKind kind;
    const char* id;
    const char* displayName;
    const char* executable;
    const char* loginLabel;
    const char* authBadge;
    const char* installCmd;
    uint32_t accentHex;
};

struct CliAgentStatus {
    bool installed = false;
    bool signedIn = false;
    std::string resolvedPath;
    std::string authSummary;
};

struct CliActivityItem {
    std::string label;
    bool ok = true;
    bool inProgress = false;
};

struct CliChatTurn {
    std::string agentName;
    std::string userPrompt;
    std::string attachedFile;
    std::string thinkingText;
    std::vector<CliActivityItem> activities;
    std::string responseMarkdown;
    std::string proposedCode;
    bool running = false;
    int exitCode = 0;
    bool modifiedWorkspace = false;
};

class CliAgentManager {
public:
    static constexpr size_t MAX_TURN_OUTPUT_BYTES = 128 * 1024; // 128 KB cap per turn
    static constexpr size_t MAX_STORED_TURNS      = 24;

    explicit CliAgentManager(Platform& platform);
    ~CliAgentManager();

    static const std::vector<CliAgentPreset>& presets();

    // Instant PATH + local credential detection (zero subprocesses, < 2 ms, 0 MB RAM)
    void scanInstalledClis();
    CliAgentStatus statusOf(int presetIdx) const;

    int activePresetIndex() const { return activePresetIdx_; }
    void setActivePresetIndex(int idx);
    bool autoApprove() const { return autoApprove_; }
    void setAutoApprove(bool v);

    const std::string& customCommand() const { return customCommand_; }
    void setCustomCommand(const std::string& cmd);

    void loadConfig();
    void saveConfig() const;

    // Pretty Chat structured streaming execution (0 MB idle RAM between turns)
    void sendPrompt(const std::string& userPrompt, const std::string& cwd, const std::string& attachedFileRelPath);
    void cancelActiveTurn();
    void newSession();
    bool isBusy() const { return busy_.load(); }
    std::vector<CliChatTurn> turnsSnapshot() const;
    bool consumeWorkspaceModifiedFlag();

    // Live Interactive TUI session (ConPTY / openpty) for Login, /model, or raw TUI mode
    void ensureTuiRunning(const std::string& cwd, int cols, int rows, bool forLogin = false);
    void restartTui(const std::string& cwd, int cols, int rows, bool forLogin = false);
    void stopTui();
    TerminalSession* tuiSession() { return tui_.get(); }
    const std::string& activeTuiTitle() const { return tuiTitle_; }

private:
    static std::string stripAnsiAndSpinners(const std::string& raw);
    static std::string extractFirstCodeBlock(const std::string& markdown);
    static bool extractJsonString(const std::string& json, const std::string& key, std::string& out, size_t startPos = 0);
    static std::string quoteShellArg(const std::string& s);
    static std::string buildLaunchCommand(const std::string& resolvedExe, const std::string& args);

    void processStreamLine(CliAgentKind kind, const std::string& rawLine, CliChatTurn& turn);
    bool buildHeadlessInvocation(
        const CliAgentPreset& preset,
        const CliAgentStatus& status,
        const std::string& fullPrompt,
        const std::string& sessionId,
        std::string& outCmdLine,
        std::string& outStdin
    ) const;

    Platform& platform_;
    mutable std::mutex mutex_;

    int activePresetIdx_ = 0; // Default: Codex
    bool autoApprove_ = false; // Default: Safe mode (user can toggle Auto in 1 click)
    std::string customCommand_;
    std::vector<CliAgentStatus> statuses_;

    std::vector<CliChatTurn> turns_;
    std::string sessionId_;
    int sessionPresetIdx_ = -1;

    std::atomic<bool> busy_{false};
    std::atomic<bool> cancelFlag_{false};
    std::atomic<bool> workspaceModified_{false};
    std::thread worker_;

    std::unique_ptr<TerminalSession> tui_;
    std::string tuiTitle_;
    int tuiPresetIdx_ = -1;
};

} // namespace tvs
