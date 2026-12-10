#include "piecetree.h"
#include <fstream>

namespace tvs {

namespace {

// Lightweight, zero-bloat built-in regex engine (replaces 350KB std::regex & avoids GCC 14.2 LTO ICE!)
// Supports: ^, $, ., *, +, ?, [abc], [a-z], [^...], \d, \D, \w, \W, \s, \S, and \ escapes.
struct ReAtom {
    enum Type : uint8_t { Literal, Dot, Digit, NonDigit, Word, NonWord, Space, NonSpace, CharClass } type = Literal;
    char ch = 0;
    bool negClass = false;
    std::string setChars; // pairs or singles encoded cleanly
    std::vector<std::pair<char, char>> ranges;
    char quant = 0; // 0, '*', '+', '?'
};

static bool compileMiniRegex(const std::string& pat, bool icase, std::vector<ReAtom>& outAtoms, bool& anchorStart, bool& anchorEnd) {
    outAtoms.clear();
    anchorStart = false;
    anchorEnd = false;
    size_t i = 0, n = pat.size();
    if (i < n && pat[i] == '^') { anchorStart = true; ++i; }
    if (n > i && pat[n - 1] == '$' && (n - 1 == i || pat[n - 2] != '\\')) {
        anchorEnd = true;
        --n;
    }

    auto normCh = [&](char c) -> char {
        return (icase && c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };

    while (i < n) {
        ReAtom a;
        char c = pat[i++];
        if (c == '.') {
            a.type = ReAtom::Dot;
        } else if (c == '\\' && i < n) {
            char esc = pat[i++];
            switch (esc) {
                case 'd': a.type = ReAtom::Digit; break;
                case 'D': a.type = ReAtom::NonDigit; break;
                case 'w': a.type = ReAtom::Word; break;
                case 'W': a.type = ReAtom::NonWord; break;
                case 's': a.type = ReAtom::Space; break;
                case 'S': a.type = ReAtom::NonSpace; break;
                case 't': a.type = ReAtom::Literal; a.ch = '\t'; break;
                default:  a.type = ReAtom::Literal; a.ch = normCh(esc); break;
            }
        } else if (c == '[') {
            a.type = ReAtom::CharClass;
            if (i < n && pat[i] == '^') { a.negClass = true; ++i; }
            while (i < n && pat[i] != ']') {
                char c0 = pat[i++];
                if (c0 == '\\' && i < n) c0 = pat[i++];
                if (i + 1 < n && pat[i] == '-' && pat[i + 1] != ']') {
                    ++i;
                    char c1 = pat[i++];
                    if (c1 == '\\' && i < n) c1 = pat[i++];
                    a.ranges.push_back({normCh(c0), normCh(c1)});
                } else {
                    a.setChars.push_back(normCh(c0));
                }
            }
            if (i < n && pat[i] == ']') ++i;
        } else {
            a.type = ReAtom::Literal;
            a.ch = normCh(c);
        }

        if (i < n && (pat[i] == '*' || pat[i] == '+' || pat[i] == '?')) {
            a.quant = pat[i++];
        }
        outAtoms.push_back(std::move(a));
    }
    return !outAtoms.empty() || anchorStart || anchorEnd;
}

static bool atomMatches(const ReAtom& a, char rawCh, bool icase) {
    if (rawCh == '\n' || rawCh == '\r') return false;
    unsigned char u = static_cast<unsigned char>(rawCh);
    char ch = (icase && rawCh >= 'A' && rawCh <= 'Z') ? static_cast<char>(rawCh - 'A' + 'a') : rawCh;
    switch (a.type) {
        case ReAtom::Literal:  return ch == a.ch;
        case ReAtom::Dot:      return true;
        case ReAtom::Digit:    return std::isdigit(u) != 0;
        case ReAtom::NonDigit: return std::isdigit(u) == 0;
        case ReAtom::Word:     return std::isalnum(u) != 0 || rawCh == '_';
        case ReAtom::NonWord:  return !(std::isalnum(u) != 0 || rawCh == '_');
        case ReAtom::Space:    return rawCh == ' ' || rawCh == '\t';
        case ReAtom::NonSpace: return rawCh != ' ' && rawCh != '\t';
        case ReAtom::CharClass: {
            bool hit = (a.setChars.find(ch) != std::string::npos);
            if (!hit) {
                for (const auto& rg : a.ranges) {
                    if (ch >= rg.first && ch <= rg.second) { hit = true; break; }
                }
            }
            return a.negClass ? !hit : hit;
        }
    }
    return false;
}

static bool matchAtomsHere(
    const std::vector<ReAtom>& atoms, size_t ai,
    const std::string& hay, size_t hi,
    bool icase, bool anchorEnd,
    size_t& outEnd, int& stepsLeft, int depth = 0
) {
    if (depth > 256 || stepsLeft <= 0) return false;
    --stepsLeft;
    if (ai == atoms.size()) {
        if (anchorEnd) {
            if (hi < hay.size() && hay[hi] != '\n' && hay[hi] != '\r') return false;
        }
        outEnd = hi;
        return true;
    }

    const ReAtom& a = atoms[ai];
    if (a.quant == 0) {
        if (hi < hay.size() && atomMatches(a, hay[hi], icase)) {
            return matchAtomsHere(atoms, ai + 1, hay, hi + 1, icase, anchorEnd, outEnd, stepsLeft, depth + 1);
        }
        return false;
    }
    if (a.quant == '?') {
        if (hi < hay.size() && atomMatches(a, hay[hi], icase)) {
            if (matchAtomsHere(atoms, ai + 1, hay, hi + 1, icase, anchorEnd, outEnd, stepsLeft, depth + 1)) return true;
        }
        return matchAtomsHere(atoms, ai + 1, hay, hi, icase, anchorEnd, outEnd, stepsLeft, depth + 1);
    }

    // '*' or '+' greedy bounded within current line (ReDoS-proof via stepsLeft budget)
    size_t minCount = (a.quant == '+') ? 1 : 0;
    size_t maxPos = hi;
    while (maxPos < hay.size() && maxPos - hi < 1024 && atomMatches(a, hay[maxPos], icase)) {
        ++maxPos;
    }
    if (maxPos - hi < minCount) return false;

    for (size_t cur = maxPos; ; --cur) {
        if (stepsLeft <= 0) return false;
        if (matchAtomsHere(atoms, ai + 1, hay, cur, icase, anchorEnd, outEnd, stepsLeft, depth + 1)) return true;
        if (cur == hi + minCount) break;
    }
    return false;
}

static bool isWordChar(char c) {
    unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) || u == '_' || u == '$' || u >= 128;
}

static char matchingClosePair(char openCh) {
    switch (openCh) {
        case '(': return ')';
        case '[': return ']';
        case '{': return '}';
        case '"': return '"';
        case '\'': return '\'';
        case '`': return '`';
        default: return 0;
    }
}

static std::string expandEmmetAbbrev(const std::string& abbr, const std::string& indentStr, const std::string& eol) {
    if (abbr == "!") {
        return "<!DOCTYPE html>" + eol +
               indentStr + "<html lang=\"en\">" + eol +
               indentStr + "<head>" + eol +
               indentStr + "    <meta charset=\"UTF-8\">" + eol +
               indentStr + "    <meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">" + eol +
               indentStr + "    <title>Document</title>" + eol +
               indentStr + "</head>" + eol +
               indentStr + "<body>" + eol +
               indentStr + "    " + eol +
               indentStr + "</body>" + eol +
               indentStr + "</html>";
    }
    if (abbr.empty()) return "";
    for (char c : abbr) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '#' || c == '-' || c == '_')) {
            return "";
        }
    }
    std::string tag = "div";
    std::string idAttr;
    std::vector<std::string> classes;

    size_t i = 0;
    if (abbr[0] != '.' && abbr[0] != '#') {
        while (i < abbr.size() && abbr[i] != '.' && abbr[i] != '#') ++i;
        tag = abbr.substr(0, i);
    }
    while (i < abbr.size()) {
        char mode = abbr[i++];
        size_t s = i;
        while (i < abbr.size() && abbr[i] != '.' && abbr[i] != '#') ++i;
        std::string token = abbr.substr(s, i - s);
        if (!token.empty()) {
            if (mode == '#') idAttr = token;
            else if (mode == '.') classes.push_back(token);
        }
    }

    // Standard HTML tags check when no .class or #id present
    if (idAttr.empty() && classes.empty()) {
        static const char* kTags[] = {
            "div","span","p","a","h1","h2","h3","h4","h5","h6","ul","ol","li",
            "section","header","footer","main","nav","article","aside","button",
            "input","form","label","img","script","style","link","meta","table","tr","td","th",nullptr
        };
        bool known = false;
        for (int k = 0; kTags[k]; ++k) {
            if (tag == kTags[k]) { known = true; break; }
        }
        if (!known) return "";
    }

    std::string attrs;
    if (!idAttr.empty()) attrs += " id=\"" + idAttr + "\"";
    if (!classes.empty()) {
        attrs += " class=\"";
        for (size_t k = 0; k < classes.size(); ++k) {
            if (k > 0) attrs += " ";
            attrs += classes[k];
        }
        attrs += "\"";
    }
    if (tag == "img") return "<img src=\"\" alt=\"\"" + attrs + ">";
    if (tag == "input") return "<input type=\"text\"" + attrs + ">";
    if (tag == "a") return "<a href=\"\"" + attrs + "></a>";
    if (tag == "link") return "<link rel=\"stylesheet\" href=\"\">";
    return "<" + tag + attrs + "></" + tag + ">";
}

} // namespace

PieceTreeDocument::PieceTreeDocument() {
    cursors_.push_back(Cursor{0, 0, 0});
    rebuildSummaries();
}

const char* PieceTreeDocument::pieceData(const Piece& p) const {
    if (p.isAdd) {
        return addBuf_.data() + p.offset;
    }
    const char* base = usingMmap_ ? mmapFile_.data() : originalBuf_.data();
    return base + p.offset;
}

uint32_t PieceTreeDocument::countNewlines(const char* data, size_t len) {
    uint32_t count = 0;
    const char* cur = data;
    size_t rem = len;
    while (rem > 0) {
        const void* found = std::memchr(cur, '\n', rem);
        if (!found) break;
        ++count;
        size_t adv = static_cast<const char*>(found) - cur + 1;
        cur += adv;
        rem -= adv;
    }
    return count;
}

void PieceTreeDocument::rebuildInitialPieces(const char* src, size_t len) {
    pieces_.clear();
    addBuf_.clear();
    undoStack_.clear();
    redoStack_.clear();
    selectionHistory_.clear();

    // Detect CRLF vs LF from first 8KB
    size_t probeLen = std::min<size_t>(len, 8192);
    for (size_t i = 0; i < probeLen; ++i) {
        if (src[i] == '\n') {
            useCrlf_ = (i > 0 && src[i - 1] == '\r');
            break;
        }
    }

    size_t pos = 0;
    while (pos < len) {
        size_t chunk = std::min<size_t>(CHUNK_SIZE, len - pos);
        Piece p;
        p.isAdd = 0;
        p.offset = static_cast<uint32_t>(pos);
        p.length = static_cast<uint32_t>(chunk);
        p.newlines = countNewlines(src + pos, chunk);
        pieces_.push_back(p);
        pos += chunk;
    }

    rebuildSummaries();
    editVersion_ = 1;
    savedVersion_ = 1;
    cursors_.assign(1, Cursor{0, 0, 0});
}

void PieceTreeDocument::rebuildSummaries() {
    summaries_.clear();
    size_t byteAcc = 0;
    size_t lineAcc = 0;
    for (size_t i = 0; i < pieces_.size(); ++i) {
        if (i % SUMMARY_STRIDE == 0) {
            summaries_.push_back(BlockSummary{byteAcc, lineAcc});
        }
        byteAcc += pieces_[i].length;
        lineAcc += pieces_[i].newlines;
    }
    totalBytes_ = byteAcc;
    totalNewlines_ = lineAcc;
}

bool PieceTreeDocument::loadFromFile(const std::string& path) {
    mmapFile_.close();
    originalBuf_.clear();
    usingMmap_ = false;
    filePath_ = path;

    uint64_t fsize = Platform::getFileSize(path);
    if (fsize >= MMAP_THRESHOLD) {
        if (mmapFile_.open(path)) {
            usingMmap_ = true;
            rebuildInitialPieces(mmapFile_.data(), mmapFile_.size());
            return true;
        }
    }

    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    std::streamoff len = in.tellg();
    in.seekg(0, std::ios::beg);
    if (len > 0) {
        originalBuf_.resize(static_cast<size_t>(len));
        in.read(&originalBuf_[0], len);
    }
    rebuildInitialPieces(originalBuf_.data(), originalBuf_.size());
    return true;
}

void PieceTreeDocument::loadFromString(const std::string& content, const std::string& virtualName) {
    mmapFile_.close();
    usingMmap_ = false;
    filePath_.clear();
    virtualName_ = virtualName;
    originalBuf_ = content;
    rebuildInitialPieces(originalBuf_.data(), originalBuf_.size());
}

bool PieceTreeDocument::saveToFile(const std::string& targetPath) {
    std::string outPath = targetPath.empty() ? filePath_ : targetPath;
    if (outPath.empty()) return false;

    // Safe atomic temp-file write so saving over an active mmap file never conflicts!
    std::string tmpPath = outPath + ".tvs_save_tmp";
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        for (const Piece& p : pieces_) {
            if (p.length > 0) {
                out.write(pieceData(p), static_cast<std::streamsize>(p.length));
            }
        }
        out.flush();
        if (!out.good()) {
            std::remove(tmpPath.c_str());
            return false;
        }
    }

    bool reopenMmap = usingMmap_;
    if (usingMmap_) {
        mmapFile_.close();
        usingMmap_ = false;
    }

    std::remove(outPath.c_str());
    if (std::rename(tmpPath.c_str(), outPath.c_str()) != 0) {
        // Fallback direct copy if cross-device rename
        std::ifstream src(tmpPath, std::ios::binary);
        std::ofstream dst(outPath, std::ios::binary | std::ios::trunc);
        if (!dst) return false;
        dst << src.rdbuf();
        dst.close();
        src.close();
        std::remove(tmpPath.c_str());
    }

    filePath_ = outPath;
    if (reopenMmap || totalBytes_ >= MMAP_THRESHOLD) {
        if (mmapFile_.open(filePath_)) {
            usingMmap_ = true;
            originalBuf_.clear();
            // Re-anchor clean pieces onto the fresh mmap while preserving undo stack!
            pieces_.clear();
            addBuf_.clear();
            size_t pos = 0, len = mmapFile_.size();
            while (pos < len) {
                size_t chunk = std::min<size_t>(CHUNK_SIZE, len - pos);
                Piece np{0, static_cast<uint32_t>(pos), static_cast<uint32_t>(chunk), countNewlines(mmapFile_.data() + pos, chunk)};
                pieces_.push_back(np);
                pos += chunk;
            }
            rebuildSummaries();
            undoStack_.clear();
            redoStack_.clear();
        }
    }

    savedVersion_ = editVersion_;
    return true;
}

std::string PieceTreeDocument::displayName() const {
    return filePath_.empty() ? virtualName_ : getFileName(filePath_);
}

void PieceTreeDocument::locateOffset(size_t targetOffset, size_t& outPieceIdx, size_t& outInPieceOffset) const {
    if (pieces_.empty() || targetOffset == 0) {
        outPieceIdx = 0;
        outInPieceOffset = 0;
        return;
    }
    if (targetOffset >= totalBytes_) {
        outPieceIdx = pieces_.size();
        outInPieceOffset = 0;
        return;
    }

    // Binary search over block summaries
    size_t lo = 0, hi = summaries_.size();
    while (lo + 1 < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (summaries_[mid].byteOffset <= targetOffset) lo = mid;
        else hi = mid;
    }

    size_t curByte = summaries_[lo].byteOffset;
    size_t idx = lo * SUMMARY_STRIDE;
    while (idx < pieces_.size()) {
        size_t plen = pieces_[idx].length;
        if (targetOffset < curByte + plen) {
            outPieceIdx = idx;
            outInPieceOffset = targetOffset - curByte;
            return;
        }
        curByte += plen;
        ++idx;
    }
    outPieceIdx = pieces_.size();
    outInPieceOffset = 0;
}

void PieceTreeDocument::locateLineStart(size_t targetLine, size_t& outByteOffset) const {
    if (targetLine == 0 || pieces_.empty()) {
        outByteOffset = 0;
        return;
    }
    if (targetLine > totalNewlines_) {
        outByteOffset = totalBytes_;
        return;
    }

    size_t lo = 0, hi = summaries_.size();
    while (lo + 1 < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (summaries_[mid].lineOffset < targetLine) lo = mid;
        else hi = mid;
    }

    size_t curLine = summaries_[lo].lineOffset;
    size_t curByte = summaries_[lo].byteOffset;
    size_t idx = lo * SUMMARY_STRIDE;

    while (idx < pieces_.size()) {
        const Piece& p = pieces_[idx];
        if (curLine + p.newlines >= targetLine) {
            const char* data = pieceData(p);
            size_t rem = p.length;
            size_t localPos = 0;
            while (rem > 0) {
                const void* nl = std::memchr(data + localPos, '\n', rem);
                if (!nl) break;
                size_t nlIdx = static_cast<const char*>(nl) - data;
                ++curLine;
                if (curLine == targetLine) {
                    outByteOffset = curByte + nlIdx + 1;
                    return;
                }
                rem -= (nlIdx - localPos + 1);
                localPos = nlIdx + 1;
            }
        } else {
            curLine += p.newlines;
        }
        curByte += p.length;
        ++idx;
    }
    outByteOffset = totalBytes_;
}

std::string PieceTreeDocument::getTextRange(size_t offset, size_t length) const {
    if (length == 0 || offset >= totalBytes_) return "";
    size_t actualLen = std::min(length, totalBytes_ - offset);
    std::string res;
    res.reserve(actualLen);

    size_t pIdx = 0, inOff = 0;
    locateOffset(offset, pIdx, inOff);
    size_t rem = actualLen;
    while (rem > 0 && pIdx < pieces_.size()) {
        const Piece& p = pieces_[pIdx];
        size_t take = std::min<size_t>(rem, p.length - inOff);
        res.append(pieceData(p) + inOff, take);
        rem -= take;
        inOff = 0;
        ++pIdx;
    }
    return res;
}

void PieceTreeDocument::getLineByteRange(size_t lineIdx, size_t& outStart, size_t& outEndWithEol, size_t& outEndNoEol) const {
    size_t lc = lineCount();
    if (lineIdx >= lc) {
        outStart = outEndWithEol = outEndNoEol = totalBytes_;
        return;
    }
    locateLineStart(lineIdx, outStart);
    if (lineIdx + 1 < lc) {
        locateLineStart(lineIdx + 1, outEndWithEol);
    } else {
        outEndWithEol = totalBytes_;
    }

    outEndNoEol = outEndWithEol;
    if (outEndNoEol > outStart) {
        std::string tail = getTextRange(outEndNoEol >= 2 ? outEndNoEol - 2 : outEndNoEol - 1,
                                        outEndNoEol >= 2 ? 2 : 1);
        if (!tail.empty() && tail.back() == '\n') {
            --outEndNoEol;
            if (tail.size() == 2 && tail[0] == '\r' && outEndNoEol > outStart) {
                --outEndNoEol;
            }
        }
    }
}

std::string PieceTreeDocument::getLineText(size_t lineIdx, size_t maxBytes) const {
    size_t s = 0, eEol = 0, eNo = 0;
    getLineByteRange(lineIdx, s, eEol, eNo);
    return getTextRange(s, std::min(eNo - s, maxBytes));
}

std::string PieceTreeDocument::getFullText() const {
    return getTextRange(0, totalBytes_);
}

size_t PieceTreeDocument::posToOffset(size_t line, size_t col) const {
    size_t s = 0, eEol = 0, eNo = 0;
    getLineByteRange(std::min(line, lineCount() - 1), s, eEol, eNo);
    return std::min(s + col, eNo);
}

TextPos PieceTreeDocument::offsetToPos(size_t offset) const {
    size_t clamped = std::min(offset, totalBytes_);
    if (pieces_.empty() || clamped == 0) return TextPos{0, 0};

    size_t lo = 0, hi = summaries_.size();
    while (lo + 1 < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (summaries_[mid].byteOffset <= clamped) lo = mid;
        else hi = mid;
    }

    size_t curByte = summaries_[lo].byteOffset;
    size_t curLine = summaries_[lo].lineOffset;
    size_t idx = lo * SUMMARY_STRIDE;

    while (idx < pieces_.size()) {
        const Piece& p = pieces_[idx];
        if (clamped <= curByte + p.length) {
            size_t within = clamped - curByte;
            curLine += countNewlines(pieceData(p), within);
            break;
        }
        curByte += p.length;
        curLine += p.newlines;
        ++idx;
    }

    size_t lineStart = 0;
    locateLineStart(curLine, lineStart);
    return TextPos{curLine, clamped >= lineStart ? (clamped - lineStart) : 0};
}

void PieceTreeDocument::rawReplace(size_t offset, size_t deleteLen, const std::string& insertStr) {
    offset = std::min(offset, totalBytes_);
    deleteLen = std::min(deleteLen, totalBytes_ - offset);
    if (deleteLen == 0 && insertStr.empty()) return;

    // Fast path: appending single characters directly to tail of previous Add piece
    if (deleteLen == 0 && !pieces_.empty()) {
        size_t pIdx = 0, inOff = 0;
        locateOffset(offset, pIdx, inOff);
        if (pIdx > 0 && inOff == 0) {
            Piece& prev = pieces_[pIdx - 1];
            if (prev.isAdd && prev.offset + prev.length == addBuf_.size() &&
                prev.length + insertStr.size() <= CHUNK_SIZE) {
                uint32_t nl = countNewlines(insertStr.data(), insertStr.size());
                addBuf_.append(insertStr);
                prev.length += static_cast<uint32_t>(insertStr.size());
                prev.newlines += nl;
                rebuildSummaries();
                ++editVersion_;
                return;
            }
        }
    }

    size_t startIdx = 0, startIn = 0;
    locateOffset(offset, startIdx, startIn);
    size_t endIdx = 0, endIn = 0;
    locateOffset(offset + deleteLen, endIdx, endIn);

    std::vector<Piece> replacement;
    if (startIdx < pieces_.size() && startIn > 0) {
        const Piece& sp = pieces_[startIdx];
        Piece left;
        left.isAdd = sp.isAdd;
        left.offset = sp.offset;
        left.length = static_cast<uint32_t>(startIn);
        left.newlines = countNewlines(pieceData(sp), startIn);
        replacement.push_back(left);
    }

    if (!insertStr.empty()) {
        size_t addStart = addBuf_.size();
        addBuf_.append(insertStr);
        size_t pos = 0;
        while (pos < insertStr.size()) {
            size_t chunk = std::min<size_t>(CHUNK_SIZE, insertStr.size() - pos);
            Piece mid;
            mid.isAdd = 1;
            mid.offset = static_cast<uint32_t>(addStart + pos);
            mid.length = static_cast<uint32_t>(chunk);
            mid.newlines = countNewlines(insertStr.data() + pos, chunk);
            replacement.push_back(mid);
            pos += chunk;
        }
    }

    size_t eraseEnd = endIdx;
    if (endIdx < pieces_.size() && endIn > 0) {
        const Piece& ep = pieces_[endIdx];
        size_t rightLen = ep.length - endIn;
        if (rightLen > 0) {
            Piece right;
            right.isAdd = ep.isAdd;
            right.offset = ep.offset + static_cast<uint32_t>(endIn);
            right.length = static_cast<uint32_t>(rightLen);
            right.newlines = countNewlines(pieceData(ep) + endIn, rightLen);
            replacement.push_back(right);
        }
        eraseEnd = endIdx + 1;
    } else if (startIdx == endIdx && startIn > 0 && deleteLen == 0 && startIdx < pieces_.size()) {
        // Pure split inside startIdx piece
        const Piece& sp = pieces_[startIdx];
        size_t rightLen = sp.length - startIn;
        if (rightLen > 0) {
            Piece right;
            right.isAdd = sp.isAdd;
            right.offset = sp.offset + static_cast<uint32_t>(startIn);
            right.length = static_cast<uint32_t>(rightLen);
            right.newlines = countNewlines(pieceData(sp) + startIn, rightLen);
            replacement.push_back(right);
        }
        eraseEnd = startIdx + 1;
    }

    pieces_.erase(pieces_.begin() + static_cast<ptrdiff_t>(startIdx),
                  pieces_.begin() + static_cast<ptrdiff_t>(std::min(eraseEnd, pieces_.size())));
    pieces_.insert(pieces_.begin() + static_cast<ptrdiff_t>(startIdx), replacement.begin(), replacement.end());

    rebuildSummaries();
    ++editVersion_;
}

void PieceTreeDocument::setSingleCursor(size_t offset, bool keepAnchor) {
    size_t clamped = std::min(offset, totalBytes_);
    TextPos tp = offsetToPos(clamped);
    if (keepAnchor && !cursors_.empty()) {
        Cursor c = cursors_.back();
        c.head = clamped;
        c.preferredCol = tp.col;
        cursors_.assign(1, c);
    } else {
        cursors_.assign(1, Cursor{clamped, clamped, tp.col});
    }
}

void PieceTreeDocument::addCursorAt(size_t offset) {
    size_t clamped = std::min(offset, totalBytes_);
    TextPos tp = offsetToPos(clamped);
    cursors_.push_back(Cursor{clamped, clamped, tp.col});
    normalizeCursors();
}

void PieceTreeDocument::setBoxCursors(size_t lineA, size_t colA, size_t lineB, size_t colB) {
    cursors_.clear();
    size_t minL = std::min(lineA, lineB);
    size_t maxL = std::min(std::max(lineA, lineB), lineCount() - 1);
    for (size_t l = minL; l <= maxL; ++l) {
        size_t a = posToOffset(l, colA);
        size_t b = posToOffset(l, colB);
        cursors_.push_back(Cursor{a, b, colB});
    }
    normalizeCursors();
}

void PieceTreeDocument::normalizeCursors() {
    if (cursors_.empty()) {
        cursors_.push_back(Cursor{0, 0, 0});
        return;
    }
    for (Cursor& c : cursors_) {
        c.anchor = std::min(c.anchor, totalBytes_);
        c.head = std::min(c.head, totalBytes_);
    }
    std::sort(cursors_.begin(), cursors_.end(), [](const Cursor& a, const Cursor& b) {
        if (a.selStart() != b.selStart()) return a.selStart() < b.selStart();
        return a.selEnd() < b.selEnd();
    });

    std::vector<Cursor> merged;
    merged.reserve(cursors_.size());
    for (const Cursor& c : cursors_) {
        if (merged.empty()) {
            merged.push_back(c);
            continue;
        }
        Cursor& prev = merged.back();
        bool overlap = (prev.selEnd() > c.selStart()) ||
                       (!prev.hasSelection() && !c.hasSelection() && prev.head == c.head);
        if (overlap) {
            size_t ns = std::min(prev.selStart(), c.selStart());
            size_t ne = std::max(prev.selEnd(), c.selEnd());
            if (c.head >= c.anchor) {
                prev.anchor = ns; prev.head = ne;
            } else {
                prev.anchor = ne; prev.head = ns;
            }
        } else {
            merged.push_back(c);
        }
    }
    cursors_ = std::move(merged);
}

void PieceTreeDocument::recordTransaction(UndoTransaction&& tx) {
    if (tx.ops.empty()) return;
    redoStack_.clear();
    uint64_t now = Platform::monotonicMillis();
    if (tx.coalescable && !undoStack_.empty()) {
        UndoTransaction& last = undoStack_.back();
        if (last.coalescable && tx.ops.size() == 1 && last.ops.size() == 1 &&
            (now - last.timestampMs) < 900) {
            EditOp& lop = last.ops[0];
            const EditOp& cop = tx.ops[0];
            if (lop.removed.empty() && cop.removed.empty() &&
                cop.offset == lop.offset + lop.inserted.size() &&
                cop.inserted != "\n" && cop.inserted != "\r\n") {
                lop.inserted += cop.inserted;
                last.cursorsAfter = tx.cursorsAfter;
                last.timestampMs = now;
                return;
            }
        }
    }
    tx.timestampMs = now;
    if (undoStack_.size() >= 1000) {
        undoStack_.erase(undoStack_.begin());
    }
    undoStack_.push_back(std::move(tx));
}

void PieceTreeDocument::undo() {
    if (undoStack_.empty()) return;
    UndoTransaction tx = std::move(undoStack_.back());
    undoStack_.pop_back();

    for (auto it = tx.ops.rbegin(); it != tx.ops.rend(); ++it) {
        rawReplace(it->offset, it->inserted.size(), it->removed);
    }
    cursors_ = tx.cursorsBefore;
    normalizeCursors();
    redoStack_.push_back(std::move(tx));
}

void PieceTreeDocument::redo() {
    if (redoStack_.empty()) return;
    UndoTransaction tx = std::move(redoStack_.back());
    redoStack_.pop_back();

    for (const EditOp& op : tx.ops) {
        rawReplace(op.offset, op.removed.size(), op.inserted);
    }
    cursors_ = tx.cursorsAfter;
    normalizeCursors();
    undoStack_.push_back(std::move(tx));
}

void PieceTreeDocument::insertText(const std::string& text, bool allowAutoPairs) {
    if (text.empty()) return;
    normalizeCursors();

    // Auto-skip over existing closing bracket/quote when typing single close char
    if (allowAutoPairs && cursors_.size() == 1 && !cursors_[0].hasSelection() && text.size() == 1) {
        char ch = text[0];
        if (ch == ')' || ch == ']' || ch == '}' || ch == '"' || ch == '\'' || ch == '`') {
            std::string nextCh = getTextRange(cursors_[0].head, 1);
            if (!nextCh.empty() && nextCh[0] == ch) {
                setSingleCursor(cursors_[0].head + 1, false);
                return;
            }
        }
    }

    UndoTransaction tx;
    tx.cursorsBefore = cursors_;
    tx.coalescable = (cursors_.size() == 1 && text.size() == 1);

    char pairClose = (allowAutoPairs && text.size() == 1) ? matchingClosePair(text[0]) : 0;
    int64_t delta = 0;

    for (Cursor& c : cursors_) {
        size_t s = static_cast<size_t>(static_cast<int64_t>(c.selStart()) + delta);
        size_t e = static_cast<size_t>(static_cast<int64_t>(c.selEnd()) + delta);
        size_t delLen = e - s;
        std::string oldStr = getTextRange(s, delLen);

        if (pairClose != 0 && delLen > 0) {
            // Wrap selection in pair just like VS Code!
            std::string wrapped = text + oldStr + std::string(1, pairClose);
            rawReplace(s, delLen, wrapped);
            tx.ops.push_back(EditOp{s, oldStr, wrapped});
            c.anchor = s + 1;
            c.head = s + 1 + oldStr.size();
            delta += 2;
        } else if (pairClose != 0 && delLen == 0) {
            std::string nextCh = getTextRange(s, 1);
            bool shouldPair = nextCh.empty() || !isWordChar(nextCh[0]);
            if ((text[0] == '\'' || text[0] == '"' || text[0] == '`') && s > 0) {
                std::string prevCh = getTextRange(s - 1, 1);
                if (!prevCh.empty() && isWordChar(prevCh[0])) shouldPair = false;
            }
            std::string ins = shouldPair ? (text + std::string(1, pairClose)) : text;
            rawReplace(s, 0, ins);
            tx.ops.push_back(EditOp{s, "", ins});
            c.anchor = c.head = s + 1;
            delta += static_cast<int64_t>(ins.size());
        } else {
            rawReplace(s, delLen, text);
            tx.ops.push_back(EditOp{s, oldStr, text});
            c.anchor = c.head = s + text.size();
            delta += static_cast<int64_t>(text.size()) - static_cast<int64_t>(delLen);
        }
        c.preferredCol = offsetToPos(c.head).col;
    }

    tx.cursorsAfter = cursors_;
    recordTransaction(std::move(tx));
}

void PieceTreeDocument::insertNewlineAutoIndent() {
    normalizeCursors();
    std::string eol = useCrlf_ ? "\r\n" : "\n";
    UndoTransaction tx;
    tx.cursorsBefore = cursors_;

    int64_t delta = 0;
    for (Cursor& c : cursors_) {
        size_t s = static_cast<size_t>(static_cast<int64_t>(c.selStart()) + delta);
        size_t e = static_cast<size_t>(static_cast<int64_t>(c.selEnd()) + delta);
        size_t delLen = e - s;
        std::string oldStr = getTextRange(s, delLen);

        TextPos tp = offsetToPos(s);
        std::string curLine = getLineText(tp.line);
        std::string indent;
        for (char ch : curLine) {
            if (ch == ' ' || ch == '\t') indent.push_back(ch);
            else break;
        }

        char prevNonSpace = 0;
        if (s > 0) {
            std::string before = getTextRange(s - 1, 1);
            if (!before.empty()) prevNonSpace = before[0];
        }
        char nextChar = 0;
        std::string after = getTextRange(e, 1);
        if (!after.empty()) nextChar = after[0];

        std::string oneTab(static_cast<size_t>(tabSize_), ' ');
        bool openBlock = (prevNonSpace == '{' || prevNonSpace == '(' || prevNonSpace == '[' || prevNonSpace == ':');
        bool splitPair = ((prevNonSpace == '{' && nextChar == '}') ||
                          (prevNonSpace == '[' && nextChar == ']') ||
                          (prevNonSpace == '(' && nextChar == ')'));

        std::string ins;
        size_t cursorPosInIns = 0;
        if (splitPair) {
            ins = eol + indent + oneTab + eol + indent;
            cursorPosInIns = eol.size() + indent.size() + oneTab.size();
        } else if (openBlock) {
            ins = eol + indent + oneTab;
            cursorPosInIns = ins.size();
        } else {
            ins = eol + indent;
            cursorPosInIns = ins.size();
        }

        rawReplace(s, delLen, ins);
        tx.ops.push_back(EditOp{s, oldStr, ins});
        c.anchor = c.head = s + cursorPosInIns;
        c.preferredCol = offsetToPos(c.head).col;
        delta += static_cast<int64_t>(ins.size()) - static_cast<int64_t>(delLen);
    }

    tx.cursorsAfter = cursors_;
    recordTransaction(std::move(tx));
}

bool PieceTreeDocument::indentOrEmmet(bool shiftTab, const std::string& langId) {
    normalizeCursors();
    std::string eol = useCrlf_ ? "\r\n" : "\n";

    // Try Emmet expansion on Tab when single cursor has no selection in HTML/JSX/TSX
    if (!shiftTab && cursors_.size() == 1 && !cursors_[0].hasSelection()) {
        if (langId == "HTML" || langId == "JSX" || langId == "TSX") {
            size_t head = cursors_[0].head;
            TextPos tp = offsetToPos(head);
            std::string lineStr = getLineText(tp.line);
            if (tp.col <= lineStr.size()) {
                size_t startCol = tp.col;
                while (startCol > 0 && lineStr[startCol - 1] != ' ' && lineStr[startCol - 1] != '\t' && lineStr[startCol - 1] != '>') {
                    --startCol;
                }
                std::string abbr = lineStr.substr(startCol, tp.col - startCol);
                std::string indent;
                for (char ch : lineStr) {
                    if (ch == ' ' || ch == '\t') indent.push_back(ch);
                    else break;
                }
                std::string expanded = expandEmmetAbbrev(abbr, indent, eol);
                if (!expanded.empty()) {
                    size_t abbrByteStart = head - abbr.size();
                    UndoTransaction tx;
                    tx.cursorsBefore = cursors_;
                    rawReplace(abbrByteStart, abbr.size(), expanded);
                    tx.ops.push_back(EditOp{abbrByteStart, abbr, expanded});
                    size_t innerSpot = expanded.find("></");
                    size_t newHead = (innerSpot != std::string::npos) ? (abbrByteStart + innerSpot + 1) : (abbrByteStart + expanded.size());
                    setSingleCursor(newHead, false);
                    tx.cursorsAfter = cursors_;
                    recordTransaction(std::move(tx));
                    return true;
                }
            }
        }
    }

    // Multi-line block indent / unindent if selection spans lines or Shift+Tab
    bool multiLine = shiftTab;
    for (const Cursor& c : cursors_) {
        if (c.hasSelection() && offsetToPos(c.selStart()).line != offsetToPos(c.selEnd()).line) {
            multiLine = true;
            break;
        }
    }

    if (!multiLine) {
        std::string spaces(static_cast<size_t>(tabSize_), ' ');
        insertText(spaces, false);
        return true;
    }

    // Collect unique affected lines
    std::vector<size_t> lines;
    for (const Cursor& c : cursors_) {
        size_t l0 = offsetToPos(c.selStart()).line;
        size_t l1 = offsetToPos(c.selEnd()).line;
        for (size_t l = l0; l <= l1; ++l) {
            if (lines.empty() || lines.back() != l) lines.push_back(l);
        }
    }

    UndoTransaction tx;
    tx.cursorsBefore = cursors_;
    std::string pad(static_cast<size_t>(tabSize_), ' ');
    int64_t totalDelta = 0;

    for (size_t l : lines) {
        size_t ls = 0, leEol = 0, leNo = 0;
        getLineByteRange(l, ls, leEol, leNo);
        if (!shiftTab) {
            rawReplace(ls, 0, pad);
            tx.ops.push_back(EditOp{ls, "", pad});
            totalDelta += static_cast<int64_t>(pad.size());
        } else {
            std::string lt = getTextRange(ls, std::min<size_t>(tabSize_, leNo - ls));
            size_t rm = 0;
            if (!lt.empty() && lt[0] == '\t') {
                rm = 1;
            } else {
                while (rm < lt.size() && lt[rm] == ' ') ++rm;
            }
            if (rm > 0) {
                std::string old = lt.substr(0, rm);
                rawReplace(ls, rm, "");
                tx.ops.push_back(EditOp{ls, old, ""});
                totalDelta -= static_cast<int64_t>(rm);
            }
        }
    }
    (void)totalDelta;
    if (!tx.ops.empty()) {
        // Re-clamp cursors cleanly
        normalizeCursors();
        tx.cursorsAfter = cursors_;
        recordTransaction(std::move(tx));
    }
    return true;
}

void PieceTreeDocument::deleteBackward(bool byWord) {
    normalizeCursors();
    UndoTransaction tx;
    tx.cursorsBefore = cursors_;
    int64_t delta = 0;

    for (Cursor& c : cursors_) {
        size_t s = static_cast<size_t>(static_cast<int64_t>(c.selStart()) + delta);
        size_t e = static_cast<size_t>(static_cast<int64_t>(c.selEnd()) + delta);
        if (s == e) {
            if (s == 0) continue;
            // Delete matching empty pair e.g. (|)
            if (!byWord && s < totalBytes_) {
                std::string pair = getTextRange(s - 1, 2);
                if (pair.size() == 2 && matchingClosePair(pair[0]) == pair[1]) {
                    rawReplace(s - 1, 2, "");
                    tx.ops.push_back(EditOp{s - 1, pair, ""});
                    c.anchor = c.head = s - 1;
                    delta -= 2;
                    continue;
                }
            }
            size_t delStart = s - 1;
            if (delStart > 0 && getTextRange(delStart - 1, 2) == "\r\n") {
                --delStart;
            } else if (byWord) {
                while (delStart > 0 && std::isspace(static_cast<unsigned char>(getTextRange(delStart - 1, 1)[0]))) --delStart;
                while (delStart > 0 && isWordChar(getTextRange(delStart - 1, 1)[0])) --delStart;
            } else {
                // UTF-8 continuation bytes step-back
                while (delStart > 0 && (static_cast<uint8_t>(getTextRange(delStart, 1)[0]) & 0xC0) == 0x80) {
                    --delStart;
                }
            }
            size_t len = s - delStart;
            std::string old = getTextRange(delStart, len);
            rawReplace(delStart, len, "");
            tx.ops.push_back(EditOp{delStart, old, ""});
            c.anchor = c.head = delStart;
            delta -= static_cast<int64_t>(len);
        } else {
            size_t len = e - s;
            std::string old = getTextRange(s, len);
            rawReplace(s, len, "");
            tx.ops.push_back(EditOp{s, old, ""});
            c.anchor = c.head = s;
            delta -= static_cast<int64_t>(len);
        }
        c.preferredCol = offsetToPos(c.head).col;
    }
    normalizeCursors();
    tx.cursorsAfter = cursors_;
    recordTransaction(std::move(tx));
}

void PieceTreeDocument::deleteForward(bool byWord) {
    normalizeCursors();
    UndoTransaction tx;
    tx.cursorsBefore = cursors_;
    int64_t delta = 0;

    for (Cursor& c : cursors_) {
        size_t s = static_cast<size_t>(static_cast<int64_t>(c.selStart()) + delta);
        size_t e = static_cast<size_t>(static_cast<int64_t>(c.selEnd()) + delta);
        if (s == e) {
            if (s >= totalBytes_) continue;
            size_t delEnd = s + 1;
            if (getTextRange(s, 2) == "\r\n") {
                delEnd = s + 2;
            } else if (byWord) {
                while (delEnd < totalBytes_ && isWordChar(getTextRange(delEnd, 1)[0])) ++delEnd;
                while (delEnd < totalBytes_ && std::isspace(static_cast<unsigned char>(getTextRange(delEnd, 1)[0]))) ++delEnd;
            } else {
                while (delEnd < totalBytes_ && (static_cast<uint8_t>(getTextRange(delEnd, 1)[0]) & 0xC0) == 0x80) {
                    ++delEnd;
                }
            }
            size_t len = delEnd - s;
            std::string old = getTextRange(s, len);
            rawReplace(s, len, "");
            tx.ops.push_back(EditOp{s, old, ""});
            c.anchor = c.head = s;
            delta -= static_cast<int64_t>(len);
        } else {
            size_t len = e - s;
            std::string old = getTextRange(s, len);
            rawReplace(s, len, "");
            tx.ops.push_back(EditOp{s, old, ""});
            c.anchor = c.head = s;
            delta -= static_cast<int64_t>(len);
        }
        c.preferredCol = offsetToPos(c.head).col;
    }
    normalizeCursors();
    tx.cursorsAfter = cursors_;
    recordTransaction(std::move(tx));
}

void PieceTreeDocument::moveCursors(MoveDir dir, bool select, bool byWord, int pageLines) {
    size_t lc = lineCount();
    for (Cursor& c : cursors_) {
        if (!select && c.hasSelection() && (dir == MoveDir::Left || dir == MoveDir::Right)) {
            c.head = (dir == MoveDir::Left) ? c.selStart() : c.selEnd();
            c.anchor = c.head;
            c.preferredCol = offsetToPos(c.head).col;
            continue;
        }

        size_t h = c.head;
        TextPos tp = offsetToPos(h);
        bool updatePrefCol = true;

        switch (dir) {
            case MoveDir::Left: {
                if (h > 0) {
                    if (byWord) {
                        while (h > 0 && !isWordChar(getTextRange(h - 1, 1)[0])) --h;
                        while (h > 0 && isWordChar(getTextRange(h - 1, 1)[0])) --h;
                    } else if (h >= 2 && getTextRange(h - 2, 2) == "\r\n") {
                        h -= 2;
                    } else {
                        --h;
                        while (h > 0 && (static_cast<uint8_t>(getTextRange(h, 1)[0]) & 0xC0) == 0x80) --h;
                    }
                }
                break;
            }
            case MoveDir::Right: {
                if (h < totalBytes_) {
                    if (byWord) {
                        while (h < totalBytes_ && isWordChar(getTextRange(h, 1)[0])) ++h;
                        while (h < totalBytes_ && !isWordChar(getTextRange(h, 1)[0])) ++h;
                    } else if (getTextRange(h, 2) == "\r\n") {
                        h += 2;
                    } else {
                        ++h;
                        while (h < totalBytes_ && (static_cast<uint8_t>(getTextRange(h, 1)[0]) & 0xC0) == 0x80) ++h;
                    }
                }
                break;
            }
            case MoveDir::Up: {
                updatePrefCol = false;
                if (tp.line > 0) h = posToOffset(tp.line - 1, c.preferredCol);
                else h = 0;
                break;
            }
            case MoveDir::Down: {
                updatePrefCol = false;
                if (tp.line + 1 < lc) h = posToOffset(tp.line + 1, c.preferredCol);
                else h = totalBytes_;
                break;
            }
            case MoveDir::PageUp: {
                updatePrefCol = false;
                size_t nl = (tp.line > static_cast<size_t>(pageLines)) ? (tp.line - pageLines) : 0;
                h = posToOffset(nl, c.preferredCol);
                break;
            }
            case MoveDir::PageDown: {
                updatePrefCol = false;
                size_t nl = std::min(lc - 1, tp.line + static_cast<size_t>(pageLines));
                h = posToOffset(nl, c.preferredCol);
                break;
            }
            case MoveDir::Home: {
                std::string lt = getLineText(tp.line);
                size_t firstNonWs = 0;
                while (firstNonWs < lt.size() && (lt[firstNonWs] == ' ' || lt[firstNonWs] == '\t')) ++firstNonWs;
                size_t targetCol = (tp.col == firstNonWs) ? 0 : firstNonWs;
                h = posToOffset(tp.line, targetCol);
                break;
            }
            case MoveDir::End: {
                size_t ls = 0, leEol = 0, leNo = 0;
                getLineByteRange(tp.line, ls, leEol, leNo);
                h = leNo;
                break;
            }
            case MoveDir::DocStart: h = 0; break;
            case MoveDir::DocEnd:   h = totalBytes_; break;
        }

        c.head = h;
        if (!select) c.anchor = h;
        if (updatePrefCol) c.preferredCol = offsetToPos(h).col;
    }
    normalizeCursors();
}

void PieceTreeDocument::selectAll() {
    cursors_.assign(1, Cursor{0, totalBytes_, 0});
}

void PieceTreeDocument::selectWordAt(size_t offset) {
    offset = std::min(offset, totalBytes_);
    size_t s = offset, e = offset;
    while (s > 0 && isWordChar(getTextRange(s - 1, 1)[0])) --s;
    while (e < totalBytes_ && isWordChar(getTextRange(e, 1)[0])) ++e;
    cursors_.assign(1, Cursor{s, e, offsetToPos(e).col});
}

void PieceTreeDocument::expandSelection() {
    selectionHistory_.push_back(cursors_);
    Cursor c = primaryCursor();
    if (!c.hasSelection()) {
        selectWordAt(c.head);
        return;
    }
    TextPos sp = offsetToPos(c.selStart());
    TextPos ep = offsetToPos(c.selEnd());
    size_t ls = 0, leEol = 0, leNo = 0;
    getLineByteRange(sp.line, ls, leEol, leNo);
    if (c.selStart() > ls || c.selEnd() < leNo) {
        size_t rs = 0, reEol = 0, reNo = 0;
        getLineByteRange(ep.line, rs, reEol, reNo);
        cursors_.assign(1, Cursor{ls, reNo, 0});
    } else {
        selectAll();
    }
}

void PieceTreeDocument::shrinkSelection() {
    if (!selectionHistory_.empty()) {
        cursors_ = selectionHistory_.back();
        selectionHistory_.pop_back();
    }
}

bool PieceTreeDocument::addNextOccurrence() {
    normalizeCursors();
    Cursor last = cursors_.back();
    if (!last.hasSelection()) {
        size_t s = last.head, e = last.head;
        while (s > 0 && isWordChar(getTextRange(s - 1, 1)[0])) --s;
        while (e < totalBytes_ && isWordChar(getTextRange(e, 1)[0])) ++e;
        if (e > s) {
            cursors_.back().anchor = s;
            cursors_.back().head = e;
            return true;
        }
        return false;
    }

    std::string needle = getTextRange(last.selStart(), last.selEnd() - last.selStart());
    if (needle.empty()) return false;

    auto matches = findMatches(needle, true, false, false, 5000);
    for (const auto& m : matches) {
        if (m.start >= last.selEnd()) {
            cursors_.push_back(Cursor{m.start, m.end, offsetToPos(m.end).col});
            normalizeCursors();
            return true;
        }
    }
    // Wrap around from start
    for (const auto& m : matches) {
        bool exists = false;
        for (const Cursor& c : cursors_) {
            if (c.selStart() == m.start && c.selEnd() == m.end) { exists = true; break; }
        }
        if (!exists) {
            cursors_.push_back(Cursor{m.start, m.end, offsetToPos(m.end).col});
            normalizeCursors();
            return true;
        }
    }
    return false;
}

int PieceTreeDocument::selectAllOccurrences() {
    Cursor p = primaryCursor();
    if (!p.hasSelection()) selectWordAt(p.head);
    p = primaryCursor();
    std::string needle = getTextRange(p.selStart(), p.selEnd() - p.selStart());
    if (needle.empty()) return 0;

    auto matches = findMatches(needle, true, false, false, 10000);
    if (matches.empty()) return 0;
    cursors_.clear();
    for (const auto& m : matches) {
        cursors_.push_back(Cursor{m.start, m.end, offsetToPos(m.end).col});
    }
    normalizeCursors();
    return static_cast<int>(cursors_.size());
}

void PieceTreeDocument::addCursorVertical(int deltaLine) {
    if (cursors_.empty()) return;
    Cursor ref = (deltaLine < 0) ? cursors_.front() : cursors_.back();
    TextPos tp = offsetToPos(ref.head);
    int64_t nl = static_cast<int64_t>(tp.line) + deltaLine;
    if (nl < 0 || nl >= static_cast<int64_t>(lineCount())) return;
    size_t off = posToOffset(static_cast<size_t>(nl), ref.preferredCol);
    cursors_.push_back(Cursor{off, off, ref.preferredCol});
    normalizeCursors();
}

void PieceTreeDocument::addCursorsToLineEnds() {
    Cursor p = primaryCursor();
    size_t l0 = offsetToPos(p.selStart()).line;
    size_t l1 = offsetToPos(p.selEnd()).line;
    cursors_.clear();
    for (size_t l = l0; l <= l1; ++l) {
        size_t ls = 0, leEol = 0, leNo = 0;
        getLineByteRange(l, ls, leEol, leNo);
        cursors_.push_back(Cursor{leNo, leNo, leNo - ls});
    }
    normalizeCursors();
}

void PieceTreeDocument::moveLinesVertical(int deltaLine) {
    Cursor p = primaryCursor();
    size_t l0 = offsetToPos(p.selStart()).line;
    size_t l1 = offsetToPos(p.selEnd()).line;
    if (deltaLine < 0 && l0 == 0) return;
    if (deltaLine > 0 && l1 + 1 >= lineCount()) return;

    UndoTransaction tx;
    tx.cursorsBefore = cursors_;
    std::string eol = useCrlf_ ? "\r\n" : "\n";

    if (deltaLine < 0) {
        std::string above = getLineText(l0 - 1);
        size_t sAbove = 0, eAboveEol = 0, eAboveNo = 0;
        getLineByteRange(l0 - 1, sAbove, eAboveEol, eAboveNo);
        size_t sBlock = 0, eBlockEol = 0, eBlockNo = 0;
        getLineByteRange(l1, sBlock, eBlockEol, eBlockNo);
        std::string blockText = getTextRange(eAboveEol, eBlockNo - eAboveEol);
        std::string combined = blockText + eol + above;
        std::string old = getTextRange(sAbove, eBlockNo - sAbove);
        rawReplace(sAbove, eBlockNo - sAbove, combined);
        tx.ops.push_back(EditOp{sAbove, old, combined});
        int64_t shift = -static_cast<int64_t>(above.size() + eol.size());
        for (Cursor& c : cursors_) {
            c.anchor = static_cast<size_t>(static_cast<int64_t>(c.anchor) + shift);
            c.head   = static_cast<size_t>(static_cast<int64_t>(c.head) + shift);
        }
    } else {
        std::string below = getLineText(l1 + 1);
        size_t sFirst = 0, eFirstEol = 0, eFirstNo = 0;
        getLineByteRange(l0, sFirst, eFirstEol, eFirstNo);
        size_t sLast = 0, eLastEol = 0, eLastNo = 0;
        getLineByteRange(l1, sLast, eLastEol, eLastNo);
        size_t sBelow = 0, eBelowEol = 0, eBelowNo = 0;
        getLineByteRange(l1 + 1, sBelow, eBelowEol, eBelowNo);

        std::string blockText = getTextRange(sFirst, eLastNo - sFirst);
        std::string combined = below + eol + blockText;
        std::string old = getTextRange(sFirst, eBelowNo - sFirst);
        rawReplace(sFirst, eBelowNo - sFirst, combined);
        tx.ops.push_back(EditOp{sFirst, old, combined});
        size_t shift = below.size() + eol.size();
        for (Cursor& c : cursors_) {
            c.anchor += shift;
            c.head   += shift;
        }
    }
    normalizeCursors();
    tx.cursorsAfter = cursors_;
    recordTransaction(std::move(tx));
}

void PieceTreeDocument::copyLinesVertical(int deltaLine) {
    Cursor p = primaryCursor();
    size_t l0 = offsetToPos(p.selStart()).line;
    size_t l1 = offsetToPos(p.selEnd()).line;
    size_t s0 = 0, e0Eol = 0, e0No = 0;
    getLineByteRange(l0, s0, e0Eol, e0No);
    size_t s1 = 0, e1Eol = 0, e1No = 0;
    getLineByteRange(l1, s1, e1Eol, e1No);

    std::string eol = useCrlf_ ? "\r\n" : "\n";
    std::string block = getTextRange(s0, e1No - s0);
    UndoTransaction tx;
    tx.cursorsBefore = cursors_;

    if (deltaLine < 0) {
        std::string ins = block + eol;
        rawReplace(s0, 0, ins);
        tx.ops.push_back(EditOp{s0, "", ins});
    } else {
        std::string ins = eol + block;
        rawReplace(e1No, 0, ins);
        tx.ops.push_back(EditOp{e1No, "", ins});
        size_t shift = ins.size();
        for (Cursor& c : cursors_) { c.anchor += shift; c.head += shift; }
    }
    normalizeCursors();
    tx.cursorsAfter = cursors_;
    recordTransaction(std::move(tx));
}

void PieceTreeDocument::deleteLines() {
    Cursor p = primaryCursor();
    size_t l0 = offsetToPos(p.selStart()).line;
    size_t l1 = offsetToPos(p.selEnd()).line;
    size_t s0 = 0, e0Eol = 0, e0No = 0;
    getLineByteRange(l0, s0, e0Eol, e0No);
    size_t s1 = 0, e1Eol = 0, e1No = 0;
    getLineByteRange(l1, s1, e1Eol, e1No);

    size_t delStart = s0;
    size_t delEnd = e1Eol;
    if (delEnd == totalBytes_ && delStart > 0) {
        if (delStart >= 2 && getTextRange(delStart - 2, 2) == "\r\n") delStart -= 2;
        else --delStart;
    }
    if (delEnd <= delStart) return;

    UndoTransaction tx;
    tx.cursorsBefore = cursors_;
    std::string old = getTextRange(delStart, delEnd - delStart);
    rawReplace(delStart, delEnd - delStart, "");
    tx.ops.push_back(EditOp{delStart, old, ""});
    setSingleCursor(std::min(s0, totalBytes_), false);
    tx.cursorsAfter = cursors_;
    recordTransaction(std::move(tx));
}

void PieceTreeDocument::duplicateSelection() {
    Cursor p = primaryCursor();
    if (!p.hasSelection()) {
        copyLinesVertical(1);
        return;
    }
    std::string sel = getTextRange(p.selStart(), p.selEnd() - p.selStart());
    UndoTransaction tx;
    tx.cursorsBefore = cursors_;
    rawReplace(p.selEnd(), 0, sel);
    tx.ops.push_back(EditOp{p.selEnd(), "", sel});
    cursors_.assign(1, Cursor{p.selEnd(), p.selEnd() + sel.size(), 0});
    tx.cursorsAfter = cursors_;
    recordTransaction(std::move(tx));
}

void PieceTreeDocument::toggleLineComment(const std::string& tok) {
    if (tok.empty()) return;
    Cursor p = primaryCursor();
    size_t l0 = offsetToPos(p.selStart()).line;
    size_t l1 = offsetToPos(p.selEnd()).line;

    bool allCommented = true;
    for (size_t l = l0; l <= l1; ++l) {
        std::string lt = getLineText(l);
        size_t ns = 0;
        while (ns < lt.size() && (lt[ns] == ' ' || lt[ns] == '\t')) ++ns;
        if (ns == lt.size()) continue;
        if (lt.compare(ns, tok.size(), tok) != 0) {
            allCommented = false;
            break;
        }
    }

    UndoTransaction tx;
    tx.cursorsBefore = cursors_;
    std::string prefix = tok + " ";

    for (size_t l = l0; l <= l1; ++l) {
        size_t ls = 0, leEol = 0, leNo = 0;
        getLineByteRange(l, ls, leEol, leNo);
        std::string lt = getTextRange(ls, leNo - ls);
        size_t ns = 0;
        while (ns < lt.size() && (lt[ns] == ' ' || lt[ns] == '\t')) ++ns;
        if (ns == lt.size() && l0 != l1) continue;

        if (!allCommented) {
            rawReplace(ls + ns, 0, prefix);
            tx.ops.push_back(EditOp{ls + ns, "", prefix});
        } else {
            size_t rmLen = tok.size();
            if (lt.compare(ns, prefix.size(), prefix) == 0) rmLen = prefix.size();
            std::string old = lt.substr(ns, rmLen);
            rawReplace(ls + ns, rmLen, "");
            tx.ops.push_back(EditOp{ls + ns, old, ""});
        }
    }
    normalizeCursors();
    tx.cursorsAfter = cursors_;
    recordTransaction(std::move(tx));
}

void PieceTreeDocument::toggleBlockComment(const std::string& openTok, const std::string& closeTok) {
    if (openTok.empty() || closeTok.empty()) return;
    Cursor p = primaryCursor();
    size_t s = p.selStart(), e = p.selEnd();
    std::string sel = getTextRange(s, e - s);
    UndoTransaction tx;
    tx.cursorsBefore = cursors_;

    if (sel.size() >= openTok.size() + closeTok.size() &&
        sel.compare(0, openTok.size(), openTok) == 0 &&
        sel.compare(sel.size() - closeTok.size(), closeTok.size(), closeTok) == 0) {
        std::string inner = sel.substr(openTok.size(), sel.size() - openTok.size() - closeTok.size());
        rawReplace(s, sel.size(), inner);
        tx.ops.push_back(EditOp{s, sel, inner});
        cursors_.assign(1, Cursor{s, s + inner.size(), 0});
    } else {
        std::string wrapped = openTok + sel + closeTok;
        rawReplace(s, sel.size(), wrapped);
        tx.ops.push_back(EditOp{s, sel, wrapped});
        cursors_.assign(1, Cursor{s + openTok.size(), s + openTok.size() + sel.size(), 0});
    }
    tx.cursorsAfter = cursors_;
    recordTransaction(std::move(tx));
}

std::string PieceTreeDocument::getCopyText(bool& outIsFullLine) const {
    outIsFullLine = false;
    if (cursors_.size() == 1 && !cursors_[0].hasSelection()) {
        outIsFullLine = true;
        TextPos tp = offsetToPos(cursors_[0].head);
        std::string eol = useCrlf_ ? "\r\n" : "\n";
        return getLineText(tp.line) + eol;
    }
    std::string out;
    std::string eol = useCrlf_ ? "\r\n" : "\n";
    for (size_t i = 0; i < cursors_.size(); ++i) {
        if (i > 0) out += eol;
        out += getTextRange(cursors_[i].selStart(), cursors_[i].selEnd() - cursors_[i].selStart());
    }
    return out;
}

std::string PieceTreeDocument::cutSelectionOrLine() {
    bool fullLine = false;
    std::string copied = getCopyText(fullLine);
    if (fullLine) {
        deleteLines();
    } else {
        deleteBackward(false);
    }
    return copied;
}

void PieceTreeDocument::pasteText(const std::string& text) {
    if (text.empty()) return;
    insertText(text, false);
}

std::vector<SearchMatch> PieceTreeDocument::findMatches(
    const std::string& query,
    bool matchCase,
    bool wholeWord,
    bool useRegex,
    size_t maxResults
) const {
    std::vector<SearchMatch> out;
    if (query.empty() || totalBytes_ == 0) return out;

    // Cap full-string regex/search scan safely for multi-hundred-MB files
    size_t scanLimit = std::min<size_t>(totalBytes_, 32 * 1024 * 1024);
    std::string hay = getTextRange(0, scanLimit);

    if (useRegex) {
        std::vector<ReAtom> atoms;
        bool anchorStart = false, anchorEnd = false;
        if (!compileMiniRegex(query, !matchCase, atoms, anchorStart, anchorEnd)) return out;
        bool icase = !matchCase;

        for (size_t i = 0; i < hay.size() && out.size() < maxResults; ) {
            if (anchorStart && i > 0 && hay[i - 1] != '\n') {
                const void* nl = std::memchr(hay.data() + i, '\n', hay.size() - i);
                if (!nl) break;
                i = static_cast<size_t>(static_cast<const char*>(nl) - hay.data()) + 1;
                continue;
            }
            size_t matchEnd = i;
            int stepsLeft = 20000;
            if (matchAtomsHere(atoms, 0, hay, i, icase, anchorEnd, matchEnd, stepsLeft) && matchEnd > i) {
                out.push_back(SearchMatch{i, matchEnd, offsetToPos(i).line});
                i = matchEnd;
            } else {
                ++i;
            }
        }
        return out;
    }

    std::string needle = matchCase ? query : toLowerAscii(query);
    size_t nlen = needle.size();
    char firstLo = needle[0];
    char firstHi = static_cast<char>(std::toupper(static_cast<unsigned char>(firstLo)));

    for (size_t i = 0; i + nlen <= hay.size() && out.size() < maxResults; ++i) {
        char ch = hay[i];
        if (matchCase ? (ch != firstLo) : (ch != firstLo && ch != firstHi)) continue;

        bool match = true;
        for (size_t k = 1; k < nlen; ++k) {
            char hc = hay[i + k];
            if (!matchCase && hc >= 'A' && hc <= 'Z') hc = static_cast<char>(hc - 'A' + 'a');
            if (hc != needle[k]) { match = false; break; }
        }
        if (!match) continue;

        if (wholeWord) {
            if (i > 0 && isWordChar(hay[i - 1])) continue;
            if (i + nlen < hay.size() && isWordChar(hay[i + nlen])) continue;
        }
        out.push_back(SearchMatch{i, i + nlen, offsetToPos(i).line});
        i += nlen - 1;
    }
    return out;
}

bool PieceTreeDocument::replaceSingleMatch(const SearchMatch& m, const std::string& replacement) {
    if (m.end > totalBytes_ || m.start > m.end) return false;
    UndoTransaction tx;
    tx.cursorsBefore = cursors_;
    std::string old = getTextRange(m.start, m.end - m.start);
    rawReplace(m.start, m.end - m.start, replacement);
    tx.ops.push_back(EditOp{m.start, old, replacement});
    setSingleCursor(m.start + replacement.size(), false);
    tx.cursorsAfter = cursors_;
    recordTransaction(std::move(tx));
    return true;
}

int PieceTreeDocument::replaceAllMatches(
    const std::string& query,
    const std::string& replacement,
    bool matchCase,
    bool wholeWord,
    bool useRegex
) {
    auto matches = findMatches(query, matchCase, wholeWord, useRegex, 50000);
    if (matches.empty()) return 0;

    UndoTransaction tx;
    tx.cursorsBefore = cursors_;
    for (auto it = matches.rbegin(); it != matches.rend(); ++it) {
        std::string old = getTextRange(it->start, it->end - it->start);
        rawReplace(it->start, it->end - it->start, replacement);
        tx.ops.push_back(EditOp{it->start, old, replacement});
    }
    std::reverse(tx.ops.begin(), tx.ops.end());
    normalizeCursors();
    tx.cursorsAfter = cursors_;
    recordTransaction(std::move(tx));
    return static_cast<int>(matches.size());
}

} // namespace tvs
