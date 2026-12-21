#include "UI/WoPlayPauseScreen.h"
#include "Common/System/OSD.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <cmath>
#include <cctype>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Common/File/FileUtil.h"
#include "Common/GPU/GraphicsContext.h"
#include "Common/GPU/Vulkan/SwitchLSFG.h"
#include "Common/System/Display.h"
#include "Common/System/NativeApp.h"
#include "Common/System/Request.h"
#include "Common/TimeUtil.h"
#include "Common/UI/Context.h"
#include "Common/UI/ScreenManager.h"
#include "Common/UI/View.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "Core/MIPS/MIPS.h"
#include "Core/CwCheat.h"
#include "gbastation/psp_cheat_bridge.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/HLE/sceDisplay.h"
#include "Core/HLE/sceNet.h"
#include "Core/HW/Display.h"
#include "Core/System.h"
#include "Core/KeyMap.h"
#include "Core/RetroAchievements.h"
#include "Core/SaveState.h"
#include "GPU/Common/Overlay.h"
#include "GPU/Common/PostShader.h"
#include "UI/PauseScreen.h"
#include "UI/SettingsPage.h"
#include "UI/Settings/MainSettingsPages.h"
#include "ext/imgui/imgui.h"
#include "ext/imgui/imgui_impl_thin3d.h"
#include "native_game.h"
#include "gbastation/switch/PauseBridge.h"
#include "tico_glass.h"
#include "gbastation/switch/StateSlots.h"
#include "Core/MemMap.h"

namespace {

constexpr ImU32 Ink = IM_COL32(244, 247, 252, 255);
constexpr ImU32 Muted = IM_COL32(190, 202, 222, 255);
constexpr ImU32 Accent = IM_COL32(108, 225, 255, 255);
constexpr ImU32 Rose = IM_COL32(255, 126, 169, 255);

struct ImGuiContextScope {
	explicit ImGuiContextScope(ImGuiContext *context) : previous(ImGui::GetCurrentContext()) { ImGui::SetCurrentContext(context); }
	~ImGuiContextScope() { ImGui::SetCurrentContext(previous); }
	ImGuiContext *previous;
};

enum class Page { Home, Save, Load, Cheats, Controls, Settings, Confirm, NativeSettings, Option };

struct MenuRow {
	const char *icon;
	std::string label;
	std::string info;
	std::function<void()> action;
	bool enabled = true;
	std::function<void(int)> adjust = {};
	std::string hint = {};
};

struct Hit {
	ImVec2 min;
	ImVec2 max;
	int index;
};

class WoPlayPrompt final : public Screen {
public:
	WoPlayPrompt(const std::string &title, const std::string &detail, std::function<void()> confirm)
		: confirm_(std::move(confirm)), id_(confirm_ ? "woplay_confirm" : "woplay_alert") {
		g_OSD.CancelById("woplay_menu");
		g_OSD.Show(OSDType::MESSAGE_CENTERED_WARNING, title, detail, 86400.f, id_);
	}
	~WoPlayPrompt() override { g_OSD.CancelById(id_); }
	const char *tag() const override { return "WoPlayPrompt"; }
	bool isTransparent() const override { return true; }
	ScreenRenderFlags render(ScreenRenderMode) override {
		screenManager()->getUIContext()->Flush();
		return ScreenRenderFlags::NONE;
	}
	bool key(const KeyInput &key) override {
		if (key.flags & KeyInputFlags::DOWN) {
			if (key.keyCode == NKCODE_BUTTON_3 || key.keyCode == NKCODE_ENTER)
				Close(true);
			else if (key.keyCode == NKCODE_BUTTON_2 || UI::IsEscapeKey(key))
				Close(false);
		}
		return true;
	}
	bool touch(const TouchInput &touch) override {
		if (touch.flags & TouchInputFlags::DOWN) {
			const int choice = WoPSP::DialogButton(touch.x / g_display.dp_xres, touch.y / g_display.dp_yres);
			if (choice != 0) Close(choice > 0);
		}
		return true;
	}
	void axis(const AxisInput &) override {}
private:
	void Close(bool accepted) {
		if (closing_) return;
		closing_ = true;
		if (accepted && confirm_) confirm_();
		screenManager()->finishDialog(this, DR_BACK);
	}
	std::function<void()> confirm_;
	const char *id_;
	bool closing_ = false;
};

class WoPlayPauseScreen final : public Screen, public SettingsPageHost {
public:
	WoPlayPauseScreen(const Path &game, bool bootPending, bool rewind)
		: gamePath_(game), title_(wo_title() && *wo_title() ? wo_title() : game.GetFilename()),
		prefix_(SaveState::GetGamePrefix(g_paramSFO)), bootPending_(bootPending), opened_(time_now_d()) {
		directRewind_ = rewind;
		ReadSystemPageState(&systemState_);
		g_OSD.CancelById("woplay_menu");
		wo_game_frame(0);
		OpenShared();
	}

	~WoPlayPauseScreen() override {
		WoPSP::Close();
		SaveSettings();
		if (context_) {
			ImGuiContextScope scope(context_);
			ImGui_ImplThin3d_Shutdown();
			ImGui::DestroyContext(context_);
		}
		__DisplaySetWasPaused();
	}

	const char *tag() const override { return "GamePause"; }
	bool isTransparent() const override { return true; }
	bool wantBrightBackground() const override { return true; }

	void deviceLost() override {
		if (context_) {
			ImGuiContextScope scope(context_);
			ImGui_ImplThin3d_DestroyDeviceObjects();
		}
	}

	void update() override {
		if (waitingForState_ && !SaveState::IsBusy()) OpenShared();
		if (shared_)
			UpdateShared();
		SaveState::RecentLoadDeadline(time_now_d());
		if (operation_ && operation_->load() != 0) {
			const bool success = operation_->load() > 0;
			operation_.reset();
			if (success && exiting_) {
				SaveSettings();
				System_ExitApp();
			} else if (success) {
				finish_ = true;
			} else {
				exiting_ = false;
				OpenShared();
			}
		}
		if (loadDone_ && loadDone_->load() != 0) {
			finish_ = loadDone_->load() > 0;
			loadDone_.reset();
		}
		if (finish_) {
			finish_ = false;
			SaveSettings();
			screenManager()->finishDialog(this, DR_BACK);
		}
	}

	void dialogFinished(const Screen *, DialogResult) override {
		if (confirmingLoad_) {
			confirmingLoad_ = false;
			if (!operation_ && !shared_) OpenShared();
		}
	}

	bool key(const KeyInput &key) override;
	bool touch(const TouchInput &touch) override;
	void axis(const AxisInput &axis) override;
	ScreenRenderFlags render(ScreenRenderMode mode) override;

	ScreenManager *PageScreenManager() override { return screenManager(); }
	int PageRequesterToken() override { return GetRequesterToken(); }
	const Path &PageGamePath() const override { return gamePath_; }
	void RecreatePageViews() override {}
	void RestartOrDo(std::function<void()>) override {
		status_ = Local("下次启动游戏时生效", "Applies the next time you launch the game");
	}

private:
	SettingItem &MenuAction(SettingsPage *page, SettingText label);
	void OpenSettings(std::string title, I18NCat cat, const std::function<void(SettingsPage *)> &build);
	std::vector<MenuRow> NativeRows();
	std::vector<MenuRow> OptionRows();
	void LayoutSettings(SettingsPage *page);
	void ControlsSettings(SettingsPage *page);
	std::string SettingValue(const SettingItem &item, I18NCat cat) const;
	bool SettingEnabled(const SettingItem &item) const;
	bool ChoiceAllowed(const SettingItem &item, int value);
	void EditSetting(const SettingItem &item);
	void ChangeSetting(const SettingItem &item, int delta);
	void SettingChanged(const SettingItem &item, UI::EventParams &event);
	void SaveSettings();
	void EditText(SettingText label, std::string *value, size_t minLength, size_t maxLength);
	void Initialize(Draw::DrawContext *draw);
	void SetPage(Page page) { page_ = page; selected_ = 0; }
	void Back();
	void OpenShared();
	void UpdateShared();
	void StateAction(int index, bool save, bool exit);
	void ApplyChanges();
	bool shared_ = false, fallback_ = false, exiting_ = false;
	bool confirmingLoad_ = false;
	std::shared_ptr<std::atomic<int>> operation_;
	std::vector<std::string> cheatNames_;
	std::vector<WoMenuItem> cheats_;
	std::unique_ptr<WoPSP::StateSlots> slots_;
	std::vector<WoPSP::Point> points_;
	WoPspMenu menu_{};
	bool directRewind_ = false, waitingForState_ = false;
	std::string binding_;
	void Activate(int index);
	void Move(int delta);
	void Confirm(std::string label, std::function<void()> action);
	std::vector<MenuRow> Rows();
	std::vector<MenuRow> SlotRows(bool save);
	void ChangeCheat(int line, bool enabled);
	void Load(const std::function<void(SaveState::Callback)> &load);
	void DrawHeader(ImDrawList *draw, float width, float scale);
	void DrawHome(ImDrawList *draw, float width, float height, float scale, const std::vector<MenuRow> &rows);
	void DrawList(ImDrawList *draw, float width, float height, float scale, const std::vector<MenuRow> &rows);
	void Text(ImDrawList *draw, float x, float y, float size, ImU32 color, const std::string &text, bool centered = false, float maxWidth = 0.0f);
	void Icon(ImDrawList *draw, const char *icon, float x, float y, float size, ImU32 color);
	std::string Local(const char *zh, const char *en) const { return chinese_ ? zh : en; }
	std::string PageName() const;

	struct SettingsLayer {
		std::unique_ptr<SettingsPage> page;
		std::string title;
		int parentSelection;
	};
	Path gamePath_;
	SystemPageState systemState_{};
	std::vector<SettingsLayer> settings_;
	std::vector<const SettingItem *> menuActions_;
	std::array<std::string, 4> shaders_;
	const SettingItem *option_ = nullptr;
	int optionReturn_ = 0;
	Page settingsReturn_ = Page::Home;
	bool settingsDirty_ = false;
	bool graphicsDirty_ = false;
	std::string title_;
	std::string prefix_;
	bool bootPending_;
	double opened_;
	std::shared_ptr<std::atomic<int>> loadDone_;
	bool finish_ = false;
	bool chinese_ = false;
	ImGuiContext *context_ = nullptr;
	ImFont *textFont_ = nullptr;
	ImFont *iconFont_ = nullptr;
	Page page_ = Page::Home;
	Page confirmReturn_ = Page::Home;
	std::function<void()> confirmAction_;
	std::string confirmLabel_;
	std::string status_;
	std::vector<Hit> hit_;
	int selected_ = 0;
	int touchIndex_ = -1;
	int touchId_ = -1;
	float touchY_ = 0.0f;
	float listScrollStep_ = 0.0f;
	int bindButton_ = 0;
	int analogX_ = 0;
	int analogY_ = 0;
};

ImFont *LoadMenuFont(const Path &path, float size) {
	size_t length = 0;
	std::unique_ptr<uint8_t[]> data(File::ReadLocalFile(path, &length));
	if (!data || !length)
		return nullptr;
	void *owned = IM_ALLOC(length);
	memcpy(owned, data.get(), length);
	return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(owned, (int)length, size);
}

void WoPlayPauseScreen::OpenShared() {
	if (fallback_) return;
	// Let a quick save finish before handing a stable directory snapshot to the menu worker.
	waitingForState_ = PSP_IsInited() && SaveState::IsBusy();
	if (waitingForState_) return;
	WoPauseFrame frame{};
	frame.hasMultiplayer = 1;
	frame.hardcore = bootPending_ || Achievements::HardcoreModeActive() || !NetworkAllowSaveState();
	if (!frame.hardcore && PSP_IsInited()) {
		slots_ = std::make_unique<WoPSP::StateSlots>(prefix_);
		slots_->Connect(menu_);
		points_ = g_Config.iRewindSnapshotInterval > 0 ? SaveState::RewindPoints() : std::vector<WoPSP::Point>{};
		menu_.points = int(points_.size());
		SaveState::MeasureRewind(menu_);
		menu_.direct = directRewind_;
		directRewind_ = false;
		menu_.saveOnExit = std::string_view(wo_option("save_on_exit", "true")) == "true";
		binding_ = wo_option("psp.key.rewind", "None");
		menu_.binding = binding_.c_str();
		menu_.history = &points_;
		menu_.age = [](void *context, int i) { return (*static_cast<std::vector<WoPSP::Point> *>(context))[i].seconds; };
		menu_.preview = [](void *context, int i) -> const unsigned char * {
			return (*static_cast<std::vector<WoPSP::Point> *>(context))[i].image->pixels.data();
		};
		frame.pspMenu = &menu_;
		frame.pspCheatDisc = WoPSP::CheatDiscId();
		frame.pspLegacyIni = WoPSP::LegacyIni();
		frame.hasCheats = true;
		const auto codes = CWCheatEngine(g_paramSFO.GetDiscID()).FileInfo();
		cheats_.clear();
		cheatNames_.clear();
		cheatNames_.reserve(codes.size() + 1);
		cheatNames_.push_back("启用金手指");
		cheats_.push_back({cheatNames_.back().c_str(), WoPSP::CheatsEnabled(), -1});
		for (const auto &code : codes) {
			if (!code.hasCode) continue;
			cheatNames_.push_back(code.name);
			cheats_.push_back({cheatNames_.back().c_str(), code.enabled, (int)code.lineNum,
				code.lineNum > 0 || WoPSP::IniCode(-2 - code.lineNum)});
		}
		frame.cheats = cheats_.data();
		frame.cheatCount = (unsigned)cheats_.size();
		if (!g_Config.bRunBehindPauseMenu && !IsNetworkConnected()) {
			frame.pspRamBase = PSP_GetUserMemoryBase();
			frame.pspRamBytes = PSP_GetUserMemoryEnd() - frame.pspRamBase;
			frame.pspRam = Memory::GetPointerUnchecked(frame.pspRamBase);
			frame.writePsp = [](unsigned address, unsigned width, uint32_t value) -> int {
				if ((width != 1 && width != 2 && width != 4) || address < PSP_GetUserMemoryBase() ||
					address > PSP_GetUserMemoryEnd() - width || !Memory::IsValidRange(address, width))
					return 0;
				Memory::MemcpyUnchecked(address, &value, width);
				currentMIPS->InvalidateICacheRangeDeferred(address, width);
				return 1;
			};
		}
	}
	shared_ = true;
	WoPSP::Open(frame);
}

void WoPlayPauseScreen::ApplyChanges() {
	const auto resolution = g_Config.iInternalResolution;
	g_Config.ApplyWoPlayOptions();
	g_Config.bRunBehindPauseMenu = false;
	WoPSP::ApplyBindings();
	WoPSP::ReloadEffects();
	if (resolution != g_Config.iInternalResolution)
		System_PostUIMessage(UIMessage::GPU_RENDER_RESIZED);
	System_PostUIMessage(UIMessage::GPU_CONFIG_CHANGED);
	if (SwitchLSFG_IsAvailable() && g_Config.bSwitchFrameGeneration != SwitchLSFG_IsEnabled()) {
		SwitchLSFG_RequestEnabled(g_Config.bSwitchFrameGeneration);
	}
}

void WoPlayPauseScreen::StateAction(int index, bool save, bool exit) {
	const int group = index / WoPspMenu::stride;
	const int slot = index % WoPspMenu::stride - 1;
	if (!slots_ || slot < 0 || slot >= slots_->Size(group) || bootPending_ || Achievements::HardcoreModeActive() || !NetworkAllowSaveState()) {
		OpenShared();
		return;
	}
	const auto prefix = slots_->Prefix(group);
	const std::string kind = group == WoPSP::Manual ? "手动存档" : group == WoPSP::Auto ? "自动存档" : "循环存档";
	exiting_ = exit;
	operation_ = std::make_shared<std::atomic<int>>(0);
	auto done = [result = operation_, exit, kind, save, slot](SaveState::Status status, std::string_view message, std::string_view metadata) {
		const bool ok = status != SaveState::Status::FAILURE;
		if (status == SaveState::Status::SUCCESS && !exit) {
			const auto label = std::string(save ? "已保存" : "已读取") + kind + " " + std::to_string(slot + 1);
			g_OSD.Show(OSDType::MESSAGE_SUCCESS, label, 2.2f, "savestateaction");
		} else if (!ok) {
			g_OSD.Show(OSDType::MESSAGE_ERROR, save ? "保存存档失败" : "读取存档失败", message, 5.f, "savestateaction");
		} else if (status != SaveState::Status::SUCCESS) {
			ShowMessageAfterSaveStateAction(status, message, metadata);
		}
		woplay_core_log(ok ? 2 : 4, "PSP", ok ? "State operation completed" : "State operation failed");
		*result = ok ? 1 : -1;
	};
	if (save)
		SaveState::SaveSlot(prefix, slot, done);
	else
		SaveState::LoadSlot(prefix, slot, done);
}

void WoPlayPauseScreen::UpdateShared() {
	int index;
	bool changed;
	const int action = WoPSP::Poll(&index, &changed);
	settingsDirty_ |= changed;
	if (!action) return;
	char trace[80];
	snprintf(trace, sizeof(trace), "Menu action=%d slot=%d", action, index);
	woplay_core_log(2, "PSP", trace);
	if (action == WoCheat) {
		// Keep the ImGui session and its navigation state. Compose waits for
		// ResumeCheats before reading these rows again.
		for (const auto &row : cheats_)
			if (row.id == index) ChangeCheat(index, row.active != 0);
		cheats_.front().active = WoPSP::CheatsEnabled();
		size_t i = 1;
		for (const auto &code : CWCheatEngine(g_paramSFO.GetDiscID()).FileInfo()) {
			if (code.hasCode && i < cheats_.size() && cheats_[i].id == code.lineNum)
				cheats_[i++].active = code.enabled;
		}
		WoPSP::ResumeCheats();
		return;
	}
	WoPSP::Close();
	shared_ = false;
	if (settingsDirty_) {
		ApplyChanges();
		SaveSettings();
	}
	switch (action) {
	case WoResume: finish_ = true; break;
	case WoExit:
		if (slots_ && !bootPending_ && NetworkAllowSaveState() && !Achievements::HardcoreModeActive() &&
			std::string_view(wo_option("save_on_exit", "true")) == "true")
			StateAction(WoPspMenu::stride + slots_->Pick(WoPSP::Auto, true) + 1, true, true);
		else
			System_ExitApp();
		break;
	case WoRewind:
		if (index < 0 || index >= int(points_.size()) || bootPending_ || !NetworkAllowSaveState() || Achievements::HardcoreModeActive()) {
			finish_ = true;
			break;
		}
		operation_ = std::make_shared<std::atomic<int>>(0);
		if (!SaveState::RewindTo(points_[index].offset, [done = operation_](SaveState::Status status, std::string_view message, std::string_view metadata) {
			ShowMessageAfterSaveStateAction(status, message, metadata);
			*done = status == SaveState::Status::FAILURE ? -1 : 1;
		})) *operation_ = -1;
		break;
	case WoSave:
		StateAction(index, true, false);
		break;
	case WoLoad:
		if (g_Config.bConfirmLoadState) {
			confirmingLoad_ = true;
			const int group = index / WoPspMenu::stride;
			const auto slot = std::string(group == WoPSP::Auto ? "自动存档 " : group == WoPSP::Cycle ? "循环存档 " : "手动存档 ") + std::to_string(index % WoPspMenu::stride);
			screenManager()->push(CreateWoPlayPrompt("读取存档", "读取" + slot + " 将替换当前进度。", [this, index] {
				StateAction(index, false, false);
			}));
		} else {
			StateAction(index, false, false);
		}
		break;
	case WoMultiplayer:
		OpenSettings(Local("联机", "Multiplayer"), I18NCat::NETWORKING, BuildNetworkingSettings);
		break;
	case WoReset:
	case WoRestart:
		System_PostUIMessage(UIMessage::REQUEST_GAME_RESET);
		finish_ = true;
		break;
	default:
		fallback_ = true;
		break;
	}
}

void WoPlayPauseScreen::Initialize(Draw::DrawContext *draw) {
	auto *previous = ImGui::GetCurrentContext();
	context_ = ImGui::CreateContext();
	ImGui::SetCurrentContext(context_);
	ImGui::GetIO().IniFilename = nullptr;
	ImGui::GetIO().LogFilename = nullptr;
	ImGui_ImplThin3d_Init(draw, nullptr, 0, nullptr, 0);
	const Path fonts = Path(wo_module_dir()) / "ui/assets/fonts";
	textFont_ = LoadMenuFont(fonts / "font.ttf", 24.0f);
	iconFont_ = LoadMenuFont(fonts / "MaterialIcons-Regular.ttf", 32.0f);
	chinese_ = textFont_ && (g_Config.sLanguageIni.rfind("zh", 0) == 0 || g_Config.sLanguageIni.empty());
	if (!textFont_)
		textFont_ = ImGui::GetIO().Fonts->Fonts[0];
	ImGui::GetIO().FontDefault = textFont_;
	ImGui::SetCurrentContext(previous);
}

void WoPlayPauseScreen::Text(ImDrawList *draw, float x, float y, float size, ImU32 color, const std::string &text, bool centered, float maxWidth) {
	float width = textFont_->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
	if (maxWidth > 0.0f && width > maxWidth) {
		size *= std::max(0.58f, maxWidth / width);
		width = textFont_->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x;
	}
	draw->AddText(textFont_, size, {x - (centered ? width * .5f : 0.0f), y}, color, text.c_str());
}

void WoPlayPauseScreen::Icon(ImDrawList *draw, const char *icon, float x, float y, float size, ImU32 color) {
	if (iconFont_) {
		float width = iconFont_->CalcTextSizeA(size, FLT_MAX, 0.0f, icon).x;
		draw->AddText(iconFont_, size, {x - width * .5f, y}, color, icon);
	} else {
		draw->AddCircleFilled({x, y + size * .5f}, size * .17f, color);
	}
}

std::string WoPlayPauseScreen::PageName() const {
	if (page_ == Page::NativeSettings)
		return settings_.back().title;
	if (page_ == Page::Option)
		return std::string(option_->text.Translate(settings_.back().page->DefaultCat()));
	static constexpr const char *zh[] = {"暂停", "保存进度", "读取进度", "金手指", "按键设置", "设置", "确认"};
	static constexpr const char *en[] = {"Paused", "Save state", "Load state", "Cheats", "Controls", "Settings", "Confirm"};
	return (chinese_ ? zh : en)[static_cast<int>(page_)];
}

void WoPlayPauseScreen::DrawHeader(ImDrawList *draw, float width, float scale) {
	const float left = 45 * scale;
	const float top = 14 * scale;
	draw->AddRectFilled({left, top}, {left + 60 * scale, top + 59 * scale}, IM_COL32(18, 22, 30, 170), 12 * scale);
	draw->AddRect({left, top}, {left + 60 * scale, top + 59 * scale}, IM_COL32(144, 165, 189, 135), 12 * scale);
	Icon(draw, "\uE30F", left + 30 * scale, top + 14 * scale, 30 * scale, Ink);
	Text(draw, left + 74 * scale, top + 5 * scale, 25 * scale, Ink, title_, false, width - 245 * scale);
	Text(draw, left + 74 * scale, top + 37 * scale, 15 * scale, Muted, std::string("PSP  ·  ") + PageName());
	draw->AddLine({left, 88 * scale}, {width - left, 88 * scale}, IM_COL32(149, 169, 195, 85));
}

void WoPlayPauseScreen::DrawHome(ImDrawList *draw, float width, float height, float scale, const std::vector<MenuRow> &rows) {
	const float left = 45 * scale;
	const float gap = 10 * scale;
	const float wide = (width - left * 2 - gap * 6) / 7.52f;
	float x = left;
	for (int i = 0; i < 7; ++i) {
		const bool focused = i == selected_;
		const float top = height * .34f - (focused ? 13 * scale : 0);
		const float w = wide * (i == 0 ? 1.52f : 1.0f);
		const ImVec2 a{x, top}, b{x + w, top + (focused ? 224 : 197) * scale};
		const ImU32 fg = !rows[i].enabled ? IM_COL32(137, 151, 173, 155) : focused ? Accent : Ink;
		draw->AddRectFilled(a, b, focused ? IM_COL32(19, 40, 56, 206) : IM_COL32(13, 18, 28, 178), 19 * scale);
		draw->AddRect(a, b, focused ? Accent : IM_COL32(163, 183, 207, 115), 19 * scale, (focused ? 2.7f : 1.0f) * scale);
		if (focused)
			draw->AddRect({a.x + 5 * scale, a.y + 5 * scale}, {b.x - 5 * scale, b.y - 5 * scale}, IM_COL32(108, 225, 255, 85), 15 * scale);
		const float center = x + w * .5f;
		Icon(draw, rows[i].icon, center, top + 35 * scale, (i == 0 ? 52 : 45) * scale, fg);
		Text(draw, center, top + (focused ? 128 : 111) * scale, 23 * scale, fg, rows[i].label, true, w - 10 * scale);
		Text(draw, center, top + (focused ? 173 : 151) * scale, 15 * scale, Muted, rows[i].info, true, w - 8 * scale);
		hit_.push_back({a, b, i});
		x += w + gap;
	}

	const float y = height * .675f;
	for (int i = 7; i < (int)rows.size(); ++i) {
		const bool focused = i == selected_;
		const float start = width * .5f + (i == 7 ? -238 : 8) * scale;
		const ImVec2 a{start, y}, b{start + 230 * scale, y + 54 * scale};
		const ImU32 color = i == 8 ? Rose : Accent;
		draw->AddRectFilled(a, b, IM_COL32(15, 20, 30, focused ? 245 : 160), 27 * scale);
		draw->AddRect(a, b, color, 27 * scale, (focused ? 2.5f : 1.1f) * scale);
		Icon(draw, rows[i].icon, start + 44 * scale, y + 11 * scale, 28 * scale, color);
		Text(draw, start + 139 * scale, y + 14 * scale, 20 * scale, Ink, rows[i].label, true);
		hit_.push_back({a, b, i});
	}
}

void WoPlayPauseScreen::DrawList(ImDrawList *draw, float width, float height, float scale, const std::vector<MenuRow> &rows) {
	const float left = std::max(45.f * scale, width * .15f);
	const float right = width - left;
	const float top = 112 * scale;
	const float rowHeight = 59 * scale;
	listScrollStep_ = 0.6f * rowHeight;
	const int visible = std::max(1, (int)((height - top - 66 * scale) / rowHeight));
	const int first = std::max(0, selected_ - visible + 1);
	draw->AddRectFilled({left - 12 * scale, top - 10 * scale}, {right + 12 * scale, height - 53 * scale}, IM_COL32(16, 23, 36, 222), 21 * scale);
	if (page_ == Page::Confirm)
		Text(draw, width * .5f, top + 10 * scale, 23 * scale, Ink, confirmLabel_, true);
	const float inset = page_ == Page::Confirm ? 57 * scale : 0;
	for (int i = first; i < (int)rows.size() && i < first + visible; ++i) {
		const float y = top + (i - first) * rowHeight + inset;
		const ImVec2 a{left, y}, b{right, y + rowHeight - 5 * scale};
		const bool focused = selected_ == i;
		if (!rows[i].action) {
			Text(draw, a.x + 17 * scale, y + 14 * scale, 17 * scale, Muted, rows[i].label, false, right - left - 34 * scale);
			if (!rows[i].info.empty())
				Text(draw, right - 165 * scale, y + 15 * scale, 16 * scale, Muted, rows[i].info);
			continue;
		}
		draw->AddRectFilled(a, b, focused ? IM_COL32(27, 69, 91, 225) : IM_COL32(29, 38, 53, 138), 12 * scale);
		if (focused)
			draw->AddRect(a, b, Accent, 12 * scale, 2 * scale);
		Text(draw, a.x + 17 * scale, y + 13 * scale, 20 * scale, rows[i].enabled ? Ink : Muted, rows[i].label, false, (right - left) * .53f);
		if (!rows[i].info.empty())
			Text(draw, a.x + (right - left) * .61f, y + 15 * scale, 16 * scale, Muted, rows[i].info, false, (right - left) * .36f);
		hit_.push_back({a, b, i});
	}
}

ScreenRenderFlags WoPlayPauseScreen::render(ScreenRenderMode) {
	auto *draw = screenManager()->getDrawContext();
	if (!draw)
		return ScreenRenderFlags::NONE;
	screenManager()->getUIContext()->Flush();
	if (shared_ || waitingForState_ || operation_ || exiting_ || confirmingLoad_)
		return ScreenRenderFlags::NONE;
	if (!context_)
		Initialize(draw);
	ImGuiContextScope scope(context_);
	auto &io = ImGui::GetIO();
	const float width = g_display.dp_xres;
	const float height = g_display.dp_yres;
	if (width <= 0 || height <= 0)
		return ScreenRenderFlags::NONE;
	const float scale = std::min(width / 1280.0f, height / 720.0f);
	io.DisplaySize = {width, height};
	io.DisplayFramebufferScale = {g_display.pixel_xres / width, g_display.pixel_yres / height};
	io.DeltaTime = 1.0f / 60.0f;
	ImGui_ImplThin3d_NewFrame(draw, ComputeOrthoMatrix(width, height, draw->GetDeviceCaps().coordConvention));
	ImGui::NewFrame();
	auto *list = ImGui::GetBackgroundDrawList();
	list->AddRectFilled({0, 0}, {width, height}, IM_COL32(3, 6, 11, 154));
	list->AddRectFilledMultiColor({0, 0}, {width, height * .30f},
		IM_COL32(5, 8, 15, 225), IM_COL32(5, 8, 15, 225), IM_COL32(5, 8, 15, 0), IM_COL32(5, 8, 15, 0));
	DrawHeader(list, width, scale);
	hit_.clear();
	const auto rows = Rows();
	if (!rows.empty() && selected_ >= (int)rows.size())
		selected_ = (int)rows.size() - 1;
	if (page_ == Page::Home)
		DrawHome(list, width, height, scale, rows);
	else
		DrawList(list, width, height, scale, rows);
	const auto hint = selected_ < (int)rows.size() ? rows[selected_].hint : std::string();
	Text(list, 45 * scale, height - 40 * scale, 16 * scale, Muted,
		bindButton_ ? Local("按下要绑定的按键，B 取消", "Press a button to bind it. B cancels.") :
		!status_.empty() ? status_ : hint.empty() ? Local("A 选择    B 返回", "A Select    B Back") : hint, false, width - 90 * scale);
	ImGui::Render();
	ImGui_ImplThin3d_RenderDrawData(ImGui::GetDrawData(), draw);
	return ScreenRenderFlags::NONE;
}

void WoPlayPauseScreen::Back() {
	if (bindButton_) {
		bindButton_ = 0;
		return;
	}
	status_.clear();
	if (page_ == Page::Confirm) {
		SetPage(confirmReturn_);
	} else if (page_ == Page::Option) {
		SetPage(Page::NativeSettings);
		selected_ = optionReturn_;
		option_ = nullptr;
	} else if (page_ == Page::NativeSettings) {
		const int parentSelection = settings_.back().parentSelection;
		const auto &items = settings_.back().page->Items();
		for (const auto &item : items)
			menuActions_.erase(std::remove(menuActions_.begin(), menuActions_.end(), &item), menuActions_.end());
		settings_.pop_back();
		SetPage(settings_.empty() ? settingsReturn_ : Page::NativeSettings);
		selected_ = parentSelection;
		if (page_ == Page::Home && !fallback_) {
			SaveSettings();
			OpenShared();
		}
	} else if (page_ == Page::Controls) {
		SetPage(Page::NativeSettings);
	} else if (page_ != Page::Home) {
		SetPage(Page::Home);
	} else {
		finish_ = true;
	}
}

void WoPlayPauseScreen::Move(int delta) {
	const auto rows = Rows();
	const int count = (int)rows.size();
	if (!count)
		return;
	int next = selected_;
	for (int i = 0; i < count; ++i) {
		next = (next + count + delta) % count;
		if (rows[next].action) {
			selected_ = next;
			break;
		}
	}
}

void WoPlayPauseScreen::Activate(int index) {
	const auto rows = Rows();
	if (!loadDone_ && index >= 0 && index < (int)rows.size() && rows[index].enabled && rows[index].action)
		rows[index].action();
}

bool WoPlayPauseScreen::key(const KeyInput &key) {
	if (shared_ || waitingForState_ || operation_ || exiting_ || confirmingLoad_) return true;
	if (!(key.flags & KeyInputFlags::DOWN))
		return true;
	if (bindButton_) {
		if (!UI::IsEscapeKey(key)) {
			KeyMap::SetInputMapping(bindButton_, KeyMap::MultiInputMapping(InputMapping(key.deviceId, key.keyCode)), true);
			KeyMap::UpdateNativeMenuKeys();
			settingsDirty_ = true;
		}
		bindButton_ = 0;
		return true;
	}
	if (UI::IsEscapeKey(key) || key.keyCode == NKCODE_BUTTON_SELECT) {
		if (time_now_d() - opened_ > .15)
			Back();
	} else if (UI::IsAcceptKey(key)) {
		Activate(selected_);
	} else if (key.keyCode == NKCODE_DPAD_LEFT || key.keyCode == NKCODE_DPAD_RIGHT) {
		if (page_ == Page::Home) {
			const int start = selected_ < 7 ? 0 : 7;
			const int count = start == 0 ? 7 : 2;
			selected_ = start + (selected_ - start + count + (key.keyCode == NKCODE_DPAD_LEFT ? -1 : 1)) % count;
		} else {
			const auto rows = Rows();
			if (selected_ < (int)rows.size() && rows[selected_].enabled && rows[selected_].adjust)
				rows[selected_].adjust(key.keyCode == NKCODE_DPAD_LEFT ? -1 : 1);
		}
	} else if (key.keyCode == NKCODE_DPAD_UP || key.keyCode == NKCODE_DPAD_DOWN) {
		if (page_ == Page::Home)
			selected_ = key.keyCode == NKCODE_DPAD_UP ? (selected_ >= 7 ? 0 : selected_) : (selected_ < 7 ? 7 : selected_);
		else
			Move(key.keyCode == NKCODE_DPAD_UP ? -1 : 1);
	}
	return true;
}

bool WoPlayPauseScreen::touch(const TouchInput &touch) {
	if (shared_ || waitingForState_ || operation_ || exiting_ || confirmingLoad_) return true;
	if (touch.flags & (TouchInputFlags::CANCEL | TouchInputFlags::RELEASE_ALL)) {
		touchIndex_ = touchId_ = -1;
		return true;
	}
	const auto found = std::find_if(hit_.begin(), hit_.end(), [&](const Hit &hit) {
		return touch.x >= hit.min.x && touch.x <= hit.max.x && touch.y >= hit.min.y && touch.y <= hit.max.y;
	});
	const int index = found == hit_.end() ? -1 : found->index;
	if (touch.flags & TouchInputFlags::DOWN) {
		touchId_ = touch.id;
		touchY_ = touch.y;
		touchIndex_ = index;
		if (index >= 0)
			selected_ = index;
	} else if (touch.id == touchId_) {
		const float movement = touch.y - touchY_;
		if (page_ != Page::Home && listScrollStep_ > 0.0f && std::abs(movement) >= listScrollStep_) {
			Move(movement < 0.0f ? 1 : -1);
			touchY_ = touch.y;
			touchIndex_ = -1;
		}
		if (touch.flags & TouchInputFlags::UP) {
			if (index >= 0 && index == touchIndex_)
				Activate(index);
			touchIndex_ = touchId_ = -1;
		}
	}
	return true;
}

void WoPlayPauseScreen::axis(const AxisInput &axis) {
	if (shared_ || waitingForState_ || operation_ || exiting_ || confirmingLoad_) return;
	if (bindButton_ && std::abs(axis.value) > 0.85f) {
		KeyMap::SetInputMapping(bindButton_, KeyMap::MultiInputMapping(InputMapping(axis.deviceId, axis.axisId, axis.value > 0 ? 1 : -1)), true);
		KeyMap::UpdateNativeMenuKeys();
		settingsDirty_ = true;
		bindButton_ = 0;
		return;
	}
	const int level = axis.value > .65f ? 1 : axis.value < -.65f ? -1 : 0;
	int *old = axis.axisId == JOYSTICK_AXIS_X ? &analogX_ : axis.axisId == JOYSTICK_AXIS_Y ? &analogY_ : nullptr;
	if (!old || *old == level)
		return;
	*old = level;
	if (!level || bindButton_)
		return;
	const int code = old == &analogX_ ? (level < 0 ? NKCODE_DPAD_LEFT : NKCODE_DPAD_RIGHT) :
		(level < 0 ? NKCODE_DPAD_UP : NKCODE_DPAD_DOWN);
	key(KeyInput{axis.deviceId, (InputKeyCode)code, KeyInputFlags::DOWN});
}

void WoPlayPauseScreen::Confirm(std::string label, std::function<void()> action) {
	confirmReturn_ = page_;
	confirmAction_ = std::move(action);
	confirmLabel_ = std::move(label);
	SetPage(Page::Confirm);
}

void WoPlayPauseScreen::Load(const std::function<void(SaveState::Callback)> &load) {
	auto done = std::make_shared<std::atomic<int>>(0);
	loadDone_ = done;
	load([done](SaveState::Status status, std::string_view message, std::string_view metadata) {
		ShowMessageAfterSaveStateAction(status, message, metadata);
		*done = status == SaveState::Status::FAILURE ? -1 : 1;
	});
}

std::vector<MenuRow> WoPlayPauseScreen::SlotRows(bool save) {
	std::vector<MenuRow> rows;
	for (int i = 0; i < g_Config.iSaveStateSlotCount; ++i) {
		const bool occupied = SaveState::HasSaveInSlot(prefix_, i);
		std::string label = Local("栏位 ", "Slot ") + std::to_string(i + 1);
		const auto name = SaveState::GetSlotCustomName(prefix_, i);
		if (!name.empty())
			label += "  ·  " + name;
		rows.push_back({"", label, occupied ? SaveState::GetSlotDateAsString(prefix_, i) : Local("空", "Empty"), [this, i, save, occupied] {
			if (!NetworkAllowSaveState() || Achievements::HardcoreModeActive())
				return;
			auto action = [this, i, save] {
				g_Config.iCurrentStateSlot = i;
				if (save) {
					SaveState::SaveSlot(prefix_, i, &ShowMessageAfterSaveStateAction);
					finish_ = true;
				} else {
					Load([this, i](SaveState::Callback callback) { SaveState::LoadSlot(prefix_, i, callback); });
				}
			};
			if ((save && occupied) || (!save && g_Config.bConfirmLoadState))
				Confirm(save ? Local("覆盖这个存档？", "Overwrite this state?") : Local("读取这个存档？", "Load this state?"), action);
			else
				action();
		}, save || occupied});
	}
	return rows;
}

void WoPlayPauseScreen::ChangeCheat(int line, bool enabled) {
	if (line < 0) {
		if (!(line == -1 ? WoPSP::ToggleMaster() : WoPSP::ToggleDatabaseCode(-2 - line)))
			status_ = Local("无法写入金手指文件", "Could not save cheat file");
		return;
	}
	const Path file = CWCheatEngine(g_paramSFO.GetDiscID()).CheatFilename();
	std::string data;
	if (!File::ReadTextFileToString(file, &data)) {
		status_ = Local("无法读取金手指文件", "Could not read cheat file");
		return;
	}
	size_t offset = 0;
	for (int index = 1; index < line && offset != std::string::npos; ++index) {
		const size_t next = data.find('\n', offset);
		offset = next == std::string::npos ? next : next + 1;
	}
	if (offset == std::string::npos) {
		status_ = Local("金手指文件已变更，请重新打开", "Cheat file changed. Reopen the menu.");
		return;
	}
	if (data.compare(offset, 3, "\xEF\xBB\xBF") == 0) offset += 3;
	offset = data.find_first_not_of(" \t", offset);
	if (offset == std::string::npos || data.size() - offset < 3 || data.compare(offset, 2, "_C") != 0 ||
		data[offset + 2] < '0' || data[offset + 2] > '9') {
		status_ = Local("金手指格式无效", "Invalid cheat entry");
		return;
	}
	data[offset + 2] = enabled ? '0' : '1';
	const Path pending = file.WithExtraExtension(".woplay-tmp");
	if (File::WriteStringToFile(true, data, pending) && File::Rename(pending, file)) {
		g_Config.bReloadCheats = true;
	} else {
		File::Delete(pending);
		status_ = Local("无法写入金手指文件", "Could not save cheat file");
	}
}

SettingItem &WoPlayPauseScreen::MenuAction(SettingsPage *page, SettingText label) {
	auto &item = page->Choice(label);
	menuActions_.push_back(&item);
	return item;
}

void WoPlayPauseScreen::OpenSettings(std::string title, I18NCat cat, const std::function<void(SettingsPage *)> &build) {
	if (settings_.empty())
		settingsReturn_ = page_;
	SettingsLayer layer{std::make_unique<SettingsPage>(cat, this), std::move(title), selected_};
	build(layer.page.get());
	if (cat == I18NCat::GRAPHICS && settings_.empty()) {
		layer.page->Link("Display layout & effects", I18NCat::GRAPHICS, [this](SettingsPage *page) { LayoutSettings(page); });
		layer.page->Header(SettingText::Raw("deko3d"));
		layer.page->Setting(&g_Config.bRenderMultiThreading).OnChange([this](UI::EventParams &) { RestartOrDo({}); });
		layer.page->Setting(&g_Config.bShaderCache).OnChange([this](UI::EventParams &) { RestartOrDo({}); });
		layer.page->Bool(&g_Config.bWoPlayPrecompilePipelines, SettingText(I18NCat::GRAPHICS, "Precompile pipelines on boot",
			"Precompile pipelines on boot")).Enabled(&g_Config.bShaderCache)
			.Hint(SettingText(I18NCat::GRAPHICS, "PrecompilePipelinesHint", "Leave off for faster startup. Enable to precompile known pipelines before entering the game."))
			.OnChange([this](UI::EventParams &) { RestartOrDo({}); });
		if (std::none_of(layer.page->Items().begin(), layer.page->Items().end(), [](const SettingItem &item) { return item.ptr == &g_Config.iInflightFrames; }))
			layer.page->Setting(&g_Config.iInflightFrames).OnChange([this](UI::EventParams &) { RestartOrDo({}); });
		ReloadAllPostShaderInfo(screenManager()->getDrawContext());
		std::vector<std::string> textureNames{Local("关闭", "Off")};
		std::vector<std::string> textureIds{"Off"};
		for (const auto &shader : GetAllTextureShaderInfo()) {
			if (shader.section != "Off") {
				textureNames.push_back(shader.name);
				textureIds.push_back(shader.section);
			}
		}
		layer.page->StringChoice(&g_Config.sTextureShaderName, "GPU texture upscaler (fast)", std::move(textureNames), std::move(textureIds))
			.Disabled(&g_Config.bSoftwareRendering).OnChange([](UI::EventParams &) {
				g_Config.bTexHardwareScaling = g_Config.sTextureShaderName != "Off";
			});
		for (const auto &flag : {std::pair{ShowStatusFlags::FPS_COUNTER, "Show FPS Counter"}, std::pair{ShowStatusFlags::SPEED_COUNTER, "Show Speed"}}) {
			const int bit = (int)flag.first;
			layer.page->Bool(flag.second, [bit] { return (g_Config.iShowStatusFlags & bit) != 0; }, [bit](bool on) {
				if (on)
					g_Config.iShowStatusFlags |= bit;
				else
					g_Config.iShowStatusFlags &= ~bit;
			});
		}
		layer.page->Bool("LSFG 2x", [] { return SwitchLSFG_IsEnabled(); }, [this](bool enabled) {
			if (!SwitchLSFG_RequestEnabled(enabled))
				status_ = Local("本次启动未初始化补帧", "Frame generation was not initialized at startup");
		}).EnabledFunc([] { return SwitchLSFG_IsAvailable(); });
	}
	if (cat == I18NCat::NETWORKING && settings_.empty()) {
		MenuAction(layer.page.get(), "Ad hoc server address").OnClick([this](UI::EventParams &) {
			EditText("Ad hoc server address", &g_Config.sProAdhocServer, 0, 253);
		});
		MenuAction(layer.page.get(), {I18NCat::SYSTEM, "Nickname"}).OnClick([this](UI::EventParams &) {
			EditText({I18NCat::SYSTEM, "Nickname"}, &g_Config.sNickName, 1, 31);
		});
		MenuAction(layer.page.get(), {I18NCat::DIALOG, "Username"}).OnClick([this](UI::EventParams &) {
			EditText({I18NCat::DIALOG, "Username"}, &g_Config.sInfrastructureUsername, 3, 16);
		});
		MenuAction(layer.page.get(), "DNS server").Disabled(&g_Config.bInfrastructureAutoDNS).OnClick([this](UI::EventParams &) {
			EditText("DNS server", &g_Config.sInfrastructureDNSServer, 0, 32);
		});
	}
	settings_.push_back(std::move(layer));
	SetPage(Page::NativeSettings);
	status_.clear();
	Move(1);
}

void WoPlayPauseScreen::EditText(SettingText label, std::string *value, size_t minLength, size_t maxLength) {
	System_InputBoxGetString(GetRequesterToken(), label.Translate(settings_.back().page->DefaultCat()), *value, false,
		[this, value, minLength, maxLength](std::string_view text, int) {
			if (text.size() >= minLength && text.size() <= maxLength &&
				(value != &g_Config.sInfrastructureUsername || std::all_of(text.begin(), text.end(), [](unsigned char c) {
					return std::isalnum(c) || c == '-' || c == '_';
				}))) {
				value->assign(text);
				settingsDirty_ = true;
			}
		});
}

void WoPlayPauseScreen::ControlsSettings(SettingsPage *page) {
	MenuAction(page, "Control mapping").OnClick([this](UI::EventParams &) { SetPage(Page::Controls); });
	BuildControlsSettings(page);
}

void WoPlayPauseScreen::LayoutSettings(SettingsPage *page) {
	ReloadAllOverlayInfo();
	ReloadAllPostShaderInfo(screenManager()->getDrawContext());
	auto &layout = g_Config.GetDisplayLayoutConfig(g_display.GetDeviceOrientation());
	auto resize = [](UI::EventParams &) { System_PostUIMessage(UIMessage::GPU_RENDER_RESIZED); };
	page->Bool(&layout.bDisplayStretch, "Stretch").OnChange(resize);
	page->Bool(&layout.bDisplayIntegerScale, "Integer scale").OnChange(resize);
	auto addSlider = [page, resize](float *value, SettingText text, float min, float max, float step, float initial) {
		auto &item = page->IntSlider(nullptr, 0, 0, text);
		item.type = SettingType::FloatSlider;
		item.ptr = value;
		item.fMinValue = min;
		item.fMaxValue = max;
		item.fStep = step;
		item.fDefaultValue = initial;
		item.OnChange(resize);
	};
	addSlider(&layout.fDisplayScale, "Scale", 0.2f, 2.0f, 0.05f, 1.0f);
	addSlider(&layout.fDisplayAspectRatio, "Aspect Ratio", 0.5f, 2.0f, 0.05f, 1.0f);
	addSlider(&layout.fDisplayOffsetX, "Horizontal Position", 0.0f, 1.0f, 0.025f, 0.5f);
	addSlider(&layout.fDisplayOffsetY, "Vertical Position", 0.0f, 1.0f, 0.025f, 0.5f);
	page->Bool("Nearest", [&layout] { return layout.iDisplayFilter == SCALE_NEAREST; }, [&layout](bool on) {
		layout.iDisplayFilter = on ? SCALE_NEAREST : SCALE_LINEAR;
		System_PostUIMessage(UIMessage::GPU_RENDER_RESIZED);
	});
	std::vector<std::string> overlayNames{Local("关闭", "Off")};
	std::vector<std::string> overlayIds{""};
	for (const auto &overlay : GetAllOverlayInfo()) {
		overlayNames.push_back(overlay.name);
		overlayIds.push_back(overlay.id);
	}
	page->StringChoice(&layout.sOverlay, "Overlay", std::move(overlayNames), std::move(overlayIds)).OnChange(resize);

	std::vector<std::string> shaderNames{Local("关闭", "Off")};
	std::vector<std::string> shaderIds{"Off"};
	for (const auto &shader : GetAllPostShaderInfo()) {
		if (shader.visible && shader.section != "Off") {
			shaderNames.push_back(shader.name);
			shaderIds.push_back(shader.section);
		}
	}
	static constexpr const char *shaderLabels[] = {"Postprocessing shader 1", "Postprocessing shader 2", "Postprocessing shader 3", "Postprocessing shader 4"};
	page->Header("Postprocessing effects");
	for (size_t i = 0; i < shaders_.size(); ++i) {
		shaders_[i] = i < g_Config.vPostShaderNames.size() ? g_Config.vPostShaderNames[i] : "Off";
		page->StringChoice(&shaders_[i], shaderLabels[i], shaderNames, shaderIds).OnChange([this](UI::EventParams &) {
			if (g_Config.vPostShaderNames.size() < shaders_.size())
				g_Config.vPostShaderNames.resize(shaders_.size(), "Off");
			std::copy(shaders_.begin(), shaders_.end(), g_Config.vPostShaderNames.begin());
			System_PostUIMessage(UIMessage::GPU_CONFIG_CHANGED);
		});
	}
}

bool WoPlayPauseScreen::SettingEnabled(const SettingItem &item) const {
	return (!item.enabledPtr || *item.enabledPtr) && (!item.disabledPtr || !*item.disabledPtr) &&
		(!item.enabledFunc || item.enabledFunc());
}

bool WoPlayPauseScreen::ChoiceAllowed(const SettingItem &item, int value) {
	if (item.ptr == &g_Config.iCpuCore)
		return value != (int)CPUCore::JIT_IR && (value != (int)CPUCore::JIT || System_GetPropertyBool(SYSPROP_CAN_JIT));
	if (item.ptr == &g_Config.iMultiSampleLevel)
		return (screenManager()->getDrawContext()->GetDeviceCaps().multiSampleLevelsMask & (1 << value)) != 0;
	if (item.ptr == &g_Config.iDepthRasterMode && value == 3)
		return *static_cast<int *>(item.ptr) == 3;
	return true;
}

std::string WoPlayPauseScreen::SettingValue(const SettingItem &item, I18NCat cat) const {
	switch (item.type) {
	case SettingType::Bool:
		return (item.getBool ? item.getBool() : *static_cast<bool *>(item.ptr)) ? Local("开", "On") : Local("关", "Off");
	case SettingType::IntChoice: {
		const int index = *static_cast<int *>(item.ptr) - item.minVal;
		if (index >= 0 && index < item.numChoices) {
			const I18NCat choicesCat = item.text.hasCat ? item.text.cat : cat;
			return std::string(SettingText(item.choices[index]).Translate(choicesCat));
		}
		return std::to_string(*static_cast<int *>(item.ptr));
	}
	case SettingType::StringChoice: {
		const auto &value = *static_cast<std::string *>(item.ptr);
		const auto &values = item.choiceValues.empty() ? item.choiceNames : item.choiceValues;
		const auto found = std::find(values.begin(), values.end(), value);
		return found == values.end() ? value : item.choiceNames[found - values.begin()];
	}
	case SettingType::IntSlider: {
		const int value = *static_cast<int *>(item.ptr);
		if (!value && !item.zeroLabel.empty())
			return std::string(item.zeroLabel.Translate(cat));
		if (value < 0 && !item.negativeLabel.empty())
			return std::string(item.negativeLabel.Translate(cat));
		return std::to_string(value) + (item.units.empty() ? "" : " " + item.units);
	}
	case SettingType::FloatSlider: {
		char value[40];
		snprintf(value, sizeof(value), "%.3g", *static_cast<float *>(item.ptr));
		return std::string(value) + (item.units.empty() ? "" : " " + item.units);
	}
	case SettingType::Link:
		return "›";
	default:
		return item.rightText;
	}
}

void WoPlayPauseScreen::SettingChanged(const SettingItem &item, UI::EventParams &event) {
	settingsDirty_ = true;
	graphicsDirty_ |= settings_.back().page->DefaultCat() == I18NCat::GRAPHICS;
	if (item.configOnChanged)
		item.configOnChanged();
	if (item.onChange)
		item.onChange(event);
}

void WoPlayPauseScreen::SaveSettings() {
	if (settingsDirty_) {
		g_Config.Save("WoPlay ImGui settings");
		settingsDirty_ = false;
	}
	if (graphicsDirty_) {
		System_PostUIMessage(UIMessage::GPU_CONFIG_CHANGED);
		graphicsDirty_ = false;
	}
}

void WoPlayPauseScreen::EditSetting(const SettingItem &item) {
	status_.clear();
	switch (item.type) {
	case SettingType::Bool: {
		const bool value = !(item.getBool ? item.getBool() : *static_cast<bool *>(item.ptr));
		if (item.setBool)
			item.setBool(value);
		else
			*static_cast<bool *>(item.ptr) = value;
		UI::EventParams event;
		event.b = value;
		SettingChanged(item, event);
		break;
	}
	case SettingType::Link:
		OpenSettings(std::string(item.text.Translate(settings_.back().page->DefaultCat())), item.linkCat, item.linkBuild);
		break;
	case SettingType::Choice:
		if (item.restoresDefaults) {
			Confirm(Local("恢复本页默认设置？", "Restore this page to its defaults?"), [this] {
				for (const auto &setting : settings_.back().page->Items()) {
					if (setting.visible && setting.ptr && setting.ptr != &g_Config.iGPUBackend && SettingEnabled(setting) &&
						Config::RestoreSettingToDefault(setting.ptr)) {
						UI::EventParams event;
						SettingChanged(setting, event);
					}
				}
				SetPage(Page::NativeSettings);
			});
		} else if (item.onChange) {
			UI::EventParams event;
			item.onChange(event);
		}
		break;
	default:
		option_ = &item;
		optionReturn_ = selected_;
		SetPage(Page::Option);
		const auto options = OptionRows();
		const auto current = std::find_if(options.begin(), options.end(), [this](const MenuRow &row) {
			return row.info == Local("当前", "Current");
		});
		if (current != options.end())
			selected_ = (int)(current - options.begin());
		break;
	}
}

void WoPlayPauseScreen::ChangeSetting(const SettingItem &item, int delta) {
	UI::EventParams event;
	if (item.type == SettingType::FloatSlider) {
		auto &value = *static_cast<float *>(item.ptr);
		const float next = delta ? std::clamp(value + delta * item.fStep, item.fMinValue, item.fMaxValue) : item.fDefaultValue;
		if (next == value)
			return;
		event.f = value = next;
	} else {
		auto &value = *static_cast<int *>(item.ptr);
		int next;
		if (delta && item.restrictCount) {
			const int *begin = item.restrictTo;
			const int *end = begin + item.restrictCount;
			auto found = delta > 0 ? std::upper_bound(begin, end, value) : std::lower_bound(begin, end, value);
			if (delta < 0 && found != begin)
				--found;
			next = found == end ? end[-1] : *found;
		} else {
			next = delta ? std::clamp(value + delta * item.step, item.minValue, item.maxValue) :
				item.hasDefault ? item.defaultValue : Config::GetDefaultValueInt(&value);
		}
		if (next == value)
			return;
		event.a = value = next;
	}
	status_.clear();
	SettingChanged(item, event);
}

std::vector<MenuRow> WoPlayPauseScreen::NativeRows() {
	const auto &page = *settings_.back().page;
	std::vector<MenuRow> rows;
	for (const auto &item : page.Items()) {
		if (!item.visible || item.text.empty() || item.ptr == &g_Config.iGPUBackend || item.ptr == &g_Config.bEnableLogging || item.type == SettingType::Custom ||
			(item.type == SettingType::Choice && !item.restoresDefaults &&
				std::find(menuActions_.begin(), menuActions_.end(), &item) == menuActions_.end()))
			continue;
		auto label = std::string(item.text.Translate(page.DefaultCat()));
		auto hint = std::string(item.hint.Translate(page.DefaultCat()));
		if (item.type == SettingType::Header || item.type == SettingType::Info || item.type == SettingType::Description) {
			rows.push_back({"", std::move(label), item.rightText, {}, false});
			continue;
		}
		MenuRow row{"", std::move(label), SettingValue(item, page.DefaultCat()), [this, &item] { EditSetting(item); }, SettingEnabled(item)};
		row.hint = std::move(hint);
		if (!row.enabled && !item.disabledReason.empty())
			row.hint = std::string(item.disabledReason.Translate(page.DefaultCat()));
		if (item.type == SettingType::IntSlider || item.type == SettingType::FloatSlider)
			row.adjust = [this, &item](int delta) { ChangeSetting(item, delta); };
		rows.push_back(std::move(row));
	}
	return rows;
}

std::vector<MenuRow> WoPlayPauseScreen::OptionRows() {
	const SettingItem &item = *option_;
	const I18NCat cat = settings_.back().page->DefaultCat();
	std::vector<MenuRow> rows;
	if (item.type == SettingType::IntChoice) {
		for (int i = 0; i < item.numChoices; ++i) {
			const int value = i + item.minVal;
			if (!ChoiceAllowed(item, value))
				continue;
			auto &current = *static_cast<int *>(item.ptr);
			std::string name(SettingText(item.choices[i]).Translate(item.text.hasCat ? item.text.cat : cat));
			rows.push_back({"", std::move(name), current == value ? Local("当前", "Current") : "", [this, &item, &current, value] {
				Back();
				if (current != value) {
					UI::EventParams event;
					event.a = current = value;
					SettingChanged(item, event);
				}
			}});
		}
	} else if (item.type == SettingType::StringChoice) {
		const auto &values = item.choiceValues.empty() ? item.choiceNames : item.choiceValues;
		auto &current = *static_cast<std::string *>(item.ptr);
		for (size_t i = 0; i < values.size(); ++i) {
			rows.push_back({"", item.choiceNames[i], current == values[i] ? Local("当前", "Current") : "", [this, &item, &current, value = values[i]] {
				Back();
				if (current != value) {
					UI::EventParams event;
					event.s = current = value;
					SettingChanged(item, event);
				}
			}});
		}
	} else {
		auto adjust = [this, &item](int delta) { ChangeSetting(item, delta); };
		rows.push_back({"", Local("减少", "Decrease"), SettingValue(item, cat), [adjust] { adjust(-1); }, true, adjust});
		rows.push_back({"", Local("增加", "Increase"), SettingValue(item, cat), [adjust] { adjust(1); }, true, adjust});
		rows.push_back({"", Local("恢复默认", "Restore default"), "", [adjust] { adjust(0); }});
	}
	return rows;
}

std::vector<MenuRow> WoPlayPauseScreen::Rows() {
	const bool stateAllowed = !bootPending_ && !Achievements::HardcoreModeActive() && NetworkAllowSaveState();
	const auto state = [this](Page page) { return [this, page] { SetPage(page); }; };
	const auto toggleText = [this](bool enabled) { return enabled ? Local("开", "On") : Local("关", "Off"); };
	switch (page_) {
	case Page::Home:
		return {
			{"\uE037", Local("继续游戏", "Resume"), Local("返回当前游戏", "Return to game"), [this] { finish_ = true; }},
			{"\uE161", Local("保存", "Save"), Local("保存当前进度", "Save progress"), state(Page::Save), stateAllowed},
			{"\uE2C8", Local("读取", "Load"), Local("读取存档进度", "Load progress"), state(Page::Load), stateAllowed},
			{"\uE3E7", Local("金手指", "Cheats"), Local("管理游戏代码", "Manage codes"), state(Page::Cheats), !bootPending_ && !Achievements::HardcoreModeActive()},
			{"\uE30C", Local("画面", "Display"), Local("显示与渲染设置", "Display and rendering"), [this] { OpenSettings(Local("图形", "Graphics"), I18NCat::GRAPHICS, BuildGraphicsSettings); }},
			{"\uE30F", Local("按键设置", "Controls"), Local("控制器映射", "Controller mapping"), [this] { OpenSettings(Local("控制", "Controls"), I18NCat::CONTROLS, [this](SettingsPage *page) { ControlsSettings(page); }); }},
			{"\uE8B8", Local("设置", "Settings"), Local("模拟器配置", "Emulator settings"), state(Page::Settings)},
			{"\uE63E", Local("联机", "Multiplayer"), Local("局域网与 Ad Hoc", "Ad Hoc networking"), [this] { OpenSettings(Local("联机", "Multiplayer"), I18NCat::NETWORKING, BuildNetworkingSettings); }},
			{"\uE8AC", Local("退出游戏", "Quit game"), "", [this] { Confirm(Local("退出游戏并返回 WoPlay？", "Quit and return to WoPlay?"), [this] { SaveSettings(); System_ExitApp(); }); }},
		};
	case Page::Save:
	case Page::Load:
		return SlotRows(page_ == Page::Save);
	case Page::Cheats: {
		std::vector<MenuRow> rows{{"", Local("启用金手指", "Enable cheats"), toggleText(WoPSP::CheatsEnabled()), [this] {
			ChangeCheat(-1, WoPSP::CheatsEnabled());
		}}};
		for (const auto &cheat : CWCheatEngine(g_paramSFO.GetDiscID()).FileInfo()) {
			if (cheat.hasCode)
				rows.push_back({"", cheat.name, toggleText(cheat.enabled), [this, cheat] { ChangeCheat(cheat.lineNum, cheat.enabled); }, WoPSP::CheatsEnabled()});
		}
		return rows;
	}
	case Page::NativeSettings:
		return NativeRows();
	case Page::Option:
		return OptionRows();
	case Page::Controls: {
		size_t count = 0;
		const auto *buttons = KeyMap::GetMappableKeys(&count);
		std::vector<MenuRow> rows;
		for (size_t i = 0; i < count; ++i) {
			const int button = buttons[i].key;
			std::vector<KeyMap::MultiInputMapping> mappings;
			KeyMap::InputMappingsFromPspButton(button, &mappings, false);
			rows.push_back({"", KeyMap::GetPspButtonName(button), mappings.empty() ? Local("未绑定", "Unassigned") : mappings.front().ToVisualString(),
				[this, button] { bindButton_ = button; }});
		}
		rows.push_back({"", Local("恢复默认按键", "Restore default controls"), "", [this] {
			Confirm(Local("恢复全部默认按键？", "Restore all default controls?"), [this] {
				KeyMap::RestoreDefault();
				KeyMap::UpdateNativeMenuKeys();
				settingsDirty_ = true;
				SetPage(Page::Controls);
			});
		}});
		return rows;
	}
	case Page::Settings:
		return {
			{"", Local("图形", "Graphics"), "", [this] { OpenSettings(Local("图形", "Graphics"), I18NCat::GRAPHICS, BuildGraphicsSettings); }},
			{"", Local("声音", "Audio"), "", [this] { OpenSettings(Local("声音", "Audio"), I18NCat::AUDIO, BuildAudioSettings); }},
			{"", Local("控制", "Controls"), "", [this] { OpenSettings(Local("控制", "Controls"), I18NCat::CONTROLS, [this](SettingsPage *page) { ControlsSettings(page); }); }},
			{"", Local("系统与模拟", "System & emulation"), "", [this] {
				OpenSettings(Local("系统与模拟", "System & emulation"), I18NCat::SYSTEM, [this](SettingsPage *page) {
					page->Header({I18NCat::SYSTEM, "CPU Core"});
					page->Setting(&g_Config.iCpuCore).OnChange([](UI::EventParams &) {
						g_Config.NotifyUpdatedCpuCore();
						System_PostUIMessage(UIMessage::REQUEST_CLEAR_JIT);
					});
					BuildSystemSettings(page, &systemState_);
					MenuAction(page, {I18NCat::SYSTEM, "Nickname"}).OnClick([this](UI::EventParams &) {
						EditText({I18NCat::SYSTEM, "Nickname"}, &g_Config.sNickName, 1, 31);
					});
				});
			}},
			{"", Local("网络与联机", "Networking"), "", [this] { OpenSettings(Local("网络与联机", "Networking"), I18NCat::NETWORKING, BuildNetworkingSettings); }},
			{"", Local("常规", "General"), "", [this] {
				OpenSettings(Local("常规", "General"), I18NCat::SYSTEM, [this](SettingsPage *page) { BuildGeneralSettings(page, &systemState_); });
			}},
			{"", Local("工具", "Tools"), "", [this] { OpenSettings(Local("工具", "Tools"), I18NCat::MAINSETTINGS, BuildToolsSettings); }},
			{"", Local("重置游戏", "Reset game"), "", [this] {
				Confirm(Local("重新启动当前游戏？", "Reset the current game?"), [this] {
					SaveSettings();
					System_PostUIMessage(UIMessage::REQUEST_GAME_RESET);
					finish_ = true;
				});
			}, !bootPending_},
		};
	case Page::Confirm:
		return {
			{"", Local("取消", "Cancel"), "", [this] { Back(); }},
			{"", Local("确认", "Confirm"), "", [this] { auto action = std::move(confirmAction_); if (action) action(); }},
		};
	}
	return {};
}

}  // namespace

Screen *CreateWoPlayPrompt(const std::string &title, const std::string &detail, std::function<void()> confirm) {
	return new WoPlayPrompt(title, detail, std::move(confirm));
}

Screen *CreateWoPlayPauseScreen(const Path &gamePath, bool bootPending, bool rewind) {
	return new WoPlayPauseScreen(gamePath, bootPending, rewind);
}
