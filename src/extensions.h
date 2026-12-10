#pragma once
// Tiny VS - Safe, Verified, Zero-RAM VS Code / OpenVSX Extensions Engine
// Features: OpenVSX live search, mandatory "I Trust This Publisher" audit, anti-typosquatting,
// SHA-256 fingerprinting, hardened anti-ZIP-slip/ZIP-bomb .vsix unpacker, and native Theme & Snippet loaders.
// MIT License

#include "common.h"
#include "platform.h"
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace tvs {

enum class RiskLevel : uint8_t {
    Safe = 0,     // Verified publisher + high reputation + clean declarative manifest
    Caution = 1,  // Unverified publisher, low downloads, or contains blocked JS code
    HighRisk = 2  // Suspected typosquat publisher, suspicious binaries, or hidden scripts
};

struct MarketplaceItem {
    std::string id;           // e.g. "dracula-theme.theme-dracula"
    std::string publisher;    // namespace
    std::string name;         // extension name
    std::string displayName;
    std::string version;
    std::string description;
    std::string downloadUrl;
    std::string repoUrl;
    std::string categories;
    uint64_t downloadCount = 0;
    float averageRating = 0.0f;
    bool verifiedPublisher = false;
    bool isLocalVsix = false;
    std::string localVsixPath;

    // Pre-install security analysis
    RiskLevel risk = RiskLevel::Safe;
    std::string typosquatTarget;
    std::vector<std::string> warnings;
    bool likelyDeclarative = true;
};

struct ContributedTheme {
    std::string label;
    std::string jsonPath;
    std::string extensionId;
};

struct ContributedSnippet {
    std::string language;   // lowercase e.g. "python", "javascript", "cpp", "html", "*"
    std::string prefix;
    std::string body;
    std::string description;
    std::string extensionId;
};

struct InstalledExtension {
    std::string id;
    std::string publisher;
    std::string displayName;
    std::string version;
    std::string installDir;
    std::string sha256;
    bool verifiedPublisher = false;
    bool hasBlockedJsCode = false;
    bool hasSuspiciousPayload = false;
    std::vector<std::string> auditNotes;
    std::vector<ContributedTheme> themes;
    size_t snippetCount = 0;
};

struct ExtensionDetails {
    MarketplaceItem item;
    std::string readmeMarkdown;
    std::string changelogMarkdown;
    std::string license;
    std::string publishedDate;
    std::vector<std::string> categoriesList;
    bool loading = false;
    bool loaded = false;
    std::string error;
};

class ExtensionManager {
public:
    static constexpr size_t MAX_VSIX_DOWNLOAD_BYTES = 24 * 1024 * 1024;  // 24 MB download cap
    static constexpr size_t MAX_UNPACKED_BYTES      = 32 * 1024 * 1024;  // 32 MB anti-ZIP-bomb cap
    static constexpr size_t MAX_ARCHIVE_FILES       = 500;               // 500 files max per VSIX

    explicit ExtensionManager(Platform& platform);
    ~ExtensionManager();

    // Initialization: loads installed declarative extensions (Themes + Snippets) at ~0 MB overhead
    void loadInstalled();

    // OpenVSX Marketplace Search & Live Popular Catalog (async background thread at low priority)
    void loadPopularCatalog();
    void searchMarketplace(const std::string& query);
    void fetchExtensionDetails(const MarketplaceItem& item);
    ExtensionDetails getExtensionDetails(const std::string& extensionId) const;
    void cancelOperations();
    bool isSearching() const { return searching_.load(); }
    bool isInstalling() const { return installing_.load(); }
    std::string statusMessage() const;
    std::vector<MarketplaceItem> searchResultsSnapshot() const;

    // Prepares a local .vsix file for the mandatory "I Trust This Publisher" review modal
    bool inspectLocalVsixForTrust(const std::string& vsixPath, MarketplaceItem& outItem, std::string& outError) const;

    // Security evaluation (typosquatting, verified publisher, download threshold)
    static void evaluateItemSecurity(MarketplaceItem& item);

    // Trusted publisher registry (optional opt-in memory)
    bool isPublisherTrusted(const std::string& publisher) const;
    void markPublisherTrusted(const std::string& publisher);

    // Executes download/extraction ONLY AFTER user explicitly confirms "I Trust This Publisher"
    void installConfirmed(const MarketplaceItem& item, bool rememberPublisher);
    bool uninstallExtension(const std::string& extensionId);
    bool isInstalled(const std::string& extensionId) const;

    // Installed catalog & declarative contributions
    std::vector<InstalledExtension> installedSnapshot() const;
    bool findInstalled(const std::string& extensionId, InstalledExtension& outExt) const;
    std::vector<ContributedTheme> allInstalledThemes() const;
    bool loadExtensionTheme(const std::string& jsonPath, Theme& outTheme) const;

    // Fast snippet lookup integrated into Tiny VS autocomplete (0 background processes!)
    std::vector<ContributedSnippet> findSnippets(const std::string& langName, const std::string& prefix, size_t maxItems = 6) const;

    // Utility: SHA-256 hex digest
    static std::string sha256Hex(const uint8_t* data, size_t len);

private:
    static int levenshtein(const std::string& a, const std::string& b);
    static std::string urlEncode(const std::string& s);
    static bool extractVsixHardened(
        const uint8_t* zipData,
        size_t zipLen,
        const std::string& destDir,
        std::vector<std::string>& outRelFiles,
        std::string& outError
    );
    static bool parsePackageJsonMetadata(
        const std::string& pkgJsonText,
        const std::string& extRootDir,
        const std::vector<std::string>& relFiles,
        InstalledExtension& outExt,
        std::vector<ContributedSnippet>& outSnippets
    );
    static void parseSnippetsJson(
        const std::string& jsonText,
        const std::string& language,
        const std::string& extensionId,
        std::vector<ContributedSnippet>& outSnippets
    );
    static std::string cleanSnippetBody(const std::string& rawBody);

    void loadTrustedPublishers();
    void saveTrustedPublishers() const;
    void saveInstalledIndex() const;
    std::string extensionsRootDir() const;

    Platform& platform_;
    mutable std::mutex mutex_;

    std::vector<MarketplaceItem> searchResults_;
    std::vector<InstalledExtension> installed_;
    std::vector<ContributedSnippet> snippets_;
    std::unordered_set<std::string> trustedPublishers_;
    std::unordered_map<std::string, ExtensionDetails> detailsCache_;
    std::string statusMessage_;
    bool popularLoaded_ = false;

    std::atomic<bool> searching_{false};
    std::atomic<bool> installing_{false};
    std::atomic<bool> cancelFlag_{false};
    std::atomic<bool> detailCancelFlag_{false};
    std::thread searchThread_;
    std::thread installThread_;
    std::thread detailThread_;
};

} // namespace tvs
