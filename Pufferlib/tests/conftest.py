import os

# 直接运行 pytest 时也要避免 WSLg 的音频连接阻塞 Godot 启动。
if os.environ.get("BROTATO_KEEP_PULSE") != "1" and os.environ.get("PULSE_SERVER") in (None, "unix:/mnt/wslg/PulseServer"):
    os.environ["PULSE_SERVER"] = "unix:/tmp/brotato-no-pulse"
