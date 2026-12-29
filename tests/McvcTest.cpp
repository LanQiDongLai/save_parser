#include "core/nbt.h"
#include "core/region_io.h"
#include "core/repo.h"
#include "core/store.h"
#include "mapviewer/SurfaceRenderer.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <sstream>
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
		       ("mcvc_test_" + std::to_string(stamp));
		std::filesystem::create_directories(path);
	}

	~TempDirectory()
	{
		std::error_code error;
		std::filesystem::remove_all(path, error);
	}

	std::filesystem::path path;
};

// --- Minimal NBT writer for the block-decoder test ---------------------------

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
	writer.u8(10); // root compound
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

// --- Tests -------------------------------------------------------------------

void testSha256()
{
	check(mcvc::sha256Hex("") ==
	          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
	      "sha256 of empty string");
	check(mcvc::sha256Hex("abc") ==
	          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
	      "sha256 of \"abc\"");
}

void testObjectStore(const std::filesystem::path& root)
{
	mcvc::ObjectStore store;
	store.dir = root / "objects";

	std::string error;
	const std::vector<uint8_t> data = {1, 2, 3, 4, 5};
	const std::string hash = store.writeBlob(data, error);
	check(!hash.empty() && error.empty(), "write blob");
	check(hash == store.blobHash(data), "blob hash is content-addressed");

	std::vector<uint8_t> read;
	check(store.readBlob(hash, read, error) && read == data, "read blob roundtrip");
	check(store.hasObject(hash), "hasObject");

	// Tree roundtrip.
	std::map<std::string, std::string> tree{{"minecraft:overworld/0/0", hash},
	                                        {"minecraft:overworld/-1/3", hash}};
	const std::string treeHash = store.writeTree(tree, error);
	std::map<std::string, std::string> treeRead;
	check(store.readTree(treeHash, treeRead, error) && treeRead == tree, "tree roundtrip");

	// Commit roundtrip.
	mcvc::Commit commit;
	commit.tree = treeHash;
	commit.parents.push_back(std::string(64, '0'));
	commit.authorName = "tester";
	commit.authorEmail = "t@example.com";
	commit.timestamp = 1700000000;
	commit.message = "hello world\n";
	const std::string commitHash = store.writeCommit(commit, error);
	mcvc::Commit commitRead;
	check(store.readCommit(commitHash, commitRead, error), "commit roundtrip");
	check(commitRead.tree == commit.tree && commitRead.authorName == "tester" &&
	          commitRead.message == "hello world\n" && commitRead.parents.size() == 1,
	      "commit fields preserved");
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

	// Overwrite in place, then delete.
	check(mcvc::writeChunk(regionFile, 0, 0, {'X'}, error), "overwrite chunk A");
	check(mcvc::readChunk(regionFile, 0, 0, read, error) && read == std::vector<uint8_t>{'X'},
	      "overwritten chunk readback");
	check(mcvc::writeChunk(regionFile, 0, 0, {}, error), "delete chunk A");
	check(mcvc::readChunk(regionFile, 0, 0, read, error) && read.empty(), "deleted chunk readback");

	// Full rewrite.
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

void testBlockDiff()
{
	std::vector<uint16_t> old(4096, 0);
	old[0] = 1; // stone at (0, 0, 0)
	std::vector<uint16_t> now(4096, 0);
	now[1] = 1; // stone at (1, 0, 0)

	const std::vector<uint8_t> oldNbt =
	    makeSimpleChunk({"minecraft:air", "minecraft:stone"}, old, 4);
	const std::vector<uint8_t> newNbt =
	    makeSimpleChunk({"minecraft:air", "minecraft:stone"}, now, 4);

	mcvc::ChunkBlockDiff diff;
	std::string error;
	check(mcvc::diffChunkBlocks(oldNbt, newNbt, diff, error), "block diff runs");
	check(diff.changes.size() == 2, "block diff detects two changes");

	bool foundStoneToAir = false;
	bool foundAirToStone = false;
	for (const mcvc::BlockChange& change : diff.changes) {
		if (change.x == 0 && change.y == 0 && change.z == 0 &&
		    change.oldState == "minecraft:stone" && change.newState == "minecraft:air")
			foundStoneToAir = true;
		if (change.x == 1 && change.y == 0 && change.z == 0 &&
		    change.oldState == "minecraft:air" && change.newState == "minecraft:stone")
			foundAirToStone = true;
	}
	check(foundStoneToAir && foundAirToStone, "block diff reports correct positions");
}

void testCompoundPalette()
{
	// 真实 Minecraft 的 palette：无属性方块以 {"": "minecraft:stone"} 存储。
	NbtWriter writer;
	writer.u8(10); // root compound
	writer.str("");
	writer.intTag("DataVersion", 5023);
	writer.listHeader("sections", 10, 1);
	writer.byteTag("Y", 0);
	writer.tag(10, "block_states");
	std::vector<uint16_t> indices(4096, 0);
	indices[0] = 1; // (0,0,0) -> stone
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

void testSurfaceRenderer()
{
	NbtWriter writer;
	writer.u8(10); // root compound
	writer.str("");
	writer.intTag("DataVersion", 5023);
	writer.listHeader("sections", 10, 2);

	// Section Y=0: stone at column 0.
	{
		writer.byteTag("Y", 0);
		writer.tag(10, "block_states");
		std::vector<uint16_t> indices(4096, 0);
		indices[0] = 1;
		writer.longArrayTag("data", packIndices(indices, 4));
		writer.listHeader("palette", 8, 2);
		writer.str("minecraft:air");
		writer.str("minecraft:stone");
		writer.end(); // block_states
		writer.end(); // section
	}
	// Section Y=1: water at column 0 (should win as the topmost block).
	{
		writer.byteTag("Y", 1);
		writer.tag(10, "block_states");
		std::vector<uint16_t> indices(4096, 0);
		indices[0] = 1;
		writer.longArrayTag("data", packIndices(indices, 4));
		writer.listHeader("palette", 8, 2);
		writer.str("minecraft:air");
		writer.str("minecraft:water");
		writer.end(); // block_states
		writer.end(); // section
	}
	writer.end(); // root

	mcvc::ChunkBlocks blocks;
	std::string error;
	check(mcvc::decodeChunkBlocks(writer.data.data(), writer.data.size(), blocks, error),
	      "surface: decode");

	const uint32_t voidColor = 0x001A1E26u;
	const mcvc::ChunkSurface surface = mcvc::computeChunkSurface(blocks, voidColor);

	check(surface.names[0] == "minecraft:water", "surface: topmost block is water");
	check(surface.heights[0] == 16, "surface: water height is 16");
	check(surface.colors[0] == mcvc::surfaceColor("minecraft:water"), "surface: water color");
	check(surface.names[1] == "minecraft:air" && surface.colors[1] == voidColor,
	      "surface: empty column stays void");
	check(mcvc::surfaceColor("minecraft:grass_block") == 0xFF7BB04Au,
	      "surface: known block color");
}

void testEndToEnd(const std::filesystem::path& root)
{
	const std::filesystem::path world = root / "world";
	std::filesystem::create_directories(world / "region");
	const std::filesystem::path regionFile = world / "region" / "r.0.0.mca";

	std::string error;
	const std::vector<uint8_t> chunkA = {'A', 'B', 'C'};
	const std::vector<uint8_t> chunkB = {'D', 'E', 'F'};
	const std::vector<uint8_t> chunkB2 = {'D', 'E', 'G'};

	check(mcvc::writeChunk(regionFile, 0, 0, chunkA, error), "e2e: write A");
	check(mcvc::writeChunk(regionFile, 1, 0, chunkB, error), "e2e: write B");

	check(mcvc::initRepository(world, error), "e2e: init");
	mcvc::Repository repo;
	check(mcvc::openRepository(world, repo, error), "e2e: open");

	std::ostringstream out;
	check(mcvc::cmdAdd(repo, {}, false, out) == 0, "e2e: add all");
	check(mcvc::cmdCommit(repo, "first", out) == 0, "e2e: first commit");
	const std::string firstCommit = mcvc::headCommit(repo);
	check(!firstCommit.empty(), "e2e: HEAD resolved");

	mcvc::Status status = mcvc::computeStatus(repo, false, error);
	check(error.empty() && mcvc::isClean(status), "e2e: clean after commit");

	// Modify one chunk; the two-level cache must still detect it.
	check(mcvc::writeChunk(regionFile, 1, 0, chunkB2, error), "e2e: modify B");
	status = mcvc::computeStatus(repo, false, error);
	check(error.empty() && status.unstaged.size() == 1 &&
	          status.unstaged[0].key == "minecraft:overworld/1/0" &&
	          status.unstaged[0].kind == mcvc::ChangeKind::Modified,
	      "e2e: modified chunk detected");

	check(mcvc::cmdAdd(repo, {}, false, out) == 0, "e2e: add modified");
	check(mcvc::cmdCommit(repo, "second", out) == 0, "e2e: second commit");

	std::ostringstream log;
	check(mcvc::cmdLog(repo, true, log) == 0, "e2e: log");
	check(log.str().find("first") != std::string::npos &&
	          log.str().find("second") != std::string::npos,
	      "e2e: log lists both commits");

	// Roll the world back to the first commit.
	check(mcvc::cmdCheckout(repo, firstCommit, "", false, out) == 0, "e2e: checkout first");
	std::vector<uint8_t> got;
	check(mcvc::readChunk(regionFile, 1, 0, got, error) && got == chunkB,
	      "e2e: chunk restored to first commit");

	// Branches.
	check(mcvc::cmdBranch(repo, {"dev"}, out) == 0, "e2e: create branch dev");
	const std::vector<std::string> branches = mcvc::listBranches(repo);
	bool hasDev = false, hasMain = false;
	for (const std::string& branch : branches) {
		hasDev = hasDev || branch == "dev";
		hasMain = hasMain || branch == "main";
	}
	check(hasDev && hasMain, "e2e: branches listed");
}

} // namespace

int main()
{
	TempDirectory temp;

	testSha256();
	testObjectStore(temp.path / "store");
	testRegionIo(temp.path / "regionio");
	testBlockDecoder();
	testBlockDiff();
	testCompoundPalette();
	testSurfaceRenderer();
	testEndToEnd(temp.path / "e2e");

	if (failures == 0)
		std::printf("all mcvc core tests passed\n");
	return failures == 0 ? 0 : 1;
}
