// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// The native PPSSPP renderer and the WoPlay menu are linked separately.
struct WoPspRect {
	float x, y, width, height;
};
extern "C" WoPspRect psp_layout_rect(float width, float height);

namespace woplay_psp {
extern "C" void psp_layout_reload();
bool keepLayoutAspect();
void previewLayout(const WoPspRect *frame);
}
