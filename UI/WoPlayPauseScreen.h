#pragma once

#include "Common/File/Path.h"

class Screen;
Screen *CreateWoPlayPauseScreen(const Path &gamePath, bool bootPending);
