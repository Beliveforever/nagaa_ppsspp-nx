#pragma once

#include "woplay/emulation/game_storage.hpp"

namespace woplay_psp {
std::filesystem::path memoryStick(const std::filesystem::path &root, const std::string &profile,
	const gbastation::emulation::GameStoragePaths &game, bool startGame);
}
