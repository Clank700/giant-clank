// Port of research/tools/rac1disc.py Hud / load_hud and research/tools/rac2_hud_icons.py load().
#include "hud.hpp"

#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <utility>

#include "wad.hpp"

namespace gcassets {
namespace {

constexpr size_t kMinHeader = 0x54;          // pal_total @0x14, tex_total @0x34, 8 u32 each
constexpr uint32_t kRac2TableSize = 0x1870;  // word0 of G/HUD.WAD
constexpr uint32_t kTerminator = 0xFFFF;

uint16_t U16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t U32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

// Bounds-checked reads from a byte vector at a signed 64-bit offset.
bool Fits(const std::vector<uint8_t>& v, int64_t at, uint64_t n) {
    return at >= 0 && uint64_t(at) + n <= v.size();
}

// Port of bank_of(): first bank whose running total exceeds i, else the last total's index.
size_t BankOf(int64_t i, const uint32_t* tot) {
    for (size_t b = 0; b < 8; ++b) {
        if (i < int64_t(tot[b])) return b;
    }
    return 7;
}

}  // namespace

bool HudParse(std::vector<uint8_t> header, std::vector<std::vector<uint8_t>> banks, Hud& out, std::string& err) {
    if (header.size() < kMinHeader) {
        err = "HUD header too short";
        return false;
    }
    out = Hud();
    const uint8_t* h = header.data();
    out.icon_count = U16(h + 0);
    out.frame_count = U16(h + 2);
    out.icon_off = U32(h + 4);
    out.frame_off = U32(h + 8);
    out.pal_off = U32(h + 12);
    out.tex_off = U32(h + 16);
    for (int i = 0; i < 8; ++i) {
        out.pal_total[i] = U32(h + 0x14 + 4 * i);
        out.tex_total[i] = U32(h + 0x34 + 4 * i);
    }
    out.header = std::move(header);
    out.banks = std::move(banks);
    return true;
}

bool HudListIcons(const Hud& hud, std::vector<HudIcon>& out, std::string& err) {
    out.clear();
    uint64_t i = hud.icon_off;
    for (;;) {
        if (!Fits(hud.header, int64_t(i), 8)) {
            err = "icon table runs past the header";
            out.clear();
            return false;
        }
        const uint8_t* e = hud.header.data() + i;
        HudIcon ic;
        ic.id = U16(e);
        if (ic.id == kTerminator) return true;
        ic.frame_count = U16(e + 2);
        ic.first_frame = U16(e + 4);
        ic.anim = e[6];
        ic.ticks_per_frame = e[7];
        out.push_back(ic);
        i += 8;
    }
}

bool HudFindIcon(const Hud& hud, uint16_t id, HudIcon& out, std::string& err) {
    std::vector<HudIcon> icons;
    if (!HudListIcons(hud, icons, err)) return false;
    for (const HudIcon& ic : icons) {
        if (ic.id == id) {
            out = ic;
            return true;
        }
    }
    err = "icon not in table";
    return false;
}

// The bank bytes a frame's records point at: its texels ((1 << lw) x (1 << lh) bytes, raster order) and its 1024-byte palette exactly
// as stored (the CSM1 order: see HudDecodeFrame).
static bool LocateFrame(const Hud& hud, uint32_t frame, const uint8_t*& px, const uint8_t*& pal_stored, uint8_t& lw, uint8_t& lh, std::string& err) {
    const std::vector<uint8_t>& h = hud.header;

    // Frame record: (pal, tex) as two int16 at frame_off + 4*frame.
    const int64_t fat = int64_t(hud.frame_off) + 4 * int64_t(frame);
    if (!Fits(h, fat, 4)) {
        err = "frame record outside the header";
        return false;
    }
    const int16_t pal = static_cast<int16_t>(U16(h.data() + fat));
    const int16_t tex = static_cast<int16_t>(U16(h.data() + fat + 2));

    // Palette record: (u32 offset, u16 bp) at pal_off + 8*pal.
    const int64_t pat = int64_t(hud.pal_off) + 8 * int64_t(pal);
    if (!Fits(h, pat, 6)) {
        err = "palette record outside the header";
        return false;
    }
    const uint32_t po = U32(h.data() + pat);

    // Texture record: (u32 offset, u16 bp, u8 log2 w, u8 log2 h) at tex_off + 8*tex.
    const int64_t tat = int64_t(hud.tex_off) + 8 * int64_t(tex);
    if (!Fits(h, tat, 8)) {
        err = "texture record outside the header";
        return false;
    }
    const uint32_t to = U32(h.data() + tat);
    lw = h[tat + 6];
    lh = h[tat + 7];

    const size_t pbi = BankOf(pal, hud.pal_total);
    const size_t tbi = BankOf(tex, hud.tex_total);
    if (pbi >= hud.banks.size() || tbi >= hud.banks.size()) {
        err = "frame refers to a bank that is not loaded";
        return false;
    }
    const std::vector<uint8_t>& pb = hud.banks[pbi];
    const std::vector<uint8_t>& tb = hud.banks[tbi];

    const uint64_t w = uint64_t(1) << lw;
    const uint64_t hgt = uint64_t(1) << lh;
    const uint64_t pix_at = to & 0x7FFFFFFFu;
    const uint64_t clut_at = po & 0x7FFFFFFFu;
    if (pix_at + w * hgt > tb.size() || clut_at + 1024 > pb.size()) {
        err = "frame pixels or palette outside the bank";
        return false;
    }
    px = tb.data() + pix_at;
    pal_stored = pb.data() + clut_at;
    return true;
}

bool HudFrameRaw(const Hud& hud, uint32_t frame, std::vector<uint8_t>& texels, std::vector<uint8_t>& palette, uint8_t& w_log2, uint8_t& h_log2, std::string& err) {
    const uint8_t* px = nullptr;
    const uint8_t* pal = nullptr;
    if (!LocateFrame(hud, frame, px, pal, w_log2, h_log2, err)) return false;
    texels.assign(px, px + (size_t(1) << (w_log2 + h_log2)));
    palette.assign(pal, pal + 1024);
    return true;
}

bool HudDecodeFrame(const Hud& hud, uint32_t frame, HudImage& out, std::string& err) {
    out = HudImage();
    const uint8_t* px = nullptr;
    const uint8_t* pal_stored = nullptr;
    uint8_t lw = 0, lh = 0;
    if (!LocateFrame(hud, frame, px, pal_stored, lw, lh, err)) return false;

    const uint64_t w = uint64_t(1) << lw;
    const uint64_t hgt = uint64_t(1) << lh;

    // CSM1 palette: 256 entries of RGBA; index bits 3 and 4 swap with 0x18 when they differ (image.h:30-32).
    uint8_t pal_rgba[256][4];
    for (int i = 0; i < 256; ++i) {
        const int j = (((i >> 3) & 1) != ((i >> 4) & 1)) ? (i ^ 0x18) : i;
        const uint8_t* c = pal_stored + 4 * j;
        pal_rgba[i][0] = c[0];
        pal_rgba[i][1] = c[1];
        pal_rgba[i][2] = c[2];
        const unsigned a = unsigned(c[3]) * 2;
        pal_rgba[i][3] = uint8_t(a > 255 ? 255 : a);
    }

    out.width = uint32_t(w);
    out.height = uint32_t(hgt);
    out.rgba.resize(size_t(w * hgt * 4));
    for (size_t k = 0; k < size_t(w * hgt); ++k) {
        const uint8_t* c = pal_rgba[px[k]];
        out.rgba[4 * k + 0] = c[0];
        out.rgba[4 * k + 1] = c[1];
        out.rgba[4 * k + 2] = c[2];
        out.rgba[4 * k + 3] = c[3];
    }
    return true;
}

bool HudLoadRac1Level(Disc& disc, const Level& level, Hud& out, std::string& err) {
    std::vector<uint8_t> header;
    if (!disc.ReadBlob(level, level.hud_header, header, err)) return false;
    std::vector<std::vector<uint8_t>> banks(5);
    for (int i = 0; i < 5; ++i) {
        std::vector<uint8_t> raw;
        if (!disc.ReadBlob(level, level.hud_banks[i], raw, err)) return false;
        if (!WadDecompressIfWad(raw, banks[i], err)) return false;
    }
    return HudParse(std::move(header), std::move(banks), out, err);
}

namespace {

bool IsoFindEntry(std::ifstream& f, uint32_t dir_lba, uint32_t dir_size, const char* want_name,
                  bool want_dir, uint32_t& out_lba, uint32_t& out_size) {
    if (dir_size == 0 || dir_size > (16u << 20)) return false;
    std::vector<uint8_t> buf(dir_size);
    f.clear();
    f.seekg(static_cast<std::streamoff>(uint64_t(dir_lba) * 2048u), std::ios::beg);
    f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    if (f.gcount() < static_cast<std::streamsize>(buf.size())) return false;
    const size_t want_len = std::strlen(want_name);
    size_t off = 0;
    while (off < buf.size()) {
        const uint8_t rec_len = buf[off];
        if (rec_len == 0) {
            off = (off + 2048u) & ~size_t(2047u);
            continue;
        }
        if (rec_len < 34 || off + rec_len > buf.size()) break;
        const bool is_dir = (buf[off + 25] & 2u) != 0;
        const uint8_t nlen = buf[off + 32];
        if (is_dir == want_dir && 33u + nlen <= rec_len) {
            size_t cmp_len = nlen;
            const char* name = reinterpret_cast<const char*>(buf.data() + off + 33);
            for (size_t i = 0; i < nlen; ++i) {
                if (name[i] == ';') { cmp_len = i; break; }
            }
            if (cmp_len == want_len) {
                bool eq = true;
                for (size_t i = 0; i < want_len; ++i) {
                    if (std::toupper(static_cast<unsigned char>(name[i])) !=
                        std::toupper(static_cast<unsigned char>(want_name[i]))) {
                        eq = false;
                        break;
                    }
                }
                if (eq) {
                    out_lba = U32(buf.data() + off + 2);
                    out_size = U32(buf.data() + off + 10);
                    return true;
                }
            }
        }
        off += rec_len;
    }
    return false;
}

bool IsoLocateRac2HudWad(const std::string& iso_path, uint64_t& out_offset, uint32_t& out_size) {
    std::ifstream f(iso_path, std::ios::binary);
    if (!f) return false;
    uint8_t pvd[2048] = {};
    f.seekg(static_cast<std::streamoff>(16u * 2048u), std::ios::beg);
    f.read(reinterpret_cast<char*>(pvd), sizeof pvd);
    if (f.gcount() != sizeof pvd || pvd[0] != 1 || std::memcmp(pvd + 1, "CD001", 5) != 0) return false;
    const uint32_t root_lba = U32(pvd + 156 + 2);
    const uint32_t root_size = U32(pvd + 156 + 10);
    uint32_t g_lba = 0, g_size = 0;
    if (!IsoFindEntry(f, root_lba, root_size, "G", true, g_lba, g_size)) return false;
    uint32_t hud_lba = 0, hud_size = 0;
    if (!IsoFindEntry(f, g_lba, g_size, "HUD.WAD", false, hud_lba, hud_size)) return false;
    out_offset = uint64_t(hud_lba) * 2048u;
    out_size = hud_size;
    return hud_size >= 16;
}

bool HudLoadRac2WadAt(const std::string& path, uint64_t base_offset, Hud& out, std::string& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = "cannot open " + path;
        return false;
    }
    // The table's size is the file's first word (0x1870 on RAC2 NTSC v1.01 and PAL): read it from the file so another version's table is not cut short.
    uint8_t w0[4] = {0, 0, 0, 0};
    f.seekg(static_cast<std::streamoff>(base_offset), std::ios::beg);
    f.read(reinterpret_cast<char*>(w0), 4);
    uint32_t table_size = f.gcount() == 4 ? U32(w0) : 0;
    if (table_size < 16 || table_size > (1u << 20) || (table_size & 3u) != 0) table_size = kRac2TableSize;   // an implausible word: the known size
    f.clear();
    f.seekg(static_cast<std::streamoff>(base_offset), std::ios::beg);
    std::vector<uint8_t> tab(table_size);
    f.read(reinterpret_cast<char*>(tab.data()), table_size);
    if (f.gcount() != static_cast<std::streamsize>(table_size)) {
        err = "HUD.WAD table too short";
        return false;
    }
    // Slot k is the pair {u32 sector, u32 sectors} at 8 + 8k; read sectors*2048 bytes (short reads at EOF are kept, as in Python).
    auto slot = [&](uint32_t k, std::vector<uint8_t>& data) -> bool {
        const size_t at = 8 + 8 * size_t(k);
        if (at + 8 > tab.size()) {
            err = "slot outside the table";
            return false;
        }
        const uint32_t sector = U32(tab.data() + at);
        const uint32_t sectors = U32(tab.data() + at + 4);
        f.clear();
        f.seekg(static_cast<std::streamoff>(base_offset + uint64_t(sector) * 2048u), std::ios::beg);
        data.assign(size_t(sectors) * 2048, 0);
        f.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
        data.resize(size_t(f.gcount() > 0 ? f.gcount() : 0));
        return true;
    };

    std::vector<uint8_t> header;
    if (!slot(0, header)) return false;
    std::vector<std::vector<uint8_t>> banks(5);
    for (uint32_t k = 1; k <= 5; ++k) {
        std::vector<uint8_t> raw;
        if (!slot(k, raw)) return false;
        if (!WadDecompressIfWad(raw, banks[k - 1], err)) return false;
    }
    return HudParse(std::move(header), std::move(banks), out, err);
}

}  // namespace

bool HudLoadRac2Wad(const std::string& path, Hud& out, std::string& err) {
    return HudLoadRac2WadAt(path, 0, out, err);
}

bool HudHasRac2Wad(const std::string& rac2_data) {
    if (rac2_data.empty()) return false;
    std::error_code ec;
    const std::filesystem::path base = std::filesystem::u8path(rac2_data) / "iso_data" / "rac2";
    if (std::filesystem::exists(base / "G" / "HUD.WAD", ec)) return true;
    const std::filesystem::path iso = base / "disc.iso";
    if (!std::filesystem::exists(iso, ec)) return false;
    uint64_t off = 0;
    uint32_t sz = 0;
    return IsoLocateRac2HudWad(iso.string(), off, sz);
}

bool HudLoadRac2FromData(const std::string& rac2_data, Hud& out, std::string& err) {
    if (rac2_data.empty()) {
        err = "no RAC2 data folder";
        return false;
    }
    std::error_code ec;
    const std::filesystem::path base = std::filesystem::u8path(rac2_data) / "iso_data" / "rac2";
    const std::filesystem::path wad = base / "G" / "HUD.WAD";
    if (std::filesystem::exists(wad, ec)) return HudLoadRac2WadAt(wad.string(), 0, out, err);
    const std::filesystem::path iso = base / "disc.iso";
    if (std::filesystem::exists(iso, ec)) {
        uint64_t off = 0;
        uint32_t sz = 0;
        if (IsoLocateRac2HudWad(iso.string(), off, sz)) return HudLoadRac2WadAt(iso.string(), off, out, err);
    }
    err = "no RAC2 HUD.WAD";
    return false;
}

}  // namespace gcassets
