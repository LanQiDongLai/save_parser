#include "RegionWorld.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <list>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include <zlib.h>

namespace {

constexpr uint64_t kSectorSize = 4096;
constexpr size_t kBlocksPerSection = 16 * 16 * 16;
constexpr size_t kMaxChunkBytes = 64 * 1024 * 1024;

enum TagType : uint8_t {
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

uint16_t readBe16(const uint8_t* p)
{
	return static_cast<uint16_t>((uint16_t(p[0]) << 8) | p[1]);
}

uint32_t readBe32(const uint8_t* p)
{
	return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

uint64_t readBe64(const uint8_t* p)
{
	return (uint64_t(readBe32(p)) << 32) | readBe32(p + 4);
}

int floorDiv(int value, int divisor)
{
	int quotient = value / divisor;
	if ((value % divisor) < 0)
		--quotient;
	return quotient;
}

int floorMod(int value, int divisor)
{
	int remainder = value % divisor;
	if (remainder < 0)
		remainder += divisor;
	return remainder;
}

// ---------------------------------------------------------------------------
// Block-state registry

class StateRegistry {
public:
	static StateRegistry& instance()
	{
		static StateRegistry registry;
		return registry;
	}

	int intern(const std::string& name)
	{
		std::lock_guard lock(mutex_);
		auto it = ids_.find(name);
		if (it != ids_.end())
			return it->second;

		const int id = static_cast<int>(names_.size());
		names_.push_back(name);
		ids_.emplace(name, id);
		return id;
	}

	std::string name(int id) const
	{
		std::lock_guard lock(mutex_);
		if (id < 0 || static_cast<size_t>(id) >= names_.size())
			return {};
		return names_[static_cast<size_t>(id)];
	}

private:
	StateRegistry()
	{
		names_.push_back("minecraft:air");
		ids_.emplace("minecraft:air", 0);
	}

	mutable std::mutex mutex_;
	std::deque<std::string> names_;
	std::unordered_map<std::string, int> ids_;
};

int internState(std::string name, std::vector<std::pair<std::string, std::string>> properties)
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

	return StateRegistry::instance().intern(name);
}

// ---------------------------------------------------------------------------
// Minimal NBT reader

class NbtReader {
public:
	NbtReader(const uint8_t* data, size_t size)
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
		if (!ok_)
			return false;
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
		if (ok_) {
			ok_ = false;
			error_ = message;
		}
		return false;
	}

	const uint8_t* data_;
	size_t size_;
	size_t offset_ = 0;
	bool ok_ = true;
	std::string error_;
};

// ---------------------------------------------------------------------------
// Chunk model

struct Section {
	int y = 0;
	std::vector<int> palette;
	std::vector<uint16_t> indices;
};

struct Chunk {
	std::unordered_map<int, Section> sections;
};

bool decodeSection(Section& section, const std::vector<uint64_t>& data)
{
	section.indices.assign(kBlocksPerSection, 0);
	if (section.palette.size() <= 1)
		return true;

	unsigned bits = 4;
	while ((size_t(1) << bits) < section.palette.size())
		++bits;

	const unsigned valuesPerLong = 64 / bits;
	const size_t longCount = (kBlocksPerSection + valuesPerLong - 1) / valuesPerLong;
	if (data.size() < longCount)
		return false;

	const uint64_t mask = (uint64_t(1) << bits) - 1;
	for (size_t i = 0; i < kBlocksPerSection; ++i) {
		const size_t longIndex = i / valuesPerLong;
		const unsigned shift = static_cast<unsigned>(i % valuesPerLong) * bits;
		const uint16_t value = static_cast<uint16_t>((data[longIndex] >> shift) & mask);
		section.indices[i] = value < section.palette.size() ? value : 0;
	}
	return true;
}

bool readLongArray(NbtReader& reader, std::vector<uint64_t>& values)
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

bool parsePaletteEntry(NbtReader& reader, std::string& name,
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

bool parsePalette(NbtReader& reader, std::vector<int>& palette)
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
			palette.push_back(internState(std::move(name), {}));
		} else if (elementType == TagCompound) {
			std::string name;
			std::vector<std::pair<std::string, std::string>> properties;
			if (!parsePaletteEntry(reader, name, properties))
				return false;
			palette.push_back(internState(std::move(name), std::move(properties)));
		} else {
			if (!reader.skip(elementType, 1))
				return false;
			palette.push_back(0);
		}
	}
	return true;
}

bool parseBlockStates(NbtReader& reader, Section& section)
{
	std::vector<int> palette;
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
	decodeSection(section, data);
	return true;
}

bool parseSection(NbtReader& reader, Section& section)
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

bool parseSections(NbtReader& reader, Chunk& chunk)
{
	uint8_t elementType = 0;
	int32_t count = 0;
	if (!reader.readU8(elementType) || !reader.readI32(count))
		return false;
	if (count < 0 || count > 4096)
		return false;

	if (elementType != TagCompound) {
		for (int32_t i = 0; i < count; ++i) {
			if (!reader.skip(elementType, 1))
				return false;
		}
		return true;
	}

	for (int32_t i = 0; i < count; ++i) {
		Section section;
		if (!parseSection(reader, section))
			return false;
		if (!section.indices.empty())
			chunk.sections.emplace(section.y, std::move(section));
	}
	return true;
}

bool parseChunkNbt(const uint8_t* data, size_t size, Chunk& chunk, std::string& error)
{
	NbtReader reader(data, size);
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
			error = reader.error();
			return false;
		}
		if (type == TagEnd)
			return true;

		std::string name;
		if (!reader.readString(name)) {
			error = reader.error();
			return false;
		}

		if (type == TagList && name == "sections") {
			if (!parseSections(reader, chunk)) {
				error = reader.error().empty() ? "invalid chunk sections" : reader.error();
				return false;
			}
		} else if (!reader.skip(type, 1)) {
			error = reader.error();
			return false;
		}
	}
}

// ---------------------------------------------------------------------------
// Region file access

bool inflateChunk(int windowBits, const uint8_t* input, size_t inputSize,
                  std::vector<uint8_t>& output, std::string& error)
{
	z_stream stream{};
	if (inflateInit2(&stream, windowBits) != Z_OK) {
		error = "zlib initialization failed";
		return false;
	}

	stream.next_in = const_cast<Bytef*>(input);
	stream.avail_in = static_cast<uInt>(inputSize);

	output.resize(std::max<size_t>(inputSize * 8, 64 * 1024));
	size_t produced = 0;

	for (;;) {
		if (produced == output.size()) {
			if (output.size() >= kMaxChunkBytes) {
				error = "decompressed chunk is too large";
				inflateEnd(&stream);
				return false;
			}
			output.resize(std::min(output.size() * 2, kMaxChunkBytes));
		}

		stream.next_out = output.data() + produced;
		stream.avail_out = static_cast<uInt>(output.size() - produced);

		const int result = inflate(&stream, Z_NO_FLUSH);
		produced = output.size() - stream.avail_out;

		if (result == Z_STREAM_END)
			break;
		if (result != Z_OK && result != Z_BUF_ERROR) {
			error = stream.msg ? stream.msg : "zlib decompression failed";
			inflateEnd(&stream);
			return false;
		}
		if (result == Z_BUF_ERROR && stream.avail_out != 0) {
			error = "truncated compressed chunk";
			inflateEnd(&stream);
			return false;
		}
	}

	inflateEnd(&stream);
	output.resize(produced);
	return true;
}

class RegionFile {
public:
	explicit RegionFile(std::filesystem::path path)
	    : path_(std::move(path))
	{
		std::error_code ec;
		exists_ = std::filesystem::exists(path_, ec);

		file_.open(path_, std::ios::binary);
		if (!file_) {
			if (exists_)
				openError_ = "failed to open region file " + path_.string();
			return;
		}

		file_.seekg(0, std::ios::end);
		const std::streamoff end = file_.tellg();
		fileSize_ = end > 0 ? static_cast<uint64_t>(end) : 0;
		if (fileSize_ == 0) {
			exists_ = false;
			return;
		}
		if (fileSize_ < 4096 * 2) {
			openError_ = "region file is shorter than its 8 KiB header: " + path_.string();
			return;
		}

		std::array<uint8_t, 4096 * 2> header{};
		file_.seekg(0, std::ios::beg);
		file_.read(reinterpret_cast<char*>(header.data()), header.size());
		if (file_.gcount() != static_cast<std::streamsize>(header.size())) {
			openError_ = "region file is shorter than its 8 KiB header: " + path_.string();
			return;
		}

		for (size_t i = 0; i < locations_.size(); ++i)
			locations_[i] = readBe32(header.data() + i * 4);

		valid_ = true;
	}

	bool exists() const { return exists_; }

	// 1 = chunk found, 0 = chunk not generated, -1 = error.
	int readChunk(int localX, int localZ, std::vector<uint8_t>& nbt, std::string& error)
	{
		if (!valid_) {
			if (!exists_)
				return 0;
			error = openError_;
			return -1;
		}

		const uint32_t location = locations_[static_cast<size_t>(localZ) * 32 + localX];
		const uint64_t offset = uint64_t(location >> 8) * kSectorSize;
		const uint32_t sectorCount = location & 0xFF;
		if (offset == 0 || sectorCount == 0)
			return 0;

		if (offset < 2 * kSectorSize) {
			error = "chunk offset points into the region header: " + path_.string();
			return -1;
		}

		if (offset + 5 > fileSize_) {
			error = "chunk offset is outside region file " + path_.string();
			return -1;
		}

		std::array<uint8_t, 5> chunkHeader{};
		file_.clear();
		file_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
		file_.read(reinterpret_cast<char*>(chunkHeader.data()), chunkHeader.size());
		if (file_.gcount() != static_cast<std::streamsize>(chunkHeader.size())) {
			error = "failed to read chunk header in " + path_.string();
			return -1;
		}

		const uint32_t length = readBe32(chunkHeader.data());
		const uint8_t compression = chunkHeader[4];
		if (length < 1) {
			error = "invalid chunk length in " + path_.string();
			return -1;
		}

		const uint32_t compressedSize = length - 1;
		const uint64_t sectorBytes = uint64_t(sectorCount) * kSectorSize;
		if (uint64_t(compressedSize) + 4 > sectorBytes || offset + 5 + compressedSize > fileSize_) {
			error = "chunk exceeds its allocated sectors in " + path_.string();
			return -1;
		}

		std::vector<uint8_t> compressed(compressedSize);
		file_.read(reinterpret_cast<char*>(compressed.data()), compressedSize);
		if (file_.gcount() != static_cast<std::streamsize>(compressedSize)) {
			error = "failed to read chunk data in " + path_.string();
			return -1;
		}

		if (compression & 0x80) {
			error = "external .mcc chunks are not supported";
			return -1;
		}

		switch (compression) {
		case 1:
			return inflateChunk(15 + 16, compressed.data(), compressed.size(), nbt, error) ? 1 : -1;
		case 2:
			return inflateChunk(15, compressed.data(), compressed.size(), nbt, error) ? 1 : -1;
		case 3:
			nbt = std::move(compressed);
			return 1;
		case 4:
			error = "LZ4-compressed chunks are not supported";
			return -1;
		default:
			error = "unknown chunk compression type " + std::to_string(compression);
			return -1;
		}
	}

private:
	std::filesystem::path path_;
	std::ifstream file_;
	std::array<uint32_t, 1024> locations_{};
	uint64_t fileSize_ = 0;
	bool exists_ = false;
	bool valid_ = false;
	std::string openError_;
};

uint64_t pairKey(int a, int b)
{
	return (uint64_t(uint32_t(a)) << 32) | uint32_t(b);
}

} // namespace

// ---------------------------------------------------------------------------
// RegionWorld

struct RegionWorld::Impl {
	struct CachedChunk {
		std::shared_ptr<Chunk> chunk;
		std::list<uint64_t>::iterator lru;
	};

	std::filesystem::path regionDir;
	std::string error;
	bool opened = false;

	std::unordered_map<uint64_t, std::unique_ptr<RegionFile>> regions;
	std::unordered_map<uint64_t, CachedChunk> chunks;
	std::list<uint64_t> lru;
	size_t maxCachedChunks = 64;

	void clear()
	{
		regions.clear();
		chunks.clear();
		lru.clear();
		regionDir.clear();
		opened = false;
		error.clear();
	}

	bool resolve(const std::filesystem::path& saveRoot, std::string_view dimension)
	{
		std::error_code ec;
		auto isDirectory = [&ec](const std::filesystem::path& path) {
			return std::filesystem::is_directory(path, ec);
		};

		if (isDirectory(saveRoot) && saveRoot.filename() == "region") {
			regionDir = saveRoot;
			opened = true;
			return true;
		}

		if (std::filesystem::is_regular_file(saveRoot, ec) && saveRoot.extension() == ".mca") {
			regionDir = saveRoot.parent_path();
			opened = true;
			return true;
		}

		std::string dimensionName(dimension);
		std::string namespaceName = "minecraft";
		if (const auto colon = dimensionName.find(':'); colon != std::string::npos) {
			namespaceName = dimensionName.substr(0, colon);
			dimensionName = dimensionName.substr(colon + 1);
		}

		const std::array<std::filesystem::path, 2> candidates = {
		    saveRoot / "dimensions" / namespaceName / dimensionName / "region",
		    saveRoot / "region",
		};

		for (const auto& candidate : candidates) {
			if (isDirectory(candidate)) {
				regionDir = candidate;
				opened = true;
				return true;
			}
		}

		error = "could not find a region folder under " + saveRoot.string();
		return false;
	}

	std::shared_ptr<Chunk> loadChunk(int chunkX, int chunkZ)
	{
		const uint64_t key = pairKey(chunkX, chunkZ);
		if (const auto it = chunks.find(key); it != chunks.end()) {
			lru.splice(lru.begin(), lru, it->second.lru);
			return it->second.chunk;
		}

		const int regionX = floorDiv(chunkX, 32);
		const int regionZ = floorDiv(chunkZ, 32);
		const uint64_t regionKey = pairKey(regionX, regionZ);

		auto& region = regions[regionKey];
		if (!region) {
			region = std::make_unique<RegionFile>(
			    regionDir / ("r." + std::to_string(regionX) + "." + std::to_string(regionZ) + ".mca"));
		}

		std::vector<uint8_t> nbt;
		const int result = region->readChunk(floorMod(chunkX, 32), floorMod(chunkZ, 32), nbt, error);
		if (result < 0)
			return nullptr;

		auto chunk = std::make_shared<Chunk>();
		if (result > 0) {
			if (!parseChunkNbt(nbt.data(), nbt.size(), *chunk, error))
				return nullptr;
		}

		lru.push_front(key);
		chunks.emplace(key, CachedChunk{chunk, lru.begin()});
		if (chunks.size() > maxCachedChunks) {
			const uint64_t victim = lru.back();
			lru.pop_back();
			chunks.erase(victim);
		}

		return chunk;
	}
};

RegionWorld::RegionWorld()
    : impl_(std::make_unique<Impl>())
{
}

RegionWorld::~RegionWorld() = default;

RegionWorld::RegionWorld(RegionWorld&&) noexcept = default;

RegionWorld& RegionWorld::operator=(RegionWorld&&) noexcept = default;

bool RegionWorld::open(const std::filesystem::path& saveRoot, std::string_view dimension)
{
	impl_->clear();
	return impl_->resolve(saveRoot, dimension);
}

void RegionWorld::close()
{
	impl_->clear();
}

bool RegionWorld::isOpen() const
{
	return impl_->opened;
}

int RegionWorld::getBlockWithXYZ(int x, int y, int z)
{
	if (!impl_->opened) {
		impl_->error = "world is not open";
		return -1;
	}

	impl_->error.clear();

	const int chunkX = floorDiv(x, 16);
	const int chunkZ = floorDiv(z, 16);
	const int sectionY = floorDiv(y, 16);

	const std::shared_ptr<Chunk> chunk = impl_->loadChunk(chunkX, chunkZ);
	if (!chunk)
		return -1;

	const auto sectionIt = chunk->sections.find(sectionY);
	if (sectionIt == chunk->sections.end())
		return 0;

	const Section& section = sectionIt->second;
	const int localX = floorMod(x, 16);
	const int localY = floorMod(y, 16);
	const int localZ = floorMod(z, 16);
	const size_t index = static_cast<size_t>(localY) * 256 + static_cast<size_t>(localZ) * 16 + static_cast<size_t>(localX);

	if (index >= section.indices.size())
		return 0;

	const uint16_t paletteIndex = section.indices[index];
	if (paletteIndex >= section.palette.size())
		return 0;

	return section.palette[paletteIndex];
}

const std::string& RegionWorld::lastError() const
{
	return impl_->error;
}

// ---------------------------------------------------------------------------
// Process-wide convenience API

namespace {

RegionWorld& defaultWorld()
{
	static RegionWorld world;
	return world;
}

bool ensureDefaultWorld()
{
	if (defaultWorld().isOpen())
		return true;

	const char* save = std::getenv("MCVC_SAVE");
	return defaultWorld().open(save && *save ? save : "saves");
}

} // namespace

bool openWorld(const std::filesystem::path& saveRoot, std::string_view dimension)
{
	return defaultWorld().open(saveRoot, dimension);
}

void closeWorld()
{
	defaultWorld().close();
}

int getBlockWithXYZ(int x, int y, int z)
{
	if (!ensureDefaultWorld())
		return -1;
	return defaultWorld().getBlockWithXYZ(x, y, z);
}

std::string blockStateName(int id)
{
	return StateRegistry::instance().name(id);
}

int blockStateId(std::string_view name)
{
	return StateRegistry::instance().intern(std::string(name));
}

const std::string& lastWorldError()
{
	return defaultWorld().lastError();
}
