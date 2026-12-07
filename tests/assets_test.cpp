// Standalone check for src/assets (not part of the mod build).
// Usage: assets_test [disc.iso] [RAC2 G/HUD.WAD] [outdir]
// Writes sound_221..223.wav (RAC1 level 15), rac1_0x7558_fN.rgba and rac2_0xEA70_fN.rgba (raw RGBA8) to outdir.
// Compare the outputs with research/tools/rac1disc.py and rac2_hud_icons.py (see the reference dump script).
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "../src/assets/disc.hpp"
#include "../src/assets/hud.hpp"
#include "../src/assets/snd.hpp"
#include "../src/assets/wad.hpp"

using namespace gcassets;

static int g_fail = 0;

static void Check(bool ok, const char* what) {
    std::printf("[%s] %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fail;
}

static bool WriteBytes(const std::string& path, const std::vector<uint8_t>& data) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(f);
}

static const char* Env(const char* name, const char* fallback) {
    const char* v = std::getenv(name);
    return (v && *v) ? v : fallback;
}

int main(int argc, char** argv) {
    const std::string iso = argc > 1 ? argv[1] : Env("RAC1_ISO", "disc.iso");
    const std::string hudwad = argc > 2 ? argv[2] : Env("RAC2_HUD", "HUD.WAD");
    const std::string outdir = argc > 3 ? argv[3] : "out";
    std::filesystem::create_directories(outdir);
    std::string err;

    // ---- negative cases: must fail cleanly, no exceptions ----
    {
        Disc bad;
        Check(!bad.Open(R"(Z:\no\such\file.iso)", err) && !err.empty(), "Disc::Open on a missing file fails with an error");
        std::vector<uint8_t> junk = {1, 2, 3, 4};
        std::vector<uint8_t> out;
        Check(!WadDecompress(junk.data(), junk.size(), out, err), "WadDecompress rejects non-WAD input");
        SoundBank sb;
        Check(!ParseSoundBank(junk, sb, err), "ParseSoundBank rejects garbage");
        Hud hud;
        Check(!HudParse(junk, {}, hud, err), "HudParse rejects a short header");
    }

    // ---- RAC1 disc: level 15 sounds ----
    Disc disc;
    if (!disc.Open(iso, err)) {
        std::printf("cannot open disc: %s\n", err.c_str());
        return 2;
    }
    Level lv;
    Check(disc.ReadLevel(15, lv, err), "ReadLevel(15)");
    std::printf("level 15: header sector %u, data sector %u (%u sectors)\n", lv.header_sector, lv.data_sector, lv.data_sectors);
    std::printf("  sound_bank %u/%u  core_data %u/%u\n", lv.sound_bank.offset, lv.sound_bank.size, lv.core_data.offset, lv.core_data.size);

    std::vector<uint8_t> raw_bank;
    Check(disc.ReadBlob(lv, lv.sound_bank, raw_bank, err), "read level 15 sound bank");
    Check(raw_bank.size() == 1799048, "sound bank size is 1,799,048 bytes");
    SoundBank bank;
    Check(ParseSoundBank(raw_bank, bank, err), "ParseSoundBank(level 15)");
    std::printf("  bank_id %u, %zu sounds, %zu sample bytes\n", bank.bank_id, bank.sounds.size(), bank.samples.size());

    for (size_t id : {221u, 222u, 223u}) {
        std::vector<int16_t> pcm;
        const bool ok = DecodeSound(bank, id, pcm, err);
        Check(ok && !pcm.empty(), ("decode sound " + std::to_string(id)).c_str());
        const std::string path = outdir + "\\sound_" + std::to_string(id) + ".wav";
        Check(WriteBytes(path, MakeWav16Mono(pcm, 44100)), ("write " + path).c_str());
        std::printf("  sound %zu: %zu samples\n", id, pcm.size());
    }

    // ---- RAC1 level 15 HUD icon 0x7558 ----
    Hud rac1hud;
    Check(HudLoadRac1Level(disc, lv, rac1hud, err), "HudLoadRac1Level(15)");
    std::printf("  RAC1 HUD bank lengths:");
    for (const auto& b : rac1hud.banks) std::printf(" %zu", b.size());
    std::printf("\n");
    HudIcon icon;
    Check(HudFindIcon(rac1hud, 0x7558, icon, err), "find RAC1 icon 0x7558");
    for (uint32_t k = 0; k < icon.frame_count; ++k) {
        HudImage img;
        const bool ok = HudDecodeFrame(rac1hud, icon.first_frame + k, img, err);
        Check(ok, ("decode RAC1 0x7558 frame " + std::to_string(k)).c_str());
        if (!ok) continue;
        std::printf("  RAC1 0x7558 frame %u: %ux%u\n", k, img.width, img.height);
        Check(WriteBytes(outdir + "\\rac1_0x7558_f" + std::to_string(k) + ".rgba", img.rgba), "write RAC1 frame rgba");
    }

    // ---- RAC2 G/HUD.WAD icon 0xEA70 ----
    Hud rac2hud;
    Check(HudLoadRac2Wad(hudwad, rac2hud, err), "HudLoadRac2Wad");
    std::printf("  RAC2 HUD bank lengths:");
    for (const auto& b : rac2hud.banks) std::printf(" %zu", b.size());
    std::printf("\n");
    HudIcon r2icon;
    Check(HudFindIcon(rac2hud, 0xEA70, r2icon, err), "find RAC2 icon 0xEA70");
    for (uint32_t k = 0; k < r2icon.frame_count; ++k) {
        HudImage img;
        const bool ok = HudDecodeFrame(rac2hud, r2icon.first_frame + k, img, err);
        Check(ok, ("decode RAC2 0xEA70 frame " + std::to_string(k)).c_str());
        if (!ok) continue;
        std::printf("  RAC2 0xEA70 frame %u: %ux%u\n", k, img.width, img.height);
        Check(WriteBytes(outdir + "\\rac2_0xEA70_f" + std::to_string(k) + ".rgba", img.rgba), "write RAC2 frame rgba");
    }

    // ---- full WAD decompression of level 15 core data (hash only; compare with the Python reference) ----
    if (argc > 4 && std::string(argv[4]) == "--core") {
        std::vector<uint8_t> core_raw, core;
        Check(disc.ReadBlob(lv, lv.core_data, core_raw, err), "read level 15 core data");
        Check(WadDecompress(core_raw.data(), core_raw.size(), core, err), "WadDecompress(level 15 core data)");
        uint64_t h = 1469598103934665603ull;  // FNV-1a 64
        for (uint8_t c : core) h = (h ^ c) * 1099511628211ull;
        std::printf("  core data: %zu bytes decompressed, fnv1a64 %016llx\n", core.size(), static_cast<unsigned long long>(h));
    }

    std::printf(g_fail ? "FAILED: %d check(s)\n" : "all checks passed\n", g_fail);
    return g_fail ? 1 : 0;
}
