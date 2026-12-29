#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// Low-level Minecraft "Anvil" region-file access for the version control
// engine. Unlike world/RegionWorld, this layer treats every chunk as opaque
// bytes: it reads the decompressed NBT payload, stores it verbatim, and can
// write chunks back into .mca files.
//
// Region file layout (see https://minecraft.wiki/w/Region_file_format):
//   * 4096-byte location table: 1024 uint32 entries, each
//       (sectorOffset << 8) | sectorCount, entry index = localZ * 32 + localX.
//   * 4096-byte timestamp table: 1024 uint32 entries.
//   * Chunk payloads aligned to 4096-byte sectors. Each payload is
//       uint32 length | uint8 compression | data, where length includes the
//       compression byte.
namespace mcvc {

constexpr size_t kSectorSize = 4096;

struct ChunkPos {
	int x = 0;
	int z = 0;
};

// One chunk slot of a region file, including the header bookkeeping used for
// fine-grained change detection.
struct ChunkEntry {
	int localX = 0;
	int localZ = 0;
	uint32_t timestamp = 0; // seconds since epoch, from the timestamp table
	uint32_t location = 0;  // (sectorOffset << 8) | sectorCount
};

std::string regionFileName(int regionX, int regionZ);

// Parses "r.X.Z.mca" into region coordinates. Returns false on malformed names.
bool parseRegionFileName(const std::string& fileName, int& regionX, int& regionZ);

// Appends the global chunk coordinates of every chunk present in a region
// file. A missing file is not an error. Returns false only on real I/O errors.
bool listRegionChunks(const std::filesystem::path& regionFile,
                      std::vector<ChunkPos>& out, std::string& error);

// Like listRegionChunks but also reports each chunk's timestamp and location
// entry. Used by the two-level working-tree cache.
bool listRegionChunkEntries(const std::filesystem::path& regionFile,
                            std::vector<ChunkEntry>& out, std::string& error);

// Reads a chunk's decompressed NBT payload. Returns true when the chunk exists
// (out is filled) or when the chunk is not generated (out is left empty).
// Returns false, with error set, on format or I/O problems.
bool readChunk(const std::filesystem::path& regionFile, int localX, int localZ,
               std::vector<uint8_t>& outNbt, std::string& error);

// Writes one chunk into a region file, compressing with zlib. If the chunk
// already occupies enough sectors the payload is overwritten in place;
// otherwise it is appended at the end of the file. Passing an empty payload
// deletes the chunk. The region file is created when missing.
bool writeChunk(const std::filesystem::path& regionFile, int localX, int localZ,
                const std::vector<uint8_t>& nbt, std::string& error);

// Rebuilds a region file so that it contains exactly the supplied chunks,
// compacting all payloads. An empty map removes the file entirely.
bool rewriteRegionFile(const std::filesystem::path& regionFile,
                       const std::map<int, std::map<int, std::vector<uint8_t>>>& chunks,
                       std::string& error);

struct Dimension {
	std::string name;                  // e.g. "minecraft:overworld"
	std::filesystem::path regionDir;   // folder holding r.X.Z.mca files
};

// Discovers the block-region dimensions of a world. Accepts a world root
// (containing level.dat or a dimensions/ folder), a dimension folder, a
// "region" folder, or a single .mca file.
bool discoverDimensions(const std::filesystem::path& root,
                        std::vector<Dimension>& out, std::string& error);

struct WorldChunk {
	std::string dimension;
	int x = 0;
	int z = 0;
};

// Lists every generated chunk across all dimensions of a world.
bool listWorldChunks(const std::filesystem::path& root,
                     std::vector<WorldChunk>& out, std::string& error);

// Zlib helpers used by the region writer and tests.
bool zlibCompress(const uint8_t* input, size_t inputSize,
                  std::vector<uint8_t>& out, std::string& error);

} // namespace mcvc
