#pragma once
// Tiny VS - Hybrid OS mmap + Chunked PieceTree Text Engine, Multi-Cursor & Undo/Redo
// Opens 100MB+ files in <1MB RAM, O(log B) line indexing, full VS Code multi-cursor editing
// MIT License

#include "common.h"
#include "platform.h"
#include <string>
#include <vector>

namespace tvs {

struct TextPos {
    size_t line = 0; // 0-based line
    size_t col  = 0; // 0-based byte column within line
};

struct Cursor {
    size_t anchor = 0;
    size_t head   = 0;
    size_t preferredCol = 0;

    bool hasSelection() const { return anchor != head; }
    size_t selStart() const { return std::min(anchor, head); }
    size_t selEnd() const { return std::max(anchor, head); }
};

struct SearchMatch {
    size_t start = 0;
    size_t end   = 0;
    size_t line  = 0;
};

class PieceTreeDocument {
public:
    static constexpr size_t MMAP_THRESHOLD = 256 * 1024; // 256 KB
    static constexpr size_t CHUNK_SIZE     = 32 * 1024;  // 32 KB piece chunks
    static constexpr size_t SUMMARY_STRIDE = 32;

    PieceTreeDocument();
    ~PieceTreeDocument() = default;

    bool loadFromFile(const std::string& path);
    void loadFromString(const std::string& content, const std::string& virtualName = "Untitled-1");
    bool saveToFile(const std::string& path = "");

    const std::string& filePath() const { return filePath_; }
    std::string displayName() const;
    void setFilePath(const std::string& p) { filePath_ = p; }

    bool isDirty() const { return editVersion_ != savedVersion_; }
    uint64_t version() const { return editVersion_; }
    bool isCrlf() const { return useCrlf_; }
    void setCrlf(bool crlf) { useCrlf_ = crlf; }
    int tabSize() const { return tabSize_; }
    void setTabSize(int sz) { tabSize_ = std::clamp(sz, 1, 8); }

    // Metrics & text retrieval
    size_t totalBytes() const { return totalBytes_; }
    size_t lineCount() const { return totalNewlines_ + 1; }
    std::string getTextRange(size_t offset, size_t length) const;
    std::string getLineText(size_t lineIdx, size_t maxBytes = SIZE_MAX) const;
    void getLineByteRange(size_t lineIdx, size_t& outStart, size_t& outEndWithEol, size_t& outEndNoEol) const;
    std::string getFullText() const;

    // Coordinate mapping
    size_t posToOffset(size_t line, size_t col) const;
    TextPos offsetToPos(size_t offset) const;

    // Primitive buffer mutation (updates pieces + block summaries)
    void rawReplace(size_t offset, size_t deleteLen, const std::string& insertStr);

    // Multi-cursor state
    const std::vector<Cursor>& cursors() const { return cursors_; }
    Cursor primaryCursor() const { return cursors_.empty() ? Cursor{} : cursors_.back(); }
    void setSingleCursor(size_t offset, bool keepAnchor = false);
    void addCursorAt(size_t offset);
    void setBoxCursors(size_t lineA, size_t colA, size_t lineB, size_t colB);
    void normalizeCursors();

    // High-level VS Code editing operations (all multi-cursor & undo-aware!)
    void insertText(const std::string& text, bool allowAutoPairs = true);
    void insertNewlineAutoIndent();
    bool indentOrEmmet(bool shiftTab, const std::string& langId);
    void deleteBackward(bool byWord);
    void deleteForward(bool byWord);

    enum class MoveDir : uint8_t {
        Left, Right, Up, Down,
        Home, End, PageUp, PageDown,
        DocStart, DocEnd
    };
    void moveCursors(MoveDir dir, bool select, bool byWord, int pageLines = 30);
    void selectAll();
    void selectWordAt(size_t offset);
    void expandSelection();
    void shrinkSelection();

    bool addNextOccurrence();
    int  selectAllOccurrences();
    void addCursorVertical(int deltaLine);
    void addCursorsToLineEnds();

    void moveLinesVertical(int deltaLine);
    void copyLinesVertical(int deltaLine);
    void deleteLines();
    void duplicateSelection();
    void toggleLineComment(const std::string& lineCommentToken);
    void toggleBlockComment(const std::string& openTok, const std::string& closeTok);

    // Clipboard helpers (VS Code full-line copy/cut when no selection!)
    std::string getCopyText(bool& outIsFullLine) const;
    std::string cutSelectionOrLine();
    void pasteText(const std::string& text);

    // Undo / Redo
    bool canUndo() const { return !undoStack_.empty(); }
    bool canRedo() const { return !redoStack_.empty(); }
    void undo();
    void redo();

    // Fast In-Document Search & Replace
    std::vector<SearchMatch> findMatches(
        const std::string& query,
        bool matchCase,
        bool wholeWord,
        bool useRegex,
        size_t maxResults = 10000
    ) const;
    bool replaceSingleMatch(const SearchMatch& m, const std::string& replacement);
    int  replaceAllMatches(const std::string& query, const std::string& replacement, bool matchCase, bool wholeWord, bool useRegex);

private:
    struct Piece {
        uint8_t isAdd = 0;
        uint32_t offset = 0;
        uint32_t length = 0;
        uint32_t newlines = 0;
    };

    struct BlockSummary {
        size_t byteOffset = 0;
        size_t lineOffset = 0;
    };

    struct EditOp {
        size_t offset = 0;
        std::string removed;
        std::string inserted;
    };

    struct UndoTransaction {
        std::vector<EditOp> ops;
        std::vector<Cursor> cursorsBefore;
        std::vector<Cursor> cursorsAfter;
        uint64_t timestampMs = 0;
        bool coalescable = false;
    };

    const char* pieceData(const Piece& p) const;
    static uint32_t countNewlines(const char* data, size_t len);
    void rebuildInitialPieces(const char* src, size_t len);
    void rebuildSummaries();
    void locateOffset(size_t targetOffset, size_t& outPieceIdx, size_t& outInPieceOffset) const;
    void locateLineStart(size_t targetLine, size_t& outByteOffset) const;
    void recordTransaction(UndoTransaction&& tx);

    std::string filePath_;
    std::string virtualName_ = "Untitled-1";

    MappedFile mmapFile_;
    std::string originalBuf_;
    bool usingMmap_ = false;
    std::string addBuf_;

    std::vector<Piece> pieces_;
    std::vector<BlockSummary> summaries_;
    size_t totalBytes_ = 0;
    size_t totalNewlines_ = 0;

    bool useCrlf_ =
#ifdef _WIN32
        true;
#else
        false;
#endif
    int tabSize_ = 4;

    uint64_t editVersion_ = 1;
    uint64_t savedVersion_ = 1;

    std::vector<Cursor> cursors_;
    std::vector<std::vector<Cursor>> selectionHistory_;
    std::vector<UndoTransaction> undoStack_;
    std::vector<UndoTransaction> redoStack_;
};

} // namespace tvs
