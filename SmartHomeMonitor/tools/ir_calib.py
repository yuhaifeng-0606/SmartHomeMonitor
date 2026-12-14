# -*- coding: utf-8 -*-
"""红外键位校准：板上后台跑 ./SmartHomeMonitor --irdump，把 NEC 原码落盘

为什么要停服务：
  smarthomemonitor.service 里的 run.sh 已经占了 /dev/fb0（linuxfb）
  和 gpio22（红外输入）。两个进程抢同一个 framebuffer 会有一个起不来，
  --irdump 也就跑不出结果。

用法：
  python tools/ir_calib.py start    # 停服务 -> 后台起 --irdump（日志 /tmp/ir.log）
  python tools/ir_calib.py log      # 看已抓到的码（含去重统计）
  python tools/ir_calib.py stop     # 杀掉 --irdump，恢复服务

按完遥控器后：log 里每个按键一行
    IR code= 0x "00ff45bd"  cmd= 0x "45"
  code 是 32bit 原码（addr + ~addr + cmd + ~cmd），cmd 取 bit16~23。
"""
import sys
import re
import time
import paramiko

HOST, USER, PWD = "192.168.14.99", "root", "0606"
BINDIR = "/root/SmartHomeMonitor/bin"
LOG = "/tmp/ir.log"

# 服务里那段触摸设备探测（/dev/input/by-path）必须带上，
# 否则 QApplication 起 linuxfb 时找不到触摸。--irdump 虽不点界面，
# 但少配环境变量 Qt 可能直接 abort。原样复用 run.sh 的逻辑。
#
# ★ 必须写成独立 .sh 再让 setsid 执行，不能塞进 ssh 的 sh -c '...'：
#   run.sh 里 sed 's#...#...#' 的单引号会和外层单引号提前配对，
#   实测报 `/bin/sh: 1: Syntax error: "then" unexpected`。
REMOTE_SH = r"""#!/bin/sh
export QT_QPA_PLATFORM=linuxfb
export LANG=C.UTF-8
export SHM_IR_DEBUG=1
TS=/dev/input/by-path/platform-21a0000.i2c-event
if [ ! -e "$TS" ]; then
    TS=$(grep -l Goodix /sys/class/input/event*/device/name 2>/dev/null | head -1 \
         | sed 's#/sys/class/input/\(event[0-9]*\)/device/name#/dev/input/\1#')
fi
if [ -n "$TS" ]; then
    export QT_QPA_GENERIC_PLUGINS="evdevtouch:$TS"
    echo "[irdump.sh] touch: $TS"
fi
cd /root/SmartHomeMonitor/bin || exit 1
exec ./SmartHomeMonitor --irdump
"""


def conn():
    c = paramiko.SSHClient()
    c.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    c.connect(HOST, username=USER, password=PWD, timeout=10)
    return c


def run(c, cmd, tmo=60):
    _, o, e = c.exec_command(cmd, timeout=tmo)
    return (o.read().decode("utf-8", "replace")
            + e.read().decode("utf-8", "replace")).strip()


def cmd_start():
    c = conn()
    print(run(c, "systemctl stop smarthomemonitor; echo stop_rc=$?"))
    time.sleep(1.5)
    # 上传远程启动脚本（换行必须是 LF，CRLF 会让 sh 报 "not found"）
    sftp = c.open_sftp()
    with sftp.file("/tmp/irdump.sh", "w") as f:
        f.write(REMOTE_SH)
    sftp.close()
    print(run(c, "chmod +x /tmp/irdump.sh; sed -i 's/\\r$//' /tmp/irdump.sh; "
                 "sh -n /tmp/irdump.sh && echo SYNTAX_OK"))
    # setsid 脱离当前 SSH 会话，channel 关掉也不会把子进程带走
    print(run(c, ": > %s; setsid /tmp/irdump.sh >> %s 2>&1 < /dev/null & "
                 "sleep 2; echo launch_ok" % (LOG, LOG)))
    print("--- pgrep ---")
    print(run(c, "pgrep -af 'SmartHomeMonitor --irdump' || echo NOT_RUNNING"))
    print("--- 启动日志（前 15 行）---")
    print(run(c, "head -15 %s" % LOG))
    c.close()


def parse(text):
    """兼容 QDebug 加引号/加空格的两种排版，抓 8 位 code 与 2 位 cmd"""
    out = []
    for line in text.splitlines():
        if "IR code" not in line:
            continue
        m8 = re.findall(r"\b([0-9a-fA-F]{8})\b", line)
        m2 = re.findall(r"cmd=0x[\"\s]*([0-9a-fA-F]{2})\b", line)
        if m8:
            code = m8[-1]
            cmd = m2[-1] if m2 else code[2:4] if len(code) == 8 else "??"
            out.append((code.lower(), cmd.lower()))
    return out


def cmd_log():
    c = conn()
    text = run(c, "cat %s" % LOG)
    pairs = parse(text)
    if not pairs:
        print("还没抓到任何红外码。确认：遥控器对着 HX1838 按、板子已上电、"
              "服务确实停过（framebuffer 释放）")
    else:
        print("按抓取顺序（共 %d 条）：" % len(pairs))
        seq = []
        for code, cmdv in pairs:
            if not seq or seq[-1][1] != code:
                seq.append((code, cmdv))
        print("%-4s %-10s %-6s" % ("#", "code", "cmd"))
        for i, (code, cmdv) in enumerate(seq, 1):
            print("%-4d 0x%-8s 0x%s" % (i, code, cmdv))
        print("\n--- 去重统计 ---")
        for code, cmdv in seq:
            print("0x%s -> cmd 0x%s  (出现 %d 次)"
                  % (code, cmdv, sum(1 for x, _ in pairs if x == code)))
    c.close()


def cmd_stop():
    c = conn()
    print(run(c, "pkill -f 'SmartHomeMonitor --irdump'; sleep 1; "
                 "pgrep -af 'SmartHomeMonitor --irdump' || echo KILLED"))
    print(run(c, "systemctl start smarthomemonitor; sleep 2; "
                 "systemctl is-active smarthomemonitor"))
    c.close()


if __name__ == "__main__":
    act = sys.argv[1] if len(sys.argv) > 1 else "log"
    {"start": cmd_start, "log": cmd_log, "stop": cmd_stop}.get(act, cmd_log)()
