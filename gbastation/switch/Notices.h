// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// Keep the emulator and WoPlay ImGui builds isolated.
enum class NoticeKind { Info, Success, Warning, Error, Progress, Menu, Speed, Save, Load, Alert, Confirm, Rate };
struct WoNotice {
	NoticeKind kind;
	const char *text;
	const char *detail;
	float alpha;
	float progress;
	float left, top, right, bottom;
};
extern "C" bool psp_notices_draw(WoNotice *items, int count, int width, int height, double now);
extern "C" void psp_notices_shutdown();
