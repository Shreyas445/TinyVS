#include "agent.h"
#include <fstream>
#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace tvs {

const std::vector<AiProviderPreset>& AgentPanel::presets() {
    static const std::vector<AiProviderPreset> kPresets = {
        {"Google Gemini",  "https://generativelanguage.googleapis.com/v1beta/openai/chat/completions", "gemini-2.5-flash", true},
        {"NVIDIA NIM",     "https://integrate.api.nvidia.com/v1/chat/completions", "meta/llama-3.3-70b-instruct", true},
        {"OpenAI",         "https://api.openai.com/v1/chat/completions", "gpt-4o-mini", true},
        {"OpenRouter",     "https://openrouter.ai/api/v1/chat/completions", "openai/gpt-4o-mini", true},
        {"xAI Grok",       "https://api.x.ai/v1/chat/completions", "grok-3-mini", true},
        {"Groq (Fast)",    "https://api.groq.com/openai/v1/chat/completions", "llama-3.3-70b-versatile", true},
        {"Local Ollama",   "http://127.0.0.1:11434/v1/chat/completions", "qwen2.5-coder:7b", false}
    };
    return kPresets;
}

AgentPanel::AgentPanel(Platform& platform) : platform_(platform) {
    apiKeys_.resize(presets().size());
    modelName_ = presets()[0].defaultModel;
    threads_.push_back(ConversationThread{"New Conversation", {}});
    loadConfig();
}

AgentPanel::~AgentPanel() {
    cancelRequest();
}

void AgentPanel::setProviderIndex(int idx) {
    const auto& p = presets();
    if (idx < 0 || idx >= static_cast<int>(p.size())) return;
    providerIdx_ = idx;
    modelName_ = p[static_cast<size_t>(idx)].defaultModel;
    saveConfig();
}

void AgentPanel::setApiKey(const std::string& key) {
    if (providerIdx_ >= 0 && providerIdx_ < static_cast<int>(apiKeys_.size())) {
        std::string clean;
        clean.reserve(key.size());
        for (unsigned char c : key) {
            if (c >= 0x20 && c != 0x7F) clean.push_back(static_cast<char>(c));
        }
        apiKeys_[static_cast<size_t>(providerIdx_)] = std::move(clean);
        saveConfig();
    }
}

void AgentPanel::loadConfig() {
    std::string cfgPath = joinPath(Platform::getAppConfigDir(), "agent_keys.cfg");
    std::ifstream in(cfgPath);
    if (!in) return;
    std::string line;
    if (std::getline(in, line)) {
        providerIdx_ = std::clamp(std::atoi(line.c_str()), 0, static_cast<int>(presets().size()) - 1);
    }
    if (std::getline(in, line) && !line.empty()) {
        modelName_ = line;
    } else {
        modelName_ = presets()[static_cast<size_t>(providerIdx_)].defaultModel;
    }
    for (size_t i = 0; i < apiKeys_.size() && std::getline(in, line); ++i) {
        apiKeys_[i] = line;
    }
}

void AgentPanel::saveConfig() const {
    std::string cfgPath = joinPath(Platform::getAppConfigDir(), "agent_keys.cfg");
    std::ofstream out(cfgPath, std::ios::trunc);
    if (!out) return;
    out << providerIdx_ << "\n" << modelName_ << "\n";
    for (const std::string& k : apiKeys_) {
        out << k << "\n";
    }
    out.close();
#ifndef _WIN32
    chmod(cfgPath.c_str(), 0600);
#endif
}

int AgentPanel::newConversation() {
    cancelRequest();
    std::lock_guard<std::mutex> lk(mutex_);
    // Reuse an existing empty conversation instead of piling up blank entries!
    for (size_t i = 0; i < threads_.size(); ++i) {
        if (threads_[i].messages.empty()) {
            activeThread_ = static_cast<int>(i);
            return activeThread_;
        }
    }
    threads_.insert(threads_.begin(), ConversationThread{"New Conversation", {}});
    activeThread_ = 0;
    return 0;
}

std::vector<std::pair<int, std::string>> AgentPanel::nonEmptyConversations() const {
    std::lock_guard<std::mutex> lk(mutex_);
    std::vector<std::pair<int, std::string>> out;
    for (size_t i = 0; i < threads_.size(); ++i) {
        if (!threads_[i].messages.empty()) {
            out.push_back({static_cast<int>(i), threads_[i].title});
        }
    }
    return out;
}

void AgentPanel::setActiveConversation(int idx) {
    std::lock_guard<std::mutex> lk(mutex_);
    if (idx < 0 || idx >= static_cast<int>(threads_.size())) return;
    activeThread_ = idx;
    // Prune any unused empty conversations that are not currently active
    for (int i = static_cast<int>(threads_.size()) - 1; i >= 0; --i) {
        if (i != activeThread_ && threads_[static_cast<size_t>(i)].messages.empty()) {
            threads_.erase(threads_.begin() + i);
            if (i < activeThread_) --activeThread_;
        }
    }
}

std::string AgentPanel::conversationTitle(int idx) const {
    std::lock_guard<std::mutex> lk(mutex_);
    if (idx < 0 || idx >= static_cast<int>(threads_.size())) return "";
    return threads_[static_cast<size_t>(idx)].title;
}

std::vector<ChatMessage> AgentPanel::activeMessagesSnapshot() const {
    std::lock_guard<std::mutex> lk(mutex_);
    if (activeThread_ < 0 || activeThread_ >= static_cast<int>(threads_.size())) return {};
    return threads_[static_cast<size_t>(activeThread_)].messages;
}

std::string AgentPanel::jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char hex[8];
                    std::snprintf(hex, sizeof(hex), "\\u%04x", c);
                    out += hex;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::string AgentPanel::extractFirstCodeBlock(const std::string& md) {
    size_t startFence = md.find("```");
    if (startFence == std::string::npos) return "";
    size_t lineEnd = md.find('\n', startFence + 3);
    if (lineEnd == std::string::npos) return "";
    size_t endFence = md.find("```", lineEnd + 1);
    if (endFence == std::string::npos || endFence <= lineEnd + 1) return "";
    return md.substr(lineEnd + 1, endFence - (lineEnd + 1));
}

void AgentPanel::parseSseDeltaContent(const std::string& line, std::string& outDelta) {
    // Handles both SSE "data: {...}" lines and non-streamed JSON fallback responses
    size_t contentKey = line.find("\"content\"");
    if (contentKey == std::string::npos) return;
    size_t colon = line.find(':', contentKey + 9);
    if (colon == std::string::npos) return;
    size_t q = colon + 1;
    while (q < line.size() && (line[q] == ' ' || line[q] == '\t')) ++q;
    if (q >= line.size() || line[q] != '"') return;
    ++q;

    while (q < line.size()) {
        char c = line[q++];
        if (c == '"') break;
        if (c == '\\' && q < line.size()) {
            char esc = line[q++];
            switch (esc) {
                case 'n':  outDelta.push_back('\n'); break;
                case 'r':  break;
                case 't':  outDelta += "    "; break;
                case '"':  outDelta.push_back('"'); break;
                case '\\': outDelta.push_back('\\'); break;
                default:   outDelta.push_back(esc); break;
            }
        } else {
            outDelta.push_back(c);
        }
    }
}

void AgentPanel::cancelRequest() {
    cancelFlag_.store(true);
    if (worker_.joinable()) worker_.join();
    busy_.store(false);
}

void AgentPanel::sendPrompt(
    const std::string& userPrompt,
    const std::string& activeFileName,
    const std::string& activeFileSnippet
) {
    if (userPrompt.empty() || busy_.load()) return;
    cancelRequest();

    const AiProviderPreset preset = presets()[static_cast<size_t>(providerIdx_)];
    std::string key = apiKeys_[static_cast<size_t>(providerIdx_)];
    std::string model = modelName_;

    std::vector<ChatMessage> historyCopy;
    int targetThread = 0;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        targetThread = activeThread_;
        auto& th = threads_[static_cast<size_t>(targetThread)];
        if (th.messages.empty()) {
            th.title = userPrompt.substr(0, 32);
        }
        th.messages.push_back(ChatMessage{true, userPrompt, ""});
        historyCopy = th.messages;

        if (preset.requiresKey && key.empty()) {
            th.messages.push_back(ChatMessage{
                false,
                std::string("[Setup Needed] No API key set for ") + preset.providerName +
                ".\nClick the [Key] button at the top of the Agent panel to paste your API key (saved locally in TinyVS config), or switch provider to Local Ollama.",
                ""
            });
            return;
        }
        th.messages.push_back(ChatMessage{false, "", ""});
    }

    // Build compact OpenAI-compatible JSON payload
    std::string sysPrompt = "You are Tiny VS Agent, an ultra-fast coding assistant integrated into Tiny VS IDE. "
                            "Give concise, accurate code and explanations. When proposing replacement code for the active file, wrap it in a fenced code block.";
    if (!activeFileName.empty() && !activeFileSnippet.empty()) {
        sysPrompt += "\n\nActive Editor File (`" + activeFileName + "`):\n```\n" +
                     activeFileSnippet.substr(0, 12000) + "\n```";
    }

    std::string body = "{\"model\":\"" + jsonEscape(model) + "\",\"stream\":true,\"messages\":[";
    body += "{\"role\":\"system\",\"content\":\"" + jsonEscape(sysPrompt) + "\"}";
    size_t startIdx = historyCopy.size() > 8 ? historyCopy.size() - 8 : 0;
    for (size_t i = startIdx; i < historyCopy.size(); ++i) {
        body += ",{\"role\":\"";
        body += historyCopy[i].isUser ? "user" : "assistant";
        body += "\",\"content\":\"" + jsonEscape(historyCopy[i].content) + "\"}";
    }
    body += "]}";

    cancelFlag_.store(false);
    busy_.store(true);

    worker_ = std::thread([this, preset, key, body, targetThread]() {
        Platform::setBackgroundThreadPriority();
        std::vector<std::pair<std::string, std::string>> headers = {
            {"Content-Type", "application/json"},
            {"Accept", "text/event-stream"}
        };
        if (!key.empty()) {
            headers.push_back({"Authorization", "Bearer " + key});
        }

        std::string lineResidual;
        std::string errMsg;
        bool ok = Platform::httpsPostStream(
            preset.endpointUrl,
            headers,
            body,
            [&](const char* chunk, size_t len) -> bool {
                if (cancelFlag_.load()) return false;
                lineResidual.append(chunk, len);
                size_t nl = 0;
                std::string deltaBatch;
                while ((nl = lineResidual.find('\n')) != std::string::npos) {
                    std::string oneLine = lineResidual.substr(0, nl);
                    lineResidual.erase(0, nl + 1);
                    if (oneLine.find("[DONE]") != std::string::npos) continue;
                    parseSseDeltaContent(oneLine, deltaBatch);
                }
                if (!deltaBatch.empty()) {
                    std::lock_guard<std::mutex> lk(mutex_);
                    if (targetThread >= 0 && targetThread < static_cast<int>(threads_.size()) &&
                        !threads_[static_cast<size_t>(targetThread)].messages.empty()) {
                        auto& msg = threads_[static_cast<size_t>(targetThread)].messages.back();
                        msg.content += deltaBatch;
                        msg.proposedCode = extractFirstCodeBlock(msg.content);
                    }
                    platform_.wakeEventLoop();
                }
                return true;
            },
            errMsg
        );

        if (!lineResidual.empty()) {
            std::string deltaBatch;
            parseSseDeltaContent(lineResidual, deltaBatch);
            if (!deltaBatch.empty()) {
                std::lock_guard<std::mutex> lk(mutex_);
                if (targetThread >= 0 && targetThread < static_cast<int>(threads_.size()) &&
                    !threads_[static_cast<size_t>(targetThread)].messages.empty()) {
                    auto& msg = threads_[static_cast<size_t>(targetThread)].messages.back();
                    msg.content += deltaBatch;
                    msg.proposedCode = extractFirstCodeBlock(msg.content);
                }
            }
        }

        if (!ok) {
            std::lock_guard<std::mutex> lk(mutex_);
            if (targetThread >= 0 && targetThread < static_cast<int>(threads_.size()) &&
                !threads_[static_cast<size_t>(targetThread)].messages.empty()) {
                threads_[static_cast<size_t>(targetThread)].messages.back().content = "[API Error] " + errMsg;
            }
        }

        busy_.store(false);
        platform_.wakeEventLoop();
    });
}

bool AgentPanel::loadVsCodeThemeJson(const std::string& jsonPath, Theme& outTheme) {
    std::ifstream in(jsonPath);
    if (!in) return false;
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (content.empty()) return false;

    outTheme = Theme::darkModern();
    outTheme.name = getFileName(jsonPath);

    auto readHexColor = [&](const char* key, Color& target) {
        std::string pat = std::string("\"") + key + "\"";
        size_t p = content.find(pat);
        if (p == std::string::npos) return;
        size_t hash = content.find('#', p + pat.size());
        if (hash == std::string::npos || hash - p > 40) return;
        uint32_t val = 0;
        int digits = 0;
        for (size_t i = hash + 1; i < content.size() && digits < 6; ++i) {
            char c = content[i];
            int hv = (c >= '0' && c <= '9') ? (c - '0') :
                     (c >= 'a' && c <= 'f') ? (10 + c - 'a') :
                     (c >= 'A' && c <= 'F') ? (10 + c - 'A') : -1;
            if (hv < 0) break;
            val = (val << 4) | static_cast<uint32_t>(hv);
            ++digits;
        }
        if (digits == 6) target = Color::hex(val);
    };

    readHexColor("editor.background", outTheme.editorBg);
    readHexColor("editor.foreground", outTheme.synDefault);
    readHexColor("sideBar.background", outTheme.sideBarBg);
    readHexColor("activityBar.background", outTheme.activityBarBg);
    readHexColor("titleBar.activeBackground", outTheme.titleBarBg);
    readHexColor("statusBar.background", outTheme.statusBarBg);
    readHexColor("statusBar.foreground", outTheme.statusBarFg);
    readHexColor("panel.background", outTheme.panelBg);
    readHexColor("tab.activeBackground", outTheme.tabActiveBg);
    readHexColor("tab.inactiveBackground", outTheme.tabInactiveBg);
    return true;
}

} // namespace tvs
