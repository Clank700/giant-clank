// Port of research/tools/rac1disc.py wad_decompress (wad.cpp:59-182, pad rule wad.cpp:97-103).
#include "wad.hpp"

namespace gcassets {
namespace {

uint32_t U32At(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

}  // namespace

bool IsWad(const uint8_t* data, size_t size) {
    return size >= 3 && data[0] == 'W' && data[1] == 'A' && data[2] == 'D';
}

bool WadDecompress(const uint8_t* b, size_t size, std::vector<uint8_t>& out, std::string& err) {
    out.clear();
    if (!IsWad(b, size)) {
        err = "not a WAD stream";
        return false;
    }
    if (size < 16) {
        err = "WAD stream shorter than its header";
        return false;
    }
    const size_t total = U32At(b + 3);
    const size_t n = size < total ? size : total;
    out.reserve(total);

    size_t p = 16;
    bool bad = false;

    // Bounds-checked byte fetch from the input (the Python version raises IndexError here).
    auto at = [&](size_t i) -> uint8_t {
        if (i >= size) {
            bad = true;
            return 0;
        }
        return b[i];
    };
    // Literal copy: Python slices silently truncate at the end of the input, so clamp.
    auto literal = [&](size_t cnt) {
        size_t avail = p < size ? size - p : 0;
        size_t take = cnt < avail ? cnt : avail;
        if (take != 0) out.insert(out.end(), b + p, b + p + take);
        p += cnt;
    };

    while (p < n && !bad) {
        const uint8_t flag = at(p);
        p += 1;
        uint8_t little = 0;
        size_t ln = 0;
        size_t disp = 0;

        if (flag < 0x10) {
            size_t cnt = size_t(flag) + 3;
            if (flag == 0) {
                cnt = size_t(at(p)) + 18;
                p += 1;
            }
            literal(cnt);
            continue;
        }
        if (flag < 0x20) {
            size_t ml = flag & 7;
            if (ml == 0) {
                ml = size_t(at(p)) + 7;
                p += 1;
            }
            const uint8_t b0 = at(p);
            const uint8_t b1 = at(p + 1);
            p += 2;
            const unsigned a = (flag >> 3) & 1;
            const size_t far = size_t(b1) * 0x40 + (b0 >> 2);
            if (a == 0 && far == 0) {
                if (ml != 1) {
                    // Pad packet: skip the INPUT stream to the next 0x1000 boundary (stream offset, header excluded).
                    // Emits nothing. This is the fix recorded in findings/01-hud-texture-decode.md.
                    p = ((p - 16 + 0xFFF) & ~size_t(0xFFF)) + 16;
                    continue;
                }
                little = b0;
                ln = 0;
                disp = 0;
            } else {
                disp = 0x4000 * (size_t(a) + 1) + far;
                ln = ml + 2;
                little = b0;
            }
        } else if (flag < 0x40) {
            size_t ml = flag & 0x1F;
            if (ml == 0) {
                ml = size_t(at(p)) + 0x1F;
                p += 1;
            }
            ln = ml + 2;
            const uint8_t b1 = at(p);
            const uint8_t b2 = at(p + 1);
            p += 2;
            disp = size_t(b2) * 0x40 + (b1 >> 2) + 1;
            little = b1;
        } else {
            ln = (flag >> 5) + 1;
            const uint8_t b1 = at(p);
            p += 1;
            disp = size_t(b1) * 8 + ((flag >> 2) & 7) + 1;
            little = flag;
        }

        if (bad) break;
        if (ln != 0) {
            // Back-reference: the source must lie inside the output produced so far.
            if (disp == 0 || disp > out.size()) {
                err = "WAD back-reference outside the output";
                out.clear();
                return false;
            }
            for (size_t i = 0; i < ln; ++i) {
                const uint8_t v = out[out.size() - disp];
                out.push_back(v);
            }
        }
        const size_t k = little & 3;
        literal(k);
    }

    if (bad) {
        err = "truncated WAD stream";
        out.clear();
        return false;
    }
    return true;
}

bool WadDecompressIfWad(const std::vector<uint8_t>& in, std::vector<uint8_t>& out, std::string& err) {
    if (!IsWad(in.data(), in.size())) {
        out = in;
        return true;
    }
    return WadDecompress(in.data(), in.size(), out, err);
}

}  // namespace gcassets
