#include "core/region_io.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <system_error>

#include <zlib.h>

namespace mcvc {

namespace {

uint32_t readBe32(const uint8_t* p)
{
	return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

void putBe32(uint8_t* out, uint32_t value)
{
	out[0] = uint8_t(value >> 24);
	out[1] = uint8_t(value >> 16);
	out[2] = uint8_t(value >> 8);
	out[3] = uint8_t(value);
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

bool readFully(std::istream& file, char* out, std::streamsize count)
{
	file.read(out, count);
	return file.gcount() == count;
}

// Decompresses gzip (1), zlib (2) or uncompressed (3) chunk data.
bool inflateChunk(uint8_t compression, const uint8_t* input, size_t inputSize,
                  std::vector<uint8_t>& output, std::string& error)
{
	if (compression == 3) {
		output.assign(input, input + inputSize);
		return true;
	}
	if (compression == 4) {
		error = "LZ4-compressed chunks are not supported";
		return false;
	}

	const int windowBits = compression == 1 ? 15 + 16 : 15;

	z_stream stream{};
	if (inflateInit2(&stream, windowBits) != Z_OK) {
		error = "zlib initialization failed";
		return false;
	}

	stream.next_in = const_cast<Bytef*>(input);
	stream.avail_in = static_cast<uInt>(inputSize);

	constexpr size_t kMaxChunkBytes = 64 * 1024 * 1024;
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

struct RegionHeader {
	std::array<uint32_t, 1024> locations{};
	std::array<uint32_t, 1024> timestamps{};
};

bool loadHeader(const std::filesystem::path& path, std::ifstream& file,
                uint64_t& fileSize, RegionHeader& header, bool& exists, std::string& error)
{
	std::error_code ec;
	exists = std::filesystem::exists(path, ec);

	file.open(path, std::ios::binary | std::ios::in);
	if (!file) {
		if (exists)
			error = "failed to open region file " + path.string();
		return false;
	}

	file.seekg(0, std::ios::end);
	const std::streamoff end = file.tellg();
	fileSize = end > 0 ? static_cast<uint64_t>(end) : 0;
	if (fileSize == 0) {
		file.close();
		return true; // empty file: no chunks
	}

	if (fileSize < kSectorSize * 2) {
		file.close();
		error = "region file is shorter than its 8 KiB header: " + path.string();
		return false;
	}

	std::array<uint8_t, kSectorSize * 2> bytes{};
	file.seekg(0, std::ios::beg);
	if (!readFully(file, reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
		file.close();
		error = "region file is shorter than its 8 KiB header: " + path.string();
		return false;
	}

	for (size_t i = 0; i < 1024; ++i) {
		header.locations[i] = readBe32(bytes.data() + i * 4);
		header.timestamps[i] = readBe32(bytes.data() + kSectorSize + i * 4);
	}
	return true;
}

size_t chunkIndex(int localX, int localZ)
{
	return static_cast<size_t>(localZ) * 32 + static_cast<size_t>(localX);
}

} // namespace

std::string regionFileName(int regionX, int regionZ)
{
	return "r." + std::to_string(regionX) + "." + std::to_string(regionZ) + ".mca";
}

bool parseRegionFileName(const std::string& fileName, int& regionX, int& regionZ)
{
	int x = 0, z = 0;
	char dot1 = 0, dot2 = 0;
	// Expected: "r.X.Z.mca"
	if (std::sscanf(fileName.c_str(), "r.%d.%d.mca%c%c", &x, &z, &dot1, &dot2) == 2) {
		regionX = x;
		regionZ = z;
		return true;
	}
	return false;
}

bool listRegionChunks(const std::filesystem::path& regionFile,
                      std::vector<ChunkPos>& out, std::string& error)
{
	out.clear();
	std::vector<ChunkEntry> entries;
	if (!listRegionChunkEntries(regionFile, entries, error))
		return false;

	int regionX = 0, regionZ = 0;
	if (!parseRegionFileName(regionFile.filename().string(), regionX, regionZ)) {
		error = "not a region file: " + regionFile.string();
		return false;
	}

	out.reserve(entries.size());
	for (const ChunkEntry& entry : entries)
		out.push_back({regionX * 32 + entry.localX, regionZ * 32 + entry.localZ});
	return true;
}

bool listRegionChunkEntries(const std::filesystem::path& regionFile,
                            std::vector<ChunkEntry>& out, std::string& error)
{
	out.clear();

	std::error_code ec;
	if (!std::filesystem::exists(regionFile, ec))
		return true;

	int regionX = 0, regionZ = 0;
	if (!parseRegionFileName(regionFile.filename().string(), regionX, regionZ)) {
		error = "not a region file: " + regionFile.string();
		return false;
	}

	std::ifstream file;
	uint64_t fileSize = 0;
	RegionHeader header;
	bool exists = false;
	if (!loadHeader(regionFile, file, fileSize, header, exists, error))
		return false;
	if (!file.is_open())
		return true; // empty file: no chunks

	for (int localZ = 0; localZ < 32; ++localZ) {
		for (int localX = 0; localX < 32; ++localX) {
			const uint32_t location = header.locations[chunkIndex(localX, localZ)];
			if (location == 0)
				continue;
			out.push_back({localX, localZ, header.timestamps[chunkIndex(localX, localZ)],
			               location});
		}
	}
	return true;
}

bool readChunk(const std::filesystem::path& regionFile, int localX, int localZ,
               std::vector<uint8_t>& outNbt, std::string& error)
{
	outNbt.clear();

	std::ifstream file;
	uint64_t fileSize = 0;
	RegionHeader header;
	bool exists = false;
	if (!loadHeader(regionFile, file, fileSize, header, exists, error))
		return false;
	if (!file.is_open())
		return true; // missing file: chunk is air

	const uint32_t location = header.locations[chunkIndex(localX, localZ)];
	const uint64_t offset = uint64_t(location >> 8) * kSectorSize;
	const uint32_t sectorCount = location & 0xFF;
	if (offset == 0 || sectorCount == 0)
		return true; // chunk not generated

	if (offset < 2 * kSectorSize) {
		error = "chunk offset points into the region header: " + regionFile.string();
		return false;
	}
	if (offset + 5 > fileSize) {
		error = "chunk offset is outside region file " + regionFile.string();
		return false;
	}

	std::array<uint8_t, 5> chunkHeader{};
	file.clear();
	file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
	if (!readFully(file, reinterpret_cast<char*>(chunkHeader.data()), chunkHeader.size())) {
		error = "failed to read chunk header in " + regionFile.string();
		return false;
	}

	const uint32_t length = readBe32(chunkHeader.data());
	const uint8_t compression = chunkHeader[4];
	if (length < 1) {
		error = "invalid chunk length in " + regionFile.string();
		return false;
	}

	const uint32_t compressedSize = length - 1;
	const uint64_t sectorBytes = uint64_t(sectorCount) * kSectorSize;
	if (uint64_t(compressedSize) + 4 > sectorBytes || offset + 5 + compressedSize > fileSize) {
		error = "chunk exceeds its allocated sectors in " + regionFile.string();
		return false;
	}

	std::vector<uint8_t> compressed(compressedSize);
	if (!readFully(file, reinterpret_cast<char*>(compressed.data()), compressedSize)) {
		error = "failed to read chunk data in " + regionFile.string();
		return false;
	}

	if (compression & 0x80) {
		error = "external .mcc chunks are not supported";
		return false;
	}
	if (compression != 1 && compression != 2 && compression != 3 && compression != 4) {
		error = "unknown chunk compression type " + std::to_string(compression);
		return false;
	}

	return inflateChunk(compression, compressed.data(), compressed.size(), outNbt, error);
}

bool zlibCompress(const uint8_t* input, size_t inputSize,
                  std::vector<uint8_t>& out, std::string& error)
{
	uLongf bound = compressBound(static_cast<uLong>(inputSize));
	out.resize(bound);
	if (compress2(out.data(), &bound, input, static_cast<uLong>(inputSize), Z_DEFAULT_COMPRESSION) != Z_OK) {
		error = "zlib compression failed";
		return false;
	}
	out.resize(bound);
	return true;
}

bool writeChunk(const std::filesystem::path& regionFile, int localX, int localZ,
                const std::vector<uint8_t>& nbt, std::string& error)
{
	if (localX < 0 || localX > 31 || localZ < 0 || localZ > 31) {
		error = "chunk coordinates out of region: " + std::to_string(localX) + "," + std::to_string(localZ);
		return false;
	}

	std::error_code ec;

	std::fstream file(regionFile, std::ios::binary | std::ios::in | std::ios::out);
	if (!file) {
		// Create a fresh region file with an 8 KiB header.
		file.open(regionFile, std::ios::binary | std::ios::out);
		if (!file) {
			error = "failed to create region file " + regionFile.string();
			return false;
		}
		std::array<uint8_t, kSectorSize * 2> header{};
		file.write(reinterpret_cast<const char*>(header.data()), header.size());
		file.flush();
		file.close();
		file.open(regionFile, std::ios::binary | std::ios::in | std::ios::out);
		if (!file) {
			error = "failed to reopen region file " + regionFile.string();
			return false;
		}
	}

	RegionHeader header;
	{
		std::array<uint8_t, kSectorSize * 2> bytes{};
		file.seekg(0, std::ios::beg);
		if (!readFully(file, reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
			error = "region file is shorter than its 8 KiB header: " + regionFile.string();
			return false;
		}
		for (size_t i = 0; i < 1024; ++i) {
			header.locations[i] = readBe32(bytes.data() + i * 4);
			header.timestamps[i] = readBe32(bytes.data() + kSectorSize + i * 4);
		}
	}

	file.seekg(0, std::ios::end);
	uint64_t fileSize = static_cast<uint64_t>(file.tellg());

	const size_t index = chunkIndex(localX, localZ);

	// Deletion: clear the location entry so the chunk disappears.
	if (nbt.empty()) {
		header.locations[index] = 0;
		header.timestamps[index] = 0;
		std::array<uint8_t, kSectorSize * 2> bytes{};
		for (size_t i = 0; i < 1024; ++i) {
			putBe32(bytes.data() + i * 4, header.locations[i]);
			putBe32(bytes.data() + kSectorSize + i * 4, header.timestamps[i]);
		}
		file.seekp(0, std::ios::beg);
		file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		file.flush();
		return static_cast<bool>(file);
	}

	std::vector<uint8_t> compressed;
	if (!zlibCompress(nbt.data(), nbt.size(), compressed, error))
		return false;

	const uint32_t length = static_cast<uint32_t>(compressed.size()) + 1;
	const uint64_t total = 4 + static_cast<uint64_t>(length);
	const uint32_t sectors = static_cast<uint32_t>((total + kSectorSize - 1) / kSectorSize);

	const uint32_t existing = header.locations[index];
	const uint64_t existingOffset = uint64_t(existing >> 8) * kSectorSize;
	const uint32_t existingSectors = existing & 0xFF;

	uint64_t offset = 0;
	if (existing != 0 && existingSectors >= sectors &&
	    existingOffset + sectors * kSectorSize <= fileSize) {
		offset = existingOffset; // overwrite in place
	} else {
		// Append at the end, aligned to a sector boundary.
		offset = ((fileSize + kSectorSize - 1) / kSectorSize) * kSectorSize;
	}

	std::vector<uint8_t> payload(total, 0);
	putBe32(payload.data(), length);
	payload[4] = 2; // zlib
	std::copy(compressed.begin(), compressed.end(), payload.begin() + 5);

	file.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
	file.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
	file.flush();

	// Recompute the end in case we appended.
	file.seekp(0, std::ios::end);
	fileSize = static_cast<uint64_t>(file.tellp());

	// Zero-pad the remaining allocated sectors when overwriting in place so
	// stale bytes never leak past the declared length.
	if (existing != 0 && existingSectors > sectors && existingOffset == offset) {
		const uint64_t padStart = offset + total;
		const uint64_t padEnd = std::min<uint64_t>(existingOffset + uint64_t(existingSectors) * kSectorSize, fileSize);
		if (padStart < padEnd) {
			std::vector<char> zeros(static_cast<size_t>(padEnd - padStart), 0);
			file.seekp(static_cast<std::streamoff>(padStart), std::ios::beg);
			file.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
			file.flush();
		}
	}

	header.locations[index] = uint32_t((offset / kSectorSize) << 8) | sectors;
	header.timestamps[index] = static_cast<uint32_t>(std::time(nullptr));

	std::array<uint8_t, kSectorSize * 2> bytes{};
	for (size_t i = 0; i < 1024; ++i) {
		putBe32(bytes.data() + i * 4, header.locations[i]);
		putBe32(bytes.data() + kSectorSize + i * 4, header.timestamps[i]);
	}
	file.seekp(0, std::ios::beg);
	file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
	file.flush();

	return static_cast<bool>(file);
}

bool rewriteRegionFile(const std::filesystem::path& regionFile,
                       const std::map<int, std::map<int, std::vector<uint8_t>>>& chunks,
                       std::string& error)
{
	std::error_code ec;
	if (chunks.empty()) {
		std::filesystem::remove(regionFile, ec);
		return true;
	}

	std::vector<uint8_t> file(kSectorSize * 2, 0);
	uint32_t sector = 2;
	const uint32_t now = static_cast<uint32_t>(std::time(nullptr));

	for (const auto& [localZ, row] : chunks) {
		for (const auto& [localX, nbt] : row) {
			std::vector<uint8_t> compressed;
			if (!zlibCompress(nbt.data(), nbt.size(), compressed, error))
				return false;

			const uint32_t length = static_cast<uint32_t>(compressed.size()) + 1;
			const uint64_t total = 4 + static_cast<uint64_t>(length);
			const uint32_t sectors = static_cast<uint32_t>((total + kSectorSize - 1) / kSectorSize);

			const size_t end = (size_t(sector) + sectors) * kSectorSize;
			if (file.size() < end)
				file.resize(end, 0);

			putBe32(file.data() + chunkIndex(localX, localZ) * 4, (sector << 8) | sectors);
			putBe32(file.data() + kSectorSize + chunkIndex(localX, localZ) * 4, now);

			uint8_t* dest = file.data() + size_t(sector) * kSectorSize;
			putBe32(dest, length);
			dest[4] = 2;
			std::copy(compressed.begin(), compressed.end(), dest + 5);
			sector += sectors;
		}
	}

	std::ofstream out(regionFile, std::ios::binary | std::ios::trunc);
	if (!out) {
		error = "failed to create region file " + regionFile.string();
		return false;
	}
	out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
	out.flush();
	return static_cast<bool>(out);
}

bool discoverDimensions(const std::filesystem::path& root,
                        std::vector<Dimension>& out, std::string& error)
{
	out.clear();
	std::error_code ec;

	auto isDir = [&ec](const std::filesystem::path& p) {
		return std::filesystem::is_directory(p, ec);
	};

	// A bare region folder.
	if (isDir(root) && root.filename() == "region") {
		out.push_back({"minecraft:overworld", root});
		return true;
	}

	// A single .mca file.
	if (std::filesystem::is_regular_file(root, ec) && root.extension() == ".mca") {
		out.push_back({"minecraft:overworld", root.parent_path()});
		return true;
	}

	// A dimension folder such as saves/dimensions/minecraft/overworld.
	const std::filesystem::path directRegion = root / "region";
	if (isDir(directRegion)) {
		std::string name = "minecraft:overworld";
		// Derive the dimension name from the folder structure when possible.
		const std::filesystem::path dim = root.filename();
		const std::filesystem::path ns = root.parent_path().filename();
		if (ns == "minecraft" && root.parent_path().parent_path().filename() == "dimensions")
			name = ns.string() + ":" + dim.string();
		out.push_back({name, directRegion});
		return true;
	}

	// A world root with a dimensions/ folder (modern layout).
	const std::filesystem::path dimensions = root / "dimensions";
	if (isDir(dimensions)) {
		for (const auto& nsEntry : std::filesystem::directory_iterator(dimensions, ec)) {
			if (!isDir(nsEntry.path()))
				continue;
			for (const auto& dimEntry : std::filesystem::directory_iterator(nsEntry.path(), ec)) {
				if (!isDir(dimEntry.path()))
					continue;
				const std::filesystem::path region = dimEntry.path() / "region";
				if (isDir(region))
					out.push_back({nsEntry.path().filename().string() + ":" +
					                   dimEntry.path().filename().string(),
					               region});
			}
		}
		if (!out.empty())
			return true;
	}

	error = "could not find a region folder under " + root.string();
	return false;
}

bool listWorldChunks(const std::filesystem::path& root,
                     std::vector<WorldChunk>& out, std::string& error)
{
	out.clear();
	std::vector<Dimension> dimensions;
	if (!discoverDimensions(root, dimensions, error))
		return false;

	std::error_code ec;
	for (const Dimension& dim : dimensions) {
		for (const auto& entry : std::filesystem::directory_iterator(dim.regionDir, ec)) {
			if (!entry.is_regular_file(ec))
				continue;
			const std::string name = entry.path().filename().string();
			int regionX = 0, regionZ = 0;
			if (!parseRegionFileName(name, regionX, regionZ))
				continue;

			std::vector<ChunkPos> chunks;
			std::string chunkError;
			if (!listRegionChunks(entry.path(), chunks, chunkError)) {
				error = chunkError;
				return false;
			}
			for (const ChunkPos& pos : chunks)
				out.push_back({dim.name, pos.x, pos.z});
		}
	}
	return true;
}

} // namespace mcvc
