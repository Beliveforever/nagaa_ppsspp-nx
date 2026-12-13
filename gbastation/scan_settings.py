"""Build the Switch module schema from the SDL launcher's supported INI keys."""
import json
import re
from pathlib import Path

root = Path(__file__).resolve().parents[1]
config = (root / "Core/Config.cpp").read_text(encoding="utf8")
launcher = (root / "SDL/SwitchLauncherUtil.h").read_text(encoding="utf8").split("LauncherSettingKeys(")[1]
groups = {"general": "General", "cpu": "CPU", "graphics": "Graphics", "textures": "Graphics",
          "performance": "Graphics", "speed": "Graphics", "audio": "Sound", "system": "SystemParam",
          "controls": "Control", "network": "Network"}
tabs = []
for group, body in re.findall(r'static const std::vector<std::string_view> (\w+)\{(.*?)\};', launcher, re.S):
    options = []
    for key in re.findall(r'"([^"]+)"', body):
        if key == "RewindSnapshotInterval":
            continue
        declaration = re.search(r'ConfigSetting\("' + key + r'",[^\n]+(?:\n\s*\.[^\n]+)*', config)
        if not declaration:
            raise ValueError(key)
        spec = declaration.group()
        label = re.search(r'\.Label\([^,]+,\s*"([^"]+)"', spec)
        option = dict(key=groups[group] + "/" + key, label=label[1] if label else key)
        choices = []
        if key == "GraphicsBackend":
            choices = [(s.upper(), s) for s in ("Deko3D", "Vulkan", "OpenGL", "Zink")]
            option.update(label="渲染后端", default="DEKO3D")
        elif re.search(r'SETTING\(g_Config,\s*b[A-Z]', spec):
            choices = [("@native", "核心默认"), ("True", "开启"), ("False", "关闭")]
        else:
            enum = re.search(r'\.Choices\((\w+)(?:,\s*(-?\d+))?\)', spec)
            names = re.search(r'\b' + enum[1] + r'\[\]\s*=\s*\{([^}]+)\}', config) if enum else None
            if names:
                choices = [("@native", "核心默认")]
                choices.extend((str(i), n) for i, n in enumerate(re.findall(r'"([^"]+)"', names[1]), int(enum[2] or 0)))
        if choices:
            option.update(type="enum", choices=[dict(value=v, label=l) for v, l in choices])
            option.setdefault("default", "@native")
        else:
            bounds = re.search(r'\.Range\(\s*(-?[\d.]+)f?,\s*(-?[\d.]+)f?', spec, re.I)
            default = re.search(r'SETTING\(g_Config,\s*\w+\),\s*(-?[\d.]+)f?,', spec)
            if bounds and default:
                numeric = float if "." in default[1] or "." in bounds[1]+bounds[2] else int
                option.update(type="int" if numeric == int else "float", default=numeric(default[1]),
                              min=numeric(bounds[1]), max=numeric(bounds[2]))
            else:
                option.update(type="text", default="", description="留空使用核心默认值")
        options.append(option)
    if group == "graphics":
        for key, values in (("SwitchFrameGeneration", ["False", "True"]),
                            ("SwitchFrameGenerationPerformance", ["False", "True"])):
            options.append(dict(key="Graphics/"+key, label=key, type="enum", default="@native",
                                choices=[dict(value=x, label=x if x != "@native" else "核心默认") for x in ["@native", *values]]))
    if options:
        title = {"general":"通用", "cpu":"处理器", "graphics":"图形", "textures":"纹理", "performance":"性能",
                 "speed":"速度", "audio":"音频", "system":"系统", "controls":"控制", "network":"网络"}[group]
        tabs.append(dict(name=title, sections=[dict(title=title, options=options)]))
tabs[0]["sections"][0]["options"].append(dict(key="WoPlay/LegacyStateGroup", label="读取旧版即时存档",
    type="enum", default="manual", choices=[dict(value=v, label=l) for v,l in
        [("manual","手动存档"),("cycle","循环存档"),("resume","继续游戏存档")]]))
(root / "gbastation/settings.json").write_text(json.dumps(dict(tabs=tabs), ensure_ascii=False, indent=2)+"\n", encoding="utf8")
