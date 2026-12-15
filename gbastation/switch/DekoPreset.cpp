// SPDX-License-Identifier: GPL-2.0-or-later
#include "DekoEffects.h"
#include "native_game.h"
#include "rf_shader_stack.hpp"
#include <algorithm>
#include <fstream>
#include <iterator>

extern "C" bool psp_load_slang(const char *paths, const char *parameters, std::vector<WoPSP::Layer> *layers) {
	const auto edits = nlohmann::json::parse(parameters, nullptr, false);
	const auto files = RFSlang::decode(paths);
	std::string error;
	for (size_t i = 0; i < files.size(); ++i) {
		auto &layer = layers->emplace_back();
		auto &preset = layer.preset;
		const auto &path = files[i];
		if (path.size() >= 6 && path.substr(path.size() - 6) == ".slang") {
			std::ifstream in(path);
			std::string source(std::istreambuf_iterator<char>{in}, {});
			if (!TicoSlang::PresetFromSource(path, source, preset, error)) break;
		} else if (!TicoSlang::LoadPreset(path, preset, error)) break;
		for (auto &p : preset.parameters) {
			auto it = edits.find(RFSlang::key(i, p.id));
			if (it != edits.end() && it->is_number())
				p.value = std::clamp(it->get<float>(), p.minimum, p.maximum);
		}
		for (const auto &pass : preset.passes) {
			TicoSlang::CompiledPass compiled;
			if (!TicoSlang::Compile(pass.source, compiled, error)) break;
			layer.reflection.push_back(std::move(compiled.reflection));
		}
		if (layer.reflection.size() != preset.passes.size() || preset.passes.empty()) break;
		if (i + 1 == files.size()) return true;
	}
	woplay_core_log(3, "Slang", error.empty() ? "Invalid Slang preset" : error.c_str());
	layers->clear();
	return false;
}
