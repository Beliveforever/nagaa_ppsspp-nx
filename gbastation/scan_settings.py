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
        if key in ("RewindSnapshotInterval", "GraphicsBackend"):
            continue
        declaration = re.search(r'ConfigSetting\("' + key + r'",[^\n]+(?:\n\s*\.[^\n]+)*', config)
        if not declaration:
            raise ValueError(key)
        spec = declaration.group()
        label = re.search(r'\.Label\([^,]+,\s*"([^"]+)"', spec)
        option = dict(key=groups[group] + "/" + key, label=label[1] if label else key)
        choices = []
        if re.search(r'SETTING\(g_Config,\s*b[A-Z]', spec):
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
# WoPlay-native actions and bindings are not PPSSPP INI entries.
labels = {
    "通用": "启动时读取 即时存档栏位数 撤销存档 读档前确认 截图模式 使用PNG截图 启用金手指 启用插件 精确报告剩余空间 读取旧版即时存档",
    "处理器": "处理器核心 CPU频率 快速内存 I/O时序",
    "图形": "内部渲染分辨率 多重采样 垂直同步 低延迟显示 并行帧数 跳帧 自动跳帧 重复帧 纹理过滤 智能2D过滤 各向异性过滤 LSFG补帧 LSFG性能模式",
    "纹理": "纹理放大倍数 纹理放大算法 去除色阶 纹理替换 替换纹理加载速度",
    "性能": "跳过缓冲区效果 GPU回读模式 光晕效果 深度光栅化",
    "速度": "备用速度 备用速度2 模拟快进速度",
    "音频": "启用声音 游戏音量 混响音量 快进音量 成就音量 音频同步 填补音频间隙",
    "系统": "PSP型号 昵称 系统语言 确认按键 时间格式 日期格式 夏令时 记忆棒容量",
    "控制": "模拟摇杆限制死区 扳机阈值 摇杆阈值 连发间隔 屏幕触控按钮 触控样式 触控透明度 触控隐藏延时 禁用方向键斜向 摇杆自动回中 固定触控方向键",
    "网络": "启用无线网络 内置AdHoc服务器 AdHoc服务器地址 中继模式 使用UDP 可靠PDP传输 端口偏移 网络用户名 自动DNS 首选DNS 最小超时 强制首次连接 启用联机聊天 聊天按钮位置 聊天窗口位置 聊天时间戳 快捷聊天 快捷消息1 快捷消息2 快捷消息3 快捷消息4 快捷消息5",
}
for tab in tabs:
    names = labels[tab["name"]].split()
    options = tab["sections"][0]["options"]
    assert len(names) == len(options), tab["name"]
    for opt, label in zip(options, names):
        opt["label"] = label
        if len(opt.get("choices", [])) > 4:
            opt["menu_stepper"] = True
    if tab["name"] == "网络":
        tab["multiplayer"] = True
        tab["name"] = "联机"
        tab["sections"][0]["title"] = "PSP · Ad Hoc"
    if tab["name"] in ("图形", "纹理", "性能"):
        tab["pausePage"] = "display"
tabs[0]["sections"][0]["options"][:0] = [
    dict(key="save_on_exit", label="退出时自动存档", type="bool", default=True),
    dict(key="resume_on_launch", label="启动时继续自动存档", type="bool", default=False),
]
tabs[2]["sections"][0]["options"].append(dict(
    key="Graphics/PrecompilePipelinesOnBoot", label="启动时预编译管线", type="enum", default="False",
    choices=[dict(value="False", label="关闭"), dict(value="True", label="开启")]))
bindings = [["circle","圆圈 ○","A"],["cross","叉号 ×","B"],["triangle","三角 △","X"],["square","方块 □","Y"],["l","L","L"],["r","R","R"],["start","START","Plus"],["select","SELECT","Minus"],["up","方向键上","Up"],["down","方向键下","Down"],["left","方向键左","Left"],["right","方向键右","Right"],["analogUp","摇杆上","LStickUp"],["analogDown","摇杆下","LStickDown"],["analogLeft","摇杆左","LStickLeft"],["analogRight","摇杆右","LStickRight"],["fast","快进","StickR"]]
tabs.append(dict(name="按键映射", sections=[dict(title="PSP", options=[
    dict(key="psp.key."+key, label=label, type="binding", default=button) for key,label,button in bindings])]))
for name, opts in [
    ("遮罩", [
        dict(key="overlayLayer", label="遮罩层级", type="enum", default="above", overlay_control=True,
             choices=[dict(value="above", label="画面上方"), dict(value="below", label="画面下方")]),
        dict(key="overlayEnabled", label="启用遮罩", type="bool", default=False, overlay_control=True),
        dict(key="overlayPath", label="遮罩路径", type="string", default="", overlay_control=True),
    ]),
    ("着色器", [
        dict(key="filter", label="内置滤镜", type="enum", default="0", choices=[
            dict(value=value,label=label) for value,label in [
                ("0","关闭"),("FXAA","FXAA"),("Natural","自然色彩"),("Sharpen","锐化"),
                ("CRT","显像管"),("Scanlines","扫描线"),("PSPColor","PSP 色彩")]]),
        dict(key="shaderEnabled", label="启用 Slang 着色器", type="bool", default=False, editor_only=True),
        dict(key="shaderPreset", label="Slang 预设", type="string", default="", editor_only=True),
        dict(key="shaderParameters", label="着色器参数", type="string", default="{}", editor_only=True),
    ]),
]:
    tabs.append(dict(name=name,pausePage="display",displayTab=name,sections=[dict(title=name,options=opts)]))
(root / "gbastation/settings.json").write_text(json.dumps(dict(tabs=tabs), ensure_ascii=False, indent=2)+"\n", encoding="utf8")
