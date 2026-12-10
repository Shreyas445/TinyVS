#include "extensions.h"
#include <fstream>
#include <sstream>

namespace tvs {

namespace {

// ============================================================================
// Pure C++ FIPS 180-4 SHA-256 (Zero OpenSSL dependency)
// ============================================================================
struct Sha256Ctx {
    uint32_t state[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    uint64_t bitLen = 0;
    uint8_t buf[64] = {};
    size_t bufLen = 0;

    static inline uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

    void transform(const uint8_t block[64]) {
        static const uint32_t K[64] = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffa,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
        };
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(block[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
        uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = h + S1 + ch + K[i] + w[i];
            uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + maj;
            h = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        state[0] += a; state[1] += b; state[2] += c; state[3] += d;
        state[4] += e; state[5] += f; state[6] += g; state[7] += h;
    }

    void update(const uint8_t* data, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            buf[bufLen++] = data[i];
            if (bufLen == 64) {
                transform(buf);
                bitLen += 512;
                bufLen = 0;
            }
        }
    }

    std::string finalHex() {
        bitLen += bufLen * 8ULL;
        buf[bufLen++] = 0x80;
        if (bufLen > 56) {
            while (bufLen < 64) buf[bufLen++] = 0;
            transform(buf);
            bufLen = 0;
        }
        while (bufLen < 56) buf[bufLen++] = 0;
        for (int i = 7; i >= 0; --i) {
            buf[bufLen++] = static_cast<uint8_t>((bitLen >> (i * 8)) & 0xFFu);
        }
        transform(buf);
        static const char* kHex = "0123456789abcdef";
        std::string out;
        out.reserve(64);
        for (int i = 0; i < 8; ++i) {
            for (int shift = 28; shift >= 0; shift -= 4) {
                out.push_back(kHex[(state[i] >> shift) & 0xFu]);
            }
        }
        return out;
    }
};

// ============================================================================
// Pure C++ RFC-1951 Raw Deflate Inflater (Zero external zlib dependency!)
// ============================================================================
struct BitReader {
    const uint8_t* data = nullptr;
    size_t len = 0;
    size_t pos = 0;
    uint32_t bitBuf = 0;
    int bitCount = 0;

    bool ensure(int n) {
        while (bitCount < n) {
            if (pos >= len) return false;
            bitBuf |= static_cast<uint32_t>(data[pos++]) << bitCount;
            bitCount += 8;
        }
        return true;
    }

    uint32_t readBits(int n) {
        if (n == 0) return 0;
        if (!ensure(n)) return 0;
        uint32_t v = bitBuf & ((1u << n) - 1u);
        bitBuf >>= n;
        bitCount -= n;
        return v;
    }

    void alignByte() {
        int drop = bitCount & 7;
        bitBuf >>= drop;
        bitCount -= drop;
    }
};

struct HuffTable {
    static constexpr int MAX_BITS = 15;
    int counts[MAX_BITS + 1] = {};
    int symbols[320] = {};

    bool build(const int* lengths, int numSyms) {
        std::memset(counts, 0, sizeof(counts));
        for (int i = 0; i < numSyms; ++i) {
            if (lengths[i] < 0 || lengths[i] > MAX_BITS) return false;
            counts[lengths[i]]++;
        }
        if (counts[0] == numSyms) return true;

        int left = 1;
        for (int b = 1; b <= MAX_BITS; ++b) {
            left <<= 1;
            left -= counts[b];
            if (left < 0) return false;
        }

        int offs[MAX_BITS + 1] = {};
        for (int b = 1; b < MAX_BITS; ++b) {
            offs[b + 1] = offs[b] + counts[b];
        }
        for (int s = 0; s < numSyms; ++s) {
            if (lengths[s] != 0) {
                symbols[offs[lengths[s]]++] = s;
            }
        }
        return true;
    }

    int decode(BitReader& br) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= MAX_BITS; ++len) {
            if (!br.ensure(1)) return -1;
            code |= static_cast<int>(br.readBits(1));
            int c = counts[len];
            if (code - c < first) {
                return symbols[index + (code - first)];
            }
            index += c;
            first += c;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }
};

static bool inflateRawDeflate(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& out, size_t maxOutBytes) {
    out.clear();
    BitReader br{src, srcLen, 0, 0, 0};

    static const int kLenBase[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static const int kLenExtra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const int kDistBase[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const int kDistExtra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static const int kOrder[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    bool finalBlock = false;
    while (!finalBlock) {
        if (!br.ensure(3)) return false;
        finalBlock = (br.readBits(1) != 0);
        uint32_t btype = br.readBits(2);

        if (btype == 0) {
            br.alignByte();
            uint16_t len = static_cast<uint16_t>(br.readBits(16));
            uint16_t nlen = static_cast<uint16_t>(br.readBits(16));
            if (static_cast<uint16_t>(~len) != nlen) return false;
            if (out.size() + len > maxOutBytes) return false;
            for (uint16_t i = 0; i < len; ++i) {
                if (!br.ensure(8)) return false;
                out.push_back(static_cast<uint8_t>(br.readBits(8)));
            }
        } else if (btype == 1 || btype == 2) {
            HuffTable litTable, distTable;
            if (btype == 1) {
                int litLens[288], distLens[32];
                for (int i = 0; i <= 143; ++i) litLens[i] = 8;
                for (int i = 144; i <= 255; ++i) litLens[i] = 9;
                for (int i = 256; i <= 279; ++i) litLens[i] = 7;
                for (int i = 280; i <= 287; ++i) litLens[i] = 8;
                for (int i = 0; i < 32; ++i) distLens[i] = 5;
                if (!litTable.build(litLens, 288) || !distTable.build(distLens, 32)) return false;
            } else {
                int hlit  = static_cast<int>(br.readBits(5)) + 257;
                int hdist = static_cast<int>(br.readBits(5)) + 1;
                int hclen = static_cast<int>(br.readBits(4)) + 4;
                if (hlit > 286 || hdist > 30) return false;
                int clLens[19] = {};
                for (int i = 0; i < hclen; ++i) clLens[kOrder[i]] = static_cast<int>(br.readBits(3));
                HuffTable clTable;
                if (!clTable.build(clLens, 19)) return false;

                int allLens[320] = {};
                int idx = 0, total = hlit + hdist;
                while (idx < total) {
                    int sym = clTable.decode(br);
                    if (sym < 0) return false;
                    if (sym < 16) {
                        allLens[idx++] = sym;
                    } else if (sym == 16) {
                        if (idx == 0) return false;
                        int rep = static_cast<int>(br.readBits(2)) + 3;
                        int prev = allLens[idx - 1];
                        while (rep-- > 0 && idx < total) allLens[idx++] = prev;
                    } else if (sym == 17) {
                        int rep = static_cast<int>(br.readBits(3)) + 3;
                        while (rep-- > 0 && idx < total) allLens[idx++] = 0;
                    } else if (sym == 18) {
                        int rep = static_cast<int>(br.readBits(7)) + 11;
                        while (rep-- > 0 && idx < total) allLens[idx++] = 0;
                    } else {
                        return false;
                    }
                }
                if (!litTable.build(allLens, hlit) || !distTable.build(allLens + hlit, hdist)) return false;
            }

            while (true) {
                int sym = litTable.decode(br);
                if (sym < 0) return false;
                if (sym < 256) {
                    if (out.size() + 1 > maxOutBytes) return false;
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    int li = sym - 257;
                    if (li < 0 || li >= 29) return false;
                    int matchLen = kLenBase[li] + static_cast<int>(br.readBits(kLenExtra[li]));
                    int di = distTable.decode(br);
                    if (di < 0 || di >= 30) return false;
                    int dist = kDistBase[di] + static_cast<int>(br.readBits(kDistExtra[di]));
                    if (dist <= 0 || static_cast<size_t>(dist) > out.size()) return false;
                    if (out.size() + static_cast<size_t>(matchLen) > maxOutBytes) return false;
                    for (int k = 0; k < matchLen; ++k) {
                        uint8_t b = out[out.size() - static_cast<size_t>(dist)];
                        out.push_back(b);
                    }
                }
            }
        } else {
            return false;
        }
    }
    return true;
}

static inline uint16_t rdU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

static inline uint32_t rdU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

// ============================================================================
// Lightweight Zero-Dependency JSON Value Extraction Helpers
// ============================================================================
static size_t skipJsonWs(const std::string& s, size_t i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    return i;
}

static bool parseJsonStringAt(const std::string& s, size_t& pos, std::string& out) {
    pos = skipJsonWs(s, pos);
    if (pos >= s.size() || s[pos] != '"') return false;
    ++pos;
    out.clear();
    while (pos < s.size()) {
        char c = s[pos++];
        if (c == '"') return true;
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
    return false;
}

static size_t findMatchingBrace(const std::string& s, size_t openPos, char openCh, char closeCh) {
    int depth = 0;
    bool inStr = false;
    for (size_t i = openPos; i < s.size(); ++i) {
        char c = s[i];
        if (inStr) {
            if (c == '\\') { ++i; continue; }
            if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; continue; }
        if (c == openCh) ++depth;
        else if (c == closeCh) {
            --depth;
            if (depth == 0) return i;
        }
    }
    return std::string::npos;
}

static bool extractJsonStringField(const std::string& obj, const std::string& key, std::string& out) {
    std::string pat = "\"" + key + "\"";
    size_t p = obj.find(pat);
    if (p == std::string::npos) return false;
    size_t colon = obj.find(':', p + pat.size());
    if (colon == std::string::npos) return false;
    size_t valPos = colon + 1;
    return parseJsonStringAt(obj, valPos, out);
}

static bool extractJsonBoolField(const std::string& obj, const std::string& key, bool& out) {
    std::string pat = "\"" + key + "\"";
    size_t p = obj.find(pat);
    if (p == std::string::npos) return false;
    size_t colon = obj.find(':', p + pat.size());
    if (colon == std::string::npos) return false;
    size_t v = skipJsonWs(obj, colon + 1);
    if (obj.compare(v, 4, "true") == 0) { out = true; return true; }
    if (obj.compare(v, 5, "false") == 0) { out = false; return true; }
    return false;
}

static uint64_t extractJsonUIntField(const std::string& obj, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    size_t p = obj.find(pat);
    if (p == std::string::npos) return 0;
    size_t colon = obj.find(':', p + pat.size());
    if (colon == std::string::npos) return 0;
    size_t v = skipJsonWs(obj, colon + 1);
    uint64_t res = 0;
    while (v < obj.size() && obj[v] >= '0' && obj[v] <= '9') {
        res = res * 10ULL + static_cast<uint64_t>(obj[v] - '0');
        ++v;
    }
    return res;
}

static void extractJsonStringArrayField(const std::string& obj, const std::string& key, std::vector<std::string>& out) {
    out.clear();
    std::string pat = "\"" + key + "\"";
    size_t p = obj.find(pat);
    if (p == std::string::npos) return;
    size_t colon = obj.find(':', p + pat.size());
    if (colon == std::string::npos) return;
    size_t arrOpen = skipJsonWs(obj, colon + 1);
    if (arrOpen >= obj.size() || obj[arrOpen] != '[') return;
    size_t arrEnd = findMatchingBrace(obj, arrOpen, '[', ']');
    if (arrEnd == std::string::npos) return;
    size_t cur = arrOpen + 1;
    while (cur < arrEnd && out.size() < 12) {
        cur = skipJsonWs(obj, cur);
        if (cur >= arrEnd) break;
        if (obj[cur] == ',') { ++cur; continue; }
        std::string item;
        if (!parseJsonStringAt(obj, cur, item)) break;
        if (!item.empty()) out.push_back(std::move(item));
    }
}

static bool isSafeRelativeZipPath(const std::string& entryPath) {
    if (entryPath.empty() || entryPath.size() > 240) return false;
    if (entryPath[0] == '/' || entryPath[0] == '\\') return false;
    if (entryPath.find(':') != std::string::npos) return false;
    if (entryPath.find("..") != std::string::npos) return false;
    for (unsigned char c : entryPath) {
        if (c < 0x20 || c == 0x7F) return false;
    }
    // Reject Windows reserved device filenames in any path segment (CON, PRN, AUX, NUL, COM1..9, LPT1..9)
    size_t s = 0;
    while (s < entryPath.size()) {
        size_t sl = entryPath.find_first_of("/\\", s);
        std::string seg = (sl == std::string::npos) ? entryPath.substr(s) : entryPath.substr(s, sl - s);
        size_t dot = seg.find('.');
        std::string base = toLowerAscii(dot == std::string::npos ? seg : seg.substr(0, dot));
        if (base == "con" || base == "prn" || base == "aux" || base == "nul" ||
            (base.size() == 4 && (base.rfind("com", 0) == 0 || base.rfind("lpt", 0) == 0) && base[3] >= '1' && base[3] <= '9')) {
            return false;
        }
        if (sl == std::string::npos) break;
        s = sl + 1;
    }
    return true;
}

static bool isSuspiciousBinaryExt(const std::string& relPath) {
    std::string ext = getExtensionLower(relPath);
    return ext == "exe" || ext == "dll" || ext == "bat" || ext == "cmd" ||
           ext == "ps1" || ext == "vbs" || ext == "scr" || ext == "msi" ||
           ext == "com" || ext == "sh"  || ext == "so"  || ext == "dylib";
}

static std::vector<MarketplaceItem> curatedStarterCatalog() {
    std::vector<MarketplaceItem> list;
    auto add = [&](const char* pub, const char* name, const char* disp, const char* ver, const char* desc, uint64_t dl, bool verif) {
        MarketplaceItem m;
        m.id = std::string(pub) + "." + name;
        m.publisher = pub;
        m.name = name;
        m.displayName = disp;
        m.version = ver;
        m.description = desc;
        m.downloadCount = dl;
        m.verifiedPublisher = verif;
        m.categories = "Themes";
        m.repoUrl = "https://open-vsx.org/extension/" + m.publisher + "/" + m.name;
        m.downloadUrl = "https://open-vsx.org/api/" + m.publisher + "/" + m.name + "/" + m.version + "/file/" + m.id + "-" + m.version + ".vsix";
        ExtensionManager::evaluateItemSecurity(m);
        list.push_back(std::move(m));
    };
    add("dracula-theme", "theme-dracula", "Dracula Theme Official", "2.25.1", "Official Dracula Dark Color Theme (Native 0 MB RAM)", 7500000, true);
    add("Catppuccin", "catppuccin-vsc", "Catppuccin for VS Code", "3.16.0", "Soothing pastel theme suite: Mocha, Macchiato, Frappe, Latte", 3100000, true);
    add("zhuangtongfa", "Material-theme", "One Dark Pro", "3.17.0", "Atom's iconic One Dark theme for VS Code", 9800000, true);
    add("enkia", "tokyo-night", "Tokyo Night", "1.0.9", "Clean dark theme celebrating downtown Tokyo lights", 1900000, true);
    add("jdinhlife", "gruvbox", "Gruvbox Theme", "1.22.0", "Retro groove color scheme for VS Code", 1200000, true);
    add("arcticicestudio", "nord-visual-studio-code", "Nord", "0.19.0", "Arctic, north-bluish clean and elegant theme", 1100000, true);
    return list;
}

} // namespace

// ============================================================================
// ExtensionManager
// ============================================================================

ExtensionManager::ExtensionManager(Platform& platform) : platform_(platform) {
    loadTrustedPublishers();
    loadInstalled();
    searchResults_ = curatedStarterCatalog();
}

ExtensionManager::~ExtensionManager() {
    cancelOperations();
}

void ExtensionManager::cancelOperations() {
    cancelFlag_.store(true);
    detailCancelFlag_.store(true);
    if (searchThread_.joinable()) searchThread_.join();
    if (installThread_.joinable()) installThread_.join();
    if (detailThread_.joinable()) detailThread_.join();
    searching_.store(false);
    installing_.store(false);
}

std::string ExtensionManager::extensionsRootDir() const {
    std::string dir = joinPath(Platform::getAppConfigDir(), "extensions");
    Platform::createDirectories(dir);
    return dir;
}

std::string ExtensionManager::sha256Hex(const uint8_t* data, size_t len) {
    Sha256Ctx ctx;
    if (data && len > 0) ctx.update(data, len);
    return ctx.finalHex();
}

int ExtensionManager::levenshtein(const std::string& a, const std::string& b) {
    const size_t n = a.size(), m = b.size();
    if (n == 0) return static_cast<int>(m);
    if (m == 0) return static_cast<int>(n);
    std::vector<int> prev(m + 1), curr(m + 1);
    for (size_t j = 0; j <= m; ++j) prev[j] = static_cast<int>(j);
    for (size_t i = 1; i <= n; ++i) {
        curr[0] = static_cast<int>(i);
        for (size_t j = 1; j <= m; ++j) {
            int cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            curr[j] = std::min({prev[j] + 1, curr[j - 1] + 1, prev[j - 1] + cost});
        }
        prev.swap(curr);
    }
    return prev[m];
}

std::string ExtensionManager::urlEncode(const std::string& s) {
    static const char* kHex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

void ExtensionManager::evaluateItemSecurity(MarketplaceItem& item) {
    item.warnings.clear();
    item.typosquatTarget.clear();
    item.risk = RiskLevel::Safe;

    // 1. Check Verified Publisher badge
    if (!item.verifiedPublisher) {
        item.risk = RiskLevel::Caution;
        item.warnings.push_back("Publisher is NOT verified on OpenVSX.");
    }

    // 2. Check Reputation (low downloads = common malware/typosquat signal)
    if (!item.isLocalVsix && item.downloadCount < 1000) {
        if (item.risk == RiskLevel::Safe) item.risk = RiskLevel::Caution;
        item.warnings.push_back("Low download count (< 1,000). Verify source repository first.");
    }

    // 3. Anti-Typosquatting check against top well-known publishers
    static const char* kOfficialPublishers[] = {
        "ms-python", "microsoft", "ms-vscode", "esbenp", "dbaeumer", "eamodio",
        "pkief", "dracula-theme", "catppuccin", "github", "redhat", "rust-lang",
        "golang", "bradlc", "ritwickdey", "formulahendry", "zhuangtongfa",
        "svelte", "vue", "charliermarsh", "enkia", "arcticicestudio", "jdinhlife",
        "sainnhe", "equinusocio", "vscode-icons-team", nullptr
    };
    std::string pubLow = toLowerAscii(item.publisher);
    for (int i = 0; kOfficialPublishers[i]; ++i) {
        std::string off = kOfficialPublishers[i];
        if (pubLow == off) {
            item.typosquatTarget.clear();
            break;
        }
        int dist = levenshtein(pubLow, off);
        bool deceptiveAffix = (off.size() >= 5 && pubLow.size() > off.size() && pubLow.find(off) != std::string::npos);
        if ((off.size() >= 5 && dist <= 2) || deceptiveAffix) {
            item.typosquatTarget = off;
            item.risk = RiskLevel::HighRisk;
            item.warnings.push_back("HIGH RISK: Publisher '" + item.publisher + "' closely mimics official publisher '" + off + "'!");
            break;
        }
    }

    // 4. Declarative compatibility hint (check OpenVSX categories first for accuracy)
    std::string catOnly = toLowerAscii(item.categories);
    std::string titleLow = toLowerAscii(item.displayName + " " + item.name);
    if (!catOnly.empty()) {
        item.likelyDeclarative = (catOnly.find("theme") != std::string::npos ||
                                  catOnly.find("snippet") != std::string::npos);
    } else {
        item.likelyDeclarative = (titleLow.find("theme") != std::string::npos ||
                                  titleLow.find("snippet") != std::string::npos);
    }
    if (!item.likelyDeclarative) {
        item.warnings.push_back("Note: Uses Node.js/VS Code APIs. Tiny VS runs Themes & Snippets natively (0 MB RAM) and blocks JS code.");
    }
}

bool ExtensionManager::isPublisherTrusted(const std::string& publisher) const {
    std::lock_guard<std::mutex> lk(mutex_);
    return trustedPublishers_.count(toLowerAscii(publisher)) > 0;
}

void ExtensionManager::markPublisherTrusted(const std::string& publisher) {
    if (publisher.empty()) return;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        trustedPublishers_.insert(toLowerAscii(publisher));
    }
    saveTrustedPublishers();
}

void ExtensionManager::loadTrustedPublishers() {
    std::string path = joinPath(Platform::getAppConfigDir(), "trusted_publishers.cfg");
    std::ifstream in(path);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (!line.empty()) trustedPublishers_.insert(toLowerAscii(line));
    }
}

void ExtensionManager::saveTrustedPublishers() const {
    std::string path = joinPath(Platform::getAppConfigDir(), "trusted_publishers.cfg");
    std::ofstream out(path, std::ios::trunc);
    if (!out) return;
    std::lock_guard<std::mutex> lk(mutex_);
    for (const auto& p : trustedPublishers_) out << p << "\n";
}

std::string ExtensionManager::statusMessage() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return statusMessage_;
}

std::vector<MarketplaceItem> ExtensionManager::searchResultsSnapshot() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return searchResults_;
}

std::vector<InstalledExtension> ExtensionManager::installedSnapshot() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return installed_;
}

std::vector<ContributedTheme> ExtensionManager::allInstalledThemes() const {
    std::lock_guard<std::mutex> lk(mutex_);
    std::vector<ContributedTheme> out;
    for (const auto& ext : installed_) {
        for (const auto& t : ext.themes) out.push_back(t);
    }
    return out;
}

bool ExtensionManager::isInstalled(const std::string& extensionId) const {
    std::lock_guard<std::mutex> lk(mutex_);
    std::string low = toLowerAscii(extensionId);
    for (const auto& e : installed_) {
        if (toLowerAscii(e.id) == low) return true;
    }
    return false;
}

bool ExtensionManager::findInstalled(const std::string& extensionId, InstalledExtension& outExt) const {
    std::lock_guard<std::mutex> lk(mutex_);
    std::string low = toLowerAscii(extensionId);
    for (const auto& e : installed_) {
        if (toLowerAscii(e.id) == low) {
            outExt = e;
            return true;
        }
    }
    return false;
}

void ExtensionManager::loadPopularCatalog() {
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (popularLoaded_) return;
        popularLoaded_ = true;
    }
    searchMarketplace("");
}

void ExtensionManager::searchMarketplace(const std::string& query) {
    if (searchThread_.joinable()) {
        cancelFlag_.store(true);
        searchThread_.join();
    }

    cancelFlag_.store(false);
    searching_.store(true);
    {
        std::lock_guard<std::mutex> lk(mutex_);
        statusMessage_ = query.empty() ? "Loading Native-Compatible OpenVSX Themes..." : "Searching OpenVSX Registry...";
    }

    searchThread_ = std::thread([this, query]() {
        Platform::setBackgroundThreadPriority();
        std::string url = query.empty()
                              ? "https://open-vsx.org/api/-/search?category=Themes&size=24&sortBy=downloadCount&sortOrder=desc"
                              : ("https://open-vsx.org/api/-/search?query=" + urlEncode(query) + "&size=24&sortBy=downloadCount&sortOrder=desc");
        std::string jsonBody;
        std::string err;
        bool ok = Platform::httpsGetStream(
            url,
            {{"Accept", "application/json"}},
            [&](const char* data, size_t len) -> bool {
                if (cancelFlag_.load() || jsonBody.size() + len > 2 * 1024 * 1024) return false;
                jsonBody.append(data, len);
                return true;
            },
            err
        );

        std::vector<MarketplaceItem> parsed;
        if (ok) {
            size_t arrKey = jsonBody.find("\"extensions\"");
            size_t arrOpen = (arrKey != std::string::npos) ? jsonBody.find('[', arrKey) : std::string::npos;
            if (arrOpen != std::string::npos) {
                size_t cur = arrOpen + 1;
                while (cur < jsonBody.size() && parsed.size() < 24) {
                    size_t objStart = jsonBody.find('{', cur);
                    if (objStart == std::string::npos) break;
                    size_t objEnd = findMatchingBrace(jsonBody, objStart, '{', '}');
                    if (objEnd == std::string::npos) break;
                    std::string obj = jsonBody.substr(objStart, objEnd - objStart + 1);
                    cur = objEnd + 1;

                    MarketplaceItem item;
                    extractJsonStringField(obj, "namespace", item.publisher);
                    extractJsonStringField(obj, "name", item.name);
                    if (item.publisher.empty() || item.name.empty()) continue;
                    item.id = item.publisher + "." + item.name;
                    if (!extractJsonStringField(obj, "displayName", item.displayName) || item.displayName.empty()) {
                        extractJsonStringField(obj, "title", item.displayName);
                    }
                    if (item.displayName.empty()) item.displayName = item.name;
                    extractJsonStringField(obj, "version", item.version);
                    extractJsonStringField(obj, "description", item.description);
                    extractJsonStringField(obj, "repository", item.repoUrl);
                    if (item.repoUrl.empty()) {
                        item.repoUrl = "https://open-vsx.org/extension/" + item.publisher + "/" + item.name;
                    }
                    item.downloadCount = extractJsonUIntField(obj, "downloadCount");

                    bool verif = false;
                    if (extractJsonBoolField(obj, "verifiedPublisher", verif) ||
                        extractJsonBoolField(obj, "verified", verif)) {
                        item.verifiedPublisher = verif;
                    } else {
                        std::string nsAccess;
                        if (extractJsonStringField(obj, "namespaceAccess", nsAccess) && nsAccess == "restricted") {
                            item.verifiedPublisher = true;
                        }
                    }

                    std::vector<std::string> cats;
                    extractJsonStringArrayField(obj, "categories", cats);
                    for (size_t ci = 0; ci < cats.size(); ++ci) {
                        if (ci > 0) item.categories += ", ";
                        item.categories += cats[ci];
                    }

                    // Extract direct .vsix download URL from nested "files": {"download": "..."}
                    std::string dlPath;
                    if (extractJsonStringField(obj, "download", dlPath) && !dlPath.empty()) {
                        if (dlPath.rfind("http", 0) == 0) item.downloadUrl = dlPath;
                        else item.downloadUrl = "https://open-vsx.org" + dlPath;
                    } else if (!item.version.empty()) {
                        item.downloadUrl = "https://open-vsx.org/api/" + item.publisher + "/" + item.name + "/" +
                                           item.version + "/file/" + item.id + "-" + item.version + ".vsix";
                    }

                    evaluateItemSecurity(item);
                    parsed.push_back(std::move(item));
                }
            }
        }

        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (ok && !parsed.empty()) {
                searchResults_ = std::move(parsed);
                statusMessage_ = query.empty()
                                     ? ("Compatible Themes (" + std::to_string(searchResults_.size()) + ") - Type to search all")
                                     : ("Found " + std::to_string(searchResults_.size()) + " extensions on OpenVSX");
            } else if (ok) {
                searchResults_.clear();
                statusMessage_ = "No OpenVSX extensions found for \"" + query + "\"";
            } else {
                if (query.empty() && searchResults_.empty()) {
                    searchResults_ = curatedStarterCatalog();
                }
                statusMessage_ = query.empty()
                                     ? "Offline starter catalog (connect to search OpenVSX)"
                                     : ("Search failed: " + err);
            }
        }
        searching_.store(false);
        platform_.wakeEventLoop();
    });
}

ExtensionDetails ExtensionManager::getExtensionDetails(const std::string& extensionId) const {
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = detailsCache_.find(toLowerAscii(extensionId));
    if (it != detailsCache_.end()) return it->second;
    return ExtensionDetails{};
}

void ExtensionManager::fetchExtensionDetails(const MarketplaceItem& item) {
    std::string key = toLowerAscii(item.id);
    if (key.empty()) return;

    // Check if already cached & loaded
    {
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = detailsCache_.find(key);
        if (it != detailsCache_.end() && it->second.loaded && !it->second.loading) {
            return;
        }
    }

    if (detailThread_.joinable()) {
        detailCancelFlag_.store(true);
        detailThread_.join();
    }
    detailCancelFlag_.store(false);

    // Seed initial loading entry (and cap cache at 8 extensions to preserve tiny RAM)
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (detailsCache_.size() >= 8) detailsCache_.clear();
        ExtensionDetails init;
        init.item = item;
        init.loading = true;
        init.loaded = false;
        detailsCache_[key] = std::move(init);
    }

    detailThread_ = std::thread([this, item, key]() {
        Platform::setBackgroundThreadPriority();
        ExtensionDetails det;
        det.item = item;
        det.loading = false;
        det.loaded = true;

        // 1. If installed locally, read README.md & CHANGELOG.md directly from disk first!
        InstalledExtension inst;
        if (findInstalled(item.id, inst)) {
            auto readLocalText = [](const std::string& path, size_t maxBytes) -> std::string {
                std::ifstream f(path, std::ios::binary);
                if (!f) return "";
                std::string buf;
                buf.resize(std::min<size_t>(maxBytes, static_cast<size_t>(Platform::getFileSize(path))));
                if (!buf.empty()) f.read(&buf[0], static_cast<std::streamsize>(buf.size()));
                return buf;
            };
            std::string extDir = joinPath(inst.installDir, "extension");
            det.readmeMarkdown = readLocalText(joinPath(extDir, "README.md"), 512 * 1024);
            if (det.readmeMarkdown.empty()) det.readmeMarkdown = readLocalText(joinPath(extDir, "readme.md"), 512 * 1024);
            det.changelogMarkdown = readLocalText(joinPath(extDir, "CHANGELOG.md"), 256 * 1024);
            if (det.changelogMarkdown.empty()) det.changelogMarkdown = readLocalText(joinPath(extDir, "changelog.md"), 256 * 1024);
        }

        // 2. Fetch live OpenVSX metadata + README.md & CHANGELOG.md if not local-only
        if (!item.isLocalVsix && !item.publisher.empty() && !item.name.empty()) {
            std::string metaUrl = "https://open-vsx.org/api/" + urlEncode(item.publisher) + "/" + urlEncode(item.name);
            std::string metaJson, err;
            bool ok = Platform::httpsGetStream(
                metaUrl,
                {{"Accept", "application/json"}},
                [&](const char* data, size_t len) -> bool {
                    if (detailCancelFlag_.load() || metaJson.size() + len > 512 * 1024) return false;
                    metaJson.append(data, len);
                    return true;
                },
                err
            );

            if (ok && !metaJson.empty()) {
                extractJsonStringField(metaJson, "license", det.license);
                extractJsonStringField(metaJson, "timestamp", det.publishedDate);
                if (det.publishedDate.size() > 10) det.publishedDate = det.publishedDate.substr(0, 10);
                extractJsonStringArrayField(metaJson, "categories", det.categoriesList);
                std::string repo;
                if (extractJsonStringField(metaJson, "repository", repo) && !repo.empty()) {
                    det.item.repoUrl = repo;
                }
                std::string ver;
                if (extractJsonStringField(metaJson, "version", ver) && !ver.empty()) {
                    det.item.version = ver;
                }
                uint64_t dlCnt = extractJsonUIntField(metaJson, "downloadCount");
                if (dlCnt > 0) det.item.downloadCount = dlCnt;

                bool verif = false;
                if (extractJsonBoolField(metaJson, "verified", verif) ||
                    extractJsonBoolField(metaJson, "verifiedPublisher", verif)) {
                    det.item.verifiedPublisher = verif;
                }
                std::string dlPath;
                if (extractJsonStringField(metaJson, "download", dlPath) && !dlPath.empty()) {
                    det.item.downloadUrl = (dlPath.rfind("http", 0) == 0) ? dlPath : ("https://open-vsx.org" + dlPath);
                }
                evaluateItemSecurity(det.item);

                auto fetchFileUrl = [&](const std::string& fieldKey, size_t maxBytes) -> std::string {
                    std::string fUrl;
                    if (!extractJsonStringField(metaJson, fieldKey, fUrl) || fUrl.empty()) return "";
                    if (fUrl.rfind("http", 0) != 0) fUrl = "https://open-vsx.org" + fUrl;
                    std::string body, fErr;
                    if (Platform::httpsGetStream(
                            fUrl,
                            {{"Accept", "text/plain, text/markdown, */*"}},
                            [&](const char* data, size_t len) -> bool {
                                if (detailCancelFlag_.load() || body.size() + len > maxBytes) return false;
                                body.append(data, len);
                                return true;
                            },
                            fErr)) {
                        return body;
                    }
                    return "";
                };

                if (det.readmeMarkdown.empty()) {
                    det.readmeMarkdown = fetchFileUrl("readme", 512 * 1024);
                }
                if (det.changelogMarkdown.empty() && !detailCancelFlag_.load()) {
                    det.changelogMarkdown = fetchFileUrl("changelog", 256 * 1024);
                }
            } else if (det.readmeMarkdown.empty()) {
                det.error = err;
            }
        }

        if (det.readmeMarkdown.empty()) {
            det.readmeMarkdown = "# " + det.item.displayName + "\n\n" +
                                 (det.item.description.empty() ? "No README provided by publisher." : det.item.description) +
                                 "\n\n---\n\n* Publisher: " + det.item.publisher +
                                 "\n* Identifier: " + det.item.id +
                                 "\n* OpenVSX: https://open-vsx.org/extension/" + det.item.publisher + "/" + det.item.name;
        }
        if (det.changelogMarkdown.empty()) {
            det.changelogMarkdown = "# Changelog\n\nNo CHANGELOG.md published for " + det.item.displayName +
                                    " (v" + det.item.version + ").";
        }

        {
            std::lock_guard<std::mutex> lk(mutex_);
            detailsCache_[key] = std::move(det);
        }
        platform_.wakeEventLoop();
    });
}

bool ExtensionManager::extractVsixHardened(
    const uint8_t* zipData,
    size_t zipLen,
    const std::string& destDir,
    std::vector<std::string>& outRelFiles,
    std::string& outError
) {
    outRelFiles.clear();
    if (!zipData || zipLen < 22) {
        outError = "Invalid .vsix archive (file too small).";
        return false;
    }

    // Locate End of Central Directory (0x06054b50)
    size_t searchStart = (zipLen > 65557) ? (zipLen - 65557) : 0;
    size_t eocd = std::string::npos;
    for (size_t i = zipLen - 22; ; --i) {
        if (rdU32(zipData + i) == 0x06054b50u) {
            eocd = i;
            break;
        }
        if (i == searchStart) break;
    }
    if (eocd == std::string::npos) {
        outError = "Invalid .vsix archive (missing ZIP central directory).";
        return false;
    }

    uint16_t entryCount = rdU16(zipData + eocd + 10);
    uint32_t cdSize     = rdU32(zipData + eocd + 12);
    uint32_t cdOffset   = rdU32(zipData + eocd + 16);
    if (entryCount > MAX_ARCHIVE_FILES) {
        outError = "Security Block: Archive exceeds 500-file safety cap.";
        return false;
    }
    if (static_cast<size_t>(cdOffset) + static_cast<size_t>(cdSize) > zipLen) {
        outError = "Corrupt .vsix central directory.";
        return false;
    }

    Platform::createDirectories(destDir);
    size_t pos = cdOffset;
    size_t totalUnpacked = 0;

    for (uint16_t e = 0; e < entryCount; ++e) {
        if (pos + 46 > zipLen || rdU32(zipData + pos) != 0x02014b50u) {
            outError = "Corrupt ZIP central directory entry.";
            return false;
        }
        uint16_t method    = rdU16(zipData + pos + 10);
        uint32_t compSize  = rdU32(zipData + pos + 20);
        uint32_t uncompSz  = rdU32(zipData + pos + 24);
        uint16_t nameLen   = rdU16(zipData + pos + 28);
        uint16_t extraLen  = rdU16(zipData + pos + 30);
        uint16_t cmtLen    = rdU16(zipData + pos + 32);
        uint32_t localOff  = rdU32(zipData + pos + 42);
        if (pos + 46 + nameLen + extraLen + cmtLen > zipLen) {
            outError = "Truncated ZIP entry header.";
            return false;
        }

        std::string relName(reinterpret_cast<const char*>(zipData + pos + 46), nameLen);
        pos += 46 + nameLen + extraLen + cmtLen;

        // Normalize forward slashes
        for (char& ch : relName) if (ch == '\\') ch = '/';
        if (!isSafeRelativeZipPath(relName)) {
            outError = "Security Block: ZIP-Slip path traversal detected (" + relName + ").";
            return false;
        }
        if (relName.back() == '/') continue; // directory marker

        if (uncompSz > MAX_UNPACKED_BYTES || totalUnpacked > MAX_UNPACKED_BYTES - static_cast<size_t>(uncompSz)) {
            outError = "Security Block: Unpacked size exceeds 32 MB ZIP-bomb safety cap.";
            return false;
        }

        if (localOff + 30 > zipLen || rdU32(zipData + localOff) != 0x04034b50u) {
            outError = "Corrupt ZIP local file header.";
            return false;
        }
        uint16_t lNameLen  = rdU16(zipData + localOff + 26);
        uint16_t lExtraLen = rdU16(zipData + localOff + 28);
        size_t dataStart = static_cast<size_t>(localOff) + 30 + lNameLen + lExtraLen;
        if (dataStart + compSize > zipLen) {
            outError = "Truncated ZIP payload data.";
            return false;
        }

        std::vector<uint8_t> plain;
        if (method == 0) {
            plain.assign(zipData + dataStart, zipData + dataStart + compSize);
        } else if (method == 8) {
            if (!inflateRawDeflate(zipData + dataStart, compSize, plain, MAX_UNPACKED_BYTES - totalUnpacked)) {
                outError = "Failed to decompress entry: " + relName;
                return false;
            }
        } else {
            continue; // skip unsupported compression methods safely
        }

        totalUnpacked += plain.size();
        std::string fullOut = joinPath(destDir, relName);
        Platform::createDirectories(getParentPath(fullOut));
        std::ofstream out(fullOut, std::ios::binary | std::ios::trunc);
        if (out) {
            if (!plain.empty()) {
                out.write(reinterpret_cast<const char*>(plain.data()), static_cast<std::streamsize>(plain.size()));
            }
            outRelFiles.push_back(relName);
        }
    }
    return true;
}

bool ExtensionManager::inspectLocalVsixForTrust(const std::string& vsixPath, MarketplaceItem& outItem, std::string& outError) const {
    outItem = MarketplaceItem{};
    outItem.isLocalVsix = true;
    outItem.localVsixPath = vsixPath;
    outItem.verifiedPublisher = false; // Local VSIX is always treated as unverified until user confirms

    uint64_t fsz = Platform::getFileSize(vsixPath);
    if (fsz < 22 || fsz > MAX_VSIX_DOWNLOAD_BYTES) {
        outError = "Local .vsix must be between 22 bytes and 24 MB.";
        return false;
    }

    std::ifstream in(vsixPath, std::ios::binary);
    if (!in) { outError = "Could not open .vsix file."; return false; }
    std::vector<uint8_t> zip(static_cast<size_t>(fsz));
    in.read(reinterpret_cast<char*>(zip.data()), static_cast<std::streamsize>(fsz));

    // Read extension/package.json directly in memory without writing to disk!
    size_t searchStart = (zip.size() > 65557) ? (zip.size() - 65557) : 0;
    size_t eocd = std::string::npos;
    for (size_t i = zip.size() - 22; ; --i) {
        if (rdU32(zip.data() + i) == 0x06054b50u) { eocd = i; break; }
        if (i == searchStart) break;
    }
    if (eocd == std::string::npos) { outError = "Not a valid .vsix ZIP archive."; return false; }

    uint16_t count = rdU16(zip.data() + eocd + 10);
    uint32_t cdOff = rdU32(zip.data() + eocd + 16);
    size_t pos = cdOff;
    std::string pkgText;
    bool foundSuspiciousBin = false;

    for (uint16_t e = 0; e < count && pos + 46 <= zip.size(); ++e) {
        if (rdU32(zip.data() + pos) != 0x02014b50u) break;
        uint16_t method = rdU16(zip.data() + pos + 10);
        uint32_t compSz = rdU32(zip.data() + pos + 20);
        uint16_t nLen   = rdU16(zip.data() + pos + 28);
        uint16_t xLen   = rdU16(zip.data() + pos + 30);
        uint16_t cLen   = rdU16(zip.data() + pos + 32);
        uint32_t locOff = rdU32(zip.data() + pos + 42);
        if (pos + 46 + nLen + xLen + cLen > zip.size()) break;
        std::string rel(reinterpret_cast<const char*>(zip.data() + pos + 46), nLen);
        pos += 46 + nLen + xLen + cLen;

        if (isSuspiciousBinaryExt(rel)) foundSuspiciousBin = true;
        if (toLowerAscii(rel) == "extension/package.json" && locOff + 30 <= zip.size()) {
            uint16_t ln = rdU16(zip.data() + locOff + 26);
            uint16_t lx = rdU16(zip.data() + locOff + 28);
            size_t ds = locOff + 30 + ln + lx;
            if (ds + compSz <= zip.size()) {
                std::vector<uint8_t> plain;
                if (method == 0) plain.assign(zip.data() + ds, zip.data() + ds + compSz);
                else if (method == 8) inflateRawDeflate(zip.data() + ds, compSz, plain, 2 * 1024 * 1024);
                pkgText.assign(reinterpret_cast<const char*>(plain.data()), plain.size());
            }
        }
    }

    extractJsonStringField(pkgText, "publisher", outItem.publisher);
    extractJsonStringField(pkgText, "name", outItem.name);
    extractJsonStringField(pkgText, "displayName", outItem.displayName);
    extractJsonStringField(pkgText, "version", outItem.version);
    extractJsonStringField(pkgText, "description", outItem.description);
    if (outItem.publisher.empty()) outItem.publisher = "local-unknown";
    if (outItem.name.empty()) outItem.name = getFileName(vsixPath);
    if (outItem.displayName.empty()) outItem.displayName = outItem.name;
    outItem.id = outItem.publisher + "." + outItem.name;
    outItem.repoUrl = "Local File: " + getFileName(vsixPath);

    evaluateItemSecurity(outItem);
    if (foundSuspiciousBin) {
        outItem.risk = RiskLevel::HighRisk;
        outItem.warnings.push_back("WARNING: Archive contains executable/script files (.exe/.dll/.bat/.ps1/.sh)!");
    }
    return true;
}

std::string ExtensionManager::cleanSnippetBody(const std::string& raw) {
    // Converts VS Code snippet placeholders like "${1:name}" -> "name" and removes "$0"/"$1"
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '$' && i + 1 < raw.size()) {
            if (std::isdigit(static_cast<unsigned char>(raw[i + 1]))) {
                ++i;
                while (i + 1 < raw.size() && std::isdigit(static_cast<unsigned char>(raw[i + 1]))) ++i;
                continue;
            }
            if (raw[i + 1] == '{') {
                size_t close = raw.find('}', i + 2);
                if (close != std::string::npos) {
                    size_t colon = raw.find(':', i + 2);
                    if (colon != std::string::npos && colon < close) {
                        out.append(raw.substr(colon + 1, close - colon - 1));
                    }
                    i = close;
                    continue;
                }
            }
        }
        out.push_back(raw[i]);
    }
    return out;
}

void ExtensionManager::parseSnippetsJson(
    const std::string& json,
    const std::string& language,
    const std::string& extensionId,
    std::vector<ContributedSnippet>& outSnippets
) {
    size_t rootOpen = json.find('{');
    if (rootOpen == std::string::npos) return;
    size_t pos = rootOpen + 1;

    while (pos < json.size() && outSnippets.size() < 4000) {
        pos = skipJsonWs(json, pos);
        if (pos >= json.size() || json[pos] == '}') break;
        if (json[pos] == ',') { ++pos; continue; }
        std::string snipName;
        if (!parseJsonStringAt(json, pos, snipName)) break;
        pos = json.find(':', pos);
        if (pos == std::string::npos) break;
        size_t objStart = json.find('{', pos + 1);
        if (objStart == std::string::npos) break;
        size_t objEnd = findMatchingBrace(json, objStart, '{', '}');
        if (objEnd == std::string::npos) break;

        std::string obj = json.substr(objStart, objEnd - objStart + 1);
        pos = objEnd + 1;

        ContributedSnippet sn;
        sn.language = toLowerAscii(language);
        sn.extensionId = extensionId;
        extractJsonStringField(obj, "prefix", sn.prefix);
        extractJsonStringField(obj, "description", sn.description);

        // "body" can be a single string OR array of strings
        size_t bodyKey = obj.find("\"body\"");
        if (bodyKey != std::string::npos) {
            size_t col = obj.find(':', bodyKey + 6);
            if (col != std::string::npos) {
                size_t vp = skipJsonWs(obj, col + 1);
                if (vp < obj.size() && obj[vp] == '"') {
                    std::string b;
                    if (parseJsonStringAt(obj, vp, b)) sn.body = cleanSnippetBody(b);
                } else if (vp < obj.size() && obj[vp] == '[') {
                    size_t arrEnd = findMatchingBrace(obj, vp, '[', ']');
                    if (arrEnd != std::string::npos) {
                        size_t ap = vp + 1;
                        std::string acc;
                        while (ap < arrEnd) {
                            ap = skipJsonWs(obj, ap);
                            if (ap >= arrEnd) break;
                            if (obj[ap] == ',') { ++ap; continue; }
                            std::string lineStr;
                            if (!parseJsonStringAt(obj, ap, lineStr)) break;
                            if (!acc.empty()) acc.push_back('\n');
                            acc += lineStr;
                        }
                        sn.body = cleanSnippetBody(acc);
                    }
                }
            }
        }

        if (!sn.prefix.empty() && !sn.body.empty()) {
            outSnippets.push_back(std::move(sn));
        }
    }
}

bool ExtensionManager::parsePackageJsonMetadata(
    const std::string& pkg,
    const std::string& extRootDir,
    const std::vector<std::string>& relFiles,
    InstalledExtension& outExt,
    std::vector<ContributedSnippet>& outSnippets
) {
    outExt.themes.clear();
    outExt.auditNotes.clear();
    outExt.snippetCount = 0;

    // Security Audit of manifest + unpacked files (Zero Auto-Execution!)
    std::string mainField;
    if (extractJsonStringField(pkg, "main", mainField) && !mainField.empty()) {
        outExt.hasBlockedJsCode = true;
        outExt.auditNotes.push_back("Safe Mode: Blocked Node.js entrypoint (" + mainField + ") - 0 MB RAM.");
    }
    if (pkg.find("\"postinstall\"") != std::string::npos || pkg.find("\"preinstall\"") != std::string::npos) {
        outExt.hasSuspiciousPayload = true;
        outExt.auditNotes.push_back("Security: Ignored npm lifecycle scripts.");
    }
    if (pkg.find("\"extensionDependencies\"") != std::string::npos || pkg.find("\"extensionPack\"") != std::string::npos) {
        outExt.auditNotes.push_back("Security: Hidden sub-dependencies are NOT auto-installed.");
    }
    for (const std::string& rf : relFiles) {
        if (isSuspiciousBinaryExt(rf)) {
            outExt.hasSuspiciousPayload = true;
            outExt.auditNotes.push_back("Warning: Contains binary/script file (" + rf + ") - never executed.");
            break;
        }
    }

    // Extract contributes.themes
    size_t themesKey = pkg.find("\"themes\"");
    if (themesKey != std::string::npos) {
        size_t arrOpen = pkg.find('[', themesKey);
        size_t arrClose = (arrOpen != std::string::npos) ? findMatchingBrace(pkg, arrOpen, '[', ']') : std::string::npos;
        if (arrOpen != std::string::npos && arrClose != std::string::npos) {
            size_t cur = arrOpen + 1;
            while (cur < arrClose) {
                size_t os = pkg.find('{', cur);
                if (os == std::string::npos || os >= arrClose) break;
                size_t oe = findMatchingBrace(pkg, os, '{', '}');
                if (oe == std::string::npos || oe > arrClose) break;
                std::string obj = pkg.substr(os, oe - os + 1);
                cur = oe + 1;

                std::string label, relPath;
                extractJsonStringField(obj, "label", label);
                extractJsonStringField(obj, "path", relPath);
                if (relPath.rfind("./", 0) == 0) relPath = relPath.substr(2);
                if (!relPath.empty() && isSafeRelativeZipPath(relPath)) {
                    std::string fullPath = joinPath(joinPath(extRootDir, "extension"), relPath);
                    if (Platform::fileExists(fullPath)) {
                        if (label.empty()) label = outExt.displayName;
                        outExt.themes.push_back(ContributedTheme{label, fullPath, outExt.id});
                    }
                }
            }
        }
    }

    // Extract contributes.snippets
    size_t snipKey = pkg.find("\"snippets\"");
    if (snipKey != std::string::npos) {
        size_t arrOpen = pkg.find('[', snipKey);
        size_t arrClose = (arrOpen != std::string::npos) ? findMatchingBrace(pkg, arrOpen, '[', ']') : std::string::npos;
        if (arrOpen != std::string::npos && arrClose != std::string::npos) {
            size_t cur = arrOpen + 1;
            while (cur < arrClose) {
                size_t os = pkg.find('{', cur);
                if (os == std::string::npos || os >= arrClose) break;
                size_t oe = findMatchingBrace(pkg, os, '{', '}');
                if (oe == std::string::npos || oe > arrClose) break;
                std::string obj = pkg.substr(os, oe - os + 1);
                cur = oe + 1;

                std::string lang, relPath;
                extractJsonStringField(obj, "language", lang);
                extractJsonStringField(obj, "path", relPath);
                if (relPath.rfind("./", 0) == 0) relPath = relPath.substr(2);
                if (!relPath.empty() && isSafeRelativeZipPath(relPath)) {
                    std::string fullPath = joinPath(joinPath(extRootDir, "extension"), relPath);
                    std::ifstream sf(fullPath);
                    if (sf) {
                        std::string sText((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>());
                        size_t before = outSnippets.size();
                        parseSnippetsJson(sText, lang.empty() ? "*" : lang, outExt.id, outSnippets);
                        outExt.snippetCount += (outSnippets.size() - before);
                    }
                }
            }
        }
    }
    return true;
}

void ExtensionManager::installConfirmed(const MarketplaceItem& item, bool rememberPublisher) {
    if (installing_.load()) return;
    if (rememberPublisher) markPublisherTrusted(item.publisher);

    if (installThread_.joinable()) installThread_.join();
    installing_.store(true);
    {
        std::lock_guard<std::mutex> lk(mutex_);
        statusMessage_ = "Downloading & verifying " + item.displayName + "...";
    }

    installThread_ = std::thread([this, item]() {
        Platform::setBackgroundThreadPriority();
        std::vector<uint8_t> vsixBytes;
        std::string err;
        bool ok = false;

        if (item.isLocalVsix) {
            std::ifstream in(item.localVsixPath, std::ios::binary);
            if (in) {
                in.seekg(0, std::ios::end);
                std::streamoff sz = in.tellg();
                in.seekg(0, std::ios::beg);
                if (sz > 22 && static_cast<size_t>(sz) <= MAX_VSIX_DOWNLOAD_BYTES) {
                    vsixBytes.resize(static_cast<size_t>(sz));
                    in.read(reinterpret_cast<char*>(vsixBytes.data()), sz);
                    ok = true;
                } else {
                    err = "Local .vsix exceeds 24 MB size cap.";
                }
            } else {
                err = "Could not read local .vsix file.";
            }
        } else {
            std::string dlUrl = item.downloadUrl;
            auto downloadVsixFrom = [&](const std::string& url) -> bool {
                vsixBytes.clear();
                err.clear();
                return Platform::httpsGetStream(
                    url,
                    {{"Accept", "application/octet-stream"}},
                    [&](const char* data, size_t len) -> bool {
                        if (vsixBytes.size() + len > MAX_VSIX_DOWNLOAD_BYTES) {
                            err = "Security Block: Download exceeded 24 MB safety limit.";
                            return false;
                        }
                        vsixBytes.insert(vsixBytes.end(), reinterpret_cast<const uint8_t*>(data), reinterpret_cast<const uint8_t*>(data) + len);
                        return true;
                    },
                    err
                );
            };

            ok = !dlUrl.empty() && downloadVsixFrom(dlUrl);
            // If pinned version URL returned 404 (e.g. starter catalog updated upstream), query latest OpenVSX metadata
            if (!ok && !item.publisher.empty() && !item.name.empty()) {
                std::string metaUrl = "https://open-vsx.org/api/" + urlEncode(item.publisher) + "/" + urlEncode(item.name);
                std::string metaJson, metaErr;
                if (Platform::httpsGetStream(
                        metaUrl,
                        {{"Accept", "application/json"}},
                        [&](const char* data, size_t len) -> bool {
                            if (metaJson.size() + len > 512 * 1024) return false;
                            metaJson.append(data, len);
                            return true;
                        },
                        metaErr)) {
                    std::string freshDl;
                    if (extractJsonStringField(metaJson, "download", freshDl) && !freshDl.empty()) {
                        if (freshDl.rfind("http", 0) != 0) freshDl = "https://open-vsx.org" + freshDl;
                        ok = downloadVsixFrom(freshDl);
                    }
                }
            }
        }

        if (ok && !vsixBytes.empty()) {
            std::string hash = sha256Hex(vsixBytes.data(), vsixBytes.size());
            std::string safeDirName;
            for (char c : item.id) {
                safeDirName.push_back((std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_') ? c : '_');
            }
            std::string destDir = joinPath(extensionsRootDir(), safeDirName);
            Platform::removeDirectoryRecursive(destDir);

            std::vector<std::string> relFiles;
            if (extractVsixHardened(vsixBytes.data(), vsixBytes.size(), destDir, relFiles, err)) {
                std::string pkgPath = joinPath(joinPath(destDir, "extension"), "package.json");
                std::ifstream pf(pkgPath);
                std::string pkgText;
                if (pf) pkgText.assign((std::istreambuf_iterator<char>(pf)), std::istreambuf_iterator<char>());

                InstalledExtension ext;
                ext.id = item.id;
                ext.publisher = item.publisher;
                ext.displayName = item.displayName;
                ext.version = item.version.empty() ? "1.0.0" : item.version;
                ext.installDir = destDir;
                ext.sha256 = hash;
                ext.verifiedPublisher = item.verifiedPublisher;

                std::vector<ContributedSnippet> freshSnips;
                parsePackageJsonMetadata(pkgText, destDir, relFiles, ext, freshSnips);

                {
                    std::lock_guard<std::mutex> lk(mutex_);
                    // Replace existing installation of same ID
                    installed_.erase(std::remove_if(installed_.begin(), installed_.end(),
                        [&](const InstalledExtension& e) { return toLowerAscii(e.id) == toLowerAscii(ext.id); }), installed_.end());
                    snippets_.erase(std::remove_if(snippets_.begin(), snippets_.end(),
                        [&](const ContributedSnippet& s) { return toLowerAscii(s.extensionId) == toLowerAscii(ext.id); }), snippets_.end());

                    size_t themeCnt = ext.themes.size();
                    size_t snipCnt  = ext.snippetCount;
                    installed_.push_back(std::move(ext));
                    snippets_.insert(snippets_.end(), freshSnips.begin(), freshSnips.end());

                    statusMessage_ = "Installed " + item.displayName + " (" +
                                     std::to_string(themeCnt) + " themes, " + std::to_string(snipCnt) +
                                     " snippets | SHA256: " + hash.substr(0, 10) + "...)";
                }
                saveInstalledIndex();
            } else {
                Platform::removeDirectoryRecursive(destDir);
                std::lock_guard<std::mutex> lk(mutex_);
                statusMessage_ = "Blocked/Failed: " + err;
            }
        } else {
            std::lock_guard<std::mutex> lk(mutex_);
            statusMessage_ = "Download failed: " + err;
        }

        installing_.store(false);
        platform_.wakeEventLoop();
    });
}

bool ExtensionManager::uninstallExtension(const std::string& extensionId) {
    std::string dirToRemove;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        std::string low = toLowerAscii(extensionId);
        for (auto it = installed_.begin(); it != installed_.end(); ++it) {
            if (toLowerAscii(it->id) == low) {
                dirToRemove = it->installDir;
                installed_.erase(it);
                break;
            }
        }
        snippets_.erase(std::remove_if(snippets_.begin(), snippets_.end(),
            [&](const ContributedSnippet& s) { return toLowerAscii(s.extensionId) == low; }), snippets_.end());
        statusMessage_ = "Uninstalled " + extensionId;
    }
    if (!dirToRemove.empty()) {
        Platform::removeDirectoryRecursive(dirToRemove);
        saveInstalledIndex();
        return true;
    }
    return false;
}

void ExtensionManager::saveInstalledIndex() const {
    std::string idxPath = joinPath(extensionsRootDir(), "installed_index.cfg");
    std::ofstream out(idxPath, std::ios::trunc);
    if (!out) return;
    std::lock_guard<std::mutex> lk(mutex_);
    for (const auto& e : installed_) {
        out << e.id << "\t" << e.publisher << "\t" << e.displayName << "\t"
            << e.version << "\t" << e.installDir << "\t" << e.sha256 << "\t"
            << (e.verifiedPublisher ? 1 : 0) << "\n";
    }
}

void ExtensionManager::loadInstalled() {
    std::string idxPath = joinPath(extensionsRootDir(), "installed_index.cfg");
    std::ifstream in(idxPath);
    if (!in) return;

    std::vector<InstalledExtension> loaded;
    std::vector<ContributedSnippet> loadedSnips;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (line.empty()) continue;
        std::vector<std::string> cols;
        size_t s = 0;
        while (s <= line.size()) {
            size_t t = line.find('\t', s);
            if (t == std::string::npos) { cols.push_back(line.substr(s)); break; }
            cols.push_back(line.substr(s, t - s));
            s = t + 1;
        }
        if (cols.size() < 7) continue;
        if (!Platform::isDirectory(cols[4])) continue;

        InstalledExtension ext;
        ext.id = cols[0];
        ext.publisher = cols[1];
        ext.displayName = cols[2];
        ext.version = cols[3];
        ext.installDir = cols[4];
        ext.sha256 = cols[5];
        ext.verifiedPublisher = (cols[6] == "1");

        std::string pkgPath = joinPath(joinPath(ext.installDir, "extension"), "package.json");
        std::ifstream pf(pkgPath);
        if (pf) {
            std::string pkgText((std::istreambuf_iterator<char>(pf)), std::istreambuf_iterator<char>());
            std::vector<std::string> emptyFiles;
            parsePackageJsonMetadata(pkgText, ext.installDir, emptyFiles, ext, loadedSnips);
        }
        loaded.push_back(std::move(ext));
    }

    std::lock_guard<std::mutex> lk(mutex_);
    installed_ = std::move(loaded);
    snippets_ = std::move(loadedSnips);
}

bool ExtensionManager::loadExtensionTheme(const std::string& jsonPath, Theme& outTheme) const {
    std::ifstream in(jsonPath);
    if (!in) return false;
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (content.empty()) return false;

    bool isLight = (content.find("\"light\"") != std::string::npos && content.find("\"type\"") != std::string::npos);
    outTheme = isLight ? Theme::lightModern() : Theme::darkModern();
    std::string nm;
    if (extractJsonStringField(content, "name", nm) && !nm.empty()) outTheme.name = nm;
    else outTheme.name = getFileName(jsonPath);

    auto parseHexAt = [&](size_t hashPos, Color& target) -> bool {
        if (hashPos == std::string::npos || hashPos + 7 > content.size()) return false;
        uint32_t rgb = 0;
        for (int k = 1; k <= 6; ++k) {
            char c = content[hashPos + static_cast<size_t>(k)];
            int v = (c >= '0' && c <= '9') ? (c - '0') :
                    (c >= 'a' && c <= 'f') ? (10 + c - 'a') :
                    (c >= 'A' && c <= 'F') ? (10 + c - 'A') : -1;
            if (v < 0) return false;
            rgb = (rgb << 4) | static_cast<uint32_t>(v);
        }
        target = Color::hex(rgb);
        return true;
    };

    auto readUiColor = [&](const char* key, Color& target) {
        std::string pat = std::string("\"") + key + "\"";
        size_t p = content.find(pat);
        if (p == std::string::npos) return;
        size_t hash = content.find('#', p + pat.size());
        if (hash != std::string::npos && hash - p < 48) parseHexAt(hash, target);
    };

    readUiColor("editor.background", outTheme.editorBg);
    outTheme.editorGroupEmptyBg = outTheme.editorBg;
    outTheme.breadcrumbBg = outTheme.editorBg;
    outTheme.minimapBg = outTheme.editorBg;
    readUiColor("editor.foreground", outTheme.synDefault);
    readUiColor("foreground", outTheme.textPrimary);
    readUiColor("sideBar.background", outTheme.sideBarBg);
    outTheme.sideBarHeaderBg = outTheme.sideBarBg;
    readUiColor("activityBar.background", outTheme.activityBarBg);
    readUiColor("titleBar.activeBackground", outTheme.titleBarBg);
    readUiColor("statusBar.background", outTheme.statusBarBg);
    readUiColor("statusBar.foreground", outTheme.statusBarFg);
    readUiColor("panel.background", outTheme.panelBg);
    readUiColor("tab.activeBackground", outTheme.tabActiveBg);
    readUiColor("tab.inactiveBackground", outTheme.tabInactiveBg);
    readUiColor("editorGroupHeader.tabsBackground", outTheme.tabBarBg);
    readUiColor("focusBorder", outTheme.accent);
    readUiColor("editorLineNumber.foreground", outTheme.lineNumberFg);
    readUiColor("editorLineNumber.activeForeground", outTheme.lineNumberActiveFg);
    readUiColor("editor.lineHighlightBackground", outTheme.activeLineBg);
    readUiColor("editorCursor.foreground", outTheme.cursorColor);

    // Also parse TextMate tokenColors scopes for rich syntax coloring!
    auto readScopeColor = [&](const char* scopeSubstr, Color& target) {
        size_t tc = content.find("\"tokenColors\"");
        if (tc == std::string::npos) return;
        size_t sc = content.find(scopeSubstr, tc);
        if (sc == std::string::npos) return;
        size_t fg = content.find("\"foreground\"", sc);
        if (fg == std::string::npos || fg - sc > 360) return;
        size_t hash = content.find('#', fg + 12);
        if (hash != std::string::npos && hash - fg < 40) parseHexAt(hash, target);
    };

    readScopeColor("\"comment", outTheme.synComment);
    readScopeColor("\"string", outTheme.synString);
    readScopeColor("\"keyword\"", outTheme.synKeyword);
    readScopeColor("\"keyword.control", outTheme.synControl);
    readScopeColor("\"entity.name.function", outTheme.synFunction);
    readScopeColor("\"entity.name.type", outTheme.synType);
    readScopeColor("\"constant.numeric", outTheme.synNumber);
    readScopeColor("\"variable", outTheme.synVariable);
    readScopeColor("\"entity.name.tag", outTheme.synTag);
    return true;
}

std::vector<ContributedSnippet> ExtensionManager::findSnippets(
    const std::string& langName,
    const std::string& prefix,
    size_t maxItems
) const {
    std::vector<ContributedSnippet> res;
    if (prefix.size() < 2) return res;
    std::string lowPref = toLowerAscii(prefix);
    std::string lowLang = toLowerAscii(langName);

    std::lock_guard<std::mutex> lk(mutex_);
    for (const auto& s : snippets_) {
        if (res.size() >= maxItems) break;
        bool langOk = (s.language == "*" || s.language == lowLang ||
                       (lowLang.find("javascript") != std::string::npos && s.language == "javascript") ||
                       (lowLang.find("typescript") != std::string::npos && s.language == "typescript") ||
                       (lowLang == "c++" && (s.language == "cpp" || s.language == "c++")));
        if (!langOk) continue;
        if (toLowerAscii(s.prefix).rfind(lowPref, 0) == 0) {
            res.push_back(s);
        }
    }
    return res;
}

} // namespace tvs
