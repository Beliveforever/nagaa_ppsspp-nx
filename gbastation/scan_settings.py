"""Build the WoPlay Switch schema using PPSSPP configuration declarations."""
import json
from fast_forward import options as fast_forward_options
from game_font import add_game_font
import re
from pathlib import Path

root = Path(__file__).resolve().parents[1]
config = (root / "Core/Config.cpp").read_text(encoding="utf8")
# Keep deployed INI sections and order stable across changes to the standalone launcher.
pages = {
    "general": ("AutoLoadSaveState", "SaveStateSlotCount", "EnableStateUndo", "ConfirmLoadState",
        "RewindSnapshotInterval", "ScreenshotMode", "ScreenshotsAsPNG", "EnableCheats",
        "EnablePlugins", "ReportAccurateFreeStorageSpace",),
    "cpu": ("CPUCore", "CPUSpeed", "FastMemoryAccess", "IOTimingMethod",),
    "graphics": ("GraphicsBackend", "InternalResolution", "MultiSampleLevel", "VerticalSync",
        "LowLatencyPresent", "InflightFrames", "FrameSkip", "AutoFrameSkip",
        "RenderDuplicateFrames", "TextureFiltering", "Smart2DTexFiltering", "AnisotropyLevel",),
    "textures": ("TexScalingLevel", "TexScalingType", "TexDeposterize", "ReplaceTextures",
        "ReplacementTextureLoadSpeed",),
    "performance": ("SkipBufferEffects", "SkipGPUReadbackMode", "BloomHack", "DepthRasterMode",),
    "audio": ("Enable", "GameVolume", "ReverbRelativeVolume",
        "AchievementVolume", "AudioSyncMode", "FillAudioGaps",),
    "system": ("PSPModel", "NickName", "GameLanguage", "ButtonPreference",
        "ParamTimeFormat", "ParamDateFormat", "DayLightSavings", "MemStickSize",),
    "controls": ("AnalogLimiterDeadzone", "AnalogTriggerThreshold", "AnalogStickThreshold", "RapidFileInterval",
        "ShowTouchControls", "TouchButtonStyle", "TouchButtonOpacity", "TouchButtonHideSeconds",
        "DisableDpadDiagonals", "AutoCenterTouchAnalog", "StickyTouchDPad",),
    "network": ("EnableWlan", "EnableAdhocServer", "proAdhocServer", "AdhocServerRelayMode",
        "AdhocUseUdp", "AdhocRelayModeEnetPdpReliable", "PortOffset", "InfrastructureUsername",
        "InfrastructureAutoDNS", "PrimaryDNSServer", "MinTimeout", "ForcedFirstConnect",
        "EnableNetworkChat", "ChatButtonPosition", "ChatScreenPosition", "ChatTimestamps",
        "EnableQuickChat", "QuickChat1", "QuickChat2", "QuickChat3",
        "QuickChat4", "QuickChat5",),
}
groups = {"general": "General", "cpu": "CPU", "graphics": "Graphics", "textures": "Graphics",
          "performance": "Graphics", "audio": "Sound", "system": "SystemParam",
          "controls": "Control", "network": "Network"}
# These keys use string storage in deployed modules. Keep that wire format for
# WoPlay 1.2.7, but describe the editor and the fresh-install fallback separately.
percent = {
    "GameVolume": (0, 100, 1, 100), "ReverbRelativeVolume": (0, 200, 1, 100),
    "AchievementVolume": (0, 100, 1, 75),
}
native = {
    "EnableStateUndo": "True", "CPUCore": "1", "IOTimingMethod": "0", "InternalResolution": "0",
    "DepthRasterMode": "0", "AudioSyncMode": "0", "PSPModel": "1", "ButtonPreference": "1",
    "ParamTimeFormat": "0", "ParamDateFormat": "0", "DayLightSavings": "False", "ShowTouchControls": "False",
    "AdhocServerRelayMode": "0", "ChatButtonPosition": "0", "ChatScreenPosition": "0",
    "SkipGPUReadbackMode": "0", "SwitchFrameGeneration": "False", "SwitchFrameGenerationPerformance": "True",
}
labels_by_key = {
    "ScreenshotMode": "最终画面 游戏原图",
    "CPUCore": "解释器 JIT IR解释器 IR-JIT",
    "IOTimingMethod": "快速 主机 模拟延迟 慢速读取",
    "InternalResolution": "自动 " + " ".join(f"{n}×" for n in range(1, 11)),
    "InflightFrames": "无缓冲 缓冲1帧 缓冲2帧",
    "TextureFiltering": "自动 最近邻 线性 高质量",
    "TexScalingType": "xBRZ 混合 双三次 混合双三次",
    "ReplacementTextureLoadSpeed": "慢速 中速 快速 立即",
    "SkipGPUReadbackMode": "正常 跳过 复制到纹理",
    "BloomHack": "关闭 保守 均衡 激进",
    "DepthRasterMode": "自动 低精度 关闭 始终开启",
    "AudioSyncMode": "平滑同步 低延迟",
    "GameLanguage": "自动 日语 英语 法语 西班牙语 德语 意大利语 荷兰语 葡萄牙语 俄语 韩语 繁体中文 简体中文",
    "ButtonPreference": "○确认 ×确认",
    "ParamTimeFormat": "24小时制 12小时制",
    "ParamDateFormat": "年月日 月日年 日月年",
    "TouchButtonStyle": "经典 细边框 发光边框",
    "AdhocServerRelayMode": "自动 开启 关闭",
    "ChatButtonPosition": "左下 下方 右下 左上 上方 右上 左侧 右侧 隐藏",
    "ChatScreenPosition": "左下 下方 右下 左上 上方 右上",
}
tabs = []
for group, keys in pages.items():
    options = []
    for key in keys:
        if key in ("RewindSnapshotInterval", "GraphicsBackend", "AutoLoadSaveState"):
            continue
        ini_key = "FastMemoryAccessDebug" if key == "FastMemoryAccess" else key
        declaration = re.search(r'ConfigSetting\("' + ini_key + r'",[^\n]+(?:\n\s*\.[^\n]+)*', config)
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
        if key in percent:
            low, high, step, initial = percent[key]
            option.update(type="text", default="", menu_percent=True, menu_min=low, menu_max=high,
                          menu_step=step, native_value=str(initial))
        elif choices:
            literal = re.search(r'SETTING\(g_Config,\s*\w+\),\s*(true|false|-?\d+),', spec)
            initial = native.get(key, literal[1].capitalize() if literal else None)
            assert initial in dict(choices), (key, initial)
            if key in labels_by_key:
                translated = labels_by_key[key].split()
                assert len(translated) == len(choices)-1, key
                choices[1:] = [(v, translated[i]) for i,(v,_) in enumerate(choices[1:])]
            else:
                choices = [(v, "关闭" if label=="Off" else label) for v,label in choices]
            option.update(native_value=initial)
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
                option.update(type="text", default="")
        options.append(option)
    if group == "graphics":
        for key, values in (("SwitchFrameGeneration", ["False", "True"]),
                            ("SwitchFrameGenerationPerformance", ["False", "True"])):
            options.append(dict(key="Graphics/"+key, label=key, type="enum", default="@native",
                                native_value=native[key], choices=[dict(value=x, label=l) for x,l in
                                    [("@native", "核心默认"), ("False", "关闭"), ("True", "开启")]]))
    if options:
        title = {"general":"通用", "cpu":"处理器", "graphics":"图形", "textures":"纹理", "performance":"性能",
                 "audio":"音频", "system":"系统", "controls":"控制", "network":"网络"}[group]
        tabs.append(dict(name=title, sections=[dict(title=title, options=options)]))
tabs[0]["sections"][0]["options"].append(dict(key="WoPlay/LegacyStateGroup", label="读取旧版即时存档",
    type="enum", default="manual", choices=[dict(value=v, label=l) for v,l in
        [("manual","手动存档"),("cycle","循环存档"),("resume","继续游戏存档")]]))
# WoPlay-native actions and bindings are not PPSSPP INI entries.
labels = {
    "通用": "即时存档栏位数 保留覆盖前的存档 读档前确认 截图模式 使用PNG截图 启用金手指 启用插件 精确报告剩余空间 读取旧版即时存档",
    "处理器": "处理器核心 CPU频率 快速内存 I/O时序",
    "图形": "内部渲染分辨率 多重采样 垂直同步 低延迟显示 并行帧数 跳帧 自动跳帧 重复帧 纹理过滤 智能2D过滤 各向异性过滤 LSFG补帧 LSFG性能模式",
    "纹理": "纹理放大倍数 纹理放大算法 去除色阶 纹理替换 替换纹理加载速度",
    "性能": "跳过缓冲区效果 GPU回读模式 光晕效果 深度光栅化",
    "音频": "启用声音 游戏音量 混响音量 成就音量 音频同步 填补音频间隙",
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
        if opt["key"] in ("CPU/CPUCore", "SystemParam/PSPModel", "Graphics/InflightFrames"):
            opt["restart"] = True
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
    dict(key="undo_load_state", label="取消读档功能", type="bool", default=True,
         description="读档成功后 3 秒内双击 ZL，可恢复读档前的进度。"),
    dict(key="rewind_interval_seconds", label="倒带记录间隔（秒）", type="int", min=1, max=10, step=1, default=2,
         description="绑定倒带快捷键后开始记录。间隔越短，记录越频繁。"),
    dict(key="rewind_max_frames", label="倒带记录数量（帧）", type="int", min=5, max=20, step=1, default=10,
         description="每帧含 225 KiB 缩略图，压缩状态大小随游戏变化。建议 10 帧，内存充足可调至 20 帧。"),
]
tabs[2]["sections"][0]["options"].append(dict(
    key="Graphics/PrecompilePipelinesOnBoot", label="启动时预编译管线", type="enum", default="False",
    choices=[dict(value="False", label="关闭"), dict(value="True", label="开启")]))
# Settings exposed by the Switch host independently of the standalone SDL pages.
def setting(key, label, default, *, values=None, bounds=None, restart=False):
    ini_key = key.split("/")[1]
    if f'ConfigSetting("{ini_key}",' not in config:
        raise ValueError(key)
    item = dict(key=key, label=label, default=default)
    if bounds:
        low, high, step = bounds
        item.update(type="int" if isinstance(default, int) else "float", min=low, max=high, step=step)
    elif values:
        item.update(type="enum", default=str(default),
                    choices=[dict(value=str(i), label=name) for i, name in enumerate(values)])
    else:
        item.update(type="enum", default=str(default),
                    choices=[dict(value="False", label="关闭"), dict(value="True", label="开启")])
    if values and len(values) > 4:
        item["menu_stepper"] = True
    if restart:
        item["restart"] = True
    return item


tabs.insert(5, dict(name="速度", sections=[dict(title="倍速", options=fast_forward_options())]))
by_title = {tab["name"]: tab["sections"] for tab in tabs}
by_title["音频"][0]["options"][:0] = [
    setting("Sound/SwitchAudioBackend", "音频后端", 0, values=["audren", "audout"], restart=True),
    setting("Sound/SwitchAudioBuffer", "音频缓冲", 1, values=["小 · 低延迟", "中 · 均衡", "大 · 更稳定"], restart=True),
]
by_title["处理器"][0]["options"].extend([
    setting("General/ForceLagSync2", "低延迟 CPU 时序", False),
    setting("General/CacheFullIsoInRam", "将完整 ISO 缓存到内存", False, restart=True),
])
by_title["通用"][0]["options"].append(
    setting("General/GameBootAnimation", "PSP 启动动画", True, restart=True))
graphics = by_title["图形"][0]["options"]
# The shared picture editor owns these controls. Keep them in native presets.
graphics.extend([
    dict(key="psp.layout.mode", label="画面模式", type="enum", default="fit", editor_only=True,
         choices=[dict(value=v, label=l) for v,l in [
             ("fit","保持比例"), ("fill","填充"), ("integer","整数倍"), ("custom","自定义")]]),
    dict(key="psp.layout.integer", label="整数倍缩放倍率", type="int", default=0, min=0, max=8, step=1, editor_only=True),
    dict(key="psp.layout.customFrame", label="自定义画面设置", type="string", default="{}", editor_only=True),
])
graphics.insert(5, setting("Graphics/LimitFrameRateTo30", "限制到 30 FPS", 0, values=["自动", "始终", "关闭"]))
for option in graphics:
    if option["key"] in ("Graphics/SwitchFrameGeneration", "Graphics/SwitchFrameGenerationPerformance"):
        option["restart"] = True
by_title["控制"][:0] = [
    dict(title="摇杆校准", options=[
        setting("Control/AnalogDeadzone", "摇杆死区", 0.1, bounds=(0, 0.95, 0.01)),
        setting("Control/AnalogSensitivity", "摇杆灵敏度", 1.1, bounds=(0.1, 3, 0.05)),
        setting("Control/AnalogDeadzoneShape", "死区形状", 1, values=["圆形", "方形", "十字形"]),
        setting("Control/AnalogAxialDeadzone", "轴向反死区", 0.0, bounds=(0, 0.5, 0.01)),
        setting("Control/AnalogInverseDeadzone", "最小输出半径", 0.0, bounds=(0, 0.5, 0.01)),
        setting("Control/AnalogResponseCurve", "响应曲线", 0, values=["线性", "灵敏", "平缓", "宽幅"]),
    ]),
    dict(title="体感控制", options=[
        setting("Control/TiltInputEnabled", "启用体感", False),
        setting("Control/TiltInputType", "映射目标", 1,
                values=["关闭", "左摇杆", "方向键", "动作键", "L / R", "右摇杆"]),
        setting("Control/TiltUseGyro", "使用陀螺仪", True),
        setting("Control/TiltSensitivityX", "水平灵敏度", 60, bounds=(10, 200, 5)),
        setting("Control/TiltSensitivityY", "垂直灵敏度", 60, bounds=(10, 200, 5)),
        setting("Control/TiltInvertX", "反转水平轴", False),
        setting("Control/TiltInvertY", "反转垂直轴", False),
        setting("Control/TiltAnalogDeadzoneRadius", "体感死区", 0.0, bounds=(0, 0.95, 0.01)),
        setting("Control/TiltInverseDeadzone", "体感反死区", 0.0, bounds=(0, 0.5, 0.01)),
    ]),
]
bindings = [["circle","圆圈 ○","A"],["cross","叉号 ×","B"],["triangle","三角 △","X"],["square","方块 □","Y"],["l","L","L"],["r","R","R"],["start","START","Plus"],["select","SELECT","Minus"],["up","方向键上","Up"],["down","方向键下","Down"],["left","方向键左","Left"],["right","方向键右","Right"],["analogUp","摇杆上","LStickUp"],["analogDown","摇杆下","LStickDown"],["analogLeft","摇杆左","LStickLeft"],["analogRight","摇杆右","LStickRight"],["fast","快进","StickR"],
            ["rewind","倒带","None"], ["quickSave","快速存档","None"], ["quickLoad","快速读档","None"]]
tabs.append(dict(name="按键映射", sections=[dict(title="PSP", options=[
    dict(key="psp.key."+key, label=label, type="binding", default=button) for key,label,button in bindings] + [
    dict(key="menu_hotkey", label="暂停菜单", type="binding", default="ZL+ZR",
         description="未绑定时使用 ZL + ZR。")])]))
servers = json.loads((root / "assets/adhoc-servers.json").read_text(encoding="utf8"))["servers"]
for tab in tabs:
    for section in tab["sections"]:
        for option in section["options"]:
            if option["key"] == "Network/proAdhocServer":
                option["suggestions"] = list(dict.fromkeys(s["host"] for s in servers if s.get("host")))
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
add_game_font(dict(tabs=tabs), "SystemParam/GameLanguage")
keys = [option["key"] for tab in tabs for section in tab["sections"] for option in section["options"]]
if len(keys) != len(set(keys)) or {"resume_on_launch", "General/AutoLoadSaveState"} & set(keys):
    raise ValueError("Duplicate or host-owned PPSSPP option")
presets = json.loads((root / "gbastation/module.json").read_text(encoding="utf8"))["displayPresetOptions"]
missing = set(presets) - set(keys)
if missing:
    raise ValueError(f"Unknown PPSSPP display preset options: {sorted(missing)}")
(root / "gbastation/settings.json").write_text(json.dumps(dict(tabs=tabs), ensure_ascii=False, indent=2)+"\n", encoding="utf8")
