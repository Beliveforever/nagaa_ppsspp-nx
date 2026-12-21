// Copyright (c) 2012- PPSSPP Project.
#pragma once

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace WoPSP {
namespace fs = std::filesystem;

// The database is shared. Only the current disc's decoded codes live in memory.
class CheatDatabase {
public:
	struct Entry {
		CheatCode code;
		std::string key;
		bool enabled;
		bool ini;
	};

	static std::string Disc(std::string_view input) {
		std::string id;
		for (char c : input) {
			if (c == '-' && id.size() == 4 && input.size() == 10) continue;
			if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
			if (!(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9')) return {};
			id += c;
		}
		return id.size() == 9 ? id : std::string();
	}

	void Open(fs::path stick, std::string_view gameID) {
		*this = {};
		if (stick.filename().empty()) stick = stick.parent_path();
		const auto core = stick.parent_path().parent_path();
		const auto id = Disc(gameID);
		if (id.empty() || stick.filename() != "memstick" || core.filename() != "ppsspp" ||
			core.parent_path().filename() != "system") return;
		disc_ = id;
		database_ = core.parent_path() / "psp" / "cheat.db";
		index_ = core / "cache" / "cheat-db-v1.idx";
		auto dir = stick / "PSP" / "Cheats";
		state_ = dir / (id + ".woplay");
		auto previous = state_;
		previous += ".previous";
		std::error_code ec;
		ini_ = database_.parent_path() / (id + ".ini");
		if (!fs::is_regular_file(ini_, ec)) {
			ini_ = dir / (id + ".ini");
			legacy_ = fs::is_regular_file(ini_, ec);
		}
		if (!fs::exists(state_, ec) && fs::is_regular_file(previous, ec))
			fs::rename(previous, state_, ec);
		std::ifstream in(state_, std::ios::binary);
		char buffer[64];
		while (in.getline(buffer, sizeof(buffer)) && selected_.size() < 16384) {
			const auto line = Trim(buffer);
			if (line == "master=0") master_ = false;
			else if (line == "master=1") master_ = true;
			else if (line == "legacy=1") imported_ = true;
			else if (line.size() == 16 && line.find_first_not_of("0123456789abcdef") == std::string::npos)
				selected_.emplace(line);
		}
		// Don't scan a large library at boot when no database codes were selected.
		if (!selected_.empty() || (legacy_ && !imported_)) Load();
	}

	void SetLocalCodes(std::string_view codes) {
		if (!Active() || codes == localCodes_) return;
		localCodes_ = codes;
		loaded_ = false;
		entries_.clear();
		enabled_ = 0;
		if (!selected_.empty() || (legacy_ && !imported_)) Load();
	}

	bool Active() const { return !disc_.empty(); }
	const char *DiscId() const { return disc_.c_str(); }
	bool Legacy() const { return legacy_; }
	bool Master(bool fallback) const { return master_.value_or(fallback); }
	bool HasEnabled() const { return enabled_ != 0; }
	const std::vector<Entry> &Entries() {
		Load();
		return entries_;
	}

	bool SetMaster(bool enabled) {
		if (!Save(enabled, selected_)) return false;
		master_ = enabled;
		return true;
	}

	bool Toggle(size_t index) {
		if (index >= entries_.size()) return false;
		auto &entry = entries_[index];
		auto next = selected_;
		if (entry.enabled) next.erase(entry.key);
		else next.insert(entry.key);
		if (!Save(master_, next)) return false;
		selected_.swap(next);
		imported_ |= legacy_;
		const bool enabled = !entry.enabled;
		for (auto &row : entries_) {
			if (row.key != entry.key) continue;
			row.enabled = enabled;
			if (enabled) ++enabled_;
			else --enabled_;
		}
		return true;
	}

	void AppendEnabled(std::vector<CheatCode> &out) const {
		if (!enabled_) return;
		std::set<std::string_view> applied;
		for (const auto &entry : entries_)
			if (entry.enabled && applied.insert(entry.key).second) out.push_back(entry.code);
	}

private:
	// Keep switches stable across database reordering and translations. Changed
	// instructions get a different key, so an update can't activate a new code.
	static std::string Key(const CheatCode &code) {
		uint64_t h = 14695981039346656037ULL;
		auto mix = [&](uint32_t n) {
			for (int i = 0; i < 4; ++i) {
				h = (h ^ (n & 255)) * 1099511628211ULL;
				n >>= 8;
			}
		};
		mix(static_cast<uint32_t>(code.format));
		for (const auto &line : code.lines) {
			mix(line.part1);
			mix(line.part2);
		}
		std::string result(16, '0');
		for (int i = 15; i >= 0; --i, h >>= 4)
			result[i] = "0123456789abcdef"[h & 15];
		return result;
	}

	static std::string_view Trim(std::string_view text) {
		const auto first = text.find_first_not_of(" \r\t\n");
		if (first == text.npos) return {};
		return text.substr(first, text.find_last_not_of(" \r\t\n") - first + 1);
	}

	static bool Word(std::string_view &s, uint32_t &result) {
		s = Trim(s);
		if (s.substr(0, 2) == "0x" || s.substr(0, 2) == "0X") s.remove_prefix(2);
		if (s.empty()) return false;
		const auto parsed = std::from_chars(s.data(), s.data() + s.size(), result, 16);
		if (parsed.ec != std::errc()) return false;
		s.remove_prefix(parsed.ptr - s.data());
		return true;
	}

	// The Windows host applies manually imported codes itself.
	enum class Source { Custom, Database, Ini };
	void Read(std::istream &in, Source source, std::set<std::string> &seen, bool single = false, std::ostream *index = nullptr) {
		if (!in) return;
		const bool ini = source == Source::Ini;
		bool match = source != Source::Database, invalid = false, nonzero = false, preset = false;
		CheatCode code;
		auto flush = [&] {
			if (!invalid && nonzero && !code.name.empty()) {
				const auto key = Key(code);
				if (seen.insert(key).second && source != Source::Custom) {
					if (ini && legacy_ && !imported_ && preset) selected_.insert(key);
					const bool enabled = selected_.count(key) != 0;
					entries_.push_back({std::move(code), key, enabled, ini});
					if (enabled) ++enabled_;
				}
			}
			code = {};
			invalid = nonzero = false;
		};
		char buffer[2048];
		size_t lines = 0;
		std::streamoff offset = 0;
		bool started = false;
		while (entries_.size() < 16384 && lines < 262144) {
			const auto begin = offset;
			in.getline(buffer, sizeof(buffer));
			offset += in.gcount();
			if (!in) {
				if (in.eof() || in.bad()) break;
				in.clear();
				in.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
				offset += in.gcount();
				if (Trim(buffer).substr(0, 2) == "_S") {
					flush();
					match = false;
				} else if (!code.name.empty()) {
					invalid = true;
				}
				continue;
			}
			auto line = Trim(buffer);
			if (line.substr(0, 3) == "\xef\xbb\xbf") line = Trim(line.substr(3));
			if (line.size() < 2 || line[0] != '_') continue;
			const auto kind = line[1];
			if (kind == 'S') {
				flush();
				if (single && started) return;
				started = true;
				const auto id = Disc(Trim(line.substr(2)));
				if (index && !id.empty()) *index << id << ' ' << begin << '\n';
				match = id == disc_;
			} else if (match && kind == 'C') {
				flush();
				if (line.size() >= 5 && line[2] >= '0' && line[2] <= '9') {
					code.name = Trim(line.substr(3));
					preset = line[2] == '1';
				}
			} else if (match && !code.name.empty() && kind != 'G') {
				const auto format = kind == 'M' ? CheatCodeFormat::PSPAR : CheatCodeFormat::CwCheat;
				CheatLine pair{};
				auto data = line.substr(2);
				if ((kind != 'L' && kind != 'M') || code.lines.size() >= 4096 ||
					(!code.lines.empty() && format != code.format) || !Word(data, pair.part1) ||
					data.empty() || (data.front() != ' ' && data.front() != '\t') || !Word(data, pair.part2)) {
					invalid = true;
					continue;
				}
				data = Trim(data);
				if (!data.empty() && data.front() != '#' && data.substr(0, 2) != "//") invalid = true;
				code.format = format;
				nonzero |= pair.part1 != 0 || pair.part2 != 0;
				code.lines.push_back(pair);
				++lines;
			}
		}
		if (in.eof()) flush();
	}

	// Cache byte offsets, never instructions. Verify every hit against the _S
	// header so even a stale index cannot apply another region's cheats.
	bool Lookup(std::ifstream &db, const std::string &stamp, std::set<std::string> &seen) {
		std::ifstream index(index_, std::ios::binary);
		std::string header;
		if (!std::getline(index, header) || header != stamp) return false;
		std::string id;
		std::streamoff offset;
		std::vector<std::streamoff> hits;
		while (index >> id && id != "end") {
			if (!(index >> offset) || offset < 0 || hits.size() > 4096) return false;
			if (id == disc_) hits.push_back(offset);
		}
		if (id != "end") return false;
		for (auto pos : hits) {
			db.clear();
			db.seekg(pos);
			char buffer[2048];
			if (!db.getline(buffer, sizeof(buffer))) return false;
			auto line = Trim(buffer);
			if (line.substr(0, 3) == "\xef\xbb\xbf") line = Trim(line.substr(3));
			if (line.substr(0, 2) != "_S" || Disc(Trim(line.substr(2))) != disc_) return false;
		}
		for (auto pos : hits) {
			db.clear();
			db.seekg(pos);
			Read(db, Source::Database, seen, true);
		}
		return true;
	}

	void ReadDatabase(std::set<std::string> &seen) {
		std::ifstream db(database_, std::ios::binary);
		if (!db) return;
		std::error_code ec;
		auto bytes = fs::file_size(database_, ec);
		if (ec || bytes < 1024 * 1024) return Read(db, Source::Database, seen);
		const auto modified = fs::last_write_time(database_, ec);
		if (ec) return Read(db, Source::Database, seen);
		auto stamp = std::to_string(bytes) + " " + std::to_string(modified.time_since_epoch().count());
		if (Lookup(db, stamp, seen)) return;
		db.clear();
		db.seekg(0);
		fs::create_directories(index_.parent_path(), ec);
		std::ofstream index(index_, std::ios::binary | std::ios::trunc);
		index << stamp << '\n';
		Read(db, Source::Database, seen, false, &index);
		if (db.eof()) index << "end\n";
	}

	void Load() {
		if (loaded_ || !Active()) return;
		loaded_ = true;
		std::set<std::string> seen;
		if (!localCodes_.empty()) {
			std::istringstream local(localCodes_);
			Read(local, Source::Custom, seen);
		}
		// Deduplicate within a column, but keep aliases visible across columns.
		std::ifstream ini(ini_, std::ios::binary);
		auto iniSeen = seen;
		Read(ini, Source::Ini, iniSeen);
		ReadDatabase(seen);
	}

	bool Save(std::optional<bool> master, const std::set<std::string> &selected) const {
		if (!Active()) return false;
		std::error_code ec;
		fs::create_directories(state_.parent_path(), ec);
		if (ec) return false;
		auto temp = state_;
		temp += ".tmp";
		std::ofstream out(temp, std::ios::binary | std::ios::trunc);
		if (master) out << "master=" << (*master ? '1' : '0') << '\n';
		if (legacy_ || imported_) out << "legacy=1\n";
		for (const auto &key : selected) out << key << '\n';
		out.close();
		if (out) {
			// Some Switch filesystems refuse to rename over an existing file.
			auto previous = state_;
			previous += ".previous";
			const bool replace = fs::is_regular_file(state_, ec);
			if (replace) {
				fs::remove(previous, ec);
				fs::rename(state_, previous, ec);
				if (ec) {
					fs::remove(temp, ec);
					return false;
				}
			}
			fs::rename(temp, state_, ec);
			if (!ec) {
				if (replace) fs::remove(previous, ec);
				return true;
			}
			if (replace) fs::rename(previous, state_, ec);
		}
		fs::remove(temp, ec);
		return false;
	}

	fs::path database_, state_, index_, ini_;
	bool legacy_ = false, imported_ = false;
	std::string disc_, localCodes_;
	std::set<std::string> selected_;
	std::optional<bool> master_;
	std::vector<Entry> entries_;
	size_t enabled_ = 0;
	bool loaded_ = false;
};
}  // namespace WoPSP
