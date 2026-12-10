#include "cli_agent.h"
#include <cstdlib>
#include <fstream>

namespace tvs {

namespace {

static bool envNonEmpty(const char* name) {
    const char* v = std::getenv(name);
    return v && v[0] != '\0';
}

static bool hasNonEmptyFile(const std::string& path) {
    return Platform::fileExists(path) && Platform::getFileSize(path) > 4;
}

static std::string unescapeJsonSlice(const std::string& s, size_t& pos) {
    std::string out;
    while (pos < s.size()) {
        char c = s[pos++];
        if (c == '"') break;
        if (c == '\\' && pos < s.size()) {
            char e = s[pos++];
            switch (e) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  break;
                case 't':  out.push_back('\t'); break;
                case 'u':
                    if (pos + 4 <= s.size()) {
                        uint32_t cp = 0;
                        for (int k = 0; k < 4; ++k) {
                            char h = s[pos++];
                            uint32_t v = (h >= '0' && h <= '9') ? (h - '0') :
                                         (h >= 'a' && h <= 'f') ? (10 + h - 'a') :
                                         (h >= 'A' && h <= 'F') ? (10 + h - 'A') : 0;
                            cp = (cp << 4) | v;
                        }
                        utf8Append(out, cp);
                    }
                    break;
                default: out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

static void appendBounded(std::string& dst, const std::string& add, size_t cap) {
    if (add.empty() || dst.size() >= cap) return;
    size_t room = cap - dst.size();
    dst.append(add.data(), std::min(room, add.size()));
}

} // namespace

const std::vector<CliAgentPreset>& CliAgentManager::presets() {
    static const std::vector<CliAgentPreset> list = {
        {
            CliAgentKind::Codex, "codex", "Codex", "codex",
            "Sign in with ChatGPT", "ChatGPT",
            "npm install -g @openai/codex", 0x10A37Fu
        },
        {
            CliAgentKind::Gemini, "gemini", "Gemini", "gemini",
            "Sign in with Google", "Google",
            "npm install -g @google/gemini-cli", 0x4285F4u
        },
        {
            CliAgentKind::Claude, "claude", "Claude", "claude",
            "Sign in with Claude", "Claude",
            "npm install -g @anthropic-ai/claude-code", 0xD97757u
        },
        {
            CliAgentKind::Aider, "aider", "Aider", "aider",
            "Configure in TUI", "Aider",
            "pip install aider-chat", 0x22C55Eu
        },
        {
            CliAgentKind::OpenCode, "opencode", "OpenCode", "opencode",
            "Sign in via TUI", "OpenCode",
            "npm install -g opencode-ai", 0xA855F7u
        },
        {
            CliAgentKind::Custom, "custom", "Custom CLI", "",
            "Launch Custom CLI", "Custom",
            "Set command in picker (use {prompt})", 0x64748Bu
        }
    };
    return list;
}

CliAgentManager::CliAgentManager(Platform& platform) : platform_(platform) {
    statuses_.resize(presets().size());
    loadConfig();
    scanInstalledClis();
}

CliAgentManager::~CliAgentManager() {
    cancelActiveTurn();
    stopTui();
}

void CliAgentManager::loadConfig() {
    std::string path = joinPath(Platform::getAppConfigDir(), "cli_agent.cfg");
    std::ifstream in(path);
    if (!in) return;
    int idx = 0, autoApp = 0;
    if (in >> idx >> autoApp) {
        activePresetIdx_ = std::clamp(idx, 0, static_cast<int>(presets().size()) - 1);
        autoApprove_ = (autoApp != 0);
        std::string dummy;
        std::getline(in, dummy);
        std::string cust;
        if (std::getline(in, cust)) {
            while (!cust.empty() && (cust.back() == '\r' || cust.back() == '\n')) cust.pop_back();
            customCommand_ = cust;
        }
    }
}

void CliAgentManager::saveConfig() const {
    std::string path = joinPath(Platform::getAppConfigDir(), "cli_agent.cfg");
    std::ofstream out(path, std::ios::trunc);
    if (!out) return;
    out << activePresetIdx_ << " " << (autoApprove_ ? 1 : 0) << "\n" << customCommand_ << "\n";
}

void CliAgentManager::setActivePresetIndex(int idx) {
    if (idx < 0 || idx >= static_cast<int>(presets().size())) return;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (activePresetIdx_ != idx) {
            activePresetIdx_ = idx;
            sessionId_.clear();
            sessionPresetIdx_ = -1;
        }
    }
    saveConfig();
}

void CliAgentManager::setAutoApprove(bool v) {
    autoApprove_ = v;
    saveConfig();
}

void CliAgentManager::setCustomCommand(const std::string& cmd) {
    {
        std::lock_guard<std::mutex> lk(mutex_);
        customCommand_ = cmd;
    }
    saveConfig();
    scanInstalledClis();
}

void CliAgentManager::scanInstalledClis() {
    const auto& list = presets();
    std::string home = Platform::getUserHomeDir();
    std::vector<CliAgentStatus> fresh(list.size());

    for (size_t i = 0; i < list.size(); ++i) {
        const auto& p = list[i];
        CliAgentStatus st;

        if (p.kind == CliAgentKind::Custom) {
            std::string cmdCopy;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                cmdCopy = customCommand_;
            }
            if (!cmdCopy.empty()) {
                size_t sp = cmdCopy.find(' ');
                std::string bin = (sp == std::string::npos) ? cmdCopy : cmdCopy.substr(0, sp);
                st.resolvedPath = Platform::findExecutableInPath(bin);
                st.installed = !st.resolvedPath.empty();
                st.signedIn = st.installed;
                st.authSummary = st.installed ? "Custom CLI ready" : ("Executable not found: " + bin);
            } else {
                st.installed = false;
                st.authSummary = "Click Custom CLI to set command";
            }
            fresh[i] = std::move(st);
            continue;
        }

        st.resolvedPath = Platform::findExecutableInPath(p.executable);
        st.installed = !st.resolvedPath.empty();

        if (p.kind == CliAgentKind::Codex) {
            bool hasOauth = hasNonEmptyFile(joinPath(joinPath(home, ".codex"), "auth.json"));
            bool hasKey = envNonEmpty("OPENAI_API_KEY");
            st.signedIn = hasOauth || hasKey;
            st.authSummary = !st.installed ? "Not installed" :
                             (hasOauth ? "Signed in with ChatGPT" :
                              (hasKey ? "OPENAI_API_KEY active" : "Not signed in"));
        } else if (p.kind == CliAgentKind::Gemini) {
            bool hasOauth = hasNonEmptyFile(joinPath(joinPath(home, ".gemini"), "oauth_creds.json")) ||
                            hasNonEmptyFile(joinPath(joinPath(home, ".gemini"), "google_accounts.json"));
            bool hasKey = envNonEmpty("GEMINI_API_KEY") || envNonEmpty("GOOGLE_API_KEY");
            st.signedIn = hasOauth || hasKey;
            st.authSummary = !st.installed ? "Not installed" :
                             (hasOauth ? "Signed in with Google" :
                              (hasKey ? "GEMINI_API_KEY active" : "Not signed in"));
        } else if (p.kind == CliAgentKind::Claude) {
            bool hasCreds = hasNonEmptyFile(joinPath(joinPath(home, ".claude"), ".credentials.json")) ||
                            hasNonEmptyFile(joinPath(home, ".claude.json"));
            bool hasKey = envNonEmpty("ANTHROPIC_API_KEY");
            st.signedIn = hasCreds || hasKey;
            st.authSummary = !st.installed ? "Not installed" :
                             (hasCreds ? "Signed in with Claude" :
                              (hasKey ? "ANTHROPIC_API_KEY active" : "Not signed in"));
        } else {
            st.signedIn = st.installed;
            st.authSummary = st.installed ? "Ready in PATH" : "Not installed";
        }

        fresh[i] = std::move(st);
    }

    std::lock_guard<std::mutex> lk(mutex_);
    statuses_ = std::move(fresh);
}

CliAgentStatus CliAgentManager::statusOf(int presetIdx) const {
    std::lock_guard<std::mutex> lk(mutex_);
    if (presetIdx < 0 || presetIdx >= static_cast<int>(statuses_.size())) return CliAgentStatus{};
    return statuses_[static_cast<size_t>(presetIdx)];
}

std::vector<CliChatTurn> CliAgentManager::turnsSnapshot() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return turns_;
}

bool CliAgentManager::consumeWorkspaceModifiedFlag() {
    return workspaceModified_.exchange(false);
}

void CliAgentManager::newSession() {
    cancelActiveTurn();
    std::lock_guard<std::mutex> lk(mutex_);
    turns_.clear();
    sessionId_.clear();
    sessionPresetIdx_ = -1;
}

void CliAgentManager::cancelActiveTurn() {
    cancelFlag_.store(true);
    if (worker_.joinable()) worker_.join();
    busy_.store(false);
}

bool CliAgentManager::extractJsonString(const std::string& json, const std::string& key, std::string& out, size_t startPos) {
    std::string pat = "\"" + key + "\"";
    size_t p = json.find(pat, startPos);
    if (p == std::string::npos) return false;
    size_t colon = json.find(':', p + pat.size());
    if (colon == std::string::npos) return false;
    size_t i = colon + 1;
    while (i < json.size() && (json[i] == ' ' || json[i] == '\t')) ++i;
    if (i >= json.size() || json[i] != '"') return false;
    ++i;
    out = unescapeJsonSlice(json, i);
    return true;
}

std::string CliAgentManager::extractFirstCodeBlock(const std::string& md) {
    size_t start = md.find("```");
    if (start == std::string::npos) return "";
    size_t nl = md.find('\n', start + 3);
    if (nl == std::string::npos) return "";
    size_t end = md.find("```", nl + 1);
    if (end == std::string::npos || end <= nl + 1) return "";
    return md.substr(nl + 1, end - (nl + 1));
}

std::string CliAgentManager::stripAnsiAndSpinners(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        unsigned char ch = static_cast<unsigned char>(raw[i]);
        if (ch == 0x1B && i + 1 < raw.size()) {
            char next = raw[i + 1];
            if (next == '[') {
                // Skip CSI sequence ESC [ ... finalByte
                i += 2;
                while (i < raw.size() && (static_cast<unsigned char>(raw[i]) < 0x40 || static_cast<unsigned char>(raw[i]) > 0x7E)) ++i;
                continue;
            } else if (next == ']') {
                // Skip OSC sequence ESC ] ... BEL or ST
                i += 2;
                while (i < raw.size()) {
                    if (raw[i] == '\x07') break;
                    if (raw[i] == 0x1B && i + 1 < raw.size() && raw[i + 1] == '\\') { ++i; break; }
                    ++i;
                }
                continue;
            }
            ++i;
            continue;
        }
        if (ch == '\r') continue;
        // Skip UTF-8 Braille spinner glyphs (U+2800..U+28FF: E2 A0 80 .. E2 A3 BF)
        if (ch == 0xE2 && i + 2 < raw.size() &&
            static_cast<unsigned char>(raw[i + 1]) >= 0xA0 &&
            static_cast<unsigned char>(raw[i + 1]) <= 0xA3) {
            i += 2;
            continue;
        }
        if (ch >= 32 || ch == '\n' || ch == '\t') {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
}

std::string CliAgentManager::quoteShellArg(const std::string& s) {
    std::string out;
    out.push_back('"');
    for (unsigned char uc : s) {
        if (uc < 0x20 || uc == 0x7F) { out.push_back(' '); continue; }
        char c = static_cast<char>(uc);
#ifdef _WIN32
        // Neutralize cmd.exe metacharacters (%VAR% expansion, & | < > ^ !) in shell arguments
        if (c == '%' || c == '^' || c == '!' || c == '&' || c == '|' || c == '<' || c == '>') {
            out.push_back(' ');
            continue;
        }
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
#else
        if (c == '"' || c == '\\' || c == '$' || c == '`') out.push_back('\\');
        out.push_back(c);
#endif
    }
    out.push_back('"');
    return out;
}

std::string CliAgentManager::buildLaunchCommand(const std::string& resolvedExe, const std::string& args) {
#ifdef _WIN32
    std::string ext = getExtensionLower(resolvedExe);
    std::string quotedExe = "\"" + resolvedExe + "\"";
    if (ext == "cmd" || ext == "bat") {
        return "cmd.exe /d /c \"" + quotedExe + (args.empty() ? "" : (" " + args)) + "\"";
    }
    return quotedExe + (args.empty() ? "" : (" " + args));
#else
    return "\"" + resolvedExe + "\"" + (args.empty() ? "" : (" " + args));
#endif
}

bool CliAgentManager::buildHeadlessInvocation(
    const CliAgentPreset& preset,
    const CliAgentStatus& status,
    const std::string& fullPrompt,
    const std::string& sessionId,
    std::string& outCmdLine,
    std::string& outStdin
) const {
    outCmdLine.clear();
    outStdin.clear();

    if (preset.kind == CliAgentKind::Custom) {
        std::string tpl;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            tpl = customCommand_;
        }
        if (tpl.empty()) return false;
        size_t ph = tpl.find("{prompt}");
        if (ph != std::string::npos) {
            outCmdLine = tpl.substr(0, ph) + quoteShellArg(fullPrompt) + tpl.substr(ph + 8);
        } else {
            outCmdLine = tpl;
            outStdin = fullPrompt + "\n";
        }
        return true;
    }

    if (!status.installed || status.resolvedPath.empty()) return false;

    if (preset.kind == CliAgentKind::Codex) {
        std::string args;
        if (!sessionId.empty()) {
            args = "exec resume " + quoteShellArg(sessionId) + " --json --skip-git-repo-check";
        } else {
            args = "exec --json --skip-git-repo-check";
        }
        if (autoApprove_) args += " --full-auto";
        else args += " --sandbox read-only";
        args += " -";
        outCmdLine = buildLaunchCommand(status.resolvedPath, args);
        outStdin = fullPrompt + "\n";
        return true;
    }

    if (preset.kind == CliAgentKind::Gemini) {
        std::string args = "--output-format stream-json";
        if (!sessionId.empty()) args += " --resume " + quoteShellArg(sessionId);
        if (autoApprove_) args += " -y";
        args += " -p " + quoteShellArg(fullPrompt);
        outCmdLine = buildLaunchCommand(status.resolvedPath, args);
        return true;
    }

    if (preset.kind == CliAgentKind::Claude) {
        std::string args = "-p --output-format stream-json --verbose";
        if (!sessionId.empty()) args += " --resume " + quoteShellArg(sessionId);
        if (autoApprove_) args += " --permission-mode acceptEdits";
        outCmdLine = buildLaunchCommand(status.resolvedPath, args);
        outStdin = fullPrompt + "\n";
        return true;
    }

    if (preset.kind == CliAgentKind::Aider) {
        std::string args = "--no-pretty --no-stream --message " + quoteShellArg(fullPrompt);
        if (autoApprove_) args += " --yes";
        outCmdLine = buildLaunchCommand(status.resolvedPath, args);
        return true;
    }

    if (preset.kind == CliAgentKind::OpenCode) {
        std::string args = "run " + quoteShellArg(fullPrompt);
        outCmdLine = buildLaunchCommand(status.resolvedPath, args);
        return true;
    }

    return false;
}

void CliAgentManager::processStreamLine(CliAgentKind kind, const std::string& rawLine, CliChatTurn& turn) {
    size_t s = 0;
    while (s < rawLine.size() && (rawLine[s] == ' ' || rawLine[s] == '\t')) ++s;
    if (s >= rawLine.size()) return;

    // Structured JSONL event decoding for Codex, Gemini, and Claude!
    if (rawLine[s] == '{' && (kind == CliAgentKind::Codex || kind == CliAgentKind::Gemini || kind == CliAgentKind::Claude)) {
        std::string evType;
        extractJsonString(rawLine, "type", evType, s);

        // Capture session / thread ID for zero-RAM multi-turn --resume!
        std::string sid;
        if (extractJsonString(rawLine, "thread_id", sid, s) && !sid.empty()) sessionId_ = sid;
        else if (extractJsonString(rawLine, "session_id", sid, s) && !sid.empty()) sessionId_ = sid;

        // 1. OpenAI Codex JSONL Events
        if (kind == CliAgentKind::Codex) {
            if (evType == "item.started" || evType == "item.completed") {
                bool done = (evType == "item.completed");
                std::string itemType;
                size_t itemPos = rawLine.find("\"item\"");
                if (itemPos != std::string::npos) {
                    extractJsonString(rawLine, "type", itemType, itemPos);
                }
                if (itemType == "reasoning") {
                    std::string txt;
                    if (extractJsonString(rawLine, "text", txt, itemPos) && !txt.empty()) {
                        turn.thinkingText = txt.substr(0, 260);
                    }
                } else if (itemType == "command_execution") {
                    std::string cmd;
                    extractJsonString(rawLine, "command", cmd, itemPos);
                    if (!cmd.empty()) {
                        std::string lbl = "Ran: " + cmd;
                        bool updated = false;
                        for (auto& a : turn.activities) {
                            if (a.label == lbl) { a.inProgress = !done; updated = true; break; }
                        }
                        if (!updated && turn.activities.size() < 24) {
                            turn.activities.push_back(CliActivityItem{lbl, true, !done});
                        }
                    }
                } else if (itemType == "file_change") {
                    std::string path;
                    extractJsonString(rawLine, "path", path, itemPos);
                    std::string lbl = path.empty() ? "Modified workspace files" : ("Edited: " + path);
                    if (done && turn.activities.size() < 24) {
                        turn.activities.push_back(CliActivityItem{lbl, true, false});
                    }
                    turn.modifiedWorkspace = true;
                    workspaceModified_.store(true);
                } else if (itemType == "agent_message" && done) {
                    std::string txt;
                    if (extractJsonString(rawLine, "text", txt, itemPos) && !txt.empty()) {
                        if (!turn.responseMarkdown.empty()) appendBounded(turn.responseMarkdown, "\n\n", MAX_TURN_OUTPUT_BYTES);
                        appendBounded(turn.responseMarkdown, txt, MAX_TURN_OUTPUT_BYTES);
                    }
                }
            } else if (evType == "error" || evType == "turn.failed") {
                std::string msg;
                if (extractJsonString(rawLine, "message", msg, s) && !msg.empty()) {
                    appendBounded(turn.responseMarkdown, "\n> Error: " + msg + "\n", MAX_TURN_OUTPUT_BYTES);
                }
            }
            return;
        }

        // 2. Google Gemini CLI stream-json Events
        if (kind == CliAgentKind::Gemini) {
            if (evType == "message") {
                std::string role, content;
                extractJsonString(rawLine, "role", role, s);
                if (role == "assistant" && extractJsonString(rawLine, "content", content, s) && !content.empty()) {
                    appendBounded(turn.responseMarkdown, content, MAX_TURN_OUTPUT_BYTES);
                }
            } else if (evType == "tool_use") {
                std::string tname;
                extractJsonString(rawLine, "tool_name", tname, s);
                if (tname.empty()) extractJsonString(rawLine, "name", tname, s);
                if (!tname.empty() && turn.activities.size() < 24) {
                    turn.activities.push_back(CliActivityItem{"Tool: " + tname, true, true});
                    std::string low = toLowerAscii(tname);
                    if (low.find("write") != std::string::npos || low.find("edit") != std::string::npos || low.find("replace") != std::string::npos) {
                        turn.modifiedWorkspace = true;
                        workspaceModified_.store(true);
                    }
                }
            } else if (evType == "tool_result") {
                std::string st;
                extractJsonString(rawLine, "status", st, s);
                if (!turn.activities.empty()) {
                    turn.activities.back().inProgress = false;
                    turn.activities.back().ok = (toLowerAscii(st) != "error");
                }
            } else if (evType == "error") {
                std::string msg;
                if (extractJsonString(rawLine, "message", msg, s) && !msg.empty()) {
                    appendBounded(turn.responseMarkdown, "\n> Error: " + msg + "\n", MAX_TURN_OUTPUT_BYTES);
                }
            }
            return;
        }

        // 3. Anthropic Claude Code stream-json Events
        if (kind == CliAgentKind::Claude) {
            if (evType == "assistant") {
                // Scan for text, thinking, or tool_use blocks inside "content": [...]
                size_t cur = s;
                while (cur < rawLine.size()) {
                    size_t btPos = rawLine.find("\"type\"", cur);
                    if (btPos == std::string::npos) break;
                    std::string bType;
                    extractJsonString(rawLine, "type", bType, btPos);
                    cur = btPos + 6;
                    if (bType == "text") {
                        std::string txt;
                        if (extractJsonString(rawLine, "text", txt, btPos) && !txt.empty()) {
                            appendBounded(turn.responseMarkdown, txt, MAX_TURN_OUTPUT_BYTES);
                        }
                    } else if (bType == "thinking") {
                        std::string th;
                        if (extractJsonString(rawLine, "thinking", th, btPos) && !th.empty()) {
                            turn.thinkingText = th.substr(0, 260);
                        }
                    } else if (bType == "tool_use") {
                        std::string name;
                        if (extractJsonString(rawLine, "name", name, btPos) && !name.empty() && turn.activities.size() < 24) {
                            turn.activities.push_back(CliActivityItem{"Tool: " + name, true, false});
                            std::string low = toLowerAscii(name);
                            if (low.find("edit") != std::string::npos || low.find("write") != std::string::npos || low.find("bash") != std::string::npos) {
                                turn.modifiedWorkspace = true;
                                workspaceModified_.store(true);
                            }
                        }
                    }
                }
            } else if (evType == "content_block_delta") {
                std::string txt;
                if (extractJsonString(rawLine, "text", txt, s) && !txt.empty()) {
                    appendBounded(turn.responseMarkdown, txt, MAX_TURN_OUTPUT_BYTES);
                }
            } else if (evType == "result") {
                if (turn.responseMarkdown.empty()) {
                    std::string res;
                    if (extractJsonString(rawLine, "result", res, s) && !res.empty()) {
                        appendBounded(turn.responseMarkdown, res, MAX_TURN_OUTPUT_BYTES);
                    }
                }
            }
            return;
        }
    }

    // Fallback ANSI + spinner cleaner (for Aider, OpenCode, Custom CLIs, or stderr diagnostics)
    std::string clean = stripAnsiAndSpinners(rawLine);
    // Trim leading/trailing whitespace
    size_t b = 0;
    while (b < clean.size() && (clean[b] == ' ' || clean[b] == '\t')) ++b;
    size_t e = clean.size();
    while (e > b && (clean[e - 1] == ' ' || clean[e - 1] == '\t' || clean[e - 1] == '\r')) --e;
    if (e > b) {
        appendBounded(turn.responseMarkdown, clean.substr(b, e - b) + "\n", MAX_TURN_OUTPUT_BYTES);
    }
}

void CliAgentManager::sendPrompt(const std::string& userPrompt, const std::string& cwd, const std::string& attachedFileRelPath) {
    if (userPrompt.empty() || busy_.load()) return;

    int presetIdx = activePresetIdx_;
    const CliAgentPreset preset = presets()[static_cast<size_t>(presetIdx)];
    CliAgentStatus status = statusOf(presetIdx);

    std::string fullPrompt = userPrompt;
    if (!attachedFileRelPath.empty()) {
        fullPrompt = "Context file: " + attachedFileRelPath + "\n\n" + userPrompt;
    }

    std::string resumeId;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (sessionPresetIdx_ == presetIdx) resumeId = sessionId_;
        else { sessionId_.clear(); sessionPresetIdx_ = presetIdx; }
    }

    std::string cmdLine, stdinPayload;
    if (!buildHeadlessInvocation(preset, status, fullPrompt, resumeId, cmdLine, stdinPayload)) {
        std::lock_guard<std::mutex> lk(mutex_);
        CliChatTurn errTurn;
        errTurn.agentName = preset.displayName;
        errTurn.userPrompt = userPrompt;
        errTurn.attachedFile = attachedFileRelPath;
        errTurn.responseMarkdown = std::string(preset.displayName) + " CLI is not installed yet.\n\nInstall it with:\n```\n" +
                                   preset.installCmd + "\n```";
        errTurn.running = false;
        turns_.push_back(std::move(errTurn));
        return;
    }

    if (worker_.joinable()) worker_.join();
    cancelFlag_.store(false);
    busy_.store(true);

    size_t turnIdx = 0;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (turns_.size() >= MAX_STORED_TURNS) turns_.erase(turns_.begin());
        CliChatTurn t;
        t.agentName = preset.displayName;
        t.userPrompt = userPrompt;
        t.attachedFile = attachedFileRelPath;
        t.running = true;
        turns_.push_back(std::move(t));
        turnIdx = turns_.size() - 1;
    }

    worker_ = std::thread([this, preset, cmdLine, stdinPayload, cwd, turnIdx]() {
        Platform::setBackgroundThreadPriority();
        std::string lineBuf;
        int exitCode = 0;
        std::string err;

        bool ok = Platform::runProcessStream(
            cmdLine,
            cwd,
            stdinPayload,
            [&](const char* data, size_t len) -> bool {
                if (cancelFlag_.load()) return false;
                if (len == 0) return true;
                lineBuf.append(data, len);
                size_t nl = 0;
                while ((nl = lineBuf.find('\n')) != std::string::npos) {
                    std::string line = lineBuf.substr(0, nl);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    lineBuf.erase(0, nl + 1);
                    {
                        std::lock_guard<std::mutex> lk(mutex_);
                        if (turnIdx < turns_.size()) {
                            processStreamLine(preset.kind, line, turns_[turnIdx]);
                        }
                    }
                    platform_.wakeEventLoop();
                }
                return true;
            },
            exitCode,
            err
        );

        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (turnIdx < turns_.size()) {
                if (!lineBuf.empty()) {
                    processStreamLine(preset.kind, lineBuf, turns_[turnIdx]);
                }
                auto& t = turns_[turnIdx];
                t.running = false;
                t.exitCode = exitCode;
                for (auto& a : t.activities) a.inProgress = false;
                if (!ok && !cancelFlag_.load() && t.responseMarkdown.empty()) {
                    t.responseMarkdown = "Failed to run " + std::string(preset.displayName) + ": " + err;
                } else if (cancelFlag_.load()) {
                    appendBounded(t.responseMarkdown, "\n\n_(Stopped by user)_", MAX_TURN_OUTPUT_BYTES);
                } else if (t.responseMarkdown.empty()) {
                    t.responseMarkdown = (exitCode == 0)
                                             ? "Completed with no text output."
                                             : ("Exited with code " + std::to_string(exitCode) + ". If you need to sign in, click the top 'Pretty' button to switch to Live TUI and log in.");
                }
                t.proposedCode = extractFirstCodeBlock(t.responseMarkdown);
            }
        }

        busy_.store(false);
        // Refresh credential detection in case user auth/token state updated
        scanInstalledClis();
        platform_.wakeEventLoop();
    });
}

void CliAgentManager::ensureTuiRunning(const std::string& cwd, int cols, int rows, bool forLogin) {
    if (tui_ && tui_->isAlive() && tuiPresetIdx_ == activePresetIdx_ && !forLogin) {
        return;
    }
    restartTui(cwd, cols, rows, forLogin);
}

void CliAgentManager::restartTui(const std::string& cwd, int cols, int rows, bool forLogin) {
    stopTui();
    const auto& preset = presets()[static_cast<size_t>(activePresetIdx_)];
    CliAgentStatus st = statusOf(activePresetIdx_);

    std::string cmd;
    if (preset.kind == CliAgentKind::Custom) {
        std::lock_guard<std::mutex> lk(mutex_);
        cmd = customCommand_;
    } else if (st.installed && !st.resolvedPath.empty()) {
        std::string extraArgs;
        if (forLogin && preset.kind == CliAgentKind::Codex) {
            extraArgs = "login";
        }
        cmd = buildLaunchCommand(st.resolvedPath, extraArgs);
    }

    if (cmd.empty()) return;

    tuiPresetIdx_ = activePresetIdx_;
    tuiTitle_ = std::string(preset.displayName) + (forLogin ? " Login" : " TUI");
    tui_ = std::make_unique<TerminalSession>(platform_, tuiTitle_, cmd, cwd, std::max(30, cols), std::max(8, rows));
}

void CliAgentManager::stopTui() {
    if (tui_) {
        tui_.reset();
        tuiPresetIdx_ = -1;
        tuiTitle_.clear();
        scanInstalledClis();
    }
}

} // namespace tvs
