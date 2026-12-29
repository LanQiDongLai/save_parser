#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

// Standalone decoder for a chunk's block states, used by the VCS engine for
// block-level diffs. This mirrors the palette decoding in world/RegionWorld.cpp
// but is self-contained (no Qt, no global state) and returns canonical block
// state names such as "minecraft:water[level=8]".
namespace mcvc {

enum NbtTag : uint8_t {
	TagEnd = 0,
	TagByte = 1,
	TagShort = 2,
	TagInt = 3,
	TagLong = 4,
	TagFloat = 5,
	TagDouble = 6,
	TagByteArray = 7,
	TagString = 8,
	TagList = 9,
	TagCompound = 10,
	TagIntArray = 11,
	TagLongArray = 12,
};

struct SectionBlocks {
	int y = 0;
	std::vector<std::string> palette;
	std::vector<uint16_t> indices; // 4096 entries
};

struct ChunkBlocks {
	std::map<int, SectionBlocks> sections; // keyed by section Y
};

namespace nbtdetail {

inline uint16_t readBe16(const uint8_t* p)
{
	return static_cast<uint16_t>((uint16_t(p[0]) << 8) | p[1]);
}

inline uint32_t readBe32(const uint8_t* p)
{
	return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

inline uint64_t readBe64(const uint8_t* p)
{
	return (uint64_t(readBe32(p)) << 32) | readBe32(p + 4);
}

class Reader {
public:
	Reader(const uint8_t* data, size_t size)
	    : data_(data)
	    , size_(size)
	{
	}

	size_t remaining() const { return size_ - offset_; }
	const std::string& error() const { return error_; }

	bool readU8(uint8_t& value)
	{
		if (!require(1))
			return false;
		value = data_[offset_++];
		return true;
	}

	bool readI8(int8_t& value)
	{
		if (!require(1))
			return false;
		value = static_cast<int8_t>(data_[offset_++]);
		return true;
	}

	bool readI32(int32_t& value)
	{
		if (!require(4))
			return false;
		value = static_cast<int32_t>(readBe32(data_ + offset_));
		offset_ += 4;
		return true;
	}

	bool readU64(uint64_t& value)
	{
		if (!require(8))
			return false;
		value = readBe64(data_ + offset_);
		offset_ += 8;
		return true;
	}

	bool readString(std::string& value)
	{
		if (!require(2))
			return false;
		const uint16_t length = readBe16(data_ + offset_);
		offset_ += 2;
		if (!require(length))
			return false;
		value.assign(reinterpret_cast<const char*>(data_ + offset_), length);
		offset_ += length;
		return true;
	}

	bool skip(uint8_t type, int depth = 0)
	{
		if (depth > 256)
			return fail("NBT nesting is too deep");

		switch (type) {
		case TagEnd:
			return true;
		case TagByte:
			return skipBytes(1);
		case TagShort:
			return skipBytes(2);
		case TagInt:
		case TagFloat:
			return skipBytes(4);
		case TagLong:
		case TagDouble:
			return skipBytes(8);
		case TagByteArray:
			return skipArray(1);
		case TagString: {
			std::string ignored;
			return readString(ignored);
		}
		case TagList: {
			uint8_t elementType = 0;
			int32_t count = 0;
			if (!readU8(elementType) || !readI32(count))
				return false;
			if (count < 0)
				return fail("negative NBT list length");
			if (static_cast<size_t>(count) > remaining())
				return fail("truncated NBT list");
			for (int32_t i = 0; i < count; ++i) {
				if (!skip(elementType, depth + 1))
					return false;
			}
			return true;
		}
		case TagCompound: {
			for (;;) {
				uint8_t childType = 0;
				if (!readU8(childType))
					return false;
				if (childType == TagEnd)
					return true;
				std::string name;
				if (!readString(name) || !skip(childType, depth + 1))
					return false;
			}
		}
		case TagIntArray:
			return skipArray(4);
		case TagLongArray:
			return skipArray(8);
		default:
			return fail("unknown NBT tag type " + std::to_string(type));
		}
	}

private:
	bool require(size_t count)
	{
		if (count > size_ - offset_)
			return fail("truncated NBT data");
		return true;
	}

	bool skipBytes(size_t count)
	{
		if (!require(count))
			return false;
		offset_ += count;
		return true;
	}

	bool skipArray(size_t elementSize)
	{
		int32_t count = 0;
		if (!readI32(count))
			return false;
		if (count < 0)
			return fail("negative NBT array length");
		if (static_cast<size_t>(count) > remaining() / elementSize)
			return fail("truncated NBT array");
		return skipBytes(static_cast<size_t>(count) * elementSize);
	}

	bool fail(const std::string& message)
	{
		if (error_.empty())
			error_ = message;
		return false;
	}

	const uint8_t* data_;
	size_t size_;
	size_t offset_ = 0;
	std::string error_;
};

inline std::string canonicalState(std::string name,
                                  std::vector<std::pair<std::string, std::string>> properties)
{
	if (name.empty())
		name = "minecraft:air";
	if (!properties.empty()) {
		std::sort(properties.begin(), properties.end(),
		          [](const auto& a, const auto& b) { return a.first < b.first; });
		name += '[';
		for (size_t i = 0; i < properties.size(); ++i) {
			if (i)
				name += ',';
			name += properties[i].first;
			name += '=';
			name += properties[i].second;
		}
		name += ']';
	}
	return name;
}

inline bool parsePaletteEntry(Reader& reader, std::string& name,
                              std::vector<std::pair<std::string, std::string>>& properties)
{
	for (;;) {
		uint8_t type = 0;
		if (!reader.readU8(type))
			return false;
		if (type == TagEnd)
			return true;

		std::string key;
		if (!reader.readString(key))
			return false;

		if (type == TagString) {
			std::string value;
			if (!reader.readString(value))
				return false;
			if (key.empty() || key == "id" || key == "Name")
				name = std::move(value);
		} else if (type == TagCompound && (key == "properties" || key == "Properties")) {
			for (;;) {
				uint8_t propertyType = 0;
				if (!reader.readU8(propertyType))
					return false;
				if (propertyType == TagEnd)
					break;
				std::string propertyKey;
				if (!reader.readString(propertyKey))
					return false;
				if (propertyType == TagString) {
					std::string propertyValue;
					if (!reader.readString(propertyValue))
						return false;
					properties.emplace_back(std::move(propertyKey), std::move(propertyValue));
				} else if (!reader.skip(propertyType, 2)) {
					return false;
				}
			}
		} else if (!reader.skip(type, 2)) {
			return false;
		}
	}
}

inline bool parsePalette(Reader& reader, std::vector<std::string>& palette)
{
	uint8_t elementType = 0;
	int32_t count = 0;
	if (!reader.readU8(elementType) || !reader.readI32(count))
		return false;
	if (count < 0 || count > 65536)
		return false;

	palette.clear();
	palette.reserve(static_cast<size_t>(count));
	for (int32_t i = 0; i < count; ++i) {
		if (elementType == TagString) {
			std::string name;
			if (!reader.readString(name))
				return false;
			palette.push_back(canonicalState(std::move(name), {}));
		} else if (elementType == TagCompound) {
			std::string name;
			std::vector<std::pair<std::string, std::string>> properties;
			if (!parsePaletteEntry(reader, name, properties))
				return false;
			palette.push_back(canonicalState(std::move(name), std::move(properties)));
		} else {
			if (!reader.skip(elementType, 1))
				return false;
			palette.push_back("minecraft:air");
		}
	}
	return true;
}

inline bool readLongArray(Reader& reader, std::vector<uint64_t>& values)
{
	int32_t count = 0;
	if (!reader.readI32(count))
		return false;
	if (count < 0 || static_cast<size_t>(count) > reader.remaining() / 8)
		return false;

	values.resize(static_cast<size_t>(count));
	for (int32_t i = 0; i < count; ++i) {
		if (!reader.readU64(values[static_cast<size_t>(i)]))
			return false;
	}
	return true;
}

inline void decodeIndices(const std::vector<uint64_t>& data, size_t paletteSize,
                          std::vector<uint16_t>& indices)
{
	constexpr size_t kBlocksPerSection = 16 * 16 * 16;
	indices.assign(kBlocksPerSection, 0);
	if (paletteSize <= 1)
		return;

	unsigned bits = 4;
	while ((size_t(1) << bits) < paletteSize)
		++bits;

	const unsigned valuesPerLong = 64 / bits;
	const size_t longCount = (kBlocksPerSection + valuesPerLong - 1) / valuesPerLong;
	if (data.size() < longCount)
		return;

	const uint64_t mask = (uint64_t(1) << bits) - 1;
	for (size_t i = 0; i < kBlocksPerSection; ++i) {
		const size_t longIndex = i / valuesPerLong;
		const unsigned shift = static_cast<unsigned>(i % valuesPerLong) * bits;
		const uint16_t value = static_cast<uint16_t>((data[longIndex] >> shift) & mask);
		indices[i] = value < paletteSize ? value : 0;
	}
}

inline bool parseBlockStates(Reader& reader, SectionBlocks& section)
{
	std::vector<std::string> palette;
	std::vector<uint64_t> data;
	bool havePalette = false;

	for (;;) {
		uint8_t type = 0;
		if (!reader.readU8(type))
			return false;
		if (type == TagEnd)
			break;

		std::string name;
		if (!reader.readString(name))
			return false;

		if (type == TagList && name == "palette") {
			if (!parsePalette(reader, palette))
				return false;
			havePalette = true;
		} else if (type == TagLongArray && name == "data") {
			if (!readLongArray(reader, data))
				return false;
		} else if (!reader.skip(type, 1)) {
			return false;
		}
	}

	if (!havePalette || palette.empty())
		return true;

	section.palette = std::move(palette);
	decodeIndices(data, section.palette.size(), section.indices);
	return true;
}

inline bool parseSection(Reader& reader, SectionBlocks& section)
{
	int32_t y = 0;
	bool haveY = false;
	bool haveBlockStates = false;

	for (;;) {
		uint8_t type = 0;
		if (!reader.readU8(type))
			return false;
		if (type == TagEnd)
			break;

		std::string name;
		if (!reader.readString(name))
			return false;

		if (type == TagByte && name == "Y") {
			int8_t value = 0;
			if (!reader.readI8(value))
				return false;
			y = value;
			haveY = true;
		} else if (type == TagInt && name == "Y") {
			if (!reader.readI32(y))
				return false;
			haveY = true;
		} else if (type == TagCompound && name == "block_states") {
			if (!parseBlockStates(reader, section))
				return false;
			haveBlockStates = true;
		} else if (!reader.skip(type, 1)) {
			return false;
		}
	}

	if (!haveY || !haveBlockStates || section.palette.empty()) {
		section.palette.clear();
		section.indices.clear();
		return true;
	}
	section.y = y;
	return true;
}

} // namespace nbtdetail

inline bool decodeChunkBlocks(const uint8_t* data, size_t size, ChunkBlocks& out,
                              std::string& error)
{
	out.sections.clear();

	nbtdetail::Reader reader(data, size);
	uint8_t rootType = 0;
	std::string rootName;
	if (!reader.readU8(rootType) || !reader.readString(rootName)) {
		error = reader.error().empty() ? "truncated chunk NBT" : reader.error();
		return false;
	}
	if (rootType != TagCompound) {
		error = "chunk NBT root is not a compound";
		return false;
	}

	for (;;) {
		uint8_t type = 0;
		if (!reader.readU8(type)) {
			error = reader.error().empty() ? "truncated chunk NBT" : reader.error();
			return false;
		}
		if (type == TagEnd)
			return true;

		std::string name;
		if (!reader.readString(name)) {
			error = reader.error().empty() ? "truncated chunk NBT" : reader.error();
			return false;
		}

		if (type == TagList && name == "sections") {
			uint8_t elementType = 0;
			int32_t count = 0;
			if (!reader.readU8(elementType) || !reader.readI32(count)) {
				error = "invalid chunk sections";
				return false;
			}
			if (count < 0 || count > 4096) {
				error = "invalid chunk section count";
				return false;
			}
			if (elementType != TagCompound) {
				for (int32_t i = 0; i < count; ++i) {
					if (!reader.skip(elementType, 1)) {
						error = reader.error();
						return false;
					}
				}
				continue;
			}
			for (int32_t i = 0; i < count; ++i) {
				SectionBlocks section;
				if (!nbtdetail::parseSection(reader, section)) {
					error = reader.error().empty() ? "invalid chunk section" : reader.error();
					return false;
				}
				if (!section.indices.empty())
					out.sections.emplace(section.y, std::move(section));
			}
		} else if (!reader.skip(type, 1)) {
			error = reader.error();
			return false;
		}
	}
}

inline std::string blockAt(const ChunkBlocks& chunk, int localX, int localY, int localZ)
{
	auto floorDiv = [](int value, int divisor) {
		int quotient = value / divisor;
		if ((value % divisor) < 0)
			--quotient;
		return quotient;
	};
	auto floorMod = [](int value, int divisor) {
		int remainder = value % divisor;
		if (remainder < 0)
			remainder += divisor;
		return remainder;
	};

	const int sectionY = floorDiv(localY, 16);
	const auto it = chunk.sections.find(sectionY);
	if (it == chunk.sections.end())
		return "minecraft:air";

	const SectionBlocks& section = it->second;
	const size_t index = static_cast<size_t>(floorMod(localY, 16)) * 256 +
	                     static_cast<size_t>(floorMod(localZ, 16)) * 16 +
	                     static_cast<size_t>(floorMod(localX, 16));
	if (index >= section.indices.size())
		return "minecraft:air";

	const uint16_t paletteIndex = section.indices[index];
	if (paletteIndex >= section.palette.size())
		return "minecraft:air";
	return section.palette[paletteIndex];
}

} // namespace mcvc
