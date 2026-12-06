#include "syntax.h"
#include <unordered_set>

namespace tvs {

namespace {

static bool isIdentStart(char c) {
    unsigned char u = static_cast<unsigned char>(c);
    return std::isalpha(u) || u == '_' || u == '$';
}

static bool isIdentCont(char c) {
    unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) || u == '_' || u == '$' || u == '-';
}

static int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static void scanCssSwatches(const std::string& s, std::vector<InlineColorSwatch>& out) {
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '#' && (i == 0 || !isIdentStart(s[i - 1]))) {
            size_t n = 0;
            while (i + 1 + n < s.size() && hexVal(s[i + 1 + n]) >= 0 && n < 8) ++n;
            bool boundary = (i + 1 + n >= s.size()) || !std::isalnum(static_cast<unsigned char>(s[i + 1 + n]));
            if (boundary && (n == 3 || n == 6 || n == 8)) {
                uint8_t r = 0, g = 0, b = 0, a = 255;
                if (n == 3) {
                    r = static_cast<uint8_t>(hexVal(s[i + 1]) * 17);
                    g = static_cast<uint8_t>(hexVal(s[i + 2]) * 17);
                    b = static_cast<uint8_t>(hexVal(s[i + 3]) * 17);
                } else {
                    r = static_cast<uint8_t>((hexVal(s[i + 1]) << 4) | hexVal(s[i + 2]));
                    g = static_cast<uint8_t>((hexVal(s[i + 3]) << 4) | hexVal(s[i + 4]));
                    b = static_cast<uint8_t>((hexVal(s[i + 5]) << 4) | hexVal(s[i + 6]));
                    if (n == 8) a = static_cast<uint8_t>((hexVal(s[i + 7]) << 4) | hexVal(s[i + 8]));
                }
                out.push_back(InlineColorSwatch{static_cast<uint32_t>(i), Color(r, g, b, a)});
                i += n;
            }
        }
    }
}

static TokenKind classifyKeyword(LangId lang, const std::string& word) {
    // Control flow keywords across C++/JS/TS/Py/Rust/Go
    static const std::unordered_set<std::string> kControl = {
        "if","else","elif","for","while","do","switch","case","default","break",
        "continue","return","try","catch","finally","throw","raise","except",
        "with","yield","await","async","match","goto","pass","import","from","export","as","include"
    };
    if (kControl.count(word)) return TokenKind::ControlFlow;

    static const std::unordered_set<std::string> kConstants = {
        "true","false","null","nullptr","None","True","False","undefined","NaN","Infinity","nil"
    };
    if (kConstants.count(word)) return TokenKind::Constant;

    static const std::unordered_set<std::string> kTypes = {
        "int","long","short","char","void","bool","float","double","unsigned","signed",
        "size_t","uint8_t","uint16_t","uint32_t","uint64_t","int8_t","int16_t","int32_t","int64_t",
        "string","wstring","vector","map","unordered_map","set","array","auto",
        "number","boolean","any","unknown","never","object","symbol","bigint",
        "str","list","dict","tuple","bytes","i8","i16","i32","i64","u8","u16","u32","u64","usize","f32","f64"
    };
    if (kTypes.count(word)) return TokenKind::TypeName;

    static const std::unordered_set<std::string> kKeywords = {
        "class","struct","enum","union","namespace","template","typename","public","private","protected",
        "virtual","override","final","const","constexpr","static","inline","explicit","friend","operator",
        "new","delete","this","self","super","sizeof","typedef","using",
        "function","var","let","interface","type","implements","extends","readonly","typeof","instanceof","in","of",
        "def","lambda","global","nonlocal","del","is","and","or","not",
        "fn","pub","mut","impl","trait","mod","use","crate","where","move","ref",
        "func","package","chan","defer","go","select","map",
        "SELECT","FROM","WHERE","INSERT","INTO","VALUES","UPDATE","SET","DELETE","JOIN","LEFT","INNER","CREATE","TABLE","ORDER","BY","GROUP","LIMIT",
        "echo","set","setlocal","endlocal","call","exit","pause","exist","errorlevel","rem","REM"
    };
    if (kKeywords.count(word)) return TokenKind::Keyword;

    if (lang != LangId::Html && lang != LangId::Css && !word.empty() &&
        std::isupper(static_cast<unsigned char>(word[0]))) {
        return TokenKind::TypeName;
    }
    return TokenKind::Variable;
}

} // namespace

LanguageProfile SyntaxHighlighter::detectLanguage(const std::string& filePath) {
    std::string fname = toLowerAscii(getFileName(filePath));
    std::string ext = getExtensionLower(fname);

    if (ext == "py" || ext == "pyw" || ext == "pyi") return {LangId::Python, "Python", "#", "", ""};
    if (ext == "html" || ext == "htm") return {LangId::Html, "HTML", "", "<!--", "-->"};
    if (ext == "css" || ext == "scss" || ext == "less") return {LangId::Css, "CSS", "//", "/*", "*/"};
    if (ext == "js" || ext == "mjs" || ext == "cjs") return {LangId::JavaScript, "JavaScript", "//", "/*", "*/"};
    if (ext == "jsx") return {LangId::Jsx, "JavaScript JSX", "//", "/*", "*/"};
    if (ext == "ts" || ext == "mts") return {LangId::TypeScript, "TypeScript", "//", "/*", "*/"};
    if (ext == "tsx") return {LangId::Tsx, "TypeScript JSX", "//", "/*", "*/"};
    if (ext == "md" || ext == "mdx" || ext == "markdown") return {LangId::Markdown, "Markdown", "", "<!--", "-->"};
    if (ext == "cpp" || ext == "cc" || ext == "cxx" || ext == "hpp" || ext == "hxx") return {LangId::Cpp, "C++", "//", "/*", "*/"};
    if (ext == "c" || ext == "h") return {LangId::C, "C", "//", "/*", "*/"};
    if (ext == "json" || ext == "jsonc") return {LangId::Json, "JSON", "//", "/*", "*/"};
    if (ext == "sh" || ext == "bash" || ext == "zsh" || fname == "makefile" || fname == "dockerfile") return {LangId::Shell, "Shell Script", "#", "", ""};
    if (ext == "bat" || ext == "cmd") return {LangId::Batch, "Batch", "::", "", ""};
    if (ext == "ps1" || ext == "psm1") return {LangId::PowerShell, "PowerShell", "#", "<#", "#>"};
    if (ext == "rs") return {LangId::Rust, "Rust", "//", "/*", "*/"};
    if (ext == "go") return {LangId::Go, "Go", "//", "/*", "*/"};
    if (ext == "sql") return {LangId::Sql, "SQL", "--", "/*", "*/"};
    if (ext == "yml" || ext == "yaml") return {LangId::Yaml, "YAML", "#", "", ""};
    if (ext == "toml" || ext == "ini" || fname == ".gitignore" || fname == ".env") return {LangId::Toml, "Config", "#", "", ""};
    if (ext == "xml" || ext == "svg" || ext == "manifest") return {LangId::Xml, "XML", "", "<!--", "-->"};
    return {LangId::PlainText, "Plain Text", "", "", ""};
}

Color SyntaxHighlighter::tokenColor(TokenKind kind, const Theme& t) {
    switch (kind) {
        case TokenKind::Keyword:      return t.synKeyword;
        case TokenKind::ControlFlow:  return t.synControl;
        case TokenKind::TypeName:     return t.synType;
        case TokenKind::Function:     return t.synFunction;
        case TokenKind::Variable:     return t.synVariable;
        case TokenKind::Property:     return t.synProperty;
        case TokenKind::Constant:     return t.synConstant;
        case TokenKind::String:       return t.synString;
        case TokenKind::Number:       return t.synNumber;
        case TokenKind::Comment:      return t.synComment;
        case TokenKind::Tag:          return t.synTag;
        case TokenKind::Attribute:    return t.synAttribute;
        case TokenKind::Operator:     return t.synOperator;
        case TokenKind::Preprocessor: return t.synPreprocessor;
        case TokenKind::Heading:      return t.synHeading;
        default:                      return t.synDefault;
    }
}

void SyntaxHighlighter::setLanguage(LangId lang) {
    if (lang_ != lang) {
        lang_ = lang;
        syncedDocVersion_ = 0;
        lineEndStates_.clear();
    }
}

void SyntaxHighlighter::syncLineStates(const PieceTreeDocument& doc, size_t upToLine) {
    if (doc.version() != syncedDocVersion_) {
        lineEndStates_.clear();
        syncedDocVersion_ = doc.version();
    }
    size_t target = std::min(upToLine + 1, doc.lineCount());
    // Cap state sync on multi-million-line logs so scrolling bottom stays instant
    if (target > 50000) return;

    while (lineEndStates_.size() < target) {
        size_t idx = lineEndStates_.size();
        uint16_t prevState = (idx == 0) ? static_cast<uint16_t>(St_Normal) : lineEndStates_[idx - 1];
        std::string line = doc.getLineText(idx, 1024);
        uint16_t nextState = tokenizeLineInternal(lang_, prevState, line, nullptr, nullptr);
        lineEndStates_.push_back(nextState);
    }
}

void SyntaxHighlighter::tokenizeLine(
    const PieceTreeDocument& doc,
    size_t lineIdx,
    const std::string& lineStr,
    std::vector<TokenSpan>& outTokens,
    std::vector<InlineColorSwatch>& outSwatches
) {
    outTokens.clear();
    outSwatches.clear();
    if (lineStr.empty()) return;

    syncLineStates(doc, lineIdx);
    uint16_t inState = (lineIdx > 0 && lineIdx - 1 < lineEndStates_.size())
                           ? lineEndStates_[lineIdx - 1]
                           : static_cast<uint16_t>(St_Normal);
    tokenizeLineInternal(lang_, inState, lineStr, &outTokens, &outSwatches);
}

uint16_t SyntaxHighlighter::tokenizeLineInternal(
    LangId baseLang,
    uint16_t state,
    const std::string& s,
    std::vector<TokenSpan>* outTokens,
    std::vector<InlineColorSwatch>* outSwatches
) {
    auto emit = [&](size_t start, size_t len, TokenKind kind) {
        if (!outTokens || len == 0) return;
        if (!outTokens->empty() && outTokens->back().kind == kind &&
            outTokens->back().start + outTokens->back().length == start) {
            outTokens->back().length += static_cast<uint32_t>(len);
        } else {
            outTokens->push_back(TokenSpan{static_cast<uint32_t>(start), static_cast<uint32_t>(len), kind});
        }
    };

    const size_t n = s.size();
    LangId lang = baseLang;
    if (state == St_HtmlInStyle) lang = LangId::Css;
    else if (state == St_HtmlInScript) lang = LangId::JavaScript;

    if (outSwatches && (lang == LangId::Css || lang == LangId::Html || lang == LangId::Jsx ||
                        lang == LangId::Tsx || lang == LangId::Json || lang == LangId::Toml)) {
        scanCssSwatches(s, *outSwatches);
    }

    // Markdown fast path
    if (lang == LangId::Markdown) {
        size_t ns = 0;
        while (ns < n && s[ns] == ' ') ++ns;
        if (ns < n && s[ns] == '#') {
            emit(0, n, TokenKind::Heading);
            return state;
        }
        if (ns < n && s[ns] == '>') {
            emit(0, n, TokenKind::Comment);
            return state;
        }
        size_t i = 0;
        while (i < n) {
            if (s[i] == '`') {
                size_t j = i + 1;
                while (j < n && s[j] != '`') ++j;
                if (j < n) ++j;
                emit(i, j - i, TokenKind::String);
                i = j;
            } else if (s.compare(i, 2, "**") == 0) {
                size_t j = s.find("**", i + 2);
                if (j != std::string::npos) {
                    emit(i, j + 2 - i, TokenKind::Keyword);
                    i = j + 2;
                } else {
                    emit(i, 2, TokenKind::Operator);
                    i += 2;
                }
            } else {
                emit(i, 1, TokenKind::Default);
                ++i;
            }
        }
        return state;
    }

    size_t i = 0;

    // Handle active multi-line states first
    while (i < n) {
        if (state == St_BlockComment) {
            size_t end = s.find("*/", i);
            if (end == std::string::npos) {
                emit(i, n - i, TokenKind::Comment);
                return St_BlockComment;
            }
            emit(i, end + 2 - i, TokenKind::Comment);
            i = end + 2;
            state = St_Normal;
            continue;
        }
        if (state == St_HtmlComment) {
            size_t end = s.find("-->", i);
            if (end == std::string::npos) {
                emit(i, n - i, TokenKind::Comment);
                return St_HtmlComment;
            }
            emit(i, end + 3 - i, TokenKind::Comment);
            i = end + 3;
            state = St_Normal;
            continue;
        }
        if (state == St_PyTripleDouble || state == St_PyTripleSingle) {
            const char* delim = (state == St_PyTripleDouble) ? "\"\"\"" : "'''";
            size_t end = s.find(delim, i);
            if (end == std::string::npos) {
                emit(i, n - i, TokenKind::String);
                return state;
            }
            emit(i, end + 3 - i, TokenKind::String);
            i = end + 3;
            state = St_Normal;
            continue;
        }
        if (state == St_JsTemplate) {
            size_t j = i;
            while (j < n) {
                if (s[j] == '\\') { j += 2; continue; }
                if (s[j] == '`') { ++j; state = St_Normal; break; }
                ++j;
            }
            emit(i, std::min(j, n) - i, TokenKind::String);
            i = std::min(j, n);
            if (state == St_JsTemplate) return St_JsTemplate;
            continue;
        }

        // Check closing </style> or </script> when inside embedded HTML blocks
        if (baseLang == LangId::Html && (state == St_HtmlInStyle || state == St_HtmlInScript)) {
            std::string lowRest = toLowerAscii(s.substr(i, std::min<size_t>(12, n - i)));
            if ((state == St_HtmlInStyle && lowRest.rfind("</style", 0) == 0) ||
                (state == St_HtmlInScript && lowRest.rfind("</script", 0) == 0)) {
                state = St_Normal;
                lang = LangId::Html;
            }
        }

        // HTML / XML Tag scanner
        if (lang == LangId::Html || lang == LangId::Xml) {
            if (s.compare(i, 4, "<!--") == 0) {
                state = St_HtmlComment;
                continue;
            }
            if (s[i] == '<') {
                size_t tagStart = i++;
                if (i < n && (s[i] == '/' || s[i] == '!')) ++i;
                emit(tagStart, i - tagStart, TokenKind::Operator);
                size_t nameStart = i;
                while (i < n && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '-' || s[i] == ':' || s[i] == '_')) ++i;
                std::string tagName = toLowerAscii(s.substr(nameStart, i - nameStart));
                emit(nameStart, i - nameStart, TokenKind::Tag);

                bool selfClosed = false;
                while (i < n && s[i] != '>') {
                    if (std::isspace(static_cast<unsigned char>(s[i]))) {
                        emit(i, 1, TokenKind::Default);
                        ++i;
                    } else if (s[i] == '"' || s[i] == '\'') {
                        char q = s[i];
                        size_t qs = i++;
                        while (i < n && s[i] != q) { if (s[i] == '\\') ++i; ++i; }
                        if (i < n) ++i;
                        emit(qs, i - qs, TokenKind::String);
                    } else if (s[i] == '=' || s[i] == '/') {
                        if (s[i] == '/') selfClosed = true;
                        emit(i, 1, TokenKind::Operator);
                        ++i;
                    } else {
                        size_t as = i;
                        while (i < n && !std::isspace(static_cast<unsigned char>(s[i])) && s[i] != '=' && s[i] != '>' && s[i] != '/') ++i;
                        emit(as, i - as, TokenKind::Attribute);
                    }
                }
                if (i < n && s[i] == '>') {
                    emit(i, 1, TokenKind::Operator);
                    ++i;
                    if (lang == LangId::Html && !selfClosed && s[tagStart + 1] != '/') {
                        if (tagName == "style") { state = St_HtmlInStyle; lang = LangId::Css; }
                        else if (tagName == "script") { state = St_HtmlInScript; lang = LangId::JavaScript; }
                    }
                }
                continue;
            }
            size_t txt = i;
            while (i < n && s[i] != '<') ++i;
            emit(txt, i - txt, TokenKind::Default);
            continue;
        }

        char c = s[i];

        // Whitespace
        if (std::isspace(static_cast<unsigned char>(c))) {
            size_t ws = i;
            while (i < n && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
            emit(ws, i - ws, TokenKind::Default);
            continue;
        }

        // Preprocessor (#include / #define in C/C++)
        if ((lang == LangId::Cpp || lang == LangId::C) && c == '#') {
            emit(i, n - i, TokenKind::Preprocessor);
            break;
        }

        // Line & block comments
        if ((lang == LangId::Python || lang == LangId::Shell || lang == LangId::PowerShell ||
             lang == LangId::Yaml || lang == LangId::Toml) && c == '#') {
            emit(i, n - i, TokenKind::Comment);
            break;
        }
        if (lang == LangId::Batch && (s.compare(i, 2, "::") == 0 ||
            (i + 3 <= n && toLowerAscii(s.substr(i, 3)) == "rem" && (i + 3 == n || std::isspace(static_cast<unsigned char>(s[i + 3])))))) {
            emit(i, n - i, TokenKind::Comment);
            break;
        }
        if (lang == LangId::Sql && s.compare(i, 2, "--") == 0) {
            emit(i, n - i, TokenKind::Comment);
            break;
        }
        if (s.compare(i, 2, "//") == 0 && lang != LangId::Python && lang != LangId::Yaml) {
            emit(i, n - i, TokenKind::Comment);
            break;
        }
        if (s.compare(i, 2, "/*") == 0) {
            size_t end = s.find("*/", i + 2);
            if (end == std::string::npos) {
                emit(i, n - i, TokenKind::Comment);
                return St_BlockComment;
            }
            emit(i, end + 2 - i, TokenKind::Comment);
            i = end + 2;
            continue;
        }

        // Python triple-quoted strings
        if (lang == LangId::Python && (s.compare(i, 3, "\"\"\"") == 0 || s.compare(i, 3, "'''") == 0)) {
            uint16_t st = (s[i] == '"') ? St_PyTripleDouble : St_PyTripleSingle;
            const char* d = (s[i] == '"') ? "\"\"\"" : "'''";
            size_t end = s.find(d, i + 3);
            if (end == std::string::npos) {
                emit(i, n - i, TokenKind::String);
                return st;
            }
            emit(i, end + 3 - i, TokenKind::String);
            i = end + 3;
            continue;
        }

        // JS/TS template strings
        if ((lang == LangId::JavaScript || lang == LangId::Jsx || lang == LangId::TypeScript || lang == LangId::Tsx) && c == '`') {
            size_t j = i + 1;
            bool closed = false;
            while (j < n) {
                if (s[j] == '\\') { j += 2; continue; }
                if (s[j] == '`') { ++j; closed = true; break; }
                ++j;
            }
            emit(i, std::min(j, n) - i, TokenKind::String);
            i = std::min(j, n);
            if (!closed) return St_JsTemplate;
            continue;
        }

        // Standard strings
        if (c == '"' || c == '\'') {
            char q = c;
            size_t j = i + 1;
            while (j < n && s[j] != q) {
                if (s[j] == '\\' && j + 1 < n) { j += 2; continue; }
                ++j;
            }
            if (j < n) ++j;
            // JSON property keys vs string values
            TokenKind sk = TokenKind::String;
            if (lang == LangId::Json) {
                size_t k = j;
                while (k < n && std::isspace(static_cast<unsigned char>(s[k]))) ++k;
                if (k < n && s[k] == ':') sk = TokenKind::Property;
            }
            emit(i, j - i, sk);
            i = j;
            continue;
        }

        // Numbers & CSS hex values
        if (std::isdigit(static_cast<unsigned char>(c)) ||
            (lang == LangId::Css && c == '#')) {
            size_t j = i + 1;
            while (j < n && (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '.' || s[j] == '_' || s[j] == '%')) ++j;
            emit(i, j - i, (lang == LangId::Css && c == '#') ? TokenKind::Constant : TokenKind::Number);
            i = j;
            continue;
        }

        // CSS custom variables / selectors
        if (lang == LangId::Css && (c == '.' || c == '-' || std::isalpha(static_cast<unsigned char>(c)))) {
            size_t j = i + 1;
            while (j < n && isIdentCont(s[j])) ++j;
            size_t k = j;
            while (k < n && std::isspace(static_cast<unsigned char>(s[k]))) ++k;
            TokenKind ck = (k < n && s[k] == ':') ? TokenKind::Property :
                           (c == '.') ? TokenKind::TypeName : TokenKind::Keyword;
            emit(i, j - i, ck);
            i = j;
            continue;
        }

        // Decorators (@...)
        if (c == '@') {
            size_t j = i + 1;
            while (j < n && isIdentCont(s[j])) ++j;
            emit(i, j - i, TokenKind::Preprocessor);
            i = j;
            continue;
        }

        // Batch %VAR% variables
        if (lang == LangId::Batch && c == '%') {
            size_t j = i + 1;
            while (j < n && s[j] != '%' && !std::isspace(static_cast<unsigned char>(s[j]))) ++j;
            if (j < n && s[j] == '%') ++j;
            emit(i, j - i, TokenKind::Variable);
            i = j;
            continue;
        }

        // Identifiers, keywords, functions
        if (isIdentStart(c)) {
            size_t j = i + 1;
            while (j < n && (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '_' || s[j] == '$')) ++j;
            std::string word = s.substr(i, j - i);
            size_t k = j;
            while (k < n && std::isspace(static_cast<unsigned char>(s[k]))) ++k;
            TokenKind tk = classifyKeyword(lang, word);
            if (tk == TokenKind::Variable && k < n && s[k] == '(') {
                tk = TokenKind::Function;
            }
            emit(i, j - i, tk);
            i = j;
            continue;
        }

        // JSX/TSX angle-bracket component tags
        if ((lang == LangId::Jsx || lang == LangId::Tsx) && c == '<' &&
            i + 1 < n && (std::isalpha(static_cast<unsigned char>(s[i + 1])) || s[i + 1] == '/')) {
            emit(i, 1, TokenKind::Operator);
            ++i;
            if (s[i] == '/') { emit(i, 1, TokenKind::Operator); ++i; }
            size_t ts = i;
            while (i < n && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '.')) ++i;
            if (i > ts) {
                bool isComp = std::isupper(static_cast<unsigned char>(s[ts]));
                emit(ts, i - ts, isComp ? TokenKind::TypeName : TokenKind::Tag);
            }
            continue;
        }

        // Operators & punctuation
        emit(i, 1, TokenKind::Operator);
        ++i;
    }

    return state;
}

bool SyntaxHighlighter::isFoldableLine(const PieceTreeDocument& doc, size_t lineIdx, size_t& outFoldEndLine) {
    size_t lc = doc.lineCount();
    if (lineIdx + 1 >= lc) return false;
    std::string cur = doc.getLineText(lineIdx, 1024);
    auto countIndent = [](const std::string& l, bool& empty) -> int {
        int ind = 0;
        for (char c : l) {
            if (c == ' ') ++ind;
            else if (c == '\t') ind += 4;
            else { empty = false; return ind; }
        }
        empty = true;
        return 0;
    };

    bool curEmpty = false;
    int curInd = countIndent(cur, curEmpty);
    if (curEmpty) return false;

    size_t probe = lineIdx + 1;
    while (probe < lc && probe < lineIdx + 500) {
        bool e = false;
        int nextInd = countIndent(doc.getLineText(probe, 1024), e);
        if (!e) {
            if (nextInd <= curInd) return false;
            break;
        }
        ++probe;
    }
    if (probe >= lc) return false;

    outFoldEndLine = probe;
    for (size_t k = probe + 1; k < lc && k < lineIdx + 2000; ++k) {
        bool e = false;
        int ind = countIndent(doc.getLineText(k, 1024), e);
        if (e) continue;
        if (ind <= curInd) break;
        outFoldEndLine = k;
    }
    return outFoldEndLine > lineIdx;
}

std::vector<DocumentSymbol> SyntaxHighlighter::extractSymbols(const PieceTreeDocument& doc, LangId lang) {
    std::vector<DocumentSymbol> syms;
    size_t maxLines = std::min<size_t>(doc.lineCount(), 5000);

    for (size_t l = 0; l < maxLines && syms.size() < 250; ++l) {
        std::string s = doc.getLineText(l);
        size_t ns = 0;
        while (ns < s.size() && (s[ns] == ' ' || s[ns] == '\t')) ++ns;
        if (ns >= s.size()) continue;
        int depth = static_cast<int>(ns / 4);
        std::string trimmed = s.substr(ns);

        if (lang == LangId::Markdown && trimmed[0] == '#') {
            size_t h = 0;
            while (h < trimmed.size() && trimmed[h] == '#') ++h;
            while (h < trimmed.size() && trimmed[h] == ' ') ++h;
            if (h < trimmed.size()) {
                syms.push_back({trimmed.substr(h), "#", l, static_cast<int>(h - 1)});
            }
            continue;
        }

        if (lang == LangId::Html) {
            const char* landmarks[] = {"<html", "<head", "<body", "<header", "<nav", "<main", "<section", "<footer", "<style", "<script", nullptr};
            std::string low = toLowerAscii(trimmed);
            for (int k = 0; landmarks[k]; ++k) {
                if (low.rfind(landmarks[k], 0) == 0) {
                    syms.push_back({ std::string(landmarks[k] + 1), "<>", l, depth });
                    break;
                }
            }
            continue;
        }

        auto matchPrefix = [&](const char* kw, const char* badge) -> bool {
            size_t kwLen = std::strlen(kw);
            if (trimmed.compare(0, kwLen, kw) == 0 && trimmed.size() > kwLen &&
                std::isspace(static_cast<unsigned char>(trimmed[kwLen]))) {
                size_t p = kwLen;
                while (p < trimmed.size() && std::isspace(static_cast<unsigned char>(trimmed[p]))) ++p;
                size_t e = p;
                while (e < trimmed.size() && (std::isalnum(static_cast<unsigned char>(trimmed[e])) || trimmed[e] == '_' || trimmed[e] == ':')) ++e;
                if (e > p) {
                    syms.push_back({trimmed.substr(p, e - p), badge, l, depth});
                    return true;
                }
            }
            return false;
        };

        if (matchPrefix("class", "C") || matchPrefix("struct", "S") ||
            matchPrefix("interface", "I") || matchPrefix("def", "f") ||
            matchPrefix("function", "f") || matchPrefix("fn", "f") ||
            matchPrefix("func", "f")) {
            continue;
        }
    }
    return syms;
}

std::vector<std::string> SyntaxHighlighter::collectCompletions(
    const PieceTreeDocument& doc,
    LangId lang,
    const std::string& prefix,
    size_t maxItems
) {
    std::vector<std::string> res;
    if (prefix.size() < 2) return res;
    std::string lowPref = toLowerAscii(prefix);
    std::unordered_set<std::string> seen;
    seen.insert(prefix);

    static const char* kCommonWords[] = {
        "function","return","const","let","import","export","default","async","await",
        "class","struct","public","private","protected","namespace","include","std","vector","string",
        "def","self","None","True","False","print","range","len","isinstance",
        "document","window","console","useState","useEffect","useRef","props","children",
        nullptr
    };
    (void)lang;
    for (int i = 0; kCommonWords[i] && res.size() < maxItems; ++i) {
        std::string w = kCommonWords[i];
        if (w.size() > prefix.size() && toLowerAscii(w).rfind(lowPref, 0) == 0 && seen.insert(w).second) {
            res.push_back(w);
        }
    }

    size_t scanBytes = std::min<size_t>(doc.totalBytes(), 128 * 1024);
    std::string buf = doc.getTextRange(0, scanBytes);
    size_t i = 0;
    while (i < buf.size() && res.size() < maxItems) {
        if (isIdentStart(buf[i])) {
            size_t s = i++;
            while (i < buf.size() && (std::isalnum(static_cast<unsigned char>(buf[i])) || buf[i] == '_')) ++i;
            size_t len = i - s;
            if (len > prefix.size() && len <= 48) {
                std::string word = buf.substr(s, len);
                if (toLowerAscii(word).rfind(lowPref, 0) == 0 && seen.insert(word).second) {
                    res.push_back(word);
                }
            }
        } else {
            ++i;
        }
    }
    return res;
}

std::vector<MdBlock> SyntaxHighlighter::parseMarkdownPreview(const PieceTreeDocument& doc) {
    std::vector<MdBlock> blocks;
    size_t lc = std::min<size_t>(doc.lineCount(), 4000);
    bool inFence = false;
    std::string fenceLang;
    std::string fenceAcc;
    size_t fenceStart = 0;

    for (size_t l = 0; l < lc; ++l) {
        std::string line = doc.getLineText(l);
        if (line.rfind("```", 0) == 0) {
            if (!inFence) {
                inFence = true;
                fenceLang = line.substr(3);
                fenceAcc.clear();
                fenceStart = l;
            } else {
                blocks.push_back(MdBlock{MdBlockKind::CodeFence, fenceAcc, fenceLang, fenceStart});
                inFence = false;
            }
            continue;
        }
        if (inFence) {
            if (!fenceAcc.empty()) fenceAcc += "\n";
            fenceAcc += line;
            continue;
        }

        size_t ns = 0;
        while (ns < line.size() && line[ns] == ' ') ++ns;
        std::string t = line.substr(ns);
        if (t.empty()) continue;

        if (t == "---" || t == "***" || t == "___") {
            blocks.push_back(MdBlock{MdBlockKind::Rule, "", "", l});
        } else if (t.rfind("### ", 0) == 0) {
            blocks.push_back(MdBlock{MdBlockKind::H3, t.substr(4), "", l});
        } else if (t.rfind("## ", 0) == 0) {
            blocks.push_back(MdBlock{MdBlockKind::H2, t.substr(3), "", l});
        } else if (t.rfind("# ", 0) == 0) {
            blocks.push_back(MdBlock{MdBlockKind::H1, t.substr(2), "", l});
        } else if (t.rfind("- ", 0) == 0 || t.rfind("* ", 0) == 0) {
            blocks.push_back(MdBlock{MdBlockKind::Bullet, t.substr(2), "", l});
        } else if (t.rfind("> ", 0) == 0) {
            blocks.push_back(MdBlock{MdBlockKind::Quote, t.substr(2), "", l});
        } else if (std::isdigit(static_cast<unsigned char>(t[0]))) {
            size_t dot = t.find(". ");
            if (dot != std::string::npos && dot <= 3) {
                blocks.push_back(MdBlock{MdBlockKind::Numbered, t.substr(dot + 2), t.substr(0, dot + 1), l});
            } else {
                blocks.push_back(MdBlock{MdBlockKind::Paragraph, t, "", l});
            }
        } else {
            blocks.push_back(MdBlock{MdBlockKind::Paragraph, t, "", l});
        }
    }
    if (inFence && !fenceAcc.empty()) {
        blocks.push_back(MdBlock{MdBlockKind::CodeFence, fenceAcc, fenceLang, fenceStart});
    }
    return blocks;
}

void MinimapCache::updateIfNeeded(
    const PieceTreeDocument& doc,
    SyntaxHighlighter& syntax,
    const Theme& theme,
    int targetHeight
) {
    targetHeight = std::clamp(targetHeight, 32, 2048);
    if (cachedVersion_ == doc.version() && cachedThemeName_ == theme.name && height_ == targetHeight && !pixels_.empty()) {
        return;
    }

    cachedVersion_ = doc.version();
    cachedThemeName_ = theme.name;
    height_ = targetHeight;
    pixels_.assign(static_cast<size_t>(WIDTH) * static_cast<size_t>(height_), theme.minimapBg.toBGRA());

    size_t totalLines = doc.lineCount();
    size_t maxPreviewLines = std::min<size_t>(totalLines, static_cast<size_t>(height_ / 2));

    std::vector<TokenSpan> toks;
    std::vector<InlineColorSwatch> sw;

    for (size_t l = 0; l < maxPreviewLines; ++l) {
        int py = static_cast<int>(l * 2);
        if (py + 1 >= height_) break;

        std::string line = doc.getLineText(l, WIDTH * 2);
        if (line.empty()) continue;

        if (totalLines <= 4000) {
            syntax.tokenizeLine(doc, l, line, toks, sw);
            for (const TokenSpan& ts : toks) {
                Color tc = SyntaxHighlighter::tokenColor(ts.kind, theme);
                tc.a = 185;
                int x0 = 4 + static_cast<int>(ts.start / 2);
                int x1 = 4 + static_cast<int>((ts.start + ts.length + 1) / 2);
                x0 = std::clamp(x0, 4, WIDTH - 2);
                x1 = std::clamp(x1, x0, WIDTH - 2);
                for (int px = x0; px < x1; ++px) {
                    if (ts.start + (px - 4) * 2 < line.size() && line[ts.start] != ' ' && line[ts.start] != '\t') {
                        uint32_t bgra = Color(
                            static_cast<uint8_t>((tc.r * 180 + theme.minimapBg.r * 75) / 255),
                            static_cast<uint8_t>((tc.g * 180 + theme.minimapBg.g * 75) / 255),
                            static_cast<uint8_t>((tc.b * 180 + theme.minimapBg.b * 75) / 255),
                            255
                        ).toBGRA();
                        pixels_[static_cast<size_t>(py) * WIDTH + px] = bgra;
                    }
                }
            }
        } else {
            // Ultra-fast raw density minimap for giant >4000-line files
            uint32_t fg = Color(130, 140, 150, 255).toBGRA();
            int limit = std::min<int>(static_cast<int>(line.size() / 2), WIDTH - 6);
            for (int px = 0; px < limit; ++px) {
                char ch = line[static_cast<size_t>(px * 2)];
                if (ch != ' ' && ch != '\t') {
                    pixels_[static_cast<size_t>(py) * WIDTH + (4 + px)] = fg;
                }
            }
        }
    }
}

} // namespace tvs
