// Copyright (c) 2012- PPSSPP Project.
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later.

#include "Common/GPU/thin3d.h"
#include "Common/System/Display.h"
#include "Common/Math/lin/matrix4x4.h"
#include "DekoPause.h"
#include "DekoEffects.h"
#include "gbastation/switch/PauseBridge.h"
#include "tico_glass.h"
#include "native_game.h"
#include "Common/System/OSD.h"
#include "Common/TimeUtil.h"
#include "gbastation/switch/Notices.h"
#include <algorithm>
#include <atomic>
#include <mutex>

namespace {
using namespace Draw;
DrawContext *context;
Pipeline *pipeline;
SamplerState *sampler;

bool InitDraw() {
	if (pipeline) return true;
	SamplerStateDesc sample{};
	sample.minFilter = sample.magFilter = TextureFilter::LINEAR;
	sample.mipFilter = TextureFilter::NEAREST;
	sample.wrapU = sample.wrapV = sample.wrapW = TextureAddressMode::CLAMP_TO_EDGE;
	sample.maxAniso = 1;
	if (!sampler) sampler = context->CreateSamplerState(sample);
	auto *layout = context->CreateInputLayout({20, {
		{SEM_POSITION, DataFormat::R32G32_FLOAT, 0},
		{SEM_TEXCOORD0, DataFormat::R32G32_FLOAT, 8},
		{SEM_COLOR0, DataFormat::R8G8B8A8_UNORM, 16},
	}});
	auto *blend = context->CreateBlendState({true, 0xF,
		BlendFactor::SRC_ALPHA, BlendFactor::ONE_MINUS_SRC_ALPHA, BlendOp::ADD,
		BlendFactor::ONE, BlendFactor::ONE_MINUS_SRC_ALPHA, BlendOp::ADD});
	auto *depth = context->CreateDepthStencilState({});
	auto *raster = context->CreateRasterState({});
	if (layout && blend && depth && raster && sampler) {
		PipelineDesc desc{Primitive::TRIANGLE_LIST,
			{context->GetVshaderPreset(VS_TEXTURE_COLOR_2D_NO_TINT), context->GetFshaderPreset(FS_TEXTURE_COLOR_2D)},
			layout, depth, blend, raster, &vsTexColBufDesc};
		pipeline = context->CreateGraphicsPipeline(desc, "WoPlay Deko UI");
	}
	if (layout) layout->Release();
	if (blend) blend->Release();
	if (depth) depth->Release();
	if (raster) raster->Release();
	return pipeline != nullptr;
}
}

extern "C" void *psp_upload(void *previous, int w, int h, const uint8_t *pixels) {
	if (!context) return nullptr;
	if (previous) {
		TextureRegionUpdate region{};
		region.w = w;
		region.h = h;
		region.data = pixels;
		region.byteStride = w * 4;
		context->UpdateTextureRegions(static_cast<Texture *>(previous), 0, &region, 1);
		return previous;
	}
	TextureDesc desc{};
	desc.width = w;
	desc.height = h;
	desc.depth = desc.mipLevels = 1;
	desc.type = TextureType::LINEAR2D;
	desc.format = DataFormat::R8G8B8A8_UNORM;
	desc.swizzle = TextureSwizzle::DEFAULT;
	desc.tag = "WoPlay UI";
	desc.initData.push_back(pixels);
	return context->CreateTexture(desc);
}
extern "C" void psp_release(void *texture) {
	static_cast<Texture *>(texture)->Release();
}
extern "C" void psp_draw(int w, int h, const void *vertices, int vertexCount, const uint16_t *indices, int indexCount,
		const WoDekoBatch *batches, int count) {
	if (!context || !InitDraw()) return;
	context->BindFramebufferAsRenderTarget(nullptr, {RPAction::KEEP, RPAction::KEEP, RPAction::KEEP}, "WoPlay menu");
	Viewport vp{};
	vp.Width = (float)w;
	vp.Height = (float)h;
	vp.MaxDepth = 1.f;
	context->SetViewport(vp);
	auto matrix = ComputeOrthoMatrix((float)w, (float)h, context->GetDeviceCaps().coordConvention);
	VsTexColUB ub{};
	memcpy(ub.WorldViewProj, matrix.getReadPtr(), sizeof(matrix));
	ub.saturation = 1.f;
	std::vector<ClippedDraw> draws;
	draws.reserve(count);
	for (int i = 0; i < count; ++i) {
		const auto &b = batches[i];
		ClippedDraw d{};
		d.indexCount = b.count;
		d.indexOffset = b.offset;
		d.clipx = b.x; d.clipy = b.y;
		d.clipw = b.width; d.cliph = b.height;
		d.pipeline = pipeline;
		d.samplerState = sampler;
		d.bindTexture = static_cast<Texture *>(b.texture);
		draws.push_back(d);
	}
	context->DrawIndexedClippedBatchUP(vertices, vertexCount, indices, indexCount, draws, &ub, sizeof(ub));
}

namespace WoPSP {
static std::mutex lock;
static WoPauseFrame frame{};
static bool visible, initialized, retiring;
static std::atomic<bool> reload{true};
void ReloadEffects() { reload = true; }

void Open(const WoPauseFrame &snapshot) {
	std::lock_guard<std::mutex> guard(lock);
	frame = snapshot;
	visible = true;
}

void Close() {
	std::lock_guard<std::mutex> guard(lock);
	visible = false;
	retiring = initialized;
	frame = {};
}

int Poll(int *index, bool *changed) {
	std::lock_guard<std::mutex> guard(lock);
	*index = frame.index;
	*changed = frame.changed;
	frame.changed = 0;
	const int action = frame.action;
	frame.action = WoNone;
	return action;
}

static void End() {
	if (initialized) wo_glass_end();
	initialized = retiring = false;
}

struct Hit {
	float x, y, right, bottom;
	double start;
	std::string id;
};
static std::vector<Hit> hits;

int DialogButton(float x, float y) {
	std::lock_guard<std::mutex> guard(lock);
	for (const auto &h : hits) {
		if (x < h.x || x >= h.right || y < h.y || y >= h.bottom) continue;
		if (h.id == "woplay_confirm") return x > .5f ? 1 : -1;
		if (h.id == "woplay_alert") return 1;
	}
	return 0;
}

bool DismissNotice(float x, float y) {
	Hit found{};
	{
		std::lock_guard<std::mutex> guard(lock);
		auto it = std::find_if(hits.begin(), hits.end(), [=](const Hit &h) {
			return x >= h.x && y >= h.y && x < h.right && y < h.bottom;
		});
		if (it == hits.end() || it->id == "woplay_alert" || it->id == "woplay_confirm") return false;
		found = *it;
	}
	g_OSD.ClickMatchingEntry(found.id, found.start, time_now_d());
	return true;
}

static NoticeKind Kind(const OnScreenDisplay::Entry &entry) {
	if (entry.id == "woplay_menu") return NoticeKind::Menu;
	if (entry.id == "woplay_alert") return NoticeKind::Alert;
	if (entry.id == "woplay_confirm") return NoticeKind::Confirm;
	switch (entry.type) {
	case OSDType::MESSAGE_CENTERED_ERROR:
	case OSDType::MESSAGE_ERROR_DUMP:
	case OSDType::MESSAGE_ERROR: return NoticeKind::Error;
	case OSDType::MESSAGE_CENTERED_WARNING:
	case OSDType::MESSAGE_WARNING: return NoticeKind::Warning;
	case OSDType::MESSAGE_SUCCESS: return NoticeKind::Success;
	case OSDType::PROGRESS_BAR: return NoticeKind::Progress;
	case OSDType::STATUS_ICON:
		if (entry.iconName == "I_ROTATE_LEFT") return NoticeKind::Load;
		if (entry.iconName == "I_ROTATE_RIGHT") return NoticeKind::Save;
		return NoticeKind::Speed;
	default: return NoticeKind::Info;
	}
}

static void Notices(int width, int height) {
	hits.clear();
	const auto entries = g_OSD.Entries();
	if (entries.empty()) return;
	const double now = time_now_d();
	WoNotice notices[3]{};
	const OnScreenDisplay::Entry *sources[3]{};
	int count = 0;
	for (const auto &entry : entries) {
		if (now < entry.startTime || now >= entry.endTime) continue;
		const auto kind = Kind(entry);
		const bool dialog = kind == NoticeKind::Alert || kind == NoticeKind::Confirm;
		if (dialog) count = 0;
		if (count == 3 || (visible && kind == NoticeKind::Menu)) continue;
		const char *label = entry.text.c_str();
		if (kind == NoticeKind::Save) label = "正在保存游戏";
		if (kind == NoticeKind::Load) label = "正在读取游戏";
		if (!*label) continue;
		const float progress = kind == NoticeKind::Progress && entry.maxValue > entry.minValue ?
			std::clamp((entry.progress-entry.minValue)/(entry.maxValue-entry.minValue), 0.f, 1.f) : -1.f;
		float alpha = (float)std::min({1.0, (now-entry.startTime)*7.0, (entry.endTime-now)*5.0});
		sources[count] = &entry;
		notices[count++] = {kind, label, entry.text2.c_str(), alpha, progress};
		if (dialog) break;
	}
	if (!count) return;
	if (!psp_notices_draw(notices, count, width, height, now)) return;
	for (int i = 0; i < count; ++i) {
		const auto &n = notices[i];
		if (n.right > n.left)
			hits.push_back({n.left, n.top, n.right, n.bottom, sources[i]->startTime, sources[i]->id});
	}
}

// PPSSPP owns the command list and waits synchronously for each menu frame.
void Compose(Draw::DrawContext *draw, int width, int height) {
	std::lock_guard<std::mutex> guard(lock);
	context = draw;
	if (retiring) End();
	if (!visible) DrawEffects(draw, width, height, reload.exchange(false));
	if (visible && !frame.action) {
		if (!initialized) woplay_core_log(2, "PSP", "WoPlay deko3d pause opened");
		initialized = true;
		frame.renderWidth = width;
		frame.renderHeight = height;
		if (!wo_deko_menu_frame(&frame)) {
			woplay_core_log(4, "PSP", "Shared pause renderer unavailable");
			frame.action = -1;
		}
	}
	Notices(width, height);
}

void Shutdown() {
	std::lock_guard<std::mutex> guard(lock);
	End();
	wo_glass_shutdown();
	psp_notices_shutdown();
	ShutdownEffects();
	if (pipeline) pipeline->Release();
	if (sampler) sampler->Release();
	pipeline = nullptr;
	sampler = nullptr;
	context = nullptr;
	hits.clear();
	reload = true;
}
}
