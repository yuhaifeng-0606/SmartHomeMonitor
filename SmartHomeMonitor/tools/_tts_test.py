# -*- coding: utf-8 -*-
"""独立测试 sherpa-onnx VITS TTS：能不能合成、耗时多久"""
import glob
import os
import time
import wave
import array

import sherpa_onnx

BASE = r"D:\Graduation_project\SmartHomeMonitor\tools\speechd\models"
d = glob.glob(os.path.join(BASE, "sherpa-onnx-vits-zh-*"))
print("模型目录:", d)
if not d:
    raise SystemExit("没找到 sherpa-onnx-vits-zh-*")

d = d[0]
t0 = time.time()
tts = sherpa_onnx.OfflineTts(sherpa_onnx.OfflineTtsConfig(
    model=sherpa_onnx.OfflineTtsModelConfig(
        vits=sherpa_onnx.OfflineTtsVitsModelConfig(
            model=os.path.join(d, "model.onnx"),
            tokens=os.path.join(d, "tokens.txt"),
            lexicon=os.path.join(d, "lexicon.txt"),
            dict_dir=d))))
print("加载耗时 %.2fs" % (time.time() - t0))

t1 = time.time()
audio = tts.generate("你好，我是小余，已为你打开灯光。", sid=0, speed=1.0)
dt = time.time() - t1
print("合成耗时 %.2fs, samples=%d, rate=%d" % (dt, len(audio.samples), audio.sample_rate))

out = r"D:\Graduation_project\SmartHomeMonitor\tools\_tts_test.wav"
pcm = array.array("h", (int(max(-1.0, min(1.0, v)) * 32767) for v in audio.samples))
w = wave.open(out, "wb")
w.setnchannels(1)
w.setsampwidth(2)
w.setframerate(audio.sample_rate)
w.writeframes(pcm.tobytes())
w.close()
print("已写出:", out)
