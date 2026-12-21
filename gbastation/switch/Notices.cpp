// SPDX-License-Identifier: GPL-2.0-or-later
#include "Notices.h"
#include "PauseBridge.h"
#include "native_game.h"
#include "woplay/rendering/render_backend.hpp"
#include "woplay/ui_components/design_system.hpp"
#include "woplay/ui_components/binding_icons.hpp"
#include "woplay/ui_components/opacity.hpp"
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

namespace {
using namespace gbastation;

ImGuiContext *hud;
std::unique_ptr<rendering::RenderBackend> renderer;
resources::Fonts fonts;
bool failed;

// The pause worker has finished its frame before the queue thread enters here.
// Leave its ImGui context and its input state untouched.
struct ContextScope {
	ImGuiContext *previous = ImGui::GetCurrentContext();
	~ContextScope() { ImGui::SetCurrentContext(previous); }
};

const char *Icon(NoticeKind kind) {
	switch (kind) {
	case NoticeKind::Error: return resources::icon::error;
	case NoticeKind::Warning: return u8"\uE002";
	case NoticeKind::Success: return resources::icon::check;
	case NoticeKind::Save: return u8"\uE161";
	case NoticeKind::Load: return u8"\uE2C8";
	case NoticeKind::Speed: return u8"\uE01F";
	case NoticeKind::Progress: return u8"\uE863";
	default: return u8"\uE88E";
	}
}

void DrawDialog(WoNotice &item, float s) {
	auto &draw = *ImGui::GetForegroundDrawList();
	const auto size = ImGui::GetIO().DisplaySize;
	const auto &palette = ui::apple_tokens::colors::palette(true);
	const float width = 590*s, wrap = width - 64*s;
	const auto detail = fonts.text->CalcTextSizeA(18*s, 100000, wrap, item.detail);
	const float h = std::clamp(detail.y + 158*s, 218*s, size.y*.75f);
	const ImVec2 origin{(size.x-width)*.5f,(size.y-h)*.5f};
	const ui::Rect r{origin,{origin.x+width,origin.y+h}};
	ui::ScopedDrawOpacity fade(draw,item.alpha);
	draw.AddRectFilled({0,0}, size, IM_COL32(0,0,0,128));
	auto paper = ui::design::material(ui::SurfaceKind::Toast, ui::apple_tokens::MaterialRole::FrostedThick, true);
	ui::surface(draw,r,24*s,paper,s);
	ui::text(draw,fonts.text,26*s,{origin.x+32*s,origin.y+26*s},palette.textPrimary,item.text,ui::TextRole::Title);
	draw.PushClipRect({origin.x+30*s,origin.y+65*s},{r.max.x-28*s,r.max.y-85*s},true);
	draw.AddText(fonts.text,18*s,{origin.x+32*s,origin.y+70*s},palette.textSecondary,item.detail,nullptr,wrap);
	draw.PopClipRect();
	const float bottom = r.max.y - 24*s;
	const bool confirm = item.kind == NoticeKind::Confirm;
	const float mid = size.x*.5f;
	item.left = (origin.x+32*s)/size.x;
	item.right = (r.max.x-32*s)/size.x;
	item.top = (bottom-48*s)/size.y;
	item.bottom = bottom/size.y;
	auto button = [&](float a,float b,bool primary,const char *label){
		ui::Rect box{{a,bottom-48*s},{b,bottom}};
		draw.AddRectFilled(box.min,box.max,primary ? palette.accent : IM_COL32(255,255,255,24),14*s);
		ui::centeredText(draw,fonts.text,18*s,box,IM_COL32_WHITE,label);
	};
	if (confirm)
		button(origin.x+32*s, mid-7*s,false,"B   取消");
	button(confirm ? mid+7*s : origin.x+32*s,r.max.x-32*s,true,confirm ? "A   确认" : "A   返回");
}

void Draw(WoNotice &item, float &y, float s, double now) {
	if (item.kind == NoticeKind::Alert || item.kind == NoticeKind::Confirm)
		return DrawDialog(item,s);
	auto &draw = *ImGui::GetForegroundDrawList();
	const auto size = ImGui::GetIO().DisplaySize;
	if (item.kind == NoticeKind::Rate) {
		const auto measured = fonts.text->CalcTextSizeA(ui::fontSize(18*s), 10000, 0, item.text);
		const ImVec2 pos{size.x - measured.x - 44*s, 16*s};
		const ImVec2 end{size.x - 16*s, pos.y + measured.y + 14*s};
		constexpr auto color = IM_COL32(121,203,255,255);
		draw.AddRectFilled(pos, end, IM_COL32(12,20,30,240), 9*s);
		draw.AddRect(pos, end, color, 9*s);
		ui::text(draw, fonts.text, 18*s, {pos.x+14*s,pos.y+7*s}, color, item.text);
		return;
	}
	const bool shortcut = item.kind == NoticeKind::Menu;
	const bool progress = item.kind == NoticeKind::Progress;
	const bool detail = item.detail && *item.detail;
	const float mainSize = ui::fontSize(18*s);
	const float maxText = std::min(size.x*.68f, 540*s);
	const auto title = fonts.text->CalcTextSizeA(mainSize, 100000, maxText, item.text);
	const auto sub = detail ? fonts.text->CalcTextSizeA(15*s, 100000, maxText, item.detail) : ImVec2();
	const bool compact = !shortcut && !progress && !detail && title.y <= mainSize+1;
	const float textWidth = std::max(title.x, sub.x);
	const float w = shortcut ? 222*s : std::max(progress ? 340*s : 170*s, textWidth + 88*s);
	const float h = compact || shortcut ? 54*s : std::min(size.y*.45f,
		std::max(56*s, title.y + 30*s + (detail ? sub.y + 6*s : 0) + (progress ? 15*s : 0)));
	const float right = size.x - (28 - 12*(1-item.alpha))*s;
	const ui::Rect r{{right-w, y-h}, {right, y}};
	if (r.min.y < 8*s) return;
	item.left = r.min.x/size.x; item.right = r.max.x/size.x;
	item.top = r.min.y/size.y; item.bottom = r.max.y/size.y;
	y = r.min.y - 10*s;

	ui::ScopedDrawOpacity opacity(draw, item.alpha);
	const auto &palette = ui::apple_tokens::colors::palette(true);
	const auto ink = palette.textPrimary;
	if (compact) {
		ui::toast(draw, r, fonts, item.text, s, Icon(item.kind), ink, true);
		return;
	}
	auto surface = ui::design::material(ui::SurfaceKind::Toast, ui::apple_tokens::MaterialRole::FrostedThick, true);
	ui::surface(draw, r, 15*s, surface, s);
	if (shortcut) {
		ui::centeredText(draw, fonts.text, 18*s, {r.min,{r.min.x+122*s,r.max.y}}, ink, item.text);
		ui::binding_icons::draw(draw, {{r.min.x+112*s,r.min.y},{r.max.x-20*s,r.max.y-16*s}},
			fonts, s, WoPSP::MenuShortcut(), ink, false, [](const char *,const char *fallback){return std::string(fallback);}, false);
		return;
	}
	const auto accent = item.kind == NoticeKind::Error ? palette.danger :
		item.kind == NoticeKind::Warning ? palette.warning :
		item.kind == NoticeKind::Success ? palette.success : palette.accent;
	ui::centeredText(draw, fonts.icons, 24*s, {r.min,{r.min.x+57*s,r.min.y+52*s}}, accent, Icon(item.kind), ui::TextRole::Icon);
	const float x = r.min.x + 58*s;
	draw.PushClipRect({x,r.min.y+6*s},{r.max.x-12*s,r.max.y-7*s},true);
	draw.AddText(fonts.text,mainSize,{x,r.min.y+14*s},ink,item.text,nullptr,maxText);
	if (detail)
		draw.AddText(fonts.text,15*s,{x,r.min.y+20*s+title.y},palette.textSecondary,item.detail,nullptr,maxText);
	if (progress) {
		const float width = r.max.x - x - 22*s, top = r.max.y - 18*s;
		const float start = item.progress < 0 ? .35f * (1 - std::cos(float(now)*4)) : 0;
		const float length = item.progress < 0 ? .3f : item.progress;
		draw.AddRectFilled({x,top},{x+width,top+4*s},IM_COL32(255,255,255,50),2*s);
		if (length > 0)
			draw.AddRectFilled({x+width*start,top},{x+width*(start+length),top+4*s},accent,2*s);
	}
	draw.PopClipRect();
}
}

extern "C" bool psp_notices_draw(WoNotice *items, int count, int width, int height, double now) {
	if (failed || width <= 0 || height <= 0) return false;
	ContextScope scope;
	if (!hud) {
		hud = ImGui::CreateContext();
		ImGui::SetCurrentContext(hud);
		ImGui::GetIO().IniFilename = nullptr;
		ImGui::GetIO().LogFilename = nullptr;
		renderer = rendering::createRenderBackend();
		resources::Assets assets(std::string(wo_module_dir()) + "/ui/assets");
		if (!renderer->initialize(nullptr,*hud) || !assets.loadFonts(fonts)) {
			woplay_core_log(4,"PSP","Unable to initialize WoPlay notifications");
			failed = true;
			return false;
		}
	}
	ImGui::SetCurrentContext(hud);
	ImGui::GetIO().DisplaySize = ImVec2(float(width),float(height));
	if (!renderer->beginFrame({{unsigned(width),unsigned(height)}})) return false;
	ImGui::NewFrame();
	const float scale = std::min(width/1280.f,height/720.f);
	float y = height-26*scale;
	for (int i=0; i<count; ++i)
		Draw(items[i], y, scale, now);
	ImGui::Render();
	renderer->renderDrawData(*ImGui::GetDrawData());
	return renderer->present();
}

extern "C" void psp_notices_shutdown() {
	if (!hud) return;
	ContextScope scope;
	ImGui::SetCurrentContext(hud);
	renderer.reset();
	ImGui::DestroyContext(hud);
	hud = nullptr;
	fonts = {};
	failed = false;
}
