#pragma once

#include <filesystem>
#include <iosfwd>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/region_io.h"
#include "core/store.h"
#include "core/wtree.h"

namespace mcvc {

// A repository is a world folder containing a ".mcvc" directory.
struct Repository {
	std::filesystem::path root;     // world root (absolute)
	std::filesystem::path dotMcvc;  // <root>/.mcvc
	ObjectStore store;
	WorkingTreeCache wtree;
};

bool initRepository(const std::filesystem::path& worldRoot, std::string& error);

// Walks upward from `start` looking for a ".mcvc" directory.
bool openRepository(const std::filesystem::path& start, Repository& repo,
                    std::string& error);

// --- chunk keys ------------------------------------------------------------
std::string makeChunkKey(std::string_view dimension, int x, int z);
bool parseChunkKey(std::string_view key, std::string& dimension, int& x, int& z);

// --- refs ------------------------------------------------------------------
std::string readRefFile(const std::filesystem::path& refFile);
bool writeRefFile(const std::filesystem::path& refFile, const std::string& hash);
std::string headRefName(const Repository& repo); // e.g. "refs/heads/main"
bool writeHeadRef(const Repository& repo, const std::string& refName);
std::string currentBranch(const Repository& repo);
std::string headCommit(const Repository& repo); // "" when unborn
bool updateBranchRef(const Repository& repo, const std::string& branch,
                     const std::string& commit);
std::vector<std::string> listBranches(const Repository& repo);

// --- index (staging area) ---------------------------------------------------
std::map<std::string, std::string> readIndex(const Repository& repo);
bool writeIndex(const Repository& repo, const std::map<std::string, std::string>& index);

// --- objects ---------------------------------------------------------------
bool treeOfCommit(const Repository& repo, const std::string& commit,
                  std::map<std::string, std::string>& tree, std::string& error);
bool resolveRevision(const Repository& repo, const std::string& rev,
                     std::string& commitOut);

// --- working tree snapshot ---------------------------------------------------
struct WorkingEntry {
	std::string key;      // "dimension/chunkX/chunkZ"
	std::string dimension;
	int x = 0;
	int z = 0;
	std::string hash;
};

// Enumerates every generated chunk and computes its blob hash, using the
// two-level cache to avoid re-reading unchanged region files and chunks.
// Blobs are written into the object store as chunks are read, so a later
// `add` can stage without any extra chunk I/O.
bool snapshotWorking(Repository& repo, bool refresh,
                     std::vector<WorkingEntry>& out, std::string& error);

// --- status ----------------------------------------------------------------
enum class ChangeKind { Added, Modified, Deleted };

struct Change {
	std::string key;
	ChangeKind kind = ChangeKind::Modified;
};

struct Status {
	std::vector<Change> staged;     // index vs HEAD
	std::vector<Change> unstaged;   // working vs index
	std::vector<std::string> untracked;
};

Status computeStatus(Repository& repo, bool refresh, std::string& error);
bool isClean(const Status& status);

// --- block-level diff --------------------------------------------------------
struct BlockChange {
	int x = 0, y = 0, z = 0;
	std::string oldState;
	std::string newState;
};

struct ChunkBlockDiff {
	std::string key;
	std::vector<BlockChange> changes;
};

bool diffChunkBlocks(const std::vector<uint8_t>& oldNbt,
                     const std::vector<uint8_t>& newNbt, ChunkBlockDiff& out,
                     std::string& error);

// --- checkout ----------------------------------------------------------------
// Rewrites the world's region files to match `tree` exactly.
bool applyTree(Repository& repo, const std::map<std::string, std::string>& tree,
               std::string& error);

// --- helpers ----------------------------------------------------------------
std::string changeKindName(ChangeKind kind);
std::string formatTimestamp(int64_t unixSeconds);
std::string shortHash(std::string_view hash);
Commit authorFromEnvironment();

// --- commands (each returns an exit code; diagnostics go to `err`) ------------
int cmdInit(const std::vector<std::string>& args, std::ostream& out, std::ostream& err);
int cmdStatus(Repository& repo, bool refresh, std::ostream& out);
int cmdAdd(Repository& repo, const std::vector<std::string>& keys, bool refresh,
           std::ostream& out);
int cmdCommit(Repository& repo, const std::string& message, std::ostream& out);
int cmdLog(const Repository& repo, bool oneline, std::ostream& out);
int cmdDiff(Repository& repo, bool staged, bool blocks, bool refresh,
            std::ostream& out);
int cmdCheckout(Repository& repo, const std::string& rev,
                const std::string& newBranch, bool force, std::ostream& out);
int cmdBranch(const Repository& repo, const std::vector<std::string>& args,
              std::ostream& out);
int cmdShow(const Repository& repo, const std::string& rev, std::ostream& out);

} // namespace mcvc
