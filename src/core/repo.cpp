#include "core/repo.h"

#include "core/nbt.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <system_error>

namespace mcvc {

namespace {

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

std::string trim(const std::string& text)
{
	size_t begin = 0;
	while (begin < text.size() && (text[begin] == ' ' || text[begin] == '\n' ||
	                               text[begin] == '\r' || text[begin] == '\t'))
		++begin;
	size_t end = text.size();
	while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\n' ||
	                       text[end - 1] == '\r' || text[end - 1] == '\t'))
		--end;
	return text.substr(begin, end - begin);
}

std::vector<std::string> splitLines(const std::string& text)
{
	std::vector<std::string> lines;
	std::istringstream in(text);
	std::string line;
	while (std::getline(in, line))
		lines.push_back(line);
	return lines;
}

// Derives the region folder for a dimension from its name, preferring the
// modern dimensions/<ns>/<dim>/region layout.
std::filesystem::path dimensionRegionDir(const std::filesystem::path& root,
                                         const std::string& dimension)
{
	std::string ns = "minecraft";
	std::string name = dimension;
	if (const auto colon = dimension.find(':'); colon != std::string::npos) {
		ns = dimension.substr(0, colon);
		name = dimension.substr(colon + 1);
	}

	if (dimension == "minecraft:overworld") {
		std::error_code ec;
		const std::filesystem::path modern = root / "dimensions" / "minecraft" / "overworld" / "region";
		if (std::filesystem::is_directory(modern, ec))
			return modern;
		return root / "region";
	}
	return root / "dimensions" / ns / name / "region";
}

// Maps a dimension name to its actual region folder, consulting the on-disk
// layout first and falling back to the conventional path.
bool regionDirFor(const Repository& repo, const std::string& dimension,
                  std::filesystem::path& out)
{
	std::vector<Dimension> dimensions;
	std::string error;
	if (discoverDimensions(repo.root, dimensions, error)) {
		for (const Dimension& dim : dimensions) {
			if (dim.name == dimension) {
				out = dim.regionDir;
				return true;
			}
		}
	}
	out = dimensionRegionDir(repo.root, dimension);
	return true;
}

bool readWorkingChunk(const Repository& repo, const std::string& dimension,
                      int x, int z, std::vector<uint8_t>& nbt, std::string& error)
{
	std::filesystem::path regionDir;
	if (!regionDirFor(repo, dimension, regionDir))
		return false;

	const int regionX = floorDiv(x, 32);
	const int regionZ = floorDiv(z, 32);
	const std::filesystem::path regionFile = regionDir / regionFileName(regionX, regionZ);
	return readChunk(regionFile, floorMod(x, 32), floorMod(z, 32), nbt, error);
}

struct RegionKey {
	int x = 0;
	int z = 0;
	bool operator<(const RegionKey& other) const
	{
		return x != other.x ? x < other.x : z < other.z;
	}
};

} // namespace

// ---------------------------------------------------------------------------
// Repository lifecycle
// ---------------------------------------------------------------------------

bool initRepository(const std::filesystem::path& worldRoot, std::string& error)
{
	std::error_code ec;
	std::filesystem::path root = std::filesystem::absolute(worldRoot, ec);
	if (ec)
		root = std::filesystem::absolute(worldRoot);
	root = root.lexically_normal();

	const std::filesystem::path dotMcvc = root / ".mcvc";
	if (std::filesystem::exists(dotMcvc, ec)) {
		error = "already a mcvc repository: " + root.string();
		return false;
	}

	std::vector<Dimension> dimensions;
	if (!discoverDimensions(root, dimensions, error))
		return false;

	std::filesystem::create_directories(dotMcvc / "objects", ec);
	std::filesystem::create_directories(dotMcvc / "refs" / "heads", ec);
	if (ec) {
		error = "failed to create repository directories: " + ec.message();
		return false;
	}

	std::ofstream head(dotMcvc / "HEAD", std::ios::trunc);
	head << "ref: refs/heads/main\n";
	head.flush();
	if (!head) {
		error = "failed to write HEAD";
		return false;
	}

	std::ofstream index(dotMcvc / "index", std::ios::trunc);
	index.flush();
	return true;
}

bool openRepository(const std::filesystem::path& start, Repository& repo,
                    std::string& error)
{
	std::error_code ec;
	std::filesystem::path dir = std::filesystem::absolute(start, ec);
	if (ec)
		dir = std::filesystem::absolute(start);

	for (;;) {
		const std::filesystem::path candidate = dir / ".mcvc";
		if (std::filesystem::is_directory(candidate, ec)) {
			repo.root = dir.lexically_normal();
			repo.dotMcvc = candidate;
			repo.store.dir = candidate / "objects";
			repo.wtree.path = candidate / "wtree-cache";
			return true;
		}
		const std::filesystem::path parent = dir.parent_path();
		if (parent == dir)
			break;
		dir = parent;
	}

	error = "not a mcvc repository (or any parent up to the filesystem root)";
	return false;
}

// ---------------------------------------------------------------------------
// Chunk keys
// ---------------------------------------------------------------------------

std::string makeChunkKey(std::string_view dimension, int x, int z)
{
	return std::string(dimension) + "/" + std::to_string(x) + "/" + std::to_string(z);
}

bool parseChunkKey(std::string_view key, std::string& dimension, int& x, int& z)
{
	const size_t first = key.find('/');
	if (first == std::string_view::npos)
		return false;
	const size_t second = key.find('/', first + 1);
	if (second == std::string_view::npos)
		return false;

	try {
		dimension = std::string(key.substr(0, first));
		x = std::stoi(std::string(key.substr(first + 1, second - first - 1)));
		z = std::stoi(std::string(key.substr(second + 1)));
	} catch (...) {
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// Refs
// ---------------------------------------------------------------------------

std::string readRefFile(const std::filesystem::path& refFile)
{
	std::ifstream in(refFile);
	if (!in)
		return {};
	std::string value;
	std::getline(in, value);
	return trim(value);
}

bool writeRefFile(const std::filesystem::path& refFile, const std::string& hash)
{
	std::error_code ec;
	std::filesystem::create_directories(refFile.parent_path(), ec);
	std::ofstream out(refFile, std::ios::trunc);
	if (!out)
		return false;
	out << hash << '\n';
	out.flush();
	return static_cast<bool>(out);
}

std::string headRefName(const Repository& repo)
{
	return readRefFile(repo.dotMcvc / "HEAD");
}

bool writeHeadRef(const Repository& repo, const std::string& refName)
{
	std::ofstream out(repo.dotMcvc / "HEAD", std::ios::trunc);
	if (!out)
		return false;
	out << "ref: " << refName << '\n';
	out.flush();
	return static_cast<bool>(out);
}

std::string currentBranch(const Repository& repo)
{
	std::string ref = headRefName(repo);
	constexpr std::string_view symbolic = "ref: ";
	if (ref.rfind(symbolic, 0) == 0)
		ref = ref.substr(symbolic.size());
	constexpr std::string_view prefix = "refs/heads/";
	if (ref.rfind(prefix, 0) == 0)
		return ref.substr(prefix.size());
	return {};
}

std::string headCommit(const Repository& repo)
{
	const std::string ref = headRefName(repo);
	if (ref.empty())
		return {};
	if (ref.rfind("ref: ", 0) == 0)
		return readRefFile(repo.dotMcvc / ref.substr(5));
	return ref; // detached HEAD
}

bool updateBranchRef(const Repository& repo, const std::string& branch,
                     const std::string& commit)
{
	return writeRefFile(repo.dotMcvc / "refs" / "heads" / branch, commit);
}

std::vector<std::string> listBranches(const Repository& repo)
{
	std::vector<std::string> branches;
	std::error_code ec;
	const std::filesystem::path heads = repo.dotMcvc / "refs" / "heads";
	for (const auto& entry : std::filesystem::directory_iterator(heads, ec))
		branches.push_back(entry.path().filename().string());
	std::sort(branches.begin(), branches.end());
	return branches;
}

// ---------------------------------------------------------------------------
// Index
// ---------------------------------------------------------------------------

std::map<std::string, std::string> readIndex(const Repository& repo)
{
	std::map<std::string, std::string> index;
	std::ifstream in(repo.dotMcvc / "index");
	std::string line;
	while (std::getline(in, line)) {
		const size_t space = line.find(' ');
		if (space == std::string::npos)
			continue;
		index[line.substr(space + 1)] = line.substr(0, space);
	}
	return index;
}

bool writeIndex(const Repository& repo, const std::map<std::string, std::string>& index)
{
	std::ofstream out(repo.dotMcvc / "index", std::ios::trunc);
	if (!out)
		return false;
	for (const auto& [key, hash] : index)
		out << hash << ' ' << key << '\n';
	out.flush();
	return static_cast<bool>(out);
}

// ---------------------------------------------------------------------------
// Objects
// ---------------------------------------------------------------------------

bool treeOfCommit(const Repository& repo, const std::string& commit,
                  std::map<std::string, std::string>& tree, std::string& error)
{
	Commit c;
	if (!repo.store.readCommit(commit, c, error))
		return false;
	return repo.store.readTree(c.tree, tree, error);
}

bool resolveRevision(const Repository& repo, const std::string& rev,
                     std::string& commitOut)
{
	if (rev == "HEAD") {
		commitOut = headCommit(repo);
		return !commitOut.empty();
	}

	// Branch name?
	const std::filesystem::path branchRef = repo.dotMcvc / "refs" / "heads" / rev;
	if (std::filesystem::exists(branchRef)) {
		commitOut = readRefFile(branchRef);
		return !commitOut.empty();
	}

	// Object id (full or unique prefix).
	const bool allHex = !rev.empty() &&
	                    std::all_of(rev.begin(), rev.end(), [](unsigned char c) {
		                    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
		                           (c >= 'A' && c <= 'F');
	                    });
	if (allHex && rev.size() >= 4) {
		std::string lower;
		lower.reserve(rev.size());
		for (char c : rev)
			lower.push_back(c >= 'A' && c <= 'F' ? char(c - 'A' + 'a') : c);

		if (lower.size() == 64) {
			if (repo.store.hasObject(lower)) {
				commitOut = lower;
				return true;
			}
			return false;
		}

		std::vector<std::string> matches;
		std::error_code ec;
		for (const auto& subdir : std::filesystem::directory_iterator(repo.store.dir, ec)) {
			if (!subdir.is_directory(ec))
				continue;
			for (const auto& object : std::filesystem::directory_iterator(subdir.path(), ec)) {
				if (!object.is_regular_file(ec))
					continue;
				const std::string full = subdir.path().filename().string() +
				                         object.path().filename().string();
				if (full.rfind(lower, 0) == 0)
					matches.push_back(full);
			}
		}
		if (matches.size() == 1) {
			commitOut = matches.front();
			return true;
		}
		return false;
	}

	return false;
}

// ---------------------------------------------------------------------------
// Working tree snapshot (two-level cache)
// ---------------------------------------------------------------------------

bool snapshotWorking(Repository& repo, bool refresh,
                     std::vector<WorkingEntry>& out, std::string& error)
{
	out.clear();

	if (refresh)
		repo.wtree.clear();
	else if (!repo.wtree.load(error))
		return false;

	std::vector<Dimension> dimensions;
	if (!discoverDimensions(repo.root, dimensions, error))
		return false;

	std::set<std::string> seenFiles;

	for (const Dimension& dim : dimensions) {
		std::error_code ec;
		for (const auto& entry : std::filesystem::directory_iterator(dim.regionDir, ec)) {
			if (ec || !entry.is_regular_file(ec))
				continue;

			int regionX = 0, regionZ = 0;
			if (!parseRegionFileName(entry.path().filename().string(), regionX, regionZ))
				continue;

			const std::filesystem::path rel = std::filesystem::relative(entry.path(), repo.root, ec);
			const std::string relPath = ec ? entry.path().filename().string() : rel.generic_string();
			seenFiles.insert(relPath);

			// Level 1: file-level check (size + modification time).
			uintmax_t size = 0;
			int64_t mtimeNs = 0;
			size = std::filesystem::file_size(entry.path(), ec);
			ec.clear();
			const auto mtime = std::filesystem::last_write_time(entry.path(), ec);
			if (!ec)
				mtimeNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
				              mtime.time_since_epoch())
				              .count();

			WorkingTreeCache::FileInfo cachedFile;
			bool fileUnchanged = false;
			if (repo.wtree.fileInfo(relPath, cachedFile) &&
			    cachedFile.size == size && cachedFile.mtimeNs == mtimeNs) {
				fileUnchanged = true;
			}

			if (fileUnchanged) {
				// Reuse every cached chunk of this file without opening it.
				for (const auto& chunk : repo.wtree.chunkInfos(relPath)) {
					WorkingEntry entry;
					entry.key = chunk.key;
					entry.hash = chunk.hash;
					if (parseChunkKey(entry.key, entry.dimension, entry.x, entry.z))
						out.push_back(std::move(entry));
				}
				continue;
			}

			// Level 2: the file changed; compare per-chunk timestamps.
			std::vector<ChunkEntry> entries;
			if (!listRegionChunkEntries(entry.path(), entries, error))
				return false;

			repo.wtree.eraseChunks(relPath);

			for (const ChunkEntry& chunkEntry : entries) {
				const int globalX = regionX * 32 + chunkEntry.localX;
				const int globalZ = regionZ * 32 + chunkEntry.localZ;
				const std::string key = makeChunkKey(dim.name, globalX, globalZ);

				std::string hash;
				WorkingTreeCache::ChunkInfo cachedChunk;
				if (repo.wtree.chunkInfo(relPath, chunkEntry.localX, chunkEntry.localZ,
				                         cachedChunk) &&
				    cachedChunk.timestamp == chunkEntry.timestamp &&
				    cachedChunk.location == chunkEntry.location) {
					hash = cachedChunk.hash;
				} else {
					std::vector<uint8_t> nbt;
					if (!readChunk(entry.path(), chunkEntry.localX, chunkEntry.localZ, nbt, error))
						return false;
					hash = repo.store.writeBlob(nbt, error);
					if (hash.empty())
						return false;
				}

				repo.wtree.setChunkInfo(relPath, {key, chunkEntry.localX, chunkEntry.localZ,
				                                  chunkEntry.timestamp, chunkEntry.location, hash});
				out.push_back({key, dim.name, globalX, globalZ, hash});
			}

			repo.wtree.setFileInfo(relPath, {size, mtimeNs});
		}
	}

	// Drop cache records for region files that no longer exist.
	for (const std::string& file : repo.wtree.files()) {
		if (!seenFiles.count(file))
			repo.wtree.eraseFile(file);
	}

	if (!repo.wtree.save(error))
		return false;

	std::sort(out.begin(), out.end(), [](const WorkingEntry& a, const WorkingEntry& b) {
		return a.key < b.key;
	});
	return true;
}

// ---------------------------------------------------------------------------
// Status
// ---------------------------------------------------------------------------

static void compareTrees(const std::map<std::string, std::string>& oldTree,
                         const std::map<std::string, std::string>& newTree,
                         std::vector<Change>& out)
{
	std::set<std::string> keys;
	for (const auto& [key, hash] : oldTree)
		keys.insert(key);
	for (const auto& [key, hash] : newTree)
		keys.insert(key);

	for (const std::string& key : keys) {
		const auto oldIt = oldTree.find(key);
		const auto newIt = newTree.find(key);
		if (oldIt == oldTree.end())
			out.push_back({key, ChangeKind::Added});
		else if (newIt == newTree.end())
			out.push_back({key, ChangeKind::Deleted});
		else if (oldIt->second != newIt->second)
			out.push_back({key, ChangeKind::Modified});
	}
}

Status computeStatus(Repository& repo, bool refresh, std::string& error)
{
	Status status;

	std::vector<WorkingEntry> work;
	if (!snapshotWorking(repo, refresh, work, error))
		return status;

	std::map<std::string, std::string> headTree;
	const std::string head = headCommit(repo);
	if (!head.empty() && !treeOfCommit(repo, head, headTree, error))
		return status;

	const std::map<std::string, std::string> index = readIndex(repo);

	std::map<std::string, std::string> working;
	for (const WorkingEntry& entry : work)
		working[entry.key] = entry.hash;

	compareTrees(headTree, index, status.staged);
	compareTrees(index, working, status.unstaged);

	for (const auto& [key, hash] : working) {
		if (!headTree.count(key) && !index.count(key))
			status.untracked.push_back(key);
	}
	std::sort(status.untracked.begin(), status.untracked.end());
	return status;
}

bool isClean(const Status& status)
{
	return status.staged.empty() && status.unstaged.empty() && status.untracked.empty();
}

// ---------------------------------------------------------------------------
// Block-level diff
// ---------------------------------------------------------------------------

bool diffChunkBlocks(const std::vector<uint8_t>& oldNbt,
                     const std::vector<uint8_t>& newNbt, ChunkBlockDiff& out,
                     std::string& error)
{
	out.changes.clear();

	ChunkBlocks oldBlocks, newBlocks;
	if (!decodeChunkBlocks(oldNbt.data(), oldNbt.size(), oldBlocks, error))
		return false;
	if (!decodeChunkBlocks(newNbt.data(), newNbt.size(), newBlocks, error))
		return false;

	std::set<int> sectionYs;
	for (const auto& [y, section] : oldBlocks.sections)
		sectionYs.insert(y);
	for (const auto& [y, section] : newBlocks.sections)
		sectionYs.insert(y);

	for (int sectionY : sectionYs) {
		for (int i = 0; i < 4096; ++i) {
			const int localX = i % 16;
			const int localY = i / 256;
			const int localZ = (i / 16) % 16;
			const int worldY = sectionY * 16 + localY;

			const std::string oldState = blockAt(oldBlocks, localX, worldY, localZ);
			const std::string newState = blockAt(newBlocks, localX, worldY, localZ);
			if (oldState != newState)
				out.changes.push_back({localX, worldY, localZ, oldState, newState});
		}
	}
	return true;
}

// ---------------------------------------------------------------------------
// Checkout
// ---------------------------------------------------------------------------

bool applyTree(Repository& repo, const std::map<std::string, std::string>& tree,
               std::string& error)
{
	// dimension -> (regionX, regionZ) -> (localZ -> (localX -> nbt))
	std::map<std::string, std::map<RegionKey, std::map<int, std::map<int, std::vector<uint8_t>>>>> grouped;

	for (const auto& [key, hash] : tree) {
		std::string dimension;
		int x = 0, z = 0;
		if (!parseChunkKey(key, dimension, x, z)) {
			error = "invalid chunk key in tree: " + key;
			return false;
		}

		std::vector<uint8_t> nbt;
		if (!repo.store.readBlob(hash, nbt, error))
			return false;

		const RegionKey regionKey{floorDiv(x, 32), floorDiv(z, 32)};
		grouped[dimension][regionKey][floorMod(z, 32)][floorMod(x, 32)] = std::move(nbt);
	}

	std::vector<Dimension> currentDims;
	discoverDimensions(repo.root, currentDims, error);
	error.clear();

	std::map<std::string, std::filesystem::path> dimDirs;
	for (const Dimension& dim : currentDims)
		dimDirs[dim.name] = dim.regionDir;

	std::set<std::string> allDims;
	for (const auto& [dim, regions] : grouped)
		allDims.insert(dim);
	for (const auto& [dim, dir] : dimDirs)
		allDims.insert(dim);

	for (const std::string& dim : allDims) {
		std::filesystem::path regionDir;
		const auto dirIt = dimDirs.find(dim);
		if (dirIt != dimDirs.end()) {
			regionDir = dirIt->second;
		} else {
			regionDir = dimensionRegionDir(repo.root, dim);
		}
		std::error_code ec;
		std::filesystem::create_directories(regionDir, ec);

		std::set<RegionKey> regionKeys;
		for (const auto& entry : std::filesystem::directory_iterator(regionDir, ec)) {
			if (ec || !entry.is_regular_file(ec))
				continue;
			int rx = 0, rz = 0;
			if (parseRegionFileName(entry.path().filename().string(), rx, rz))
				regionKeys.insert({rx, rz});
		}
		const auto groupedIt = grouped.find(dim);
		if (groupedIt != grouped.end()) {
			for (const auto& [regionKey, chunks] : groupedIt->second)
				regionKeys.insert(regionKey);
		}

		for (const RegionKey& regionKey : regionKeys) {
			const std::filesystem::path regionFile = regionDir / regionFileName(regionKey.x, regionKey.z);

			const std::map<int, std::map<int, std::vector<uint8_t>>> empty;
			const std::map<int, std::map<int, std::vector<uint8_t>>>* chunks = &empty;
			if (groupedIt != grouped.end()) {
				const auto regionIt = groupedIt->second.find(regionKey);
				if (regionIt != groupedIt->second.end())
					chunks = &regionIt->second;
			}

			if (!rewriteRegionFile(regionFile, *chunks, error))
				return false;
		}
	}
	return true;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

std::string changeKindName(ChangeKind kind)
{
	switch (kind) {
	case ChangeKind::Added:
		return "added";
	case ChangeKind::Modified:
		return "modified";
	case ChangeKind::Deleted:
		return "deleted";
	}
	return "?";
}

std::string formatTimestamp(int64_t unixSeconds)
{
	std::time_t t = static_cast<std::time_t>(unixSeconds);
	std::tm tm{};
	gmtime_r(&t, &tm);
	char buffer[64];
	std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S +0000", &tm);
	return buffer;
}

std::string shortHash(std::string_view hash)
{
	return hash.size() > 7 ? std::string(hash.substr(0, 7)) : std::string(hash);
}

Commit authorFromEnvironment()
{
	Commit commit;
	if (const char* name = std::getenv("MCVC_AUTHOR_NAME"))
		commit.authorName = name;
	else if (const char* name = std::getenv("GIT_AUTHOR_NAME"))
		commit.authorName = name;

	if (const char* email = std::getenv("MCVC_AUTHOR_EMAIL"))
		commit.authorEmail = email;
	else if (const char* email = std::getenv("GIT_AUTHOR_EMAIL"))
		commit.authorEmail = email;
	return commit;
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------

int cmdInit(const std::vector<std::string>& args, std::ostream& out, std::ostream& err)
{
	const std::filesystem::path root =
	    args.empty() ? std::filesystem::path(".") : std::filesystem::path(args[0]);
	std::string error;
	if (!initRepository(root, error)) {
		err << "mcvc init: " << error << '\n';
		return 1;
	}
	out << "Initialized empty mcvc repository in " << std::filesystem::absolute(root).string() << '\n';
	return 0;
}

int cmdStatus(Repository& repo, bool refresh, std::ostream& out)
{
	std::string error;
	const Status status = computeStatus(repo, refresh, error);
	if (!error.empty()) {
		std::cerr << "mcvc status: " << error << '\n';
		return 1;
	}

	const std::string branch = currentBranch(repo);
	out << "On branch " << (branch.empty() ? "(detached HEAD)" : branch) << "\n\n";

	if (!status.staged.empty()) {
		out << "Changes to be committed:\n";
		for (const Change& change : status.staged)
			out << "  (" << changeKindName(change.kind) << ") " << change.key << '\n';
		out << '\n';
	}
	if (!status.unstaged.empty()) {
		out << "Changes not staged for commit:\n";
		for (const Change& change : status.unstaged)
			out << "  (" << changeKindName(change.kind) << ") " << change.key << '\n';
		out << '\n';
	}
	if (!status.untracked.empty()) {
		out << "Untracked chunks:\n";
		for (const std::string& key : status.untracked)
			out << "  " << key << '\n';
		out << '\n';
	}
	if (isClean(status))
		out << "nothing to commit, working tree clean\n";
	return 0;
}

int cmdAdd(Repository& repo, const std::vector<std::string>& keys, bool refresh,
           std::ostream& out)
{
	std::map<std::string, std::string> index = readIndex(repo);
	std::string error;

	if (keys.empty()) {
		std::vector<WorkingEntry> work;
		if (!snapshotWorking(repo, refresh, work, error)) {
			std::cerr << "mcvc add: " << error << '\n';
			return 1;
		}
		index.clear();
		for (const WorkingEntry& entry : work)
			index[entry.key] = entry.hash;
	} else {
		for (const std::string& key : keys) {
			std::string dimension;
			int x = 0, z = 0;
			if (!parseChunkKey(key, dimension, x, z)) {
				std::cerr << "mcvc add: invalid chunk key: " << key << '\n';
				return 1;
			}

			std::vector<uint8_t> nbt;
			if (!readWorkingChunk(repo, dimension, x, z, nbt, error)) {
				std::cerr << "mcvc add: " << error << '\n';
				return 1;
			}
			if (nbt.empty()) {
				if (index.erase(key) == 0) {
					std::cerr << "mcvc add: no such chunk: " << key << '\n';
					return 1;
				}
			} else {
				const std::string hash = repo.store.writeBlob(nbt, error);
				if (hash.empty()) {
					std::cerr << "mcvc add: " << error << '\n';
					return 1;
				}
				index[key] = hash;
			}
		}
	}

	if (!writeIndex(repo, index)) {
		std::cerr << "mcvc add: failed to write index\n";
		return 1;
	}
	out << "staged " << index.size() << " chunk(s)\n";
	return 0;
}

int cmdCommit(Repository& repo, const std::string& message, std::ostream& out)
{
	std::string error;
	const std::map<std::string, std::string> index = readIndex(repo);

	const std::string head = headCommit(repo);
	std::map<std::string, std::string> headTree;
	if (!head.empty() && !treeOfCommit(repo, head, headTree, error)) {
		std::cerr << "mcvc commit: " << error << '\n';
		return 1;
	}

	if (index == headTree) {
		out << "nothing to commit\n";
		return 0;
	}

	const std::string treeHash = repo.store.writeTree(index, error);
	if (treeHash.empty()) {
		std::cerr << "mcvc commit: " << error << '\n';
		return 1;
	}

	Commit commit = authorFromEnvironment();
	commit.tree = treeHash;
	if (!head.empty())
		commit.parents.push_back(head);
	commit.timestamp = std::chrono::duration_cast<std::chrono::seconds>(
	                       std::chrono::system_clock::now().time_since_epoch())
	                       .count();
	commit.message = message;

	const std::string commitHash = repo.store.writeCommit(commit, error);
	if (commitHash.empty()) {
		std::cerr << "mcvc commit: " << error << '\n';
		return 1;
	}

	const std::string branch = currentBranch(repo);
	if (branch.empty()) {
		std::cerr << "mcvc commit: detached HEAD\n";
		return 1;
	}
	if (!updateBranchRef(repo, branch, commitHash)) {
		std::cerr << "mcvc commit: failed to update branch " << branch << '\n';
		return 1;
	}

	const std::string firstLine = message.empty() ? "" : splitLines(message).front();
	out << '[' << branch << ' ' << shortHash(commitHash) << "] " << firstLine << '\n';
	out << ' ' << index.size() << " chunk(s)\n";
	return 0;
}

int cmdLog(const Repository& repo, bool oneline, std::ostream& out)
{
	std::string hash = headCommit(repo);
	if (hash.empty()) {
		out << "(no commits yet)\n";
		return 0;
	}

	while (!hash.empty()) {
		Commit commit;
		std::string error;
		if (!repo.store.readCommit(hash, commit, error)) {
			std::cerr << "mcvc log: " << error << '\n';
			return 1;
		}

		if (oneline) {
			const std::string firstLine = commit.message.empty() ? "" : splitLines(commit.message).front();
			out << shortHash(hash) << ' ' << firstLine << '\n';
		} else {
			out << "commit " << hash << '\n';
			out << "Author: " << commit.authorName << " <" << commit.authorEmail << ">\n";
			out << "Date:   " << formatTimestamp(commit.timestamp) << "\n\n";
			out << commit.message;
			if (commit.message.empty() || commit.message.back() != '\n')
				out << '\n';
			out << '\n';
		}

		hash = commit.parents.empty() ? "" : commit.parents.front();
	}
	return 0;
}

int cmdDiff(Repository& repo, bool staged, bool blocks, bool refresh,
            std::ostream& out)
{
	std::string error;

	std::map<std::string, std::string> headTree;
	const std::string head = headCommit(repo);
	if (!head.empty() && !treeOfCommit(repo, head, headTree, error)) {
		std::cerr << "mcvc diff: " << error << '\n';
		return 1;
	}
	const std::map<std::string, std::string> index = readIndex(repo);

	std::map<std::string, std::string> working;
	if (!staged) {
		std::vector<WorkingEntry> work;
		if (!snapshotWorking(repo, refresh, work, error)) {
			std::cerr << "mcvc diff: " << error << '\n';
			return 1;
		}
		for (const WorkingEntry& entry : work)
			working[entry.key] = entry.hash;
	}

	const std::map<std::string, std::string>& oldTree = staged ? headTree : index;
	const std::map<std::string, std::string>& newTree = staged ? index : working;

	std::vector<Change> changes;
	compareTrees(oldTree, newTree, changes);

	if (changes.empty()) {
		out << (staged ? "no staged changes\n" : "no changes\n");
		return 0;
	}

	constexpr size_t kMaxBlockChanges = 50;
	for (const Change& change : changes) {
		out << change.key << "  (" << changeKindName(change.kind) << ")\n";

		if (blocks && change.kind == ChangeKind::Modified) {
			std::vector<uint8_t> oldNbt;
			std::vector<uint8_t> newNbt;
			const auto oldIt = oldTree.find(change.key);
			const auto newIt = newTree.find(change.key);
			if (oldIt == oldTree.end() || newIt == newTree.end())
				continue;

			if (!repo.store.readBlob(oldIt->second, oldNbt, error)) {
				std::cerr << "mcvc diff: " << error << '\n';
				return 1;
			}
			if (staged) {
				if (!repo.store.readBlob(newIt->second, newNbt, error)) {
					std::cerr << "mcvc diff: " << error << '\n';
					return 1;
				}
			} else {
				std::string dimension;
				int x = 0, z = 0;
				parseChunkKey(change.key, dimension, x, z);
				if (!readWorkingChunk(repo, dimension, x, z, newNbt, error)) {
					std::cerr << "mcvc diff: " << error << '\n';
					return 1;
				}
			}

			ChunkBlockDiff blockDiff;
			if (!diffChunkBlocks(oldNbt, newNbt, blockDiff, error)) {
				std::cerr << "mcvc diff: " << error << '\n';
				return 1;
			}

			size_t shown = 0;
			for (const BlockChange& block : blockDiff.changes) {
				if (shown++ >= kMaxBlockChanges) {
					out << "  ... and " << (blockDiff.changes.size() - kMaxBlockChanges)
					    << " more block(s)\n";
					break;
				}
				out << "  (" << block.x << ',' << block.y << ',' << block.z << ") "
				    << block.oldState << " -> " << block.newState << '\n';
			}
			out << "  " << blockDiff.changes.size() << " block(s) changed\n";
		}
	}
	return 0;
}

int cmdCheckout(Repository& repo, const std::string& rev,
                const std::string& newBranch, bool force, std::ostream& out)
{
	std::string error;

	std::string commit;
	if (!resolveRevision(repo, rev, commit)) {
		std::cerr << "mcvc checkout: unknown revision: " << rev << '\n';
		return 1;
	}

	std::map<std::string, std::string> tree;
	if (!treeOfCommit(repo, commit, tree, error)) {
		std::cerr << "mcvc checkout: " << error << '\n';
		return 1;
	}

	if (!force) {
		const Status status = computeStatus(repo, false, error);
		if (!error.empty()) {
			std::cerr << "mcvc checkout: " << error << '\n';
			return 1;
		}
		if (!isClean(status)) {
			std::cerr << "mcvc checkout: uncommitted changes would be overwritten; "
			             "commit them or use --force\n";
			return 1;
		}
	}

	if (!applyTree(repo, tree, error)) {
		std::cerr << "mcvc checkout: " << error << '\n';
		return 1;
	}

	if (!writeIndex(repo, tree)) {
		std::cerr << "mcvc checkout: failed to write index\n";
		return 1;
	}

	if (!newBranch.empty()) {
		if (!writeRefFile(repo.dotMcvc / "refs" / "heads" / newBranch, commit) ||
		    !writeHeadRef(repo, "refs/heads/" + newBranch)) {
			std::cerr << "mcvc checkout: failed to create branch " << newBranch << '\n';
			return 1;
		}
	} else {
		// Switching to a branch moves HEAD; a raw commit rolls the current
		// branch back to that commit.
		const std::filesystem::path branchRef = repo.dotMcvc / "refs" / "heads" / rev;
		if (std::filesystem::exists(branchRef)) {
			writeHeadRef(repo, "refs/heads/" + rev);
		} else {
			const std::string branch = currentBranch(repo);
			if (!branch.empty())
				updateBranchRef(repo, branch, commit);
		}
	}

	out << "Checked out " << shortHash(commit) << " (" << tree.size() << " chunk(s))\n";
	return 0;
}

int cmdBranch(const Repository& repo, const std::vector<std::string>& args,
              std::ostream& out)
{
	const std::vector<std::string> branches = listBranches(repo);
	const std::string current = currentBranch(repo);

	if (args.empty() || args[0] == "--list" || args[0] == "-l") {
		for (const std::string& branch : branches) {
			out << (branch == current ? "* " : "  ") << branch << '\n';
		}
		return 0;
	}

	const std::string name = args[0];
	std::string start = headCommit(repo);
	if (start.empty()) {
		std::cerr << "mcvc branch: no HEAD commit yet\n";
		return 1;
	}

	if (args.size() >= 2) {
		if (!resolveRevision(repo, args[1], start)) {
			std::cerr << "mcvc branch: unknown revision: " << args[1] << '\n';
			return 1;
		}
	}

	if (!writeRefFile(repo.dotMcvc / "refs" / "heads" / name, start)) {
		std::cerr << "mcvc branch: failed to create branch " << name << '\n';
		return 1;
	}
	out << "created branch " << name << " at " << shortHash(start) << '\n';
	return 0;
}

int cmdShow(const Repository& repo, const std::string& rev, std::ostream& out)
{
	std::string commitHash;
	if (!resolveRevision(repo, rev, commitHash)) {
		std::cerr << "mcvc show: unknown revision: " << rev << '\n';
		return 1;
	}

	Commit commit;
	std::string error;
	if (!repo.store.readCommit(commitHash, commit, error)) {
		std::cerr << "mcvc show: " << error << '\n';
		return 1;
	}

	out << "commit " << commitHash << '\n';
	out << "Author: " << commit.authorName << " <" << commit.authorEmail << ">\n";
	out << "Date:   " << formatTimestamp(commit.timestamp) << "\n\n";
	out << commit.message;
	if (commit.message.empty() || commit.message.back() != '\n')
		out << '\n';
	out << '\n';

	std::map<std::string, std::string> tree;
	if (!repo.store.readTree(commit.tree, tree, error)) {
		std::cerr << "mcvc show: " << error << '\n';
		return 1;
	}
	out << "tree " << commit.tree << " (" << tree.size() << " chunk(s))\n";
	for (const auto& [key, hash] : tree)
		out << "  " << hash << ' ' << key << '\n';
	return 0;
}

} // namespace mcvc
