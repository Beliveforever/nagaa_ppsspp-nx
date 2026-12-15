// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
struct WoPauseFrame;
struct WoDekoBatch {
    void *texture;
    int offset, count;
    int16_t x, y, width, height;
};
// Only plain vertex/index data crosses the two ImGui builds.
extern "C" {
bool wo_deko_menu_frame(WoPauseFrame *);
void *psp_upload(void *previous, int width, int height, const uint8_t *pixels);
void psp_release(void *texture);
void psp_draw(int width, int height, const void *vertices, int vertexCount,
              const uint16_t *indices, int indexCount, const WoDekoBatch *batch, int count);
}
