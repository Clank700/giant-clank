// Port of research/tools/rac1disc.py SoundBank / adpcm_decode / write_wav (sound_bank.cpp, adpcm.cpp).
#include "snd.hpp"

#include <algorithm>
#include <cstring>

namespace gcassets {
namespace {

const int kK0[5] = {0, 60, 115, 98, 122};
const int kK1[5] = {0, 0, -52, -55, -60};

uint16_t U16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t U32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
int8_t I8(const uint8_t* p) { return static_cast<int8_t>(p[0]); }

void PutU16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(uint8_t(x & 0xFF));
    v.push_back(uint8_t(x >> 8));
}
void PutU32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(uint8_t((x >> (8 * i)) & 0xFF));
}

}  // namespace

bool ParseSoundBank(const std::vector<uint8_t>& raw, SoundBank& out, std::string& err) {
    out = SoundBank();
    if (raw.size() < 24) {
        err = "sound bank too short";
        return false;
    }
    const uint8_t* r = raw.data();
    if (U32(r) != 3 || U32(r + 4) != 2) {
        err = "not a 989snd bank (type 3, 2 chunks expected)";
        return false;
    }
    const uint32_t o0 = U32(r + 8), s0 = U32(r + 12), o1 = U32(r + 16), s1 = U32(r + 20);
    if (uint64_t(o0) + s0 > raw.size() || uint64_t(o1) + s1 > raw.size()) {
        err = "sound bank chunk outside the file";
        return false;
    }
    const uint8_t* blk = r + o0;
    if (s0 < 0x20 || std::memcmp(blk, "SBlk", 4) != 0) {
        err = "sound bank block is not SBlk";
        return false;
    }
    out.samples.assign(r + o1, r + o1 + s1);
    out.version = U32(blk + 4);
    out.flags = U32(blk + 8);
    out.bank_id = U32(blk + 12);

    const int16_t nsounds = static_cast<int16_t>(U16(blk + 0x16));
    const uint32_t first_sound = U32(blk + 0x1C);
    const uint32_t first_grain = U32(blk + 0x20);

    auto in_block = [&](uint64_t at, uint64_t n) { return at + n <= s0; };

    for (int i = 0; i < nsounds; ++i) {
        const uint64_t o = uint64_t(first_sound) + 12ull * uint64_t(i);
        if (!in_block(o, 12)) {
            err = "sound record outside the block";
            return false;
        }
        Sound snd;
        snd.volume = I8(blk + o);
        snd.pan = static_cast<int16_t>(U16(blk + o + 2));
        const uint8_t ngr = blk[o + 4];
        snd.flags = U16(blk + o + 6);
        const uint32_t fg = U32(blk + o + 8);
        for (uint32_t k = 0; k < ngr; ++k) {
            const uint64_t g = uint64_t(first_grain) + fg + 0x28ull * k;
            if (!in_block(g, 8)) {
                err = "grain record outside the block";
                return false;
            }
            const uint32_t gtype = U32(blk + g);
            if (gtype == 1 || gtype == 9) {
                // Tone data: d = blk[g+8 : g+8+32]; note @2, vol @1, flags @14 (u16), sample offset @16 (u32).
                if (!in_block(g + 8, 20)) {
                    err = "tone grain outside the block";
                    return false;
                }
                const uint8_t* d = blk + g + 8;
                SoundTone t;
                t.note = I8(d + 2);
                t.volume = I8(d + 1);
                t.flags = U16(d + 14);
                t.sample_offset = U32(d + 16);
                snd.tones.push_back(t);
            }
        }
        out.sounds.push_back(snd);
    }
    return true;
}

bool AdpcmDecode(const std::vector<uint8_t>& samples, size_t offset, std::vector<int16_t>& pcm) {
    pcm.clear();
    int h1 = 0, h2 = 0;
    size_t p = offset;
    while (p + 16 <= samples.size()) {
        const int shift = samples[p] & 0xF;
        const int filt = std::min(int((samples[p] >> 4) & 0xF), 4);
        const uint8_t flags = samples[p + 1];
        for (int i = 0; i < 28; ++i) {
            const uint8_t byte = samples[p + 2 + i / 2];
            const int nib = (i & 1) ? (byte >> 4) : (byte & 0xF);
            int s = (nib << 12) & 0xFFFF;
            if (s & 0x8000) s -= 0x10000;
            s >>= shift;  // arithmetic shift (floor), as Python's >>
            s += (kK0[filt] * h1 + kK1[filt] * h2 + 32) >> 6;
            s = std::max(-32768, std::min(32767, s));
            h2 = h1;
            h1 = s;
            pcm.push_back(static_cast<int16_t>(s));
        }
        p += 16;
        if (flags & 1) break;
    }
    return true;
}

bool DecodeSound(const SoundBank& bank, size_t index, std::vector<int16_t>& pcm, std::string& err) {
    pcm.clear();
    if (index >= bank.sounds.size()) {
        err = "sound index out of range: " + std::to_string(index);
        return false;
    }
    const Sound& s = bank.sounds[index];
    if (s.tones.empty()) return true;
    return AdpcmDecode(bank.samples, s.tones[0].sample_offset, pcm);
}

std::vector<uint8_t> MakeWav16Mono(const std::vector<int16_t>& pcm, uint32_t sample_rate) {
    const uint32_t data_bytes = uint32_t(pcm.size() * 2);
    std::vector<uint8_t> w;
    w.reserve(44 + data_bytes);
    w.insert(w.end(), {'R', 'I', 'F', 'F'});
    PutU32(w, 36 + data_bytes);
    w.insert(w.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    PutU32(w, 16);                       // fmt chunk size
    PutU16(w, 1);                        // PCM
    PutU16(w, 1);                        // mono
    PutU32(w, sample_rate);
    PutU32(w, sample_rate * 2);          // byte rate
    PutU16(w, 2);                        // block align
    PutU16(w, 16);                       // bits per sample
    w.insert(w.end(), {'d', 'a', 't', 'a'});
    PutU32(w, data_bytes);
    for (int16_t s : pcm) PutU16(w, static_cast<uint16_t>(s));
    return w;
}

}  // namespace gcassets
