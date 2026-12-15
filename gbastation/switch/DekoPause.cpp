// SPDX-License-Identifier: GPL-2.0-or-later
#include "DekoPause.h"
#include "woplay/rendering/render_backend.hpp"
#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace {
using namespace gbastation::rendering;
class DekoPause final : public RenderBackend {
public:
    ~DekoPause() override { shutdown(); }
    GraphicsApi api() const noexcept override { return GraphicsApi::Deko3D; }
    const char *name() const noexcept override { return "WoPlay deko3d"; }
    bool isReady() const noexcept override { return ready_; }
    bool initialize(void *, ImGuiContext &) override {
        auto &io = ImGui::GetIO();
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.BackendRendererName = "WoPlay deko3d";
        return ready_ = true;
    }
    bool beginFrame(const FrameInfo &) override { return ready_; }
    bool present() override { return ready_; }
    // The device owns submission and defers releases until its fences complete.
    void waitIdle() noexcept override {}

    static bool update(ImTextureData &tex) {
        if (tex.Status == ImTextureStatus_OK || tex.Status == ImTextureStatus_Destroyed) return true;
        void *prev = reinterpret_cast<void *>(tex.GetTexID());
        if (tex.Status == ImTextureStatus_WantDestroy) {
            if (prev) psp_release(prev);
            tex.SetTexID(ImTextureID_Invalid);
            tex.SetStatus(ImTextureStatus_Destroyed);
            return true;
        }
        if (tex.Format != ImTextureFormat_RGBA32) return false;
        void *result = psp_upload(prev, tex.Width, tex.Height, static_cast<const uint8_t *>(tex.GetPixels()));
        if (!result) return false;
        tex.SetTexID(reinterpret_cast<ImTextureID>(result));
        tex.SetStatus(ImTextureStatus_OK);
        return true;
    }
    void renderDrawData(ImDrawData &data) override {
        static_assert(sizeof(ImDrawVert)==20 && sizeof(ImDrawIdx)==2);
        if (data.Textures) for (auto *tex : *data.Textures)
            if (!update(*tex)) { ready_ = false; return; }
        const auto scale = data.FramebufferScale;
        const int w = int(data.DisplaySize.x * scale.x), h = int(data.DisplaySize.y * scale.y);
        if (w <= 0 || h <= 0) return;
        std::vector<WoDekoBatch> batches;
        for (const auto *list : data.CmdLists) {
            batches.clear();
            for (const auto &cmd : list->CmdBuffer) {
                if (cmd.UserCallback) {
                    if (cmd.UserCallback != ImDrawCallback_ResetRenderState) cmd.UserCallback(list, &cmd);
                    continue;
                }
                const auto clip = cmd.ClipRect;
                const int x = std::max(0, int((clip.x-data.DisplayPos.x)*scale.x));
                const int y = std::max(0, int((clip.y-data.DisplayPos.y)*scale.y));
                const int r = std::min(w, int((clip.z-data.DisplayPos.x)*scale.x));
                const int b = std::min(h, int((clip.w-data.DisplayPos.y)*scale.y));
                if (r <= x || b <= y || !cmd.ElemCount || !cmd.GetTexID()) continue;
                batches.push_back({reinterpret_cast<void *>(cmd.GetTexID()), int(cmd.IdxOffset), int(cmd.ElemCount),
                    int16_t(x), int16_t(y), int16_t(r-x), int16_t(b-y)});
            }
            if (!batches.empty()) psp_draw(w,h,list->VtxBuffer.Data,list->VtxBuffer.Size,
                list->IdxBuffer.Data,list->IdxBuffer.Size,batches.data(),int(batches.size()));
        }
    }
    TextureHandle createTexture(const PixelView& view) override {
        if (!valid(view)) return {};
        auto texture = std::make_unique<ImTextureData>();
        texture->Create(ImTextureFormat_RGBA32, view.size.width, view.size.height);
        copyPixels(*texture, view);
        if (!update(*texture)) return {};
        const auto id = nextTexture_++;
        textures_.emplace(id, std::move(texture));
        return {id};
    }

    bool updateTexture(TextureHandle handle, const PixelView& view) override {
        const auto it = textures_.find(handle.value);
        if (it == textures_.end() || !valid(view)) return false;
        auto& texture = *it->second;
        if (view.size.width != static_cast<unsigned>(texture.Width) ||
            view.size.height != static_cast<unsigned>(texture.Height)) return false;
        copyPixels(texture, view);
        texture.UpdateRect = {0, 0, static_cast<unsigned short>(texture.Width),
                                    static_cast<unsigned short>(texture.Height)};
        texture.SetStatus(ImTextureStatus_WantUpdates);
        return update(texture);
    }

    void destroyTexture(TextureHandle& handle) noexcept override {
        const auto it = textures_.find(handle.value);
        if (it != textures_.end()) {
            auto& texture = *it->second;
            texture.SetStatus(ImTextureStatus_WantDestroy);
            update(texture);
            textures_.erase(it);
        }
        handle = {};
    }

    ImTextureRef textureRef(TextureHandle handle) const noexcept override {
        const auto it = textures_.find(handle.value);
        return it == textures_.end() ? ImTextureRef{} : it->second->GetTexRef();
    }


    void shutdown() noexcept override {
        while (!textures_.empty()) {
            TextureHandle handle{textures_.begin()->first};
            destroyTexture(handle);
        }
        if (!ImGui::GetCurrentContext()) return;
        for (auto *tex : ImGui::GetPlatformIO().Textures) {
            if (tex->GetTexID() != ImTextureID_Invalid) {
                tex->SetStatus(ImTextureStatus_WantDestroy);
                update(*tex);
            }
        }
        ImGui::GetIO().BackendFlags &= ~ImGuiBackendFlags_RendererHasTextures;
        ImGui::GetIO().BackendRendererName = nullptr;
        ready_ = false;
    }
private:
    static size_t rowStride(const PixelView& view) {
        return view.rowStride ? view.rowStride : size_t(view.size.width) * 4;
    }

    static bool valid(const PixelView& view) {
        if (!view.pixels || !view.size.width || !view.size.height ||
            view.size.width > 4096 || view.size.height > 4096) return false;
        const size_t rowBytes = size_t(view.size.width) * 4;
        const size_t stride = rowStride(view);
        return stride >= rowBytes && view.byteCount >= rowBytes &&
               view.size.height - 1 <= (view.byteCount - rowBytes) / stride;
    }

    static void copyPixels(ImTextureData& texture, const PixelView& view) {
        const size_t bytes = texture.GetPitch();
        for (uint32_t y = 0; y < view.size.height; ++y)
            std::memcpy(texture.GetPixelsAt(0, y), view.pixels + y * rowStride(view), bytes);
    }

    bool ready_ = false;
    uint64_t nextTexture_ = 1;
    std::unordered_map<uint64_t, std::unique_ptr<ImTextureData>> textures_;
};
}

std::unique_ptr<gbastation::rendering::RenderBackend> gbastation::rendering::createRenderBackend() {
    return std::make_unique<DekoPause>();
}
