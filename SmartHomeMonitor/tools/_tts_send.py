# -*- coding: utf-8 -*-
"""模拟 PC 端给板端发 TTS（走真实协议），验证板端能否放音"""
import base64
import socket
import wave

WAV = r"D:\Graduation_project\SmartHomeMonitor\tools\_tts_test.wav"
w = wave.open(WAV, "rb")
rate = w.getframerate()
frames = w.readframes(w.getnframes())
w.close()
print("PCM %d 字节, rate=%d, 时长 %.1fs  base64=%d 字符"
      % (len(frames), rate, len(frames) / 2 / rate, len(base64.b64encode(frames))))

b64 = base64.b64encode(frames).decode()
cmd = "TTS?rate=%d&data=%s\n" % (rate, b64)
print("命令总长 %d 字节（旧上限 8192，新上限 512K）" % len(cmd.encode()))

s = socket.create_connection(("192.168.14.99", 9500), timeout=10)
s.sendall(cmd.encode())
s.settimeout(20)
try:
    resp = s.recv(8192).decode("utf-8", "replace")
    print("板端响应:", resp.strip()[:300])
except Exception as e:
    print("读响应失败:", e)
s.close()
