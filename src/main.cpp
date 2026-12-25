#include <iostream>
#include "world/RegionWorld.h"

int main(int argc, char* argv[]) {
	RegionWorld regionWorld;
	regionWorld.open("/home/Lan/Codes/mcvc/save_parser/saves");
	if(!regionWorld.isOpen()) {
		std::printf("Haven't open yet\n");
		return 0;
	}
	int blockId = regionWorld.getBlockWithXYZ(9, -22, 7);
	std::string blockName = blockStateName(blockId);
	std::printf("block: %d\n", blockId);
	std::printf("blockName: %s\n", blockName.c_str());
	regionWorld.close();
	return 0;
}
