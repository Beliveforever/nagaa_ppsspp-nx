// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "../../../woplay-snes9x/tico/TicoSlang.h"

namespace Draw { class DrawContext; }
namespace WoPSP {
struct Layer {
	TicoSlang::Preset preset;
	std::vector<TicoSlang::Reflection> reflection;
};
void DrawEffects(Draw::DrawContext *draw, int width, int height, bool reload);
void ShutdownEffects();
}
// The menu archive has a private glslang build. Pass only owned preset data
// and reflection metadata to PPSSPP, which compiles native deko3d shaders.
extern "C" bool psp_load_slang(const char *paths, const char *parameters, std::vector<WoPSP::Layer> *layers);
