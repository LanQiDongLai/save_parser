#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace mcvc {

// ---------------------------------------------------------------------------
// SHA-256 (FIPS 180-4). A small streaming implementation used for the
// content-addressed object database.
// ---------------------------------------------------------------------------
class Sha256 {
public:
	Sha256() { reset(); }

	void reset();
	void update(const uint8_t* data, size_t size);
	void update(const char* data, size_t size)
	{
		update(reinterpret_cast<const uint8_t*>(data), size);
	}
	void update(std::string_view data)
	{
		update(data.data(), data.size());
	}
	void finalize(std::array<uint8_t, 32>& digest);

private:
	void processBlock(const uint8_t* block);

	std::array<uint32_t, 8> h_{};
	std::array<uint8_t, 64> buf_{};
	size_t bufLen_ = 0;
	uint64_t totalLen_ = 0;
};

std::string sha256Hex(const uint8_t* data, size_t size);
std::string sha256Hex(std::string_view data);

// ---------------------------------------------------------------------------
// Commit model.
// ---------------------------------------------------------------------------
struct Commit {
	std::string tree;
	std::vector<std::string> parents;
	std::string authorName = "mcvc";
	std::string authorEmail = "mcvc@localhost";
	int64_t timestamp = 0; // unix seconds
	std::string message;
};

// ---------------------------------------------------------------------------
// Content-addressed object database.
//
// Object file contents are "<type> <size>\0<payload>" and the object id is the
// SHA-256 of that full byte string, mirroring Git's hash semantics.
// ---------------------------------------------------------------------------
class ObjectStore {
public:
	std::filesystem::path dir; // the "objects" directory

	bool writeObject(const std::string& type, const std::vector<uint8_t>& payload,
	                 std::string& hashOut, std::string& error);
	bool readObject(const std::string& hash, std::vector<uint8_t>& payload,
	                std::string& error) const;
	bool hasObject(const std::string& hash) const;

	// Computes the blob hash without writing anything.
	std::string blobHash(const std::vector<uint8_t>& data) const;
	std::string writeBlob(const std::vector<uint8_t>& data, std::string& error);
	bool readBlob(const std::string& hash, std::vector<uint8_t>& data,
	              std::string& error) const;

	// Tree payload is one "100644 <hash> <key>\n" line per chunk, sorted by key.
	std::string writeTree(const std::map<std::string, std::string>& entries,
	                      std::string& error);
	bool readTree(const std::string& hash,
	              std::map<std::string, std::string>& entries,
	              std::string& error) const;

	std::string writeCommit(const Commit& commit, std::string& error);
	bool readCommit(const std::string& hash, Commit& commit,
	                std::string& error) const;

	static std::string objectPathFor(const std::filesystem::path& objectsDir,
	                                 const std::string& hash);
};

} // namespace mcvc
