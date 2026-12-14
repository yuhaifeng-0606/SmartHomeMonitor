#!/bin/sh
# SmartHomeMonitor 启动脚本（systemd 单元 smarthomemonitor.service 调它）
export QT_QPA_PLATFORM=linuxfb
export LANG=C.UTF-8

# 触摸设备节点号不是固定的：Goodix 挂在 i2c-0（platform-21a0000.i2c），
# 但 /dev/input/eventN 的编号会随 USB 设备枚举顺序变。曾经写死 event3，
# 重启后 event3 变成 Web Camera，Qt 直接报
#   evdevtouch: /dev/input/event3: Invalid ABS limits
# 整个界面点不动。所以按 by-path 锁定，再退回按设备名扫，绝不写死编号。
TS=/dev/input/by-path/platform-21a0000.i2c-event
if [ ! -e "$TS" ]; then
    TS=$(grep -l Goodix /sys/class/input/event*/device/name 2>/dev/null | head -1 \
         | sed 's#/sys/class/input/\(event[0-9]*\)/device/name#/dev/input/\1#')
fi
if [ -n "$TS" ]; then
    export QT_QPA_GENERIC_PLUGINS="evdevtouch:$TS"
    echo "[run.sh] 触摸设备: $TS"
else
    echo "[run.sh] 未找到触摸设备，界面将无法点击"
fi

cd /root/SmartHomeMonitor/bin || exit 1
exec ./SmartHomeMonitor
