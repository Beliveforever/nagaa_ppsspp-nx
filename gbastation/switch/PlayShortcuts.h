#pragma once

#include <string_view>

namespace WoPSP {
struct SpeedKey {
	bool held = false;
	bool active = false;
	bool toggle = false;
	int percent = 200;

	void Configure(std::string_view mode, std::string_view rate) {
		held = active = false;
		toggle = mode == "toggle";
		percent = rate == "unlimited" ? 0 : rate == "150" ? 150 :
			rate == "300" ? 300 : rate == "400" ? 400 : 200;
	}

	bool Update(bool down, bool allowed) {
		if (!allowed)
			active = false;
		else if (!toggle)
			active = down;
		else if (down && !held)
			active = !active;
		held = down;
		return active;
	}
};

struct UndoTap {
	double generation = 0.0;
	double first = -1.0;
	bool held = true;

	bool Poll(double now, double deadline, bool zl, bool zr) {
		if (deadline != generation || now >= deadline || zr) {
			generation = deadline;
			first = -1.0;
			held = zl;
			return false;
		}
		const bool pressed = zl && !held;
		held = zl;
		if (!pressed) return false;
		if (first >= 0.0 && now - first <= 0.42) {
			first = -1.0;
			return true;
		}
		first = now;
		return false;
	}
};
}  // namespace WoPSP
