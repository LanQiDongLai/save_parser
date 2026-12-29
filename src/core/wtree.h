#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

// Working-tree cache for fast "has this chunk changed?" checks.
//
// Reading and hashing every chunk in a world on each `status`/`add` would be
// far too slow, so we persist a two-level cache (mirroring how Git's index
// caches stat information):
//
//   Level 1 (per region file): file size + modification time. If both match,
//       every chunk in that file is unchanged and the file is never opened.
//   Level 2 (per chunk): the Anvil region header's per-chunk timestamp and
//       location entry. Within a changed file, only chunks whose timestamp or
//       location changed are decompressed and re-hashed.
//
// The cache is purely an optimization: every record can be reconstructed by
// re-reading the world, so it is always safe to delete the file.
namespace mcvc {

class WorkingTreeCache {
public:
	struct FileInfo {
		uintmax_t size = 0;
		int64_t mtimeNs = 0;
	};

	struct ChunkInfo {
		std::string key;      // "dimension/chunkX/chunkZ"
		int localX = 0;
		int localZ = 0;
		uint32_t timestamp = 0;
		uint32_t location = 0;
		std::string hash;
	};

	std::filesystem::path path; // where the cache file lives

	bool load(std::string& error);
	bool save(std::string& error) const;
	void clear();

	bool fileInfo(const std::string& file, FileInfo& out) const;
	void setFileInfo(const std::string& file, const FileInfo& info);
	void eraseFile(const std::string& file);

	bool chunkInfo(const std::string& file, int localX, int localZ, ChunkInfo& out) const;
	void setChunkInfo(const std::string& file, const ChunkInfo& info);
	void eraseChunks(const std::string& file);

	// All cached chunk records of a file, in no particular order.
	std::vector<ChunkInfo> chunkInfos(const std::string& file) const;

	// The set of region-file paths currently known to the cache.
	std::vector<std::string> files() const;

private:
	std::map<std::string, FileInfo> files_;
	std::map<std::string, std::map<int, ChunkInfo>> chunks_; // file -> (localZ*32+localX) -> info
};

} // namespace mcvc
