#pragma once

#include "Common/File/Path.h"
#include <functional>
#include <string>

class Screen;
Screen *CreateWoPlayPrompt(const std::string &title, const std::string &detail, std::function<void()> confirm = {});
Screen *CreateWoPlayPauseScreen(const Path &gamePath, bool bootPending, bool rewind = false);
