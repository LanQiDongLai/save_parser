#include "core/wtree.h"

#include <cstdint>
#include <fstream>
#include <sstream>

namespace mcvc {

namespace {

std::vector<std::string> split(const std::string& text, char delimiter)
{
	std::vector<std::string> parts;
	std::string current;
	std::istringstream in(text);
	while (std::getline(in, current, delimiter))
		parts.push_back(current);
	return parts;
}

} // namespace

bool WorkingTreeCache::load(std::string& error)
{
	clear();

	std::ifstream in(path);
	if (!in)
		return true; // no cache yet

	std::string line;
	size_t lineNo = 0;
	while (std::getline(in, line)) {
		++lineNo;
		if (line.empty())
			continue;

		const std::vector<std::string> fields = split(line, '\t');
		if (fields.empty())
			continue;

		if (fields[0] == "file" && fields.size() == 4) {
			FileInfo info;
			info.size = std::stoull(fields[2]);
			info.mtimeNs = std::stoll(fields[3]);
			files_[fields[1]] = info;
		} else if (fields[0] == "chunk" && fields.size() == 8) {
			ChunkInfo info;
			info.key = fields[1];
			info.localX = std::stoi(fields[3]);
			info.localZ = std::stoi(fields[4]);
			info.timestamp = static_cast<uint32_t>(std::stoul(fields[5]));
			info.location = static_cast<uint32_t>(std::stoul(fields[6]));
			info.hash = fields[7];
			const int slot = info.localZ * 32 + info.localX;
			chunks_[fields[2]][slot] = std::move(info);
		}
	}
	return true;
}

bool WorkingTreeCache::save(std::string& error) const
{
	std::ofstream out(path, std::ios::trunc);
	if (!out) {
		error = "failed to write working-tree cache: " + path.string();
		return false;
	}

	for (const auto& [file, info] : files_) {
		out << "file\t" << file << '\t' << info.size << '\t' << info.mtimeNs << '\n';
	}
	for (const auto& [file, chunks] : chunks_) {
		for (const auto& [slot, info] : chunks) {
			out << "chunk\t" << info.key << '\t' << file << '\t' << info.localX << '\t'
			    << info.localZ << '\t' << info.timestamp << '\t' << info.location << '\t'
			    << info.hash << '\n';
		}
	}
	out.flush();
	if (!out) {
		error = "failed to write working-tree cache: " + path.string();
		return false;
	}
	return true;
}

void WorkingTreeCache::clear()
{
	files_.clear();
	chunks_.clear();
}

bool WorkingTreeCache::fileInfo(const std::string& file, FileInfo& out) const
{
	const auto it = files_.find(file);
	if (it == files_.end())
		return false;
	out = it->second;
	return true;
}

void WorkingTreeCache::setFileInfo(const std::string& file, const FileInfo& info)
{
	files_[file] = info;
}

void WorkingTreeCache::eraseFile(const std::string& file)
{
	files_.erase(file);
	chunks_.erase(file);
}

bool WorkingTreeCache::chunkInfo(const std::string& file, int localX, int localZ,
                                 ChunkInfo& out) const
{
	const auto fileIt = chunks_.find(file);
	if (fileIt == chunks_.end())
		return false;
	const int slot = localZ * 32 + localX;
	const auto chunkIt = fileIt->second.find(slot);
	if (chunkIt == fileIt->second.end())
		return false;
	out = chunkIt->second;
	return true;
}

void WorkingTreeCache::setChunkInfo(const std::string& file, const ChunkInfo& info)
{
	const int slot = info.localZ * 32 + info.localX;
	chunks_[file][slot] = info;
}

void WorkingTreeCache::eraseChunks(const std::string& file)
{
	chunks_.erase(file);
}

std::vector<WorkingTreeCache::ChunkInfo> WorkingTreeCache::chunkInfos(
    const std::string& file) const
{
	std::vector<ChunkInfo> out;
	const auto it = chunks_.find(file);
	if (it == chunks_.end())
		return out;
	out.reserve(it->second.size());
	for (const auto& [slot, info] : it->second)
		out.push_back(info);
	return out;
}

std::vector<std::string> WorkingTreeCache::files() const
{
	std::vector<std::string> out;
	out.reserve(files_.size());
	for (const auto& [file, info] : files_)
		out.push_back(file);
	return out;
}

} // namespace mcvc
