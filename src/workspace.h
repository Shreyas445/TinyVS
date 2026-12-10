#pragma once
// Tiny VS - Lazy Virtualized Workspace Tree, Git Reader, Timeline, Fuzzy Quick Open & Streaming Search
// Zero RAM bloat on 50,000-file repos; background search runs at low priority so PC never lags!
// MIT License

#include "common.h"
#include "platform.h"
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace tvs {

enum class GitFileState : uint8_t {
    Clean = 0,
    Modified,
    Added,
    Untracked,
    Deleted,
    Ignored
};

struct ExplorerNode {
    std::string name;
    std::string fullPath;
    int depth = 0;
    bool isDir = false;
    bool expanded = false;
    bool childrenLoaded = false;
    GitFileState gitState = GitFileState::Clean;
    std::vector<ExplorerNode> children;
};

struct FlatTreeItem {
    ExplorerNode* node = nullptr;
};

struct WorkspaceSearchHit {
    std::string filePath;
    std::string relPath;
    size_t line = 0;     // 0-based
    size_t col  = 0;     // 0-based
    size_t matchLen = 0;
    std::string previewLine;
};

struct TimelineEntry {
    std::string timestampLabel;
    std::string snapshotPath;
    uint64_t bytes = 0;
};

struct QuickOpenEntry {
    std::string relPath;
    std::string fullPath;
    int score = 0;
};

struct GitChangeEntry {
    std::string relPath;
    std::string fullPath;
    char statusChar = 'M'; // 'M', 'A', 'U', 'D', 'R'
    bool staged = false;
    GitFileState state = GitFileState::Clean;
};

struct GitSnapshot {
    bool isRepo = false;
    std::string branch;
    std::vector<std::string> branches;
    std::vector<GitChangeEntry> staged;
    std::vector<GitChangeEntry> unstaged;
    int totalChanges = 0;
};

class WorkspaceManager {
public:
    explicit WorkspaceManager(Platform& platform);
    ~WorkspaceManager();

    bool openFolder(const std::string& folderPath);
    void closeFolder();
    bool hasFolder() const { return !rootPath_.empty(); }
    const std::string& rootPath() const { return rootPath_; }
    std::string rootName() const { return getFileName(rootPath_); }
    std::string toRelativePath(const std::string& fullPath) const;

    // Virtualized Explorer flat visible row list (lazily expands folders on click!)
    void toggleDirectory(ExplorerNode* node);
    void refreshTree();
    const std::vector<FlatTreeItem>& flatItems() const { return flatItems_; }

    // Create new file / folder directly inside workspace
    bool createNewFile(const std::string& relOrFullPath);
    bool createNewFolder(const std::string& relOrFullPath);

    // Lightweight Git status & branch reader (reads .git/HEAD & refs directly + async git status)
    void refreshGitStatus();
    std::string gitBranch() const;
    GitSnapshot gitSnapshot() const;
    GitFileState getGitFileState(const std::string& fullPath) const;
    int modifiedCount() const;
    void gitStageFile(const std::string& relPath);
    void gitUnstageFile(const std::string& relPath);
    void gitStageAll();
    void gitUnstageAll();
    void gitCommit(const std::string& message);
    void gitCheckoutBranch(const std::string& branchName);
    std::string gitLastStatusMessage() const;

    // Fuzzy Quick Open (Ctrl+P)
    std::vector<QuickOpenEntry> queryQuickOpen(const std::string& query, size_t maxResults = 30);

    // Background Low-Priority Streaming Find in Files (Ctrl+Shift+F)
    void startSearchInFiles(
        const std::string& query,
        bool matchCase,
        bool wholeWord,
        bool useRegex
    );
    void cancelSearch();
    bool isSearching() const { return searchRunning_.load(); }
    std::vector<WorkspaceSearchHit> getSearchResultsSnapshot(size_t& outFilesScanned) const;
    int replaceAllInFiles(const std::string& query, const std::string& replacement, bool matchCase, bool wholeWord);

    // Local Timeline snapshots (saved automatically into .tinyvs/timeline on Ctrl+S)
    void recordTimelineSnapshot(const std::string& filePath, const std::string& content);
    std::vector<TimelineEntry> getTimelineForFile(const std::string& filePath) const;

private:
    void loadNodeChildren(ExplorerNode& node);
    void rebuildFlatList();
    void appendFlatRecursive(ExplorerNode& node);
    void ensureQuickOpenIndex();
    void readDotGitInstant(const std::string& repoRoot, std::string& outBranch, std::vector<std::string>& outBranches, bool& outIsRepo) const;
    void refreshGitStatusSync(const std::string& repoRoot);
    void runGitActionAsync(const std::string& gitArgs, const std::string& successMsg);
    static std::string normalizeGitPathKey(const std::string& path);
    static bool isSkippedHeavyDir(const std::string& dirName);
    static int fuzzyScore(const std::string& patternLower, const std::string& candidateLower);

    Platform& platform_;
    std::string rootPath_;
    ExplorerNode rootNode_;
    std::vector<FlatTreeItem> flatItems_;

    mutable std::mutex gitMutex_;
    bool gitIsRepo_ = false;
    std::string gitBranch_;
    std::vector<std::string> gitBranches_;
    std::vector<GitChangeEntry> gitStaged_;
    std::vector<GitChangeEntry> gitUnstaged_;
    int gitModifiedCount_ = 0;
    std::unordered_map<std::string, GitFileState> gitStates_;
    std::string gitLastMessage_;
    std::atomic<bool> gitBusy_{false};
    std::thread gitThread_;

    bool quickIndexReady_ = false;
    std::vector<std::string> indexedRelFiles_;

    std::atomic<bool> searchRunning_{false};
    std::atomic<bool> searchCancel_{false};
    std::atomic<size_t> filesScanned_{0};
    mutable std::mutex searchMutex_;
    std::vector<WorkspaceSearchHit> searchHits_;
    std::thread searchThread_;
};

} // namespace tvs
