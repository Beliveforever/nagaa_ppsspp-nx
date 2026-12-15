// SPDX-License-Identifier: GPL-2.0-or-later
#include "DekoEffects.h"
#include "DekoPause.h"
#include "Common/GPU/Deko3D/DekoContext.h"
#include "Common/Render/ManagedTexture.h"
#include "native_game.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace WoPSP {
namespace {
using namespace Draw;
struct Release {
	template<class T> void operator()(T *obj) const { obj->Release(); }
};
template<class T> using Handle = std::unique_ptr<T, Release>;
struct Pass {
	Handle<Framebuffer> output;
	Handle<Pipeline> pipeline;
	Handle<SamplerState> sampler;
	std::vector<uint8_t> push, ubo;
};
struct Chain {
	Layer layer;
	std::vector<Pass> passes;
	std::map<std::string, Handle<Draw::Texture>> textures;
};
std::vector<Chain> chains;
Handle<Framebuffer> original;
Handle<Draw::Texture> overlay;
int width, height;
bool above;
uint32_t frames;

struct Vertex { float x, y, z, w, u, v; };
static constexpr Vertex quad[] = {
	{0,0,0,1,0,0}, {1,0,0,1,1,0}, {0,1,0,1,0,1},
	{0,1,0,1,0,1}, {1,0,0,1,1,0}, {1,1,0,1,1,1},
};

int Size(int src, int screen, TicoSlang::ScaleType type, float scale, bool last) {
	using TicoSlang::ScaleType;
	if (type == ScaleType::Unset) return last ? screen : src;
	const int base = type == ScaleType::Absolute ? 1 : type == ScaleType::Viewport ? screen : src;
	return std::isfinite(scale) ? int(std::clamp(std::round(scale * base), 1.f, 4096.f)) : src;
}

bool Build(DrawContext *draw, std::vector<Layer> &layers) {
	Handle<InputLayout> layout(draw->CreateInputLayout({sizeof(Vertex), {
		{0, DataFormat::R32G32B32A32_FLOAT, 0}, {1, DataFormat::R32G32_FLOAT, 16}}}));
	Handle<BlendState> blend(draw->CreateBlendState({false, 0xf}));
	Handle<RasterState> raster(draw->CreateRasterState({}));
	Handle<DepthStencilState> depth(draw->CreateDepthStencilState({}));
	original.reset(draw->CreateFramebuffer({width, height, 1, 1, 0, false, "WoPlay input"}));
	if (!original || !layout || !blend || !raster || !depth) return false;
	int w = width, h = height;
	for (auto &layer : layers) {
		auto &chain = chains.emplace_back();
		chain.layer = std::move(layer);
		const auto &preset = chain.layer.preset;
		for (const auto &tex : preset.textures) {
			auto &image = chain.textures[tex.name];
			image.reset(CreateTextureFromFile(draw, tex.path.c_str(), ImageFileType::DETECT, tex.mipmap));
			if (!image) return false;
		}
		for (size_t i = 0; i < preset.passes.size(); ++i) {
			auto &pass = chain.passes.emplace_back();
			const auto &cfg = preset.passes[i];
			const auto &info = chain.layer.reflection[i];
			if (info.uboSize > 65536 || info.pushSize > 65536 || info.uboBinding >= 7) return false;
			for (const auto &s : info.samplers) if (s.binding >= MAX_TEXTURE_SLOTS) return false;
			pass.ubo.resize(info.uboSize);
			pass.push.resize(info.pushSize);
			const bool last = i + 1 == preset.passes.size();
			w = Size(w, width, cfg.scaleTypeX, cfg.scaleX, last);
			h = Size(h, height, cfg.scaleTypeY, cfg.scaleY, last);
			pass.output.reset(draw->CreateFramebuffer({w, h, 1, 1, 0, false, "WoPlay Slang"}));
			SamplerStateDesc sample{};
			sample.magFilter = sample.minFilter = cfg.filterLinear ? TextureFilter::LINEAR : TextureFilter::NEAREST;
			sample.mipFilter = TextureFilter::NEAREST;
			using TicoSlang::WrapMode;
			sample.wrapU = sample.wrapV = sample.wrapW =
				cfg.wrap == WrapMode::Repeat ? TextureAddressMode::REPEAT :
				cfg.wrap == WrapMode::MirroredRepeat ? TextureAddressMode::REPEAT_MIRROR :
				cfg.wrap == WrapMode::ClampToEdge ? TextureAddressMode::CLAMP_TO_EDGE : TextureAddressMode::CLAMP_TO_BORDER;
			sample.maxAniso = 1;
			pass.sampler.reset(draw->CreateSamplerState(sample));
			Handle<ShaderModule> vs(Deko3DCreateEmulationShader(draw, ShaderStage::Vertex, cfg.source.vertex, "Slang VS"));
			Handle<ShaderModule> fs(Deko3DCreateEmulationShader(draw, ShaderStage::Fragment, cfg.source.fragment, "Slang FS"));
			if (!vs || !fs || !pass.sampler || !pass.output) return false;
			pass.pipeline.reset(draw->CreateGraphicsPipeline({Primitive::TRIANGLE_LIST, {vs.get(), fs.get()},
				layout.get(), depth.get(), blend.get(), raster.get(), nullptr}, "WoPlay Slang"));
			if (!pass.pipeline) return false;
		}
	}
	return true;
}

void Reload(DrawContext *draw, int w, int h) {
	ShutdownEffects();
	width = w;
	height = h;
	if (!strcmp(wo_option("overlayEnabled", "false"), "true")) {
		int iw = 0, ih = 0;
		auto *rgba = wo_load_overlay_rgba(wo_option("overlayPath", ""), &iw, &ih);
		if (rgba) {
			overlay.reset(static_cast<Draw::Texture *>(psp_upload(nullptr, iw, ih, rgba)));
			free(rgba);
		}
		above = strcmp(wo_option("overlayLayer", "above"), "below") != 0;
		if (!overlay) woplay_core_log(3, "Overlay", "Cannot load overlay");
	}
	if (strcmp(wo_option("shaderEnabled", "false"), "true")) return;
	std::vector<Layer> layers;
	const std::string paths = wo_option("shaderPreset", "");
	if (paths.empty() || !psp_load_slang(paths.c_str(), wo_option("shaderParameters", "{}"), &layers)) return;
	if (!Build(draw, layers)) {
		woplay_core_log(3, "Slang", "Cannot build deko3d passes, preserving game output");
		chains.clear();
		original.reset();
	} else {
		woplay_core_log(2, "Slang", "Loaded deko3d shader chain");
	}
}

void DrawChain(DrawContext *draw) {
	draw->CopyFramebufferImage(nullptr,0,0,0,0,original.get(),0,0,0,0,width,height,1,Aspect::COLOR_BIT,"WoPlay copy");
	auto *src = original.get();
	for (auto &chain : chains) {
		auto *input = src;
		const auto &preset = chain.layer.preset;
		for (size_t i = 0; i < chain.passes.size(); ++i) {
			auto &pass = chain.passes[i];
			const auto &info = chain.layer.reflection[i];
			const auto &cfg = preset.passes[i];
			auto *dst = pass.output.get();
			const int w = dst->Width(), h = dst->Height();
			auto resolve = [&](const std::string &key) {
				if (key == "Original") return input;
				for (size_t j = 0; j < i; ++j)
					if (key == "PassOutput" + std::to_string(j) || key == preset.passes[j].alias)
						return chain.passes[j].output.get();
				return src;
			};
			draw->BindFramebufferAsRenderTarget(dst, {RPAction::DONT_CARE, RPAction::DONT_CARE, RPAction::DONT_CARE}, "Slang");
			draw->BindPipeline(pass.pipeline.get());
			draw->SetViewport({0, 0, float(w), float(h), 0, 1});
			draw->SetScissorRect(0, 0, w, h);
			for (const auto &s : info.samplers) {
				auto *sampler = pass.sampler.get();
				draw->BindSamplerStates(s.binding, 1, &sampler);
				auto it = chain.textures.find(s.name);
				if (it != chain.textures.end()) draw->BindTexture(s.binding, it->second.get());
				else draw->BindFramebufferAsTexture(resolve(s.name), s.binding, Aspect::COLOR_BIT, 0);
			}
			for (const auto &m : info.members) {
				auto &bytes = m.inPushConstant ? pass.push : pass.ubo;
				if (m.offset > bytes.size() || m.size > bytes.size()-m.offset || m.size < 4) continue;
				auto *data = bytes.data()+m.offset;
				if (m.name == "MVP" && m.size >= 64) {
					const float matrix[]{2,0,0,0, 0,2,0,0, 0,0,1,0, -1,-1,0,1};
					memcpy(data, matrix, 64);
				} else if (m.name == "FrameCount") {
					uint32_t frame = cfg.frameCountMod ? frames % cfg.frameCountMod : frames;
					memcpy(data, &frame, 4);
				} else if (m.name == "FrameDirection" || m.name == "TotalSubFrames" || m.name == "CurrentSubFrame") {
					const uint32_t one = 1;
					memcpy(data, &one, 4);
				} else if (m.size >= 16 && m.name.find("Size") != std::string::npos) {
					float x = float(w), y = float(h);
					if (m.name == "FinalViewportSize") { x = float(width); y = float(height); }
					else if (m.name != "OutputSize") {
						auto key = m.name;
						key.erase(key.find("Size"), 4);
						auto *fb = resolve(key);
						x = float(fb->Width()); y = float(fb->Height());
					}
					const float dim[]{x, y, 1.f/x, 1.f/y};
					memcpy(data, dim, 16);
				} else {
					for (const auto &p : preset.parameters) if (p.id == m.name) memcpy(data, &p.value, 4);
				}
			}
			if (!pass.ubo.empty()) Deko3DBindUniform(draw, info.uboBinding, pass.ubo.data(), pass.ubo.size());
			if (!pass.push.empty()) Deko3DBindUniform(draw, 7, pass.push.data(), pass.push.size());
			draw->DrawUP(quad, 6);
			src = dst;
		}
	}
	draw->BlitFramebuffer(src, 0,0,src->Width(),src->Height(), nullptr,0,0,width,height,Aspect::COLOR_BIT,FB_BLIT_LINEAR,"WoPlay output");
	++frames;
}

void DrawOverlay() {
	struct V { float x, y, u, v; uint32_t color; };
	const float w = float(width), h = float(height);
	const V vertices[]{{0,0,0,0,~0u}, {w,0,1,0,~0u}, {w,h,1,1,~0u}, {0,h,0,1,~0u}};
	const uint16_t indices[]{0,1,2,0,2,3};
	auto rect = [&](int x, int y, int rw, int rh) {
		if (rw <= 0 || rh <= 0) return;
		WoDekoBatch batch{overlay.get(), 0, 6, int16_t(x), int16_t(y), int16_t(rw), int16_t(rh)};
		psp_draw(width, height, vertices, 4, indices, 6, &batch, 1);
	};
	if (above) rect(0, 0, width, height);
	else {
		const int x = std::max(0, int((w-h*480/272)/2));
		const int y = std::max(0, int((h-w*272/480)/2));
		rect(0, 0, x, height); rect(width-x, 0, x, height);
		rect(0, 0, width, y); rect(0, height-y, width, y);
	}
}
}

void DrawEffects(DrawContext *draw, int w, int h, bool reload) {
	if (reload || width != w || height != h) Reload(draw, w, h);
	if (!chains.empty()) DrawChain(draw);
	if (overlay) DrawOverlay();
}

void ShutdownEffects() {
	chains.clear();
	original.reset();
	overlay.reset();
	frames = width = height = 0;
}
}
