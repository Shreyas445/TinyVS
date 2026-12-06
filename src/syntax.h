#pragma once
// Tiny VS - 2-Byte/Line Viewport-Lazy Syntax Highlighter, Color Swatches, Outline, Minimap & MD Preview
// MIT License

#include "common.h"
#include "piecetree.h"
#include <string>
#include <vector>

namespace tvs {

enum class LangId : uint8_t {
    PlainText = 0,
    Python,
    Html,
    Css,
    JavaScript,
    Jsx,
    TypeScript,
    Tsx,
    Markdown,
    Cpp,
    C,
    Json,
    Shell,
    Batch,
    PowerShell,
    Rust,
    Go,
    Sql,
    Yaml,
    Toml,
    Xml
};

struct LanguageProfile {
    LangId id = LangId::PlainText;
    const char* name = "Plain Text";
    const char* lineComment = "";
    const char* blockCommentOpen = "";
    const char* blockCommentClose = "";
};

enum class TokenKind : uint8_t {
    Default = 0,
    Keyword,
    ControlFlow,
    TypeName,
    Function,
    Variable,
    Property,
    Constant,
    String,
    Number,
    Comment,
    Tag,
    Attribute,
    Operator,
    Preprocessor,
    Heading
};

struct TokenSpan {
    uint32_t start = 0;
    uint32_t length = 0;
    TokenKind kind = TokenKind::Default;
};

struct InlineColorSwatch {
    uint32_t colOffset = 0;
    Color color;
};

struct DocumentSymbol {
    std::string name;
    std::string kindLabel; // "fn", "class", "tag", "#"
    size_t line = 0;
    int depth = 0;
};

enum class MdBlockKind : uint8_t {
    H1 = 0,
    H2,
    H3,
    Paragraph,
    Bullet,
    Numbered,
    CodeFence,
    Quote,
    Rule
};

struct MdBlock {
    MdBlockKind kind = MdBlockKind::Paragraph;
    std::string text;
    std::string meta; // e.g. language or number label
    size_t sourceLine = 0;
};

class SyntaxHighlighter {
public:
    static LanguageProfile detectLanguage(const std::string& filePath);
    static Color tokenColor(TokenKind kind, const Theme& theme);

    void setLanguage(LangId lang);
    LangId language() const { return lang_; }

    // Synchronizes line-end states up to targetLine (only 2 bytes RAM per line!)
    void syncLineStates(const PieceTreeDocument& doc, size_t upToLine);

    // Tokenizes a single visible line using cached start state
    void tokenizeLine(
        const PieceTreeDocument& doc,
        size_t lineIdx,
        const std::string& lineStr,
        std::vector<TokenSpan>& outTokens,
        std::vector<InlineColorSwatch>& outSwatches
    );

    // Returns true if lineIdx starts a foldable block (indentation or '{' increase)
    static bool isFoldableLine(const PieceTreeDocument& doc, size_t lineIdx, size_t& outFoldEndLine);

    // Extracts Outline & Breadcrumb symbols
    static std::vector<DocumentSymbol> extractSymbols(const PieceTreeDocument& doc, LangId lang);

    // Collects fast identifier + keyword autocomplete candidates matching prefix
    static std::vector<std::string> collectCompletions(
        const PieceTreeDocument& doc,
        LangId lang,
        const std::string& prefix,
        size_t maxItems = 12
    );

    // Parses Markdown into native rich preview blocks (zero DOM/browser overhead)
    static std::vector<MdBlock> parseMarkdownPreview(const PieceTreeDocument& doc);

private:
    enum LineState : uint16_t {
        St_Normal         = 0,
        St_BlockComment   = 1,
        St_HtmlComment    = 2,
        St_HtmlInStyle    = 3,
        St_HtmlInScript   = 4,
        St_PyTripleDouble = 5,
        St_PyTripleSingle = 6,
        St_JsTemplate     = 7
    };

    static uint16_t tokenizeLineInternal(
        LangId lang,
        uint16_t inState,
        const std::string& line,
        std::vector<TokenSpan>* outTokens,
        std::vector<InlineColorSwatch>* outSwatches
    );

    LangId lang_ = LangId::PlainText;
    uint64_t syncedDocVersion_ = 0;
    std::vector<uint16_t> lineEndStates_;
};

class MinimapCache {
public:
    static constexpr int WIDTH = 84;

    void updateIfNeeded(
        const PieceTreeDocument& doc,
        SyntaxHighlighter& syntax,
        const Theme& theme,
        int targetHeight
    );

    int width() const { return WIDTH; }
    int height() const { return height_; }
    const uint32_t* pixels() const { return pixels_.data(); }

private:
    uint64_t cachedVersion_ = 0;
    std::string cachedThemeName_;
    int height_ = 0;
    std::vector<uint32_t> pixels_;
};

} // namespace tvs
