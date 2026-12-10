#pragma once
// Tiny VS - Multi-Provider Native AI Agent Panel & Zero-RAM VSIX/JSON Theme Loader
// Supports NVIDIA NIM, Google Gemini, OpenAI, OpenRouter, xAI Grok, Groq, and Local Ollama!
// MIT License

#include "common.h"
#include "platform.h"
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tvs {

struct AiProviderPreset {
    const char* providerName;
    const char* endpointUrl;
    const char* defaultModel;
    bool requiresKey;
};

struct ChatMessage {
    bool isUser = true;
    std::string content;
    std::string proposedCode; // Extracted code block ready for 1-click Apply to Active Editor!
};

struct ConversationThread {
    std::string title;
    std::vector<ChatMessage> messages;
};

class AgentPanel {
public:
    explicit AgentPanel(Platform& platform);
    ~AgentPanel();

    // Presets (NVIDIA NIM, Gemini, OpenAI, OpenRouter, Grok, Groq, Local Ollama)
    static const std::vector<AiProviderPreset>& presets();

    int providerIndex() const { return providerIdx_; }
    void setProviderIndex(int idx);
    const std::string& modelName() const { return modelName_; }
    void setModelName(const std::string& m) { modelName_ = m; }
    const std::string& apiKey() const { return apiKeys_[static_cast<size_t>(providerIdx_)]; }
    void setApiKey(const std::string& key);

    void loadConfig();
    void saveConfig() const;

    // Conversations management
    int newConversation();
    int conversationCount() const { return static_cast<int>(threads_.size()); }
    std::vector<std::pair<int, std::string>> nonEmptyConversations() const;
    int activeConversationIndex() const { return activeThread_; }
    void setActiveConversation(int idx);
    std::string conversationTitle(int idx) const;
    std::vector<ChatMessage> activeMessagesSnapshot() const;

    // Send prompt + active file context asynchronously via streaming SSE
    void sendPrompt(const std::string& userPrompt, const std::string& activeFileName, const std::string& activeFileSnippet);
    void cancelRequest();
    bool isBusy() const { return busy_.load(); }

    // Zero-RAM VS Code JSON Color Theme Loader (.json theme files)
    static bool loadVsCodeThemeJson(const std::string& jsonPath, Theme& outTheme);

private:
    static std::string jsonEscape(const std::string& s);
    static std::string extractFirstCodeBlock(const std::string& markdown);
    static void parseSseDeltaContent(const std::string& sseLine, std::string& outDelta);

    Platform& platform_;
    int providerIdx_ = 0; // Default: NVIDIA NIM / Gemini / OpenAI selectable
    std::string modelName_;
    std::vector<std::string> apiKeys_;

    mutable std::mutex mutex_;
    std::vector<ConversationThread> threads_;
    int activeThread_ = 0;

    std::atomic<bool> busy_{false};
    std::atomic<bool> cancelFlag_{false};
    std::thread worker_;
};

} // namespace tvs
