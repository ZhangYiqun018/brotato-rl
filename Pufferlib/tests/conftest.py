import os

# 直接运行 pytest 时也要避免 WSLg 的音频连接阻塞 Godot 启动。
os.environ.setdefault("PULSE_SERVER", "unix:/tmp/brotato-no-pulse")
