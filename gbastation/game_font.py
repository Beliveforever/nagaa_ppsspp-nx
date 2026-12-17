"""WoPlay game font option shared by the native and libretro hosts."""


def add_game_font(settings, language_key):
    for tab in settings["tabs"]:
        for section in tab["sections"]:
            options = section["options"]
            for index, option in enumerate(options):
                if option["key"] == language_key:
                    options.insert(index + 1, dict(
                        key="ppsspp_game_font", label="游戏字体", type="enum", default="ppsspp",
                        restart=True, description="汉化游戏缺字时建议使用 PPSSPP 字体。更改后请重新启动游戏。",
                        choices=[dict(value="ppsspp", label="PPSSPP 字体"),
                                 dict(value="xmb", label="XMB 固件字体")]))
                    return
    raise ValueError(f"Missing system language setting: {language_key}")
