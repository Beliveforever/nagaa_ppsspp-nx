#pragma once

#include "Common/Data/Format/IniFile.h"
#include "Common/File/DirListing.h"
#include "Common/File/FileUtil.h"
#include "Core/Config.h"
#include "Core/SaveState.h"
#include "Core/Util/PathUtil.h"
#include "gbastation/switch/PspMenu.h"
#include "native_game.h"
#include <algorithm>
#include <array>
#include <ctime>
#include <cstdlib>
#include <map>

namespace WoPSP {
enum Group { Manual, Auto, Cycle };

struct Slot {
	std::string name, date, preview;
	bool occupied = false;
	uint64_t order = 0;
};

// PPSSPP keeps its native .ppst/.jpg files. Only the capacity and ordering
// supplement them: FAT timestamps can be absent or tie for successive saves.
class StateSlots {
public:
	explicit StateSlots(std::string prefix) : prefix_(std::move(prefix)), path_(GetSysDirectory(DIRECTORY_SAVESTATE) / (prefix_ + "_slots.ini")) {
		const auto recovery = Recover(prefix_, path_);
		if (recovery == Recovery::Blocked)
			return;
		writable_ = recovery == Recovery::Clean;
		if (writable_ ? !ReadIndex(ini_, path_) : !ini_.Load(path_.WithExtraExtension(".pending")))
			return;
		std::vector<File::FileInfo> files;
		File::GetFilesInDir(GetSysDirectory(DIRECTORY_SAVESTATE), &files, nullptr, 0, prefix_ + "_");
		std::map<std::string, time_t> disk;
		for (const auto &f : files)
			disk[f.name] = f.mtime;
		for (int group = 0; group < 3; ++group) {
			const auto prefix = Prefix(group);
			int capacity = 10;
			ini_.GetOrCreateSection("capacity")->Get(prefix, &capacity);
			if (group == Manual)
				capacity = std::max(capacity, g_Config.iSaveStateSlotCount);
			// Recover expanded slots if the sidecar was lost or the setting decreased.
			const auto lead = prefix + "_";
			for (const auto &f : files) {
				if (f.name.compare(0, lead.size(), lead) != 0) continue;
				const auto dot = f.name.find('.', lead.size());
				if (dot == std::string::npos || dot == lead.size() || dot > lead.size() + 4 || f.name.substr(dot) != ".ppst") continue;
				const auto number = f.name.substr(lead.size(), dot - lead.size());
				if (number.find_first_not_of("0123456789") == std::string::npos)
					capacity = std::max(capacity, std::atoi(number.c_str()) + 1);
			}
			rows_[group].resize(std::clamp(capacity, 10, WoPspMenu::stride - 1));
			for (int i = 0; i < Size(group); ++i) {
				auto &row = rows_[group][i];
				auto base = prefix + "_" + std::to_string(i);
				const auto state = disk.find(base + ".ppst");
				if (disk.count(base + ".name.txt"))
					File::ReadBinaryFileToString(SaveState::GenerateSaveSlotPath(prefix, i, "name.txt"), &row.name);
				if (state == disk.end()) {
					if (group == Manual && i < 30 && !Hidden(i) && *wo_legacy_state(i)) {
						row.occupied = true;
						auto legacy = Path(wo_legacy_state(i)).NavigateUp() / "preview.png";
						if (File::Exists(legacy)) row.preview = legacy.ToString();
					}
					continue;
				}
				row.occupied = true;
				if (disk.count(base + ".jpg"))
					row.preview = SaveState::GenerateSaveSlotPath(prefix, i, "jpg").ToString();
				uint64_t stamp = std::max<time_t>(0, state->second);
				ini_.GetOrCreateSection("time")->Get(base, &stamp);
				row.order = stamp * 1000;
				ini_.GetOrCreateSection("order")->Get(base, &row.order);
				if (stamp) {
					time_t t = time_t(stamp);
					tm local{};
					char formatted[40];
					if (localtime_r(&t, &local) && strftime(formatted, sizeof(formatted), "%Y-%m-%d %H:%M:%S", &local))
						row.date = formatted;
				}
			}
		}
	}

	std::string Prefix(int group) const {
		return GroupPrefix(prefix_, group);
	}

	int Size(int group) const { return group >= 0 && group < 3 ? int(rows_[group].size()) : 0; }

	// Returns a zero-based PPSSPP slot, or -1 if no slot can be read.
	int Pick(int group, bool writing) const {
		int best = -1;
		for (int i = 0; i < Size(group); ++i) {
			const auto &entry = rows_[group][i];
			if (!entry.occupied) {
				if (writing) return i;
				continue;
			}
			if (best < 0 || (writing ? entry.order < rows_[group][best].order : entry.order > rows_[group][best].order))
				best = i;
		}
		return best;
	}

	// Called by the single savestate worker BEFORE opening the .ppst.tmp file.
	// An interrupted transaction may still need that file to decide whether to roll back.
	static bool Prepare(const std::string &base) {
		return Recover(base, IndexPath(base)) == Recovery::Clean;
	}

	static bool Publish(const std::string &base, const std::string &prefix, int i, bool backup) {
		const int group = prefix == base ? Manual : prefix == GroupPrefix(base, Auto) ? Auto : Cycle;
		if (i < 0 || i >= WoPspMenu::stride - 1 || prefix != GroupPrefix(base, group))
			return false;
		const auto path = IndexPath(base);
		const auto pending = path.WithExtraExtension(".pending");
		const auto state = SaveState::GenerateSaveSlotPath(prefix, i, "ppst");
		const auto temp = state.WithExtraExtension(".tmp");
		const auto image = SaveState::GenerateSaveSlotPath(prefix, i, "jpg");
		IniFile ini;
		if (File::Exists(pending) || !File::Exists(temp)) return false;
		if (!ReadIndex(ini, path)) {
			File::Delete(temp, true);
			return false;
		}
		const auto id = prefix + "_" + std::to_string(i);
		auto *order = ini.GetOrCreateSection("order");
		uint64_t last = 0, now = std::max<time_t>(0, std::time(nullptr));
		order->Get("sequence", &last);
		last = std::max(last + 1, now * 1000);
		order->Set("sequence", last);
		order->Set(id, last);
		ini.GetOrCreateSection("time")->Set(id, now);
		auto *txn = ini.GetOrCreateSection("transaction");
		txn->Set("group", group);
		txn->Set("slot", i);
		txn->Set("backup", backup);

		// Prepare the complete new index before moving either live file. Only
		// renaming the finished PPST into place commits the transaction.
		const auto draft = path.WithExtraExtension(".tmp");
		if (!ini.Save(draft) || !File::Rename(draft, pending)) {
			File::Delete(draft, true);
			File::Delete(temp, true);
			return false;
		}
		if (!Stage(state) || !Stage(image) || !File::Rename(temp, state)) {
			if (Recover(base, path) != Recovery::Clean)
				woplay_core_log(4, "PSP", "Save rollback pending, retaining recovery files");
			return false;
		}
		// The journal is also a readable index if finalization must be retried.
		if (Recover(base, path) != Recovery::Clean)
			woplay_core_log(3, "PSP", "Save committed, retaining pending index for recovery");
		return true;
	}

	void Connect(WoPspMenu &menu) {
		menu.capacity = [](void *ctx, int group){ return static_cast<StateSlots *>(ctx)->Size(group); };
		menu.entry = [](void *ctx, int g, int n, const char **name, const char **date, const char **preview) {
			auto &s = *static_cast<StateSlots *>(ctx);
			if (n < 1 || n > s.Size(g)) return false;
			const auto &row = s.rows_[g][n-1];
			if (name) *name = row.name.c_str();
			if (date) *date = row.date.c_str();
			if (preview) *preview = row.preview.c_str();
			return row.occupied;
		};
		menu.expand = [](void *ctx, int g) {
			auto &s = *static_cast<StateSlots *>(ctx);
			if (!s.writable_ || !s.Size(g) || s.Size(g) >= WoPspMenu::stride - 1) return;
			s.ini_.GetOrCreateSection("capacity")->Set(s.Prefix(g), s.Size(g)+1);
			if (Commit(s.ini_, s.path_)) s.rows_[g].emplace_back();
		};
		menu.rename = [](void *ctx, int g, int n, const char *value) {
			auto &s = *static_cast<StateSlots *>(ctx);
			if (n < 1 || n > s.Size(g)) return;
			const Path file = SaveState::GenerateSaveSlotPath(s.Prefix(g), n-1, "name.txt");
			if (*value ? File::WriteStringToFile(false, value, file) : (!File::Exists(file) || File::Delete(file)))
				s.rows_[g][n-1].name = value;
		};
		menu.erase = [](void *ctx, int g, int n) {
			auto &s = *static_cast<StateSlots *>(ctx);
			if (!s.writable_ || n < 1 || n > s.Size(g)) return;
			const auto prefix = s.Prefix(g);
			const auto state = SaveState::GenerateSaveSlotPath(prefix, n-1, "ppst");
			if (g == Manual && *wo_legacy_state(n-1)) {
				s.ini_.GetOrCreateSection("hiddenLegacy")->Set(std::to_string(n-1), true);
				if (!Commit(s.ini_, s.path_)) return;
			}
			if (File::Exists(state) && !File::Delete(state)) return;
			const auto image = SaveState::GenerateSaveSlotPath(prefix, n-1, "jpg");
			if (File::Exists(image)) File::Delete(image);
			auto &row = s.rows_[g][n-1];
			row.occupied = false;
			row.date.clear();
			row.order = 0;
		};
		menu.context = this;
	}
private:
	enum class Recovery { Clean, Committed, Blocked };

	static Path IndexPath(const std::string &base) {
		return GetSysDirectory(DIRECTORY_SAVESTATE) / (base + "_slots.ini");
	}

	static std::string GroupPrefix(const std::string &base, int group) {
		return base + (group == Auto ? "_auto" : group == Cycle ? "_cycle" : "");
	}

	static bool ReadIndex(IniFile &ini, const Path &file) {
		const auto old = file.WithExtraExtension(".previous");
		if (File::Exists(file) && ini.Load(file) && (ini.HasSection("order") ||
			ini.HasSection("capacity") || ini.HasSection("hiddenLegacy")))
			return true;
		if (File::Exists(old) && ini.Load(old)) return true;
		return !File::Exists(file) && !File::Exists(old);
	}

	static bool Stage(const Path &file) {
		const auto prior = file.WithExtraExtension(".rollback");
		return !File::Exists(prior) && (!File::Exists(file) || File::Rename(file, prior));
	}

	static bool Restore(const Path &file) {
		const auto prior = file.WithExtraExtension(".rollback");
		return !File::Exists(prior) || (!File::Exists(file) && File::Rename(prior, file));
	}

	static bool Retire(const Path &file, const Path &undo, bool backup) {
		const auto prior = file.WithExtraExtension(".rollback");
		if (!File::Exists(prior)) return true;
		if (!backup) return File::Delete(prior);
		if (File::Exists(undo) && !File::Delete(undo)) return false;
		return File::Rename(prior, undo);
	}

	static Recovery Recover(const std::string &base, const Path &path) {
		const auto pending = path.WithExtraExtension(".pending");
		if (!File::Exists(pending)) return Recovery::Clean;
		IniFile ini;
		if (!ini.Load(pending)) return Recovery::Blocked;
		auto *txn = ini.GetOrCreateSection("transaction");
		int group = -1, slot = -1;
		bool backup = false;
		if (!txn->Get("group", &group) || !txn->Get("slot", &slot) || !txn->Get("backup", &backup) ||
			group < Manual || group > Cycle || slot < 0 || slot >= WoPspMenu::stride - 1)
			return Recovery::Blocked;
		const auto prefix = GroupPrefix(base, group);
		const auto *order = ini.GetOrCreateSection("order");
		uint64_t sequence = 0, slotOrder = 0;
		if (!order->Get("sequence", &sequence) || !order->Get(prefix + "_" + std::to_string(slot), &slotOrder) ||
			!sequence || slotOrder != sequence)
			return Recovery::Blocked;
		const auto state = SaveState::GenerateSaveSlotPath(prefix, slot, "ppst");
		const auto temp = state.WithExtraExtension(".tmp");
		const auto image = SaveState::GenerateSaveSlotPath(prefix, slot, "jpg");
		if (File::Exists(temp)) {
			// Never remove the temp file before the journal: a second failure
			// must be distinguishable from a committed save on the next boot.
			if (!Restore(state) || !Restore(image) || !File::Delete(pending))
				return Recovery::Blocked;
			File::Delete(temp, true);
			return Recovery::Clean;
		}
		if (!File::Exists(state)) return Recovery::Blocked;
		if (!Retire(state, SaveState::GenerateSaveSlotPath(prefix, slot, "undo.ppst"), backup) ||
			!Retire(image, SaveState::GenerateSaveSlotPath(prefix, slot, "undo.jpg"), backup) ||
			!Commit(ini, path))
			return Recovery::Committed;
		// Preserve an up-to-date mirror even on FAT volumes without mtimes.
		const auto old = path.WithExtraExtension(".previous");
		if ((File::Exists(old) && !File::Delete(old)) || !File::Rename(pending, old))
			return Recovery::Committed;
		return Recovery::Clean;
	}

	static bool Commit(IniFile &ini, const Path &file) {
		// FS on the console can reject rename over an existing destination.
		const auto pending = file.WithExtraExtension(".tmp");
		const auto old = file.WithExtraExtension(".previous");
		if (!ini.Save(pending)) return false;
		if (File::Exists(file)) {
			if (File::Exists(old) && !File::Delete(old)) return false;
			if (!File::Rename(file, old)) return false;
		}
		if (File::Rename(pending, file)) return true;
		if (File::Exists(old)) File::Rename(old, file);
		woplay_core_log(4, "PSP", "Cannot update save slot index");
		return false;
	}
	bool Hidden(int slot) {
		bool hidden = false;
		ini_.GetOrCreateSection("hiddenLegacy")->Get(std::to_string(slot), &hidden);
		return hidden;
	}
	bool writable_ = false;
	std::string prefix_;
	Path path_;
	IniFile ini_;
	std::array<std::vector<Slot>,3> rows_;
};
} // namespace WoPSP
