#include "workspace.h"
#include "piecetree.h"
#include <cstdio>
#include <ctime>
#include <fstream>

namespace tvs {

WorkspaceManager::WorkspaceManager(Platform& platform) : platform_(platform) {}

WorkspaceManager::~WorkspaceManager() {
    cancelSearch();
}

bool WorkspaceManager::isSkippedHeavyDir(const std::string& name) {
    std::string low = toLowerAscii(name);
    return low == ".git" || low == "node_modules" || low == ".next" ||
           low == "__pycache__" || low == ".venv" || low == "venv" ||
           low == "target" || low == ".gradle" || low == ".tinyvs";
}

bool WorkspaceManager::openFolder(const std::string& folderPath) {
    if (folderPath.empty() || !Platform::isDirectory(folderPath)) return false;
    cancelSearch();

    rootPath_ = folderPath;
    while (rootPath_.size() > 3 && (rootPath_.back() == '/' || rootPath_.back() == '\\')) {
        rootPath_.pop_back();
    }

    rootNode_ = ExplorerNode{};
    rootNode_.name = getFileName(rootPath_);
    if (rootNode_.name.empty()) rootNode_.name = rootPath_;
    rootNode_.fullPath = rootPath_;
    rootNode_.depth = 0;
    rootNode_.isDir = true;
    rootNode_.expanded = true;

    quickIndexReady_ = false;
    indexedRelFiles_.clear();

    refreshGitStatus();
    loadNodeChildren(rootNode_);
    rebuildFlatList();
    return true;
}

void WorkspaceManager::closeFolder() {
    cancelSearch();
    rootPath_.clear();
    rootNode_ = ExplorerNode{};
    flatItems_.clear();
    gitBranch_.clear();
    gitModifiedCount_ = 0;
    gitStates_.clear();
    quickIndexReady_ = false;
    indexedRelFiles_.clear();
}

std::string WorkspaceManager::toRelativePath(const std::string& fullPath) const {
    if (rootPath_.empty()) return fullPath;
    if (fullPath.size() > rootPath_.size() &&
        toLowerAscii(fullPath.substr(0, rootPath_.size())) == toLowerAscii(rootPath_)) {
        size_t p = rootPath_.size();
        if (fullPath[p] == '/' || fullPath[p] == '\\') ++p;
        return fullPath.substr(p);
    }
    return fullPath;
}

void WorkspaceManager::loadNodeChildren(ExplorerNode& node) {
    node.children.clear();
    node.childrenLoaded = true;
    std::vector<DirEntry> entries;
    if (!Platform::listDirectory(node.fullPath, entries)) return;

    node.children.reserve(entries.size());
    for (const DirEntry& de : entries) {
        if (de.name == ".git" || de.name == ".tinyvs") continue;
        ExplorerNode child;
        child.name = de.name;
        child.fullPath = joinPath(node.fullPath, de.name);
        child.depth = node.depth + 1;
        child.isDir = de.isDir;
        child.expanded = false;
        child.childrenLoaded = false;
        child.gitState = getGitFileState(child.fullPath);
        if (de.isDir && isSkippedHeavyDir(de.name)) {
            child.gitState = GitFileState::Ignored;
        }
        node.children.push_back(std::move(child));
    }
}

void WorkspaceManager::toggleDirectory(ExplorerNode* node) {
    if (!node || !node->isDir) return;
    node->expanded = !node->expanded;
    if (node->expanded && !node->childrenLoaded) {
        loadNodeChildren(*node);
    }
    rebuildFlatList();
}

void WorkspaceManager::refreshTree() {
    if (rootPath_.empty()) return;
    refreshGitStatus();
    loadNodeChildren(rootNode_);
    rebuildFlatList();
    quickIndexReady_ = false;
}

void WorkspaceManager::rebuildFlatList() {
    flatItems_.clear();
    if (rootPath_.empty()) return;
    for (ExplorerNode& c : rootNode_.children) {
        appendFlatRecursive(c);
    }
}

void WorkspaceManager::appendFlatRecursive(ExplorerNode& node) {
    node.gitState = getGitFileState(node.fullPath);
    flatItems_.push_back(FlatTreeItem{&node});
    if (node.isDir && node.expanded) {
        for (ExplorerNode& child : node.children) {
            appendFlatRecursive(child);
        }
    }
}

bool WorkspaceManager::createNewFile(const std::string& relOrFullPath) {
    if (relOrFullPath.empty()) return false;
    std::string full = (relOrFullPath.find(':') != std::string::npos || relOrFullPath[0] == '/')
                           ? relOrFullPath
                           : joinPath(rootPath_.empty() ? Platform::getCurrentWorkingDir() : rootPath_, relOrFullPath);
    Platform::createDirectories(getParentPath(full));
    std::ofstream out(full, std::ios::binary | std::ios::app);
    if (!out) return false;
    out.close();
    refreshTree();
    return true;
}

bool WorkspaceManager::createNewFolder(const std::string& relOrFullPath) {
    if (relOrFullPath.empty()) return false;
    std::string full = (relOrFullPath.find(':') != std::string::npos || relOrFullPath[0] == '/')
                           ? relOrFullPath
                           : joinPath(rootPath_.empty() ? Platform::getCurrentWorkingDir() : rootPath_, relOrFullPath);
    bool ok = Platform::createDirectories(full);
    refreshTree();
    return ok;
}

void WorkspaceManager::refreshGitStatus() {
    gitBranch_.clear();
    gitStates_.clear();
    gitModifiedCount_ = 0;
    if (rootPath_.empty()) return;

    // Instant zero-process .git/HEAD reader!
    std::string headFile = joinPath(joinPath(rootPath_, ".git"), "HEAD");
    std::ifstream in(headFile);
    if (!in) return;
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
        line.pop_back();
    }
    const std::string refPrefix = "ref: refs/heads/";
    if (line.rfind(refPrefix, 0) == 0) {
        gitBranch_ = line.substr(refPrefix.size());
    } else if (line.size() >= 7) {
        gitBranch_ = line.substr(0, 7);
    }
}

GitFileState WorkspaceManager::getGitFileState(const std::string& fullPath) const {
    auto it = gitStates_.find(toLowerAscii(fullPath));
    if (it != gitStates_.end()) return it->second;
    return GitFileState::Clean;
}

void WorkspaceManager::ensureQuickOpenIndex() {
    if (quickIndexReady_ || rootPath_.empty()) return;
    quickIndexReady_ = true;
    indexedRelFiles_.clear();

    // Bounded iterative directory walk (skips heavy node_modules/.git, caps at 25,000 files)
    std::vector<std::string> stack;
    stack.push_back(rootPath_);
    while (!stack.empty() && indexedRelFiles_.size() < 25000) {
        std::string cur = std::move(stack.back());
        stack.pop_back();
        std::vector<DirEntry> entries;
        if (!Platform::listDirectory(cur, entries)) continue;
        for (const DirEntry& e : entries) {
            std::string full = joinPath(cur, e.name);
            if (e.isDir) {
                if (!isSkippedHeavyDir(e.name)) stack.push_back(std::move(full));
            } else {
                indexedRelFiles_.push_back(toRelativePath(full));
            }
        }
    }
}

int WorkspaceManager::fuzzyScore(const std::string& pat, const std::string& cand) {
    if (pat.empty()) return 1;
    size_t pi = 0;
    int score = 0;
    int streak = 0;
    for (size_t ci = 0; ci < cand.size() && pi < pat.size(); ++ci) {
        if (cand[ci] == pat[pi]) {
            score += 10 + streak * 6;
            if (ci == 0 || cand[ci - 1] == '/' || cand[ci - 1] == '\\' || cand[ci - 1] == '_' || cand[ci - 1] == '-') {
                score += 15; // Boundary bonus
            }
            ++streak;
            ++pi;
        } else {
            streak = 0;
        }
    }
    if (pi < pat.size()) return -1;
    // Prefer shorter filenames
    score -= static_cast<int>(cand.size() / 4);
    return std::max(1, score);
}

std::vector<QuickOpenEntry> WorkspaceManager::queryQuickOpen(const std::string& query, size_t maxResults) {
    ensureQuickOpenIndex();
    std::string qLow = toLowerAscii(query);
    std::vector<QuickOpenEntry> matches;
    matches.reserve(128);

    for (const std::string& rel : indexedRelFiles_) {
        int sc = fuzzyScore(qLow, toLowerAscii(rel));
        if (sc > 0) {
            matches.push_back(QuickOpenEntry{rel, joinPath(rootPath_, rel), sc});
        }
    }

    std::sort(matches.begin(), matches.end(), [](const QuickOpenEntry& a, const QuickOpenEntry& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.relPath.size() < b.relPath.size();
    });
    if (matches.size() > maxResults) matches.resize(maxResults);
    return matches;
}

void WorkspaceManager::cancelSearch() {
    searchCancel_.store(true);
    if (searchThread_.joinable()) {
        searchThread_.join();
    }
    searchRunning_.store(false);
}

void WorkspaceManager::startSearchInFiles(
    const std::string& query,
    bool matchCase,
    bool wholeWord,
    bool useRegex
) {
    cancelSearch();
    {
        std::lock_guard<std::mutex> lk(searchMutex_);
        searchHits_.clear();
    }
    filesScanned_.store(0);
    if (query.empty() || rootPath_.empty()) return;

    ensureQuickOpenIndex();
    std::vector<std::string> filesCopy = indexedRelFiles_;
    std::string rootCopy = rootPath_;

    searchCancel_.store(false);
    searchRunning_.store(true);

    searchThread_ = std::thread([this, filesCopy, rootCopy, query, matchCase, wholeWord, useRegex]() {
        // Run below normal priority so background grep NEVER slows down UI or other PC apps!
        Platform::setBackgroundThreadPriority();

        for (const std::string& rel : filesCopy) {
            if (searchCancel_.load()) break;
            std::string full = joinPath(rootCopy, rel);
            uint64_t fsz = Platform::getFileSize(full);
            if (fsz == 0 || fsz > 8 * 1024 * 1024) continue; // Skip >8MB binaries/blobs

            std::ifstream in(full, std::ios::binary);
            if (!in) continue;
            std::string buf(static_cast<size_t>(fsz), '\0');
            in.read(&buf[0], static_cast<std::streamsize>(fsz));

            // Skip binary files containing null bytes in first 512 bytes
            size_t checkLen = std::min<size_t>(buf.size(), 512);
            if (std::memchr(buf.data(), '\0', checkLen) != nullptr) continue;

            filesScanned_.fetch_add(1);

            PieceTreeDocument tmpDoc;
            tmpDoc.loadFromString(buf, rel);
            auto matches = tmpDoc.findMatches(query, matchCase, wholeWord, useRegex, 200);
            if (!matches.empty()) {
                std::lock_guard<std::mutex> lk(searchMutex_);
                for (const auto& m : matches) {
                    if (searchHits_.size() >= 2500) {
                        searchCancel_.store(true);
                        break;
                    }
                    TextPos tp = tmpDoc.offsetToPos(m.start);
                    std::string preview = tmpDoc.getLineText(tp.line);
                    if (preview.size() > 140) preview = preview.substr(0, 140) + "...";
                    searchHits_.push_back(WorkspaceSearchHit{
                        full, rel, tp.line, tp.col, m.end - m.start, std::move(preview)
                    });
                }
            }
        }

        searchRunning_.store(false);
        platform_.wakeEventLoop();
    });
}

std::vector<WorkspaceSearchHit> WorkspaceManager::getSearchResultsSnapshot(size_t& outFilesScanned) const {
    outFilesScanned = filesScanned_.load();
    std::lock_guard<std::mutex> lk(searchMutex_);
    return searchHits_;
}

int WorkspaceManager::replaceAllInFiles(
    const std::string& query,
    const std::string& replacement,
    bool matchCase,
    bool wholeWord
) {
    if (query.empty() || rootPath_.empty()) return 0;
    ensureQuickOpenIndex();
    int totalReplaced = 0;

    for (const std::string& rel : indexedRelFiles_) {
        std::string full = joinPath(rootPath_, rel);
        uint64_t fsz = Platform::getFileSize(full);
        if (fsz == 0 || fsz > 4 * 1024 * 1024) continue;
        PieceTreeDocument doc;
        if (!doc.loadFromFile(full)) continue;
        int n = doc.replaceAllMatches(query, replacement, matchCase, wholeWord, false);
        if (n > 0) {
            doc.saveToFile(full);
            totalReplaced += n;
        }
    }
    return totalReplaced;
}

void WorkspaceManager::recordTimelineSnapshot(const std::string& filePath, const std::string& content) {
    if (filePath.empty() || content.size() > 512 * 1024) return; // Keep timeline featherlight
    std::string baseDir = joinPath(Platform::getAppConfigDir(), "timeline");
    uint64_t pathHash = fnv1aBytes(fnv1aInit(), filePath.data(), filePath.size());
    char hashHex[32];
    std::snprintf(hashHex, sizeof(hashHex), "%016llx", static_cast<unsigned long long>(pathHash));
    std::string slotDir = joinPath(baseDir, hashHex);
    Platform::createDirectories(slotDir);

    std::time_t now = std::time(nullptr);
    struct std::tm* tmv = std::localtime(&now);
    char stamp[64];
    if (tmv) {
        std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", tmv);
    } else {
        std::snprintf(stamp, sizeof(stamp), "%llu", static_cast<unsigned long long>(now));
    }
    std::string snapFile = joinPath(slotDir, std::string(stamp) + "_" + getFileName(filePath));
    std::ofstream out(snapFile, std::ios::binary | std::ios::trunc);
    if (out) {
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
}

std::vector<TimelineEntry> WorkspaceManager::getTimelineForFile(const std::string& filePath) const {
    std::vector<TimelineEntry> entries;
    if (filePath.empty()) return entries;
    std::string baseDir = joinPath(Platform::getAppConfigDir(), "timeline");
    uint64_t pathHash = fnv1aBytes(fnv1aInit(), filePath.data(), filePath.size());
    char hashHex[32];
    std::snprintf(hashHex, sizeof(hashHex), "%016llx", static_cast<unsigned long long>(pathHash));
    std::string slotDir = joinPath(baseDir, hashHex);

    std::vector<DirEntry> raw;
    if (!Platform::listDirectory(slotDir, raw)) return entries;
    for (auto it = raw.rbegin(); it != raw.rend() && entries.size() < 15; ++it) {
        if (it->isDir) continue;
        std::string label = it->name.size() >= 15
                                ? (it->name.substr(9, 2) + ":" + it->name.substr(11, 2) + ":" + it->name.substr(13, 2) + " Saved")
                                : it->name;
        entries.push_back(TimelineEntry{label, joinPath(slotDir, it->name), it->size});
    }
    return entries;
}

} // namespace tvs
