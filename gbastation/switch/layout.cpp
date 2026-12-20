// SPDX-License-Identifier: GPL-2.0-or-later
#include "psp_layout.h"
#include "native_game.h"
#include "woplay/emulation/session.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string_view>

namespace {
struct Layout {
	bool fill = false;
	int multiple = -1;
	bool keepAspect = true;
	std::optional<WoPspRect> custom;
};

std::mutex mutex;
Layout layout;
std::optional<WoPspRect> preview;
}

namespace woplay_psp {
extern "C" void psp_layout_reload() {
	Layout next;
	const std::string_view mode = wo_option("psp.layout.mode", "fit");
	if (mode == "fill") {
		next.fill = true;
	} else if (mode == "integer") {
		next.multiple = std::clamp(std::atoi(wo_option("psp.layout.integer", "0")), 0, 8);
	} else if (mode == "custom") {
		using gbastation::emulation::Json;
		auto frame = Json::parse(wo_option("psp.layout.customFrame", "{}"), nullptr, false);
		if (frame.is_object() && frame["x"].is_number() && frame["y"].is_number() &&
			frame["width"].is_number() && frame["height"].is_number()) {
			const auto w = std::clamp(frame["width"].get<float>(), 0.f, 1.f);
			const auto h = std::clamp(frame["height"].get<float>(), 0.f, 1.f);
			if (w > 0 && h > 0)
				next.custom = WoPspRect{std::clamp(frame["x"].get<float>(), 0.f, 1.f - w),
					std::clamp(frame["y"].get<float>(), 0.f, 1.f - h), w, h};
			next.keepAspect = frame["keepAspect"] != false;
		}
	}
	std::lock_guard<std::mutex> guard(mutex);
	layout = next;
}

bool keepLayoutAspect() {
	std::lock_guard<std::mutex> guard(mutex);
	return layout.keepAspect;
}

void previewLayout(const WoPspRect *frame) {
	std::lock_guard<std::mutex> guard(mutex);
	if (frame) preview = *frame;
	else preview.reset();
}
}

// Use the PSP LCD size, independent of the internal rendering resolution.
// Read a snapshot here, never the mutable menu option map on the GPU thread.
extern "C" WoPspRect psp_layout_rect(float width, float height) {
	std::lock_guard<std::mutex> guard(mutex);
	const auto &custom = preview ? preview : layout.custom;
	if (custom) {
		const float x = std::floor(custom->x * width);
		const float y = std::floor(custom->y * height);
		return {x, y, std::max(1.f, std::round((custom->x + custom->width) * width) - x),
			std::max(1.f, std::round((custom->y + custom->height) * height) - y)};
	}
	if (layout.fill) return {0, 0, width, height};
	float scale = std::min(width / 480.f, height / 272.f);
	if (layout.multiple >= 0 && scale >= 1.f) {
		scale = std::floor(scale);
		if (layout.multiple) scale = std::min(scale, float(layout.multiple));
	}
	const float w = std::round(480.f * scale);
	const float h = std::round(272.f * scale);
	return {std::floor((width - w) * .5f), std::floor((height - h) * .5f), w, h};
}
