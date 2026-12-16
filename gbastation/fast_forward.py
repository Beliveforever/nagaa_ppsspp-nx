"""Shared options for the two WoPlay PPSSPP hosts."""
def options():
    def choice(key, label, default, values):
        return dict(key=key, label=label, type="enum", default=default,
                    choices=[dict(value=value, label=text) for value, text in values])

    return [
        choice("fast_forward_mode", "倍速模式", "hold", [("hold", "按住"), ("toggle", "切换")]),
        choice("fast_forward_speed", "倍速速率", "200", [
            ("150", "1.5×"), ("200", "2×"), ("300", "3×"), ("400", "4×"), ("unlimited", "无限制")]),
        dict(key="fast_forward_volume", label="倍速音量（%）", type="int", default=100, min=0, max=100, step=5),
    ]
