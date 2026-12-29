#pragma once

#include "core/nbt.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>

// Pure (Qt-free) top-down surface computation for the map viewer: given a
// chunk's decoded block states, find the topmost non-air block of every
// 16x16 column and assign it a color. Kept header-only so it can be unit
// tested without linking Qt.
namespace mcvc {

struct ChunkSurface {
	std::array<uint32_t, 256> colors{}; // ARGB
	std::array<int16_t, 256> heights{}; // topmost block Y (world coordinates)
	std::array<std::string, 256> names{}; // topmost block state name
};

inline uint32_t hsvToRgb(int hue, int saturation, int value)
{
	const double hp = (hue % 360) / 60.0;
	const double sp = saturation / 255.0;
	const double vp = value / 255.0;
	const double c = vp * sp;
	const double x = c * (1.0 - std::abs(std::fmod(hp, 2.0) - 1.0));
	const double m = vp - c;

	double r = 0, g = 0, b = 0;
	if (hp < 1) { r = c; g = x; }
	else if (hp < 2) { r = x; g = c; }
	else if (hp < 3) { g = c; b = x; }
	else if (hp < 4) { g = x; b = c; }
	else if (hp < 5) { r = x; b = c; }
	else { r = c; b = x; }

	const auto clampByte = [](double v) {
		return static_cast<uint32_t>(v * 255.0 + 0.5) & 0xFF;
	};
	return 0xFF000000u | (clampByte(r + m) << 16) | (clampByte(g + m) << 8) | clampByte(b + m);
}

inline uint32_t surfaceColor(std::string_view name)
{
	static const std::unordered_map<std::string, uint32_t> table = {
	    {"minecraft:grass_block", 0xFF7BB04A},
	    {"minecraft:grass", 0xFF7BB04A},
	    {"minecraft:dirt", 0xFF8F6B4A},
	    {"minecraft:coarse_dirt", 0xFF7A5A3F},
	    {"minecraft:stone", 0xFF7F7F7F},
	    {"minecraft:cobblestone", 0xFF6E6E6E},
	    {"minecraft:water", 0xFF3F76E4},
	    {"minecraft:sand", 0xFFDBC98C},
	    {"minecraft:gravel", 0xFF7F7870},
	    {"minecraft:snow", 0xFFE8F0F0},
	    {"minecraft:snow_block", 0xFFF0F5F5},
	    {"minecraft:bedrock", 0xFF333333},
	    {"minecraft:oak_log", 0xFF6B4F2A},
	    {"minecraft:spruce_log", 0xFF4A3822},
	    {"minecraft:birch_log", 0xFFC8C0B0},
	    {"minecraft:jungle_log", 0xFF5A432A},
	    {"minecraft:acacia_log", 0xFF6B5A45},
	    {"minecraft:dark_oak_log", 0xFF3E2E1A},
	    {"minecraft:oak_leaves", 0xFF3B8F3B},
	    {"minecraft:spruce_leaves", 0xFF2E6B3A},
	    {"minecraft:birch_leaves", 0xFF5B8F4B},
	    {"minecraft:oak_planks", 0xFFA8823F},
	    {"minecraft:spruce_planks", 0xFF7A5A35},
	    {"minecraft:birch_planks", 0xFFC8B078},
	    {"minecraft:clay", 0xFF9BA4B0},
	    {"minecraft:terracotta", 0xFF985F3D},
	    {"minecraft:obsidian", 0xFF1A1026},
	    {"minecraft:andesite", 0xFF8A8A88},
	    {"minecraft:diorite", 0xFFBDBDBD},
	    {"minecraft:granite", 0xFF9A6A5A},
	    {"minecraft:deepslate", 0xFF4E4E52},
	    {"minecraft:tuff", 0xFF6B6B62},
	};

	const auto it = table.find(std::string(name));
	if (it != table.end())
		return it->second;

	const size_t hash = std::hash<std::string>{}(std::string(name));
	return hsvToRgb(static_cast<int>(hash % 360), 150, 215);
}

inline ChunkSurface computeChunkSurface(const ChunkBlocks& blocks, uint32_t voidColor)
{
	ChunkSurface surface;
	surface.colors.fill(voidColor);
	surface.heights.fill(-32000);
	surface.names.fill("minecraft:air");

	std::array<bool, 256> filled{};
	for (auto it = blocks.sections.rbegin(); it != blocks.sections.rend(); ++it) {
		const SectionBlocks& section = it->second;
		const int baseY = section.y * 16;
		for (int localY = 15; localY >= 0; --localY) {
			const size_t row = size_t(localY) * 256;
			for (int localZ = 0; localZ < 16; ++localZ) {
				for (int localX = 0; localX < 16; ++localX) {
					const size_t column = size_t(localZ) * 16 + size_t(localX);
					if (filled[column])
						continue;

					const uint16_t paletteIndex = section.indices[row + column];
					if (paletteIndex >= section.palette.size())
						continue;
					const std::string& name = section.palette[paletteIndex];
					if (name == "minecraft:air")
						continue;

					filled[column] = true;
					surface.colors[column] = surfaceColor(name);
					surface.heights[column] = static_cast<int16_t>(baseY + localY);
					surface.names[column] = name;
				}
			}
		}
	}
	return surface;
}

} // namespace mcvc
