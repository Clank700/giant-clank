// 989snd sound bank parsing and ADPCM decode (RAC1 level sound banks). Port of research/tools/rac1disc.py
// SoundBank, adpcm_decode and write_wav (sound_bank.cpp, adpcm.cpp). No exceptions: failures return false and set `err`.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gcassets {

// A tone grain (grain types 1 and 9) of a sound.
struct SoundTone {
    int8_t note = 0;              // centre note
    int8_t volume = 0;
    uint16_t flags = 0;
    uint32_t sample_offset = 0;   // offset of the first ADPCM frame in the bank's sample chunk
};

struct Sound {
    int8_t volume = 0;
    int16_t pan = 0;
    uint16_t flags = 0;
    std::vector<SoundTone> tones;
};

struct SoundBank {
    uint32_t version = 0;
    uint32_t flags = 0;
    uint32_t bank_id = 0;
    std::vector<uint8_t> samples; // sample chunk (ADPCM frames)
    std::vector<Sound> sounds;
};

// Parses a 989snd bank (file type 3, two chunks: "SBlk" block and sample data).
bool ParseSoundBank(const std::vector<uint8_t>& raw, SoundBank& out, std::string& err);

// Decodes one ADPCM sample starting at `offset` of `samples` to int16 PCM; stops at the first end flag.
// Returns true with an empty `pcm` if the offset is past the end.
bool AdpcmDecode(const std::vector<uint8_t>& samples, size_t offset, std::vector<int16_t>& pcm);

// Decodes sound `index` (first tone's sample). Returns true with an empty `pcm` if the sound has no tone grains.
bool DecodeSound(const SoundBank& bank, size_t index, std::vector<int16_t>& pcm, std::string& err);

// Builds a canonical 44-byte-header 16-bit mono PCM WAV file (byte-identical to Python's wave module output).
std::vector<uint8_t> MakeWav16Mono(const std::vector<int16_t>& pcm, uint32_t sample_rate = 44100);

}  // namespace gcassets
