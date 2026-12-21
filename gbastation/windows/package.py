"""Package the Windows WoPlay host with the installed PPSSPP libretro runtime."""
import argparse
import json
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from fast_forward import options as fast_forward_options
from game_font import add_game_font


def network_tab():
    def toggle(key, label):
        return dict(key="ppsspp_" + key, label=label, type="bool", default="disabled", restart=True)

    def choice(key, label, values, default):
        return dict(key="ppsspp_" + key, label=label, type="enum", default=default, restart=True,
                    menu_stepper=len(values) > 4, choices=[dict(label=v, value=v) for v in values])

    options = [
        toggle("enable_wlan", "启用无线网络"),
        toggle("enable_builtin_pro_ad_hoc_server", "内置 Ad Hoc 服务器"),
        choice("change_pro_ad_hoc_server_address", "Ad Hoc 服务器地址",
               ["localhost", "socom.cc", "psp.gameplayer.club", "myneighborsushicat.com"], "socom.cc"),
        choice("wlan_channel", "无线信道", ["Auto", "1", "6", "11"], "Auto"),
        choice("port_offset", "端口偏移", [str(i * 1000) for i in range(66)], "0"),
        toggle("enable_upnp", "启用 UPnP"),
        toggle("upnp_use_original_port", "UPnP 使用原始端口"),
        toggle("forced_first_connect", "强制首次连接"),
    ]
    return dict(name="联机", multiplayer=True, sections=[dict(title="PSP · Ad Hoc", options=options)])


def package(runtime, build, output):
    def read(path):
        return json.loads(path.read_text(encoding="utf-8-sig"))

    module = read(runtime / "module.json")
    if module["id"] != "ppsspp" or not module["is_libretro"]:
        raise ValueError("Expected the Windows PPSSPP libretro runtime")
    descriptor = read(Path(__file__).resolve().parents[1] / "module.json")
    for key in ("version", "minimumFrontendVersion"):
        module[key] = descriptor[key]
    module.pop("userStorageVersion", None)
    module["storagePathsVersion"] = 1
    module["playSessionVersion"] = 1
    settings = read(runtime / "settings.json")
    # An installed runtime can already contain the tabs generated below.
    settings["tabs"] = [tab for tab in settings["tabs"]
                        if not tab.get("multiplayer") and tab["name"] != "速度"]
    settings["tabs"].append(network_tab())
    for tab in settings["tabs"]:
        for section in tab["sections"]:
            options = section["options"]
            options[:] = [o for o in options if o["key"] != "ppsspp_game_font"]
            for option in options:
                if option["key"] == "remember_cheat_switches":
                    option["default"] = "enabled"
            keys = {option["key"] for option in options}
            if "fast_forward_speed" in keys:
                options[:] = [o for o in options if o["key"] not in {
                    "fast_forward_mode", "fast_forward_speed", "fast_forward_volume"}]
            if "auto_save_on_exit" in keys and "rewind_max_frames" not in keys:
                options[:0] = [
                    dict(key="rewind_interval_seconds", label="倒带记录间隔（秒）", type="int", min=1, max=10, step=1, default=2,
                         description="绑定倒带快捷键后开始记录。间隔越短，记录越频繁。"),
                    dict(key="rewind_max_frames", label="倒带记录数量（帧）", type="int", min=5, max=20, step=1, default=10,
                         description="每帧包含压缩状态和缩略图，大小随游戏变化。建议 10 帧，缓存上限 64 MiB。"),
                ]
            if "fast_forward_hotkey" in keys and "rewind_hotkey" not in keys:
                options.append(dict(key="rewind_hotkey", label="倒带", type="binding", default="None"))
    add_game_font(settings, "ppsspp_language")
    settings["tabs"].insert(1, dict(name="速度", sections=[dict(title="倍速", options=fast_forward_options())]))
    files = {p.relative_to(runtime).as_posix(): p for p in runtime.rglob("*")
             if p.is_file() and not any(part.startswith(".") for part in p.relative_to(runtime).parts)
             and (p.suffix.lower() == ".dll" or
                p.relative_to(runtime).parts[0] in {"lang", "gamelists", "shaders", "system", "ui",
                                                  "icon.png", "LICENSE-PPSSPP.txt"})}
    for name in ("woplay-ppsspp.exe", "woplay-ppsspp.dll"):
        files[name] = build / name
    if b"stateSearchDirectory" not in files["woplay-ppsspp.dll"].read_bytes():
        raise ValueError("Rebuild the WoPlay host with session storage paths before packaging")
    if "ppsspp_libretro.dll" not in files:
        raise FileNotFoundError("ppsspp_libretro.dll")
    output.parent.mkdir(exist_ok=True, parents=True)
    with ZipFile(output, "w", ZIP_DEFLATED, compresslevel=6) as archive:
        for name, obj in (("module.json", module), ("settings.json", settings)):
            archive.writestr("ppsspp/" + name, json.dumps(obj, ensure_ascii=False, indent=2) + "\n")
        for name, path in sorted(files.items()):
            archive.write(path, "ppsspp/" + name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("runtime", "build", "output"):
        parser.add_argument(name, type=Path)
    package(**vars(parser.parse_args()))
