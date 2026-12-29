#include "core/store.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <sstream>
#include <system_error>

namespace mcvc {

namespace {

constexpr std::array<uint32_t, 64> kSha256K = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
    0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

uint32_t rotr(uint32_t value, unsigned bits)
{
	return (value >> bits) | (value << (32 - bits));
}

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

} // namespace

void Sha256::reset()
{
	h_ = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
	      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
	buf_.fill(0);
	bufLen_ = 0;
	totalLen_ = 0;
}

void Sha256::processBlock(const uint8_t* block)
{
	std::array<uint32_t, 64> w{};
	for (int i = 0; i < 16; ++i)
		w[i] = readBe32(block + i * 4);
	for (int i = 16; i < 64; ++i) {
		const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
		const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}

	uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3];
	uint32_t e = h_[4], f = h_[5], g = h_[6], h = h_[7];

	for (int i = 0; i < 64; ++i) {
		const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
		const uint32_t ch = (e & f) ^ (~e & g);
		const uint32_t temp1 = h + s1 + ch + kSha256K[i] + w[i];
		const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
		const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
		const uint32_t temp2 = s0 + maj;

		h = g;
		g = f;
		f = e;
		e = d + temp1;
		d = c;
		c = b;
		b = a;
		a = temp1 + temp2;
	}

	h_[0] += a; h_[1] += b; h_[2] += c; h_[3] += d;
	h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += h;
}

void Sha256::update(const uint8_t* data, size_t size)
{
	totalLen_ += size;

	if (bufLen_ > 0) {
		const size_t fill = 64 - bufLen_;
		const size_t take = size < fill ? size : fill;
		std::memcpy(buf_.data() + bufLen_, data, take);
		bufLen_ += take;
		data += take;
		size -= take;

		if (bufLen_ == 64) {
			processBlock(buf_.data());
			bufLen_ = 0;
		}
	}

	while (size >= 64) {
		processBlock(data);
		data += 64;
		size -= 64;
	}

	if (size > 0) {
		std::memcpy(buf_.data(), data, size);
		bufLen_ = size;
	}
}

void Sha256::finalize(std::array<uint8_t, 32>& digest)
{
	const uint64_t bitLen = totalLen_ * 8;

	buf_[bufLen_++] = 0x80;
	if (bufLen_ > 56) {
		while (bufLen_ < 64)
			buf_[bufLen_++] = 0;
		processBlock(buf_.data());
		bufLen_ = 0;
	}
	while (bufLen_ < 56)
		buf_[bufLen_++] = 0;

	for (int i = 0; i < 8; ++i)
		buf_[56 + i] = uint8_t(bitLen >> (56 - i * 8));

	processBlock(buf_.data());

	for (int i = 0; i < 8; ++i)
		putBe32(digest.data() + i * 4, h_[i]);
}

std::string sha256Hex(const uint8_t* data, size_t size)
{
	Sha256 hasher;
	hasher.update(data, size);
	std::array<uint8_t, 32> digest{};
	hasher.finalize(digest);

	static constexpr char kHex[] = "0123456789abcdef";
	std::string out;
	out.reserve(64);
	for (uint8_t byte : digest) {
		out.push_back(kHex[byte >> 4]);
		out.push_back(kHex[byte & 0x0f]);
	}
	return out;
}

std::string sha256Hex(std::string_view data)
{
	return sha256Hex(reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

// ---------------------------------------------------------------------------
// ObjectStore
// ---------------------------------------------------------------------------

std::string ObjectStore::objectPathFor(const std::filesystem::path& objectsDir,
                                       const std::string& hash)
{
	return (objectsDir / hash.substr(0, 2) / hash.substr(2)).string();
}

static std::string objectHeader(const std::string& type, size_t payloadSize)
{
	return type + " " + std::to_string(payloadSize) + '\0';
}

bool ObjectStore::writeObject(const std::string& type, const std::vector<uint8_t>& payload,
                              std::string& hashOut, std::string& error)
{
	const std::string header = objectHeader(type, payload.size());

	Sha256 hasher;
	hasher.update(header);
	hasher.update(payload.data(), payload.size());
	std::array<uint8_t, 32> digest{};
	hasher.finalize(digest);

	static constexpr char kHex[] = "0123456789abcdef";
	hashOut.clear();
	hashOut.reserve(64);
	for (uint8_t byte : digest) {
		hashOut.push_back(kHex[byte >> 4]);
		hashOut.push_back(kHex[byte & 0x0f]);
	}

	const std::filesystem::path objectPath = objectPathFor(dir, hashOut);
	if (std::filesystem::exists(objectPath)) {
		// Same hash implies same content; nothing to do.
		return true;
	}

	std::error_code ec;
	std::filesystem::create_directories(objectPath.parent_path(), ec);
	if (ec) {
		error = "failed to create object directory: " + ec.message();
		return false;
	}

	std::ofstream out(objectPath, std::ios::binary | std::ios::trunc);
	if (!out) {
		error = "failed to write object " + hashOut;
		return false;
	}
	out.write(header.data(), static_cast<std::streamsize>(header.size()));
	out.write(reinterpret_cast<const char*>(payload.data()),
	          static_cast<std::streamsize>(payload.size()));
	out.flush();
	if (!out) {
		error = "failed to write object " + hashOut;
		return false;
	}
	return true;
}

bool ObjectStore::readObject(const std::string& hash, std::vector<uint8_t>& payload,
                             std::string& error) const
{
	payload.clear();
	if (hash.size() != 64) {
		error = "invalid object id: " + hash;
		return false;
	}

	const std::filesystem::path objectPath = objectPathFor(dir, hash);
	std::ifstream in(objectPath, std::ios::binary);
	if (!in) {
		error = "object not found: " + hash;
		return false;
	}

	std::ostringstream contents;
	contents << in.rdbuf();
	const std::string raw = contents.str();

	const size_t nul = raw.find('\0');
	if (nul == std::string::npos) {
		error = "corrupt object (missing header): " + hash;
		return false;
	}

	// Verify integrity against the requested id.
	const std::string computed = sha256Hex(reinterpret_cast<const uint8_t*>(raw.data()), raw.size());
	if (computed != hash) {
		error = "corrupt object (hash mismatch): " + hash;
		return false;
	}

	payload.assign(raw.begin() + static_cast<std::ptrdiff_t>(nul + 1), raw.end());
	return true;
}

bool ObjectStore::hasObject(const std::string& hash) const
{
	if (hash.size() != 64)
		return false;
	return std::filesystem::exists(objectPathFor(dir, hash));
}

std::string ObjectStore::blobHash(const std::vector<uint8_t>& data) const
{
	const std::string header = objectHeader("blob", data.size());
	Sha256 hasher;
	hasher.update(header);
	hasher.update(data.data(), data.size());
	std::array<uint8_t, 32> digest{};
	hasher.finalize(digest);

	static constexpr char kHex[] = "0123456789abcdef";
	std::string out;
	out.reserve(64);
	for (uint8_t byte : digest) {
		out.push_back(kHex[byte >> 4]);
		out.push_back(kHex[byte & 0x0f]);
	}
	return out;
}

std::string ObjectStore::writeBlob(const std::vector<uint8_t>& data, std::string& error)
{
	std::string hash;
	if (!writeObject("blob", data, hash, error))
		return {};
	return hash;
}

bool ObjectStore::readBlob(const std::string& hash, std::vector<uint8_t>& data,
                           std::string& error) const
{
	return readObject(hash, data, error);
}

std::string ObjectStore::writeTree(const std::map<std::string, std::string>& entries,
                                   std::string& error)
{
	std::string payload;
	for (const auto& [key, hash] : entries) {
		payload += "100644 ";
		payload += hash;
		payload += ' ';
		payload += key;
		payload += '\n';
	}

	std::string treeHash;
	std::vector<uint8_t> bytes(payload.begin(), payload.end());
	if (!writeObject("tree", bytes, treeHash, error))
		return {};
	return treeHash;
}

bool ObjectStore::readTree(const std::string& hash,
                           std::map<std::string, std::string>& entries,
                           std::string& error) const
{
	entries.clear();
	std::vector<uint8_t> payload;
	if (!readObject(hash, payload, error))
		return false;

	std::string text(payload.begin(), payload.end());
	std::istringstream in(text);
	std::string line;
	while (std::getline(in, line)) {
		if (line.empty())
			continue;
		std::istringstream lineIn(line);
		std::string mode, entryHash, key;
		if (!(lineIn >> mode >> entryHash >> key)) {
			error = "corrupt tree object: " + hash;
			return false;
		}
		entries[key] = entryHash;
	}
	return true;
}

static std::string commitPayload(const Commit& commit)
{
	std::ostringstream out;
	out << "tree " << commit.tree << '\n';
	for (const std::string& parent : commit.parents)
		out << "parent " << parent << '\n';
	out << "author " << commit.authorName << " <" << commit.authorEmail << "> "
	    << commit.timestamp << " +0000\n";
	out << "committer " << commit.authorName << " <" << commit.authorEmail << "> "
	    << commit.timestamp << " +0000\n";
	out << '\n';
	out << commit.message;
	if (commit.message.empty() || commit.message.back() != '\n')
		out << '\n';
	return out.str();
}

std::string ObjectStore::writeCommit(const Commit& commit, std::string& error)
{
	const std::string payload = commitPayload(commit);
	std::vector<uint8_t> bytes(payload.begin(), payload.end());
	std::string hash;
	if (!writeObject("commit", bytes, hash, error))
		return {};
	return hash;
}

bool ObjectStore::readCommit(const std::string& hash, Commit& commit,
                             std::string& error) const
{
	commit = Commit{};
	std::vector<uint8_t> payload;
	if (!readObject(hash, payload, error))
		return false;

	std::string text(payload.begin(), payload.end());
	std::istringstream in(text);

	std::string line;
	bool sawBlank = false;
	while (std::getline(in, line)) {
		if (line.empty()) {
			sawBlank = true;
			break;
		}
		const size_t space = line.find(' ');
		if (space == std::string::npos) {
			error = "corrupt commit object: " + hash;
			return false;
		}
		const std::string field = line.substr(0, space);
		const std::string value = line.substr(space + 1);
		if (field == "tree") {
			commit.tree = value;
		} else if (field == "parent") {
			commit.parents.push_back(value);
		} else if (field == "author" || field == "committer") {
			// "Name <email> ts +0000"
			const size_t lt = value.rfind(" <");
			const size_t gt = value.rfind("> ");
			if (lt != std::string::npos && gt != std::string::npos && gt > lt) {
				commit.authorName = value.substr(0, lt);
				commit.authorEmail = value.substr(lt + 2, gt - lt - 2);
				const size_t space = value.find(' ', gt + 2);
				if (space != std::string::npos)
					commit.timestamp = std::stoll(value.substr(gt + 2, space - gt - 2));
			}
		}
	}

	if (!sawBlank) {
		error = "corrupt commit object (missing message): " + hash;
		return false;
	}

	std::ostringstream message;
	message << in.rdbuf();
	commit.message = message.str();
	return true;
}

} // namespace mcvc
