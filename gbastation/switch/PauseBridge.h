// Copyright (c) 2012- PPSSPP Project.
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later.

#pragma once

struct WoPauseFrame;
extern "C" void wo_psp_menu_error(const char *message);

namespace WoPSP {
void Open(const WoPauseFrame &frame);
void Close();
void ResumeCheats();
void ReloadEffects();
int DialogButton(float x, float y);
bool DismissNotice(float x, float y);
int Poll(int *index, bool *changed);
const char *MenuShortcut();
bool MenuPressed();
void SpeedButton(bool down, bool allowed);
void StopSpeed();
int ActiveSpeed();
void ApplyBindings();
void RecordHeap(const char *phase);
}
