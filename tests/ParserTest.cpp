#include "core/nbt.h"
#include "core/region_io.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const std::string& message)
{
	if (!condition) {
		std::fprintf(stderr, "FAIL: %s\n", message.c_str());
		++failures;
	}
}

struct TempDirectory {
	TempDirectory()
	{
		const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
		path = std::filesystem::temp_directory_path() /
		       ("save_parser_test_" + std::to_string(stamp));
		std::filesystem::create_directories(path);
	}

	~TempDirectory()
	{
		std::error_code error;
		std::filesystem::remove_all(path, error);
	}

	std::filesystem::path path;
};

class NbtWriter {
public:
	void u8(uint8_t value) { data.push_back(value); }

	void i16(uint16_t value)
	{
		u8(uint8_t(value >> 8));
		u8(uint8_t(value));
	}

	void i32(int32_t value)
	{
		u8(uint8_t(value >> 24));
		u8(uint8_t(value >> 16));
		u8(uint8_t(value >> 8));
		u8(uint8_t(value));
	}

	void i64(uint64_t value)
	{
		i32(static_cast<int32_t>(value >> 32));
		i32(static_cast<int32_t>(value));
	}

	void str(std::string_view value)
	{
		i16(static_cast<uint16_t>(value.size()));
		data.insert(data.end(), value.begin(), value.end());
	}

	void tag(uint8_t type, std::string_view name)
	{
		u8(type);
		str(name);
	}

	void end() { u8(0); }

	void byteTag(std::string_view name, int8_t value)
	{
		tag(1, name);
		u8(static_cast<uint8_t>(value));
	}

	void intTag(std::string_view name, int32_t value)
	{
		tag(3, name);
		i32(value);
	}

	void longArrayTag(std::string_view name, const std::vector<uint64_t>& values)
	{
		tag(12, name);
		i32(static_cast<int32_t>(values.size()));
		for (uint64_t value : values)
			i64(value);
	}

	void listHeader(std::string_view name, uint8_t elementType, int32_t count)
	{
		tag(9, name);
		u8(elementType);
		i32(count);
	}

	std::vector<uint8_t> data;
};

std::vector<uint64_t> packIndices(const std::vector<uint16_t>& values, unsigned bits)
{
	const unsigned perLong = 64 / bits;
	const size_t longCount = (values.size() + perLong - 1) / perLong;
	std::vector<uint64_t> packed(longCount, 0);
	const uint64_t mask = (uint64_t(1) << bits) - 1;
	for (size_t i = 0; i < values.size(); ++i)
		packed[i / perLong] |= (uint64_t(values[i]) & mask) << ((i % perLong) * bits);
	return packed;
}

std::vector<uint8_t> makeSimpleChunk(const std::vector<std::string>& palette,
                                     const std::vector<uint16_t>& indices, unsigned bits)
{
	NbtWriter writer;
	writer.u8(10);
	writer.str("");
	writer.intTag("DataVersion", 5023);
	writer.listHeader("sections", 10, 1);
	writer.byteTag("Y", 0);
	writer.tag(10, "block_states");
	writer.longArrayTag("data", packIndices(indices, bits));
	writer.listHeader("palette", 8, static_cast<int32_t>(palette.size()));
	for (const std::string& name : palette)
		writer.str(name);
	writer.end(); // block_states
	writer.end(); // section
	writer.end(); // root
	return writer.data;
}

void testRegionIo(const std::filesystem::path& root)
{
	const std::filesystem::path regionDir = root / "region";
	std::filesystem::create_directories(regionDir);
	const std::filesystem::path regionFile = regionDir / "r.0.0.mca";

	std::string error;
	const std::vector<uint8_t> chunkA = {'A', 'B', 'C'};
	const std::vector<uint8_t> chunkB = {'D', 'E', 'F', 'G'};

	check(mcvc::writeChunk(regionFile, 0, 0, chunkA, error), "writeChunk A");
	check(mcvc::writeChunk(regionFile, 1, 0, chunkB, error), "writeChunk B");

	std::vector<uint8_t> read;
	check(mcvc::readChunk(regionFile, 0, 0, read, error) && read == chunkA, "readChunk A");
	check(mcvc::readChunk(regionFile, 1, 0, read, error) && read == chunkB, "readChunk B");
	check(mcvc::readChunk(regionFile, 2, 0, read, error) && read.empty(), "missing chunk");

	std::vector<mcvc::ChunkEntry> entries;
	check(mcvc::listRegionChunkEntries(regionFile, entries, error) && entries.size() == 2,
	      "listRegionChunkEntries");

	std::vector<mcvc::ChunkPos> chunks;
	check(mcvc::listRegionChunks(regionFile, chunks, error) && chunks.size() == 2 &&
	          chunks[0].x == 0 && chunks[1].x == 1,
	      "listRegionChunks global coords");

	check(mcvc::writeChunk(regionFile, 0, 0, {'X'}, error), "overwrite chunk A");
	check(mcvc::readChunk(regionFile, 0, 0, read, error) && read == std::vector<uint8_t>{'X'},
	      "overwritten chunk readback");
	check(mcvc::writeChunk(regionFile, 0, 0, {}, error), "delete chunk A");
	check(mcvc::readChunk(regionFile, 0, 0, read, error) && read.empty(), "deleted chunk readback");

	std::map<int, std::map<int, std::vector<uint8_t>>> rewritten;
	rewritten[0][0] = {'R', '0'};
	rewritten[1][2] = {'R', '2'};
	check(mcvc::rewriteRegionFile(regionFile, rewritten, error), "rewriteRegionFile");
	check(mcvc::readChunk(regionFile, 0, 0, read, error) &&
	          read == std::vector<uint8_t>{'R', '0'},
	      "rewrite readback 1");
	check(mcvc::readChunk(regionFile, 2, 1, read, error) &&
	          read == std::vector<uint8_t>{'R', '2'},
	      "rewrite readback 2");
	check(mcvc::readChunk(regionFile, 1, 0, read, error) && read.empty(),
	      "rewrite dropped old chunk");
}

void testBlockDecoder()
{
	std::vector<uint16_t> indices(4096, 0);
	indices[0] = 1; // (0, 0, 0) -> stone
	const std::vector<uint8_t> nbt = makeSimpleChunk({"minecraft:air", "minecraft:stone"}, indices, 4);

	mcvc::ChunkBlocks blocks;
	std::string error;
	check(mcvc::decodeChunkBlocks(nbt.data(), nbt.size(), blocks, error), "decodeChunkBlocks");
	check(mcvc::blockAt(blocks, 0, 0, 0) == "minecraft:stone", "block at (0,0,0)");
	check(mcvc::blockAt(blocks, 1, 0, 0) == "minecraft:air", "block at (1,0,0)");
	check(mcvc::blockAt(blocks, 0, 16, 0) == "minecraft:air", "block in empty section");
}

void testCompoundPalette()
{
	NbtWriter writer;
	writer.u8(10);
	writer.str("");
	writer.intTag("DataVersion", 5023);
	writer.listHeader("sections", 10, 1);
	writer.byteTag("Y", 0);
	writer.tag(10, "block_states");
	std::vector<uint16_t> indices(4096, 0);
	indices[0] = 1;
	writer.longArrayTag("data", packIndices(indices, 4));
	writer.listHeader("palette", 10, 2); // TagCompound elements
	writer.tag(8, "");
	writer.str("minecraft:air");
	writer.end();
	writer.tag(8, "");
	writer.str("minecraft:stone");
	writer.end();
	writer.end(); // block_states
	writer.end(); // section
	writer.end(); // root

	mcvc::ChunkBlocks blocks;
	std::string error;
	check(mcvc::decodeChunkBlocks(writer.data.data(), writer.data.size(), blocks, error),
	      "compound palette decode");
	check(mcvc::blockAt(blocks, 0, 0, 0) == "minecraft:stone",
	      "compound palette block at (0,0,0)");
	check(mcvc::blockAt(blocks, 1, 0, 0) == "minecraft:air",
	      "compound palette block at (1,0,0)");
}

} // namespace

int main()
{
	TempDirectory temp;

	testRegionIo(temp.path / "regionio");
	testBlockDecoder();
	testCompoundPalette();

	if (failures == 0)
		std::printf("all save_parser tests passed\n");
	return failures == 0 ? 0 : 1;
}
