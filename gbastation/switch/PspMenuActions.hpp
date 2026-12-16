#pragma once
#include "PspMenu.h"
#include "rewind_timeline.hpp"

inline void ConfigurePspMenu(gbastation::menus::CoreActions &a, WoPauseFrame &frame) {
    using namespace gbastation;
    using Group = menus::SlotGroup;
    using Cmd = menus::CoreCommand;
    using Timeline = gbastation::rewind::Timeline;
    auto &m = *frame.pspMenu;
    a.autoSaveEnabled = [&m]{ return m.saveOnExit; };
    a.expandableStates = a.deleteStates = true;
    a.capacity = [&m](Group g){ return m.capacity(m.context, int(g)); };
    a.state = [&m](Group g, int n){
        menus::StateSlot slot;
        const char *date = "", *name = "";
        slot.occupied = m.entry(m.context, int(g), n, &name, &date, nullptr);
        slot.savedAt = date;
        slot.name = name;
        return slot;
    };
    a.statePreviewPath = [&m](Group g, int n){
        const char *path = "";
        m.entry(m.context, int(g), n, nullptr, nullptr, &path);
        return std::string(path);
    };
    a.renameState = [&m](Group g, int n, const std::string &name){ m.rename(m.context, int(g), n, name.c_str()); };
    a.command = [&frame, &m](Cmd cmd, Group group, int n){
        if (frame.hardcore) return;
        if (cmd == Cmd::ExpandStates) m.expand(m.context, int(group));
        if (cmd == Cmd::DeleteState) m.erase(m.context, int(group), n);
        if (cmd != Cmd::SaveState && cmd != Cmd::LoadState) return;
        frame.action = cmd == Cmd::SaveState ? WoSave : WoLoad;
        frame.index = int(group) * WoPspMenu::stride + n;
    };
    a.rewindMemory = [&m]{
        return menus::CoreActions::RewindMemory{size_t(m.measuredPoints),size_t(m.historyBytes),size_t(m.sharedBytes),0};
    };
    if (!m.points) return;
    a.openRewind = m.direct;
    a.rewindView = [&frame, &m, timeline=Timeline{}, reset=true](const resources::Fonts &fonts,
            const menus::CoreActions::UploadPreview &upload) mutable {
        if (reset) timeline.reset(m.points - 1, m.binding);
        reset = false;
        const auto result = timeline.draw(m.points - 1, fonts, ImGui::GetIO().DisplaySize, 2.0,
            [&](int i){ return m.age(m.history, i); }, [](size_t, size_t){},
            [&](int i){
                const auto image = upload(i, m.width, m.height, m.preview(m.history, i));
                return Timeline::Texture{image.texture.GetTexID(), float(m.width) / m.height};
            }, [](const char *s){ return std::string(s); });
        if (result == Timeline::Result::None) return Cmd::None;
        reset = true;
        if (result == Timeline::Result::Cancel) return m.direct ? Cmd::Resume : Cmd::Continue;
        frame.action = WoRewind;
        frame.index = int(timeline.selected());
        return Cmd::Resume;
    };
}
