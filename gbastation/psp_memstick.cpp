#include "psp_memstick.hpp"

#include "woplay/common/log.hpp"
#include "woplay/emulation/local_profiles.hpp"
#include "woplay/emulation/user_storage.hpp"

#include <algorithm>
#include <set>

namespace woplay_psp {
namespace fs = std::filesystem;
namespace em = gbastation::emulation;
using namespace gbastation::common;

namespace {
struct Migration {
	fs::path stick;
	unsigned copied = 0;
	unsigned conflicts = 0;

	void merge(const fs::path &source, const fs::path &dest) {
		const auto from = fs::symlink_status(source);
		if (!fs::is_directory(from) && !fs::is_regular_file(from))
			return;
		const auto to = fs::symlink_status(dest);
		if (fs::is_symlink(to))
			throw std::runtime_error("Linked PSP migration destination");
		if (fs::is_regular_file(from)) {
			const auto result = em::copySaveFile(source, dest);
			copied += result == em::SaveCopy::Copied;
			conflicts += result == em::SaveCopy::Conflict;
			return;
		}
		if (fs::exists(to) && !fs::is_directory(to)) {
			++conflicts;
			return;
		}
		fs::create_directories(dest);
		for (const auto &entry : fs::directory_iterator(source)) {
			const auto name = entry.path().filename();
			if (dest == stick / "PSP" / "SYSTEM" && (name == "CACHE" || name == "DUMP"))
				continue;
			if (dest == stick / "PSP" / "SAVEDATA" && fs::is_directory(entry.symlink_status())) {
				// PARAM.SFO and the encrypted payload belong to the same save.
				// Publish a whole slot at once, never mix revisions of its files.
				const auto slot = dest / name;
				if (fs::exists(fs::symlink_status(slot))) {
					++conflicts;
					continue;
				}
				const auto stage = stick.parent_path() / ("slot-" + em::newProfileId());
				if (!fs::create_directory(stage))
					throw std::runtime_error("Cannot stage PSP save");
				try {
					merge(entry.path(), stage);
					fs::rename(stage, slot);
				} catch (...) {
					std::error_code ignored;
					fs::remove_all(stage, ignored);
					throw;
				}
			} else {
				merge(entry.path(), dest / name);
			}
		}
	}

	void importStick(const fs::path &source) {
		if (!fs::is_directory(fs::symlink_status(source)))
			return;
		auto leaf = source.filename().u8string();
		for (auto &c : leaf)
			if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
		const bool direct = leaf == "PSP";
		const auto psp = direct ? source : source / "PSP";
		if (fs::is_directory(fs::symlink_status(psp))) {
			// Only take PSP content. The old root may also contain WoPlay metadata,
			// screenshots and independent state slots (including imported saves).
			for (const auto *dir : {"SAVEDATA", "GAME", "SYSTEM", "NAND", "Cheats", "TEXTURES",
					"PLUGINS", "SHADERS", "THEMES", "OVERLAYS", "SCREENSHOT", "VIDEO", "AUDIO"})
				merge(psp / dir, stick / "PSP" / dir);
		}
		for (const auto *dir : {"PAUTH", "EXDATA"})
			merge(source / dir, stick / dir);
	}
};
}  // namespace

fs::path memoryStick(const fs::path &root, const std::string &profile,
		const em::GameStoragePaths &game, bool startGame) {
	const auto player = em::profileDirectory(root, profile);
	const auto system = root / "system" / "ppsspp";
	const auto home = system / profile;
	const auto stick = home / "memstick";
	if (!em::insideDirectory(stick / "PSP", root))
		throw std::runtime_error("Invalid PSP memory stick path");
	if (!startGame)
		return stick;

	// The libretro backend creates only part of the usual PSP tree. Software
	// using sceIoMkdir expects its parent directory to exist on a blank card.
	const auto psp = stick / "PSP";
	for (const auto *dir : {"GAME", "SAVEDATA", "SYSTEM", "Cheats", "TEXTURES", "PLUGINS"}) {
		const auto path = psp / dir;
		if (fs::is_symlink(fs::symlink_status(path)))
			throw std::runtime_error("Linked PSP memory stick directory");
		fs::create_directories(path);
	}

	const auto marker = home / "memstick-v1.json";
	if (!em::insideDirectory(marker, home))
		throw std::runtime_error("Invalid PSP migration record");
	const bool first = !fs::exists(marker);
	if (!first && !game.importedSavePath)
		return stick;

	Migration migration{stick};
	auto record = em::readJson(marker, {{"imports", em::Json::array()}});
	auto &imports = record.at("imports");
	const auto &current = game.savepath;
	if (game.importedSavePath && current != stick && current != psp) {
		const auto key = current.generic_u8string();
		if (std::find(imports.begin(), imports.end(), key) == imports.end()) {
			// An external source may itself be another player's managed memory stick.
			// Never import another profile or walk into our own destination.
			if (em::insideDirectory(current, system) || em::insideDirectory(stick, current))
				throw std::runtime_error("Overlapping PSP memory stick import");
			if (fs::is_directory(fs::symlink_status(current))) {
				migration.importStick(current);
				imports.push_back(key);
			} else if (!first) {
				return stick;
			}
		} else if (!first) {
			return stick;
		}
	} else if (!game.importedSavePath) {
		migration.importStick(current);
	}

	if (first) {
		// A sequel must be able to find the first game's save before that game
		// has been launched again. Prefer the current game, then stable UUID order.
		const auto documents = em::userStorageRoot(root);
		const auto saves = documents.empty() ? player / "saves" / "psp" :
			documents / "saves" / profile / "psp";
		if (em::insideDirectory(saves, documents.empty() ? root : documents) && fs::is_directory(saves)) {
			std::set<fs::path> sources;
			for (const auto &entry : fs::directory_iterator(saves)) {
				if (entry.path() != current && fs::is_directory(entry.symlink_status()))
					sources.insert(entry.path());
			}
			for (const auto &source : sources)
				migration.importStick(source);
		}
	}
	em::writeJson(marker, record);
	log(LogLevel::Info, "PSP", "Memory stick migrated: %u files copied, %u existing entries kept",
		migration.copied, migration.conflicts);
	return stick;
}
}  // namespace woplay_psp
