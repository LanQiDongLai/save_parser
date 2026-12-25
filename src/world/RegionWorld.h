#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

// Reader for Minecraft "Anvil" region folders (26.3 world format).
// Chunks compressed with gzip, zlib or no compression are read; LZ4 and
// external .mcc chunks are reported as errors. A RegionWorld instance is not
// thread-safe.
//
// Block states are interned into a process-wide registry. IDs are stable for
// the lifetime of the process, and all chunks/dimensions share the same IDs.
class RegionWorld {
public:
	RegionWorld();
	~RegionWorld();

	RegionWorld(RegionWorld&&) noexcept;
	RegionWorld& operator=(RegionWorld&&) noexcept;
	RegionWorld(const RegionWorld&) = delete;
	RegionWorld& operator=(const RegionWorld&) = delete;

	// saveRoot may be the world folder (containing level.dat), a dimension
	// folder such as saves/dimensions/minecraft/overworld, a region folder,
	// or a single .mca file inside a region folder.
	bool open(const std::filesystem::path& saveRoot,
	          std::string_view dimension = "minecraft:overworld");
	void close();
	bool isOpen() const;

	// Returns an interned block-state id. 0 is always minecraft:air.
	// Returns -1 on I/O or chunk-format errors; missing chunks are air.
	int getBlockWithXYZ(int x, int y, int z);

	// Human readable description of the most recent error.
	const std::string& lastError() const;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

// Convenience API around a process-wide default world. If no world has been
// opened yet, getBlockWithXYZ() tries MCVC_SAVE (or ./saves) as the save root.
bool openWorld(const std::filesystem::path& saveRoot,
               std::string_view dimension = "minecraft:overworld");
void closeWorld();
int getBlockWithXYZ(int x, int y, int z);

// A state is either "minecraft:stone" or
// "minecraft:water[level=8]" (properties are sorted by key).
std::string blockStateName(int id);
// Returns the id for a state name, registering it on first use.
int blockStateId(std::string_view name);
const std::string& lastWorldError();
