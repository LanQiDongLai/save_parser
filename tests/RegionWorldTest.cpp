#include "world/RegionWorld.h"

#include <zlib.h>

#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

enum TagType : uint8_t {
	TagByte = 1,
	TagInt = 3,
	TagString = 8,
	TagList = 9,
	TagCompound = 10,
	TagLongArray = 12,
};

void putBe32(uint8_t* out, uint32_t value)
{
	out[0] = uint8_t(value >> 24);
	out[1] = uint8_t(value >> 16);
	out[2] = uint8_t(value >> 8);
	out[3] = uint8_t(value);
}

class NbtWriter {
public:
	void u8(uint8_t value) { data.push_back(value); }

	void i32(int32_t value)
	{
		uint8_t bytes[4];
		putBe32(bytes, static_cast<uint32_t>(value));
		data.insert(data.end(), bytes, bytes + 4);
	}

	void i64(uint64_t value)
	{
		i32(static_cast<int32_t>(value >> 32));
		i32(static_cast<int32_t>(value));
	}

	void str(std::string_view value)
	{
		u8(uint8_t(value.size() >> 8));
		u8(uint8_t(value.size()));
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
		tag(TagByte, name);
		u8(static_cast<uint8_t>(value));
	}

	void intTag(std::string_view name, int32_t value)
	{
		tag(TagInt, name);
		i32(value);
	}

	void stringTag(std::string_view name, std::string_view value)
	{
		tag(TagString, name);
		str(value);
	}

	void longArrayTag(std::string_view name, const std::vector<uint64_t>& values)
	{
		tag(TagLongArray, name);
		i32(static_cast<int32_t>(values.size()));
		for (uint64_t value : values)
			i64(value);
	}

	void listHeader(std::string_view name, uint8_t elementType, int32_t count)
	{
		tag(TagList, name);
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

void addBlockStates(NbtWriter& writer, const std::vector<std::string>& palette,
                    const std::vector<uint16_t>& values, unsigned bits)
{
	writer.tag(TagCompound, "block_states");
	writer.longArrayTag("data", packIndices(values, bits));
	writer.listHeader("palette", TagString, static_cast<int32_t>(palette.size()));
	for (const std::string& name : palette)
		writer.str(name);
	writer.end();
}

std::vector<uint8_t> makeChunk()
{
	NbtWriter writer;
	writer.u8(TagCompound);
	writer.str("");
	writer.intTag("DataVersion", 5023);

	writer.listHeader("sections", TagCompound, 3);

	{
		std::vector<uint16_t> blocks(4096, 0);
		blocks[0] = 1;                                  // (0, 0, 0)
		blocks[2 * 256 + 3 * 16 + 1] = 4;               // (1, 2, 3)
		blocks[15 * 256 + 15 * 16 + 15] = 2;            // (15, 15, 15)
		blocks[15 * 16 + 15] = 4;                       // (-1, 0, -1) in chunk (-1, -1)
		writer.byteTag("Y", 0);
		addBlockStates(writer, {"minecraft:air", "minecraft:stone", "minecraft:dirt",
		                        "minecraft:water", "minecraft:bedrock"},
		               blocks, 4);
		writer.end();
	}

	{
		std::vector<std::string> palette{"minecraft:air"};
		for (int i = 0; i < 16; ++i)
			palette.push_back("test:block" + std::to_string(i));

		std::vector<uint16_t> blocks(4096, 0);
		blocks[0] = 16;                                 // (0, 16, 0)
		writer.byteTag("Y", 1);
		addBlockStates(writer, palette, blocks, 5);
		writer.end();
	}

	{
		std::vector<uint16_t> blocks(4096, 0);
		blocks[0] = 1;                                  // (0, -16, 0)
		writer.byteTag("Y", -1);
		writer.tag(TagCompound, "block_states");
		writer.longArrayTag("data", packIndices(blocks, 4));
		writer.listHeader("palette", TagCompound, 2);
		writer.stringTag("", "minecraft:air");
		writer.end();
		writer.stringTag("id", "minecraft:water");
		writer.tag(TagCompound, "properties");
		writer.stringTag("level", "8");
		writer.end();
		writer.end();
		writer.end();
	}

	writer.end(); // section -1
	writer.end(); // root
	return writer.data;
}

std::vector<uint8_t> makeChunkPayload(const std::vector<uint8_t>& nbt)
{
	uLongf compressedSize = compressBound(static_cast<uLong>(nbt.size()));
	std::vector<uint8_t> compressed(compressedSize);
	if (compress2(compressed.data(), &compressedSize, nbt.data(), static_cast<uLong>(nbt.size()),
	              Z_BEST_SPEED) != Z_OK) {
		return {};
	}
	compressed.resize(compressedSize);

	std::vector<uint8_t> payload(5 + compressed.size());
	putBe32(payload.data(), static_cast<uint32_t>(1 + compressed.size()));
	payload[4] = 2;
	std::memcpy(payload.data() + 5, compressed.data(), compressed.size());
	return payload;
}

struct ChunkEntry {
	int localX;
	int localZ;
	std::vector<uint8_t> payload;
};

bool writeRegion(const std::filesystem::path& path, const std::vector<ChunkEntry>& chunks)
{
	std::vector<uint8_t> file(8192, 0);
	uint32_t sector = 2;

	for (const ChunkEntry& chunk : chunks) {
		const uint32_t total = static_cast<uint32_t>(4 + chunk.payload.size());
		const uint32_t sectors = (total + 4095) / 4096;
		const uint32_t location = (sector << 8) | sectors;
		const size_t index = static_cast<size_t>(chunk.localZ) * 32 + static_cast<size_t>(chunk.localX);
		putBe32(file.data() + index * 4, location);

		const size_t end = (size_t(sector) + sectors) * 4096;
		if (file.size() < end)
			file.resize(end, 0);
		std::memcpy(file.data() + size_t(sector) * 4096, chunk.payload.data(), chunk.payload.size());
		sector += sectors;
	}

	std::ofstream out(path, std::ios::binary);
	out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
	return static_cast<bool>(out);
}

struct TempDirectory {
	TempDirectory()
	{
		const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
		path = std::filesystem::temp_directory_path() / ("mcvc_region_test_" + std::to_string(stamp));
		std::filesystem::create_directories(path / "region");
	}

	~TempDirectory()
	{
		std::error_code error;
		std::filesystem::remove_all(path, error);
	}

	std::filesystem::path path;
};

int failures = 0;

void check(bool condition, const std::string& message)
{
	if (!condition) {
		std::fprintf(stderr, "FAIL: %s\n", message.c_str());
		++failures;
	}
}

void checkBlock(RegionWorld& world, int x, int y, int z, std::string_view expected)
{
	const int actual = world.getBlockWithXYZ(x, y, z);
	const std::string name = actual < 0 ? "<error>" : blockStateName(actual);
	std::string detail = "block at (" + std::to_string(x) + ", " + std::to_string(y) + ", " +
	                     std::to_string(z) + ") is " + name + ", expected " + std::string(expected);
	if (actual < 0 && !world.lastError().empty())
		detail += " [" + world.lastError() + "]";
	check(name == expected, detail);
}

} // namespace

int main()
{
	TempDirectory temp;
	const std::vector<uint8_t> payload = makeChunkPayload(makeChunk());
	if (payload.empty()) {
		std::fprintf(stderr, "failed to build test chunk\n");
		return 1;
	}

	check(writeRegion(temp.path / "region" / "r.0.0.mca", {{0, 0, payload}}), "write r.0.0.mca");
	check(writeRegion(temp.path / "region" / "r.-1.-1.mca", {{31, 31, payload}}), "write r.-1.-1.mca");

	RegionWorld world;
	check(world.open(temp.path), "open test world");
	if (!world.isOpen())
		return 1;

	const int stoneId = blockStateId("minecraft:stone");
	check(world.getBlockWithXYZ(0, 0, 0) == stoneId, "pre-registered state id is stable");
	checkBlock(world, 0, 0, 0, "minecraft:stone");
	checkBlock(world, 1, 2, 3, "minecraft:bedrock");
	checkBlock(world, 15, 15, 15, "minecraft:dirt");
	checkBlock(world, 0, 16, 0, "test:block15");
	checkBlock(world, 0, -16, 0, "minecraft:water[level=8]");
	checkBlock(world, -1, 0, -1, "minecraft:bedrock");
	checkBlock(world, 0, 32, 0, "minecraft:air");
	checkBlock(world, 16, 0, 0, "minecraft:air");
	checkBlock(world, 0, 1000, 0, "minecraft:air");

	check(world.lastError().empty(), "no error after successful reads");
	check(blockStateName(blockStateId("minecraft:stone")) == "minecraft:stone", "block state registry");

	if (failures == 0)
		std::printf("all region world tests passed\n");
	return failures == 0 ? 0 : 1;
}
