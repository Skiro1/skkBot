#include "gif_decoder.hpp"

#include <cstring>

namespace skkbot2::gui::gif {
namespace {

constexpr size_t kMaxFrames = 300;
constexpr size_t kMaxRgbaBytes = 256ull * 1024ull * 1024ull;
constexpr long long kMaxCanvasPixels = 4096LL * 4096LL;

struct Reader {
    const unsigned char* p = nullptr;
    size_t n = 0;
    size_t pos = 0;
    bool ok = true;

    bool need(size_t k) {
        if (pos + k > n) {
            ok = false;
            return false;
        }
        return true;
    }
    unsigned char u8() {
        if (!need(1)) return 0;
        return p[pos++];
    }
    unsigned short u16() {
        if (!need(2)) return 0;
        unsigned v = (unsigned)p[pos] | ((unsigned)p[pos + 1] << 8);
        pos += 2;
        return (unsigned short)v;
    }
};

bool skipSubBlocks(Reader& r) {
    for (;;) {
        if (!r.need(1)) return false;
        unsigned len = r.p[r.pos++];
        if (len == 0) return true;
        if (!r.need(len)) return false;
        r.pos += len;
    }
}

bool readSubBlocks(Reader& r, std::vector<unsigned char>& out) {
    out.clear();
    for (;;) {
        if (!r.need(1)) return false;
        unsigned len = r.p[r.pos++];
        if (len == 0) return true;
        if (!r.need(len)) return false;
        out.insert(out.end(), r.p + r.pos, r.p + r.pos + len);
        r.pos += len;
    }
}

bool lzwDecode(const unsigned char* data, size_t size, int minCodeSize,
               size_t outCount, std::vector<unsigned char>& out) {
    if (!data || size == 0 || outCount == 0) return false;
    if (minCodeSize < 2 || minCodeSize > 11) return false;

    const int clearCode = 1 << minCodeSize;
    const int endCode = clearCode + 1;
    int codeSize = minCodeSize + 1;
    int nextCode = endCode + 1;

    short prefix[4096];
    unsigned char suffix[4096];
    unsigned char stack[4096];
    for (int i = 0; i < 4096; ++i) {
        prefix[i] = -1;
        suffix[i] = (unsigned char)(i < clearCode ? i : 0);
    }

    out.clear();
    out.reserve(outCount);

    size_t bytePos = 0;
    unsigned acc = 0;
    int accBits = 0;
    auto readCode = [&](int bits) -> int {
        while (accBits < bits) {
            if (bytePos >= size) return -1;
            acc |= (unsigned)data[bytePos++] << accBits;
            accBits += 8;
        }
        int code = (int)(acc & ((1u << bits) - 1u));
        acc >>= bits;
        accBits -= bits;
        return code;
    };

    int prev = -1;
    while (out.size() < outCount) {
        int code = readCode(codeSize);
        if (code < 0) break;
        if (code == clearCode) {
            codeSize = minCodeSize + 1;
            nextCode = endCode + 1;
            prev = -1;
            continue;
        }
        if (code == endCode) break;

        int firstChar = 0;
        if (prev < 0) {
            if (code >= clearCode) return false;
            out.push_back((unsigned char)code);
            prev = code;
            continue;
        }

        if (code < nextCode) {
            int c = code;
            int sp = 0;
            while (c >= 0 && sp < 4096) {
                stack[sp++] = suffix[c];
                c = prefix[c];
            }
            if (sp == 0) return false;
            firstChar = stack[sp - 1];
            while (sp > 0) out.push_back(stack[--sp]);
        } else if (code == nextCode) {
            int c = prev;
            int sp = 0;
            while (c >= 0 && sp < 4096) {
                stack[sp++] = suffix[c];
                c = prefix[c];
            }
            if (sp == 0) return false;
            firstChar = stack[sp - 1];
            while (sp > 0) out.push_back(stack[--sp]);
            out.push_back((unsigned char)firstChar);
        } else {
            return false;
        }

        if (nextCode < 4096) {
            prefix[nextCode] = (short)prev;
            suffix[nextCode] = (unsigned char)firstChar;
            ++nextCode;
            if (nextCode == (1 << codeSize) && codeSize < 12) ++codeSize;
        }
        prev = code;
    }

    if (out.empty()) return false;
    if (out.size() < outCount) out.resize(outCount, 0);
    return true;
}

void fillRect(std::vector<unsigned char>& canvas, int cw, int ch,
              int left, int top, int w, int h, const unsigned char* rgba) {
    int x0 = left < 0 ? 0 : left;
    int y0 = top < 0 ? 0 : top;
    int x1 = left + w > cw ? cw : left + w;
    int y1 = top + h > ch ? ch : top + h;
    for (int y = y0; y < y1; ++y) {
        unsigned char* row = canvas.data() + ((size_t)y * (size_t)cw + (size_t)x0) * 4;
        for (int x = x0; x < x1; ++x) {
            row[(size_t)(x - x0) * 4 + 0] = rgba[0];
            row[(size_t)(x - x0) * 4 + 1] = rgba[1];
            row[(size_t)(x - x0) * 4 + 2] = rgba[2];
            row[(size_t)(x - x0) * 4 + 3] = rgba[3];
        }
    }
}

}

bool looksLikeGif(const unsigned char* data, size_t size) {
    if (!data || size < 6) return false;
    return std::memcmp(data, "GIF87a", 6) == 0 || std::memcmp(data, "GIF89a", 6) == 0;
}

Result decode(const unsigned char* data, size_t size) {
    Result res;
    if (!looksLikeGif(data, size)) {
        res.error = "not a GIF";
        return res;
    }

    Reader r;
    r.p = data;
    r.n = size;
    r.pos = 6;

    const int canvasW = r.u16();
    const int canvasH = r.u16();
    const unsigned char lsdPacked = r.u8();
    const int bgIndex = r.u8();
    r.u8();
    if (!r.ok || canvasW <= 0 || canvasH <= 0) {
        res.error = "bad GIF header";
        return res;
    }
    if ((long long)canvasW * (long long)canvasH > kMaxCanvasPixels) {
        res.error = "canvas too large";
        return res;
    }

    std::vector<unsigned char> gct;
    if (lsdPacked & 0x80) {
        size_t n = (size_t)(2 << (lsdPacked & 7));
        if (!r.need(n * 3)) {
            res.error = "truncated global color table";
            return res;
        }
        gct.assign(r.p + r.pos, r.p + r.pos + n * 3);
        r.pos += n * 3;
    }

    std::vector<unsigned char> canvas((size_t)canvasW * (size_t)canvasH * 4, 0);
    std::vector<unsigned char> saved;
    std::vector<unsigned char> bgFill(4, 0);
    bool canvasInit = false;
    std::vector<unsigned char> lzw;
    std::vector<unsigned char> indices;
    std::vector<int> rowMap;

    int delayCs = 0;
    int transparent = -1;
    int disposal = 0;

    int lastL = 0, lastT = 0, lastW = 0, lastH = 0, lastDisposal = 0;

    res.width = canvasW;
    res.height = canvasH;
    size_t rgbaBudget = kMaxRgbaBytes;

    while (r.ok && r.pos < size) {
        unsigned char block = r.u8();
        if (!r.ok) break;
        if (block == 0x3B) break;
        if (block == 0x00) continue;

        if (block == 0x21) {
            unsigned char label = r.u8();
            if (!r.ok) break;
            if (label == 0xF9) {
                if (!r.need(4)) break;
                r.u8();
                unsigned char pk = r.u8();
                delayCs = r.u16();
                unsigned char tIdx = r.u8();
                disposal = (pk >> 2) & 0x07;
                transparent = (pk & 0x01) ? (int)tIdx : -1;
                if (!skipSubBlocks(r)) break;
            } else if (label == 0xFF) {
                unsigned char idLen = r.u8();
                if (!r.ok || !r.need(idLen)) break;
                std::string appId((const char*)(r.p + r.pos), idLen);
                r.pos += idLen;
                std::vector<unsigned char> sub;
                if (!readSubBlocks(r, sub)) break;
                if (idLen >= 11 &&
                    (appId.compare(0, 11, "NETSCAPE2.0") == 0 ||
                     appId.compare(0, 11, "ANIMEXTS1.0") == 0)) {
                    if (sub.size() >= 3 && sub[0] == 1) {
                        res.loop = (int)sub[1] | ((int)sub[2] << 8);
                    }
                }
            } else {
                if (!skipSubBlocks(r)) break;
            }
            continue;
        }

        if (block != 0x2C) {
            res.error = "unknown GIF block";
            break;
        }

        const int left = r.u16();
        const int top = r.u16();
        const int fw = r.u16();
        const int fh = r.u16();
        const unsigned char pk = r.u8();
        if (!r.ok || fw <= 0 || fh <= 0) {
            res.error = "bad image descriptor";
            break;
        }

        const unsigned char* ct = gct.empty() ? nullptr : gct.data();
        int ctCount = (int)(gct.size() / 3);
        std::vector<unsigned char> lct;
        if (pk & 0x80) {
            size_t n = (size_t)(2 << (pk & 7));
            if (!r.need(n * 3)) {
                res.error = "truncated local color table";
                break;
            }
            lct.assign(r.p + r.pos, r.p + r.pos + n * 3);
            r.pos += n * 3;
            ct = lct.data();
            ctCount = (int)n;
        }
        const bool interlaced = (pk & 0x40) != 0;
        const unsigned char minCode = r.u8();
        if (!readSubBlocks(r, lzw)) {
            res.error = "truncated LZW data";
            break;
        }

        if (!canvasInit) {
            canvasInit = true;
            if (transparent < 0 && !gct.empty() && bgIndex >= 0 &&
                bgIndex < (int)(gct.size() / 3)) {
                const unsigned char* c = &gct[(size_t)bgIndex * 3];
                bgFill[0] = c[0];
                bgFill[1] = c[1];
                bgFill[2] = c[2];
                bgFill[3] = 255;
                for (size_t i = 0; i < canvas.size(); i += 4) {
                    canvas[i + 0] = bgFill[0];
                    canvas[i + 1] = bgFill[1];
                    canvas[i + 2] = bgFill[2];
                    canvas[i + 3] = bgFill[3];
                }
            }
        }

        if (lastDisposal == 2) {
            fillRect(canvas, canvasW, canvasH, lastL, lastT, lastW, lastH, bgFill.data());
        } else if (lastDisposal == 3 && !saved.empty()) {
            canvas = saved;
        }
        if (disposal == 3) saved = canvas;

        rowMap.resize((size_t)fh);
        if (interlaced) {
            int i = 0;
            for (int y = 0; y < fh; y += 8) rowMap[(size_t)i++] = y;
            for (int y = 4; y < fh; y += 8) rowMap[(size_t)i++] = y;
            for (int y = 2; y < fh; y += 4) rowMap[(size_t)i++] = y;
            for (int y = 1; y < fh; y += 2) rowMap[(size_t)i++] = y;
        } else {
            for (int y = 0; y < fh; y++) rowMap[(size_t)y] = y;
        }

        if (lzwDecode(lzw.data(), lzw.size(), (int)minCode, (size_t)fw * (size_t)fh,
                      indices)) {
            for (int sy = 0; sy < fh; ++sy) {
                const int dy = top + rowMap[(size_t)sy];
                if (dy < 0 || dy >= canvasH) continue;
                for (int sx = 0; sx < fw; ++sx) {
                    const unsigned char idx = indices[(size_t)sy * (size_t)fw + (size_t)sx];
                    if (transparent >= 0 && (int)idx == transparent) continue;
                    if (!ct || (int)idx >= ctCount) continue;
                    const int dx = left + sx;
                    if (dx < 0 || dx >= canvasW) continue;
                    const size_t di = ((size_t)dy * (size_t)canvasW + (size_t)dx) * 4;
                    const size_t ci = (size_t)idx * 3;
                    canvas[di + 0] = ct[ci + 0];
                    canvas[di + 1] = ct[ci + 1];
                    canvas[di + 2] = ct[ci + 2];
                    canvas[di + 3] = 255;
                }
            }

            const size_t frameBytes = canvas.size();
            if (res.frames.size() < kMaxFrames &&
                (res.frames.size() + 1) * frameBytes <= rgbaBudget) {
                Frame f;
                f.rgba = canvas;
                int delayMs = delayCs * 10;
                if (delayMs < 20) delayMs = 100;
                f.delayMs = delayMs;
                res.frames.push_back(std::move(f));
            } else {
                res.truncated = true;
            }
        } else {
            if (res.frames.empty()) {
                res.error = "LZW decode failed";
                break;
            }
            res.truncated = true;
        }

        lastL = left;
        lastT = top;
        lastW = fw;
        lastH = fh;
        lastDisposal = disposal;

        delayCs = 0;
        transparent = -1;
        disposal = 0;

        if (res.truncated) break;
    }

    if (res.frames.empty()) {
        if (res.error.empty()) res.error = "no frames decoded";
        res.ok = false;
        return res;
    }
    res.ok = true;
    return res;
}

}
