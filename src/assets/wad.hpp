// WAD stream decompression (RAC1/RAC2 "WAD" compressed blobs). Port of research/tools/rac1disc.py wad_decompress
// (port/assets/disc/wad.cpp:59-182).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gcassets {

// True when the blob starts with the "WAD" magic.
bool IsWad(const uint8_t* data, size_t size);

// Decompresses a WAD blob into `out`. Returns false (and sets `err`) if the blob is not WAD or is corrupt.
bool WadDecompress(const uint8_t* data, size_t size, std::vector<uint8_t>& out, std::string& err);

// Decompresses a WAD blob, or copies the blob unchanged when it is not WAD (as the Python loaders do).
bool WadDecompressIfWad(const std::vector<uint8_t>& in, std::vector<uint8_t>& out, std::string& err);

}  // namespace gcassets
