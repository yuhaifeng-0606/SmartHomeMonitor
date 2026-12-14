# -*- coding: utf-8 -*-
"""把本地改动同步到板子并编译（§3.6 挂载相关代码）"""
import os, sys, paramiko

HOST, USER, PWD = "192.168.14.99", "root", "0606"
BASE = r"D:\Graduation_project\SmartHomeMonitor"
REMOTE = "/root/SmartHomeMonitor"

FILES = [
    "main.cpp",
    "SmartHomeMonitor.pro",
    "core/global.h",
    "core/sensorbus.cpp",
    "core/sensorbus.h",
    "core/sensorhub.cpp",
    "core/sensorhub.h",
    "core/netconfig.cpp",
    "core/syncserver.cpp",
    "core/syncserver.h",
    "core/syncprotocol.h",
    "core/datasource.cpp",
    "core/datasource.h",
    "core/settingutil.cpp",
    "core/storagepath.cpp",
    "core/storagepath.h",
    "core/audiolink.cpp",
    "core/audiolink.h",
    "ai/speechengine.cpp",
    "ai/speechengine.h",
    "controller/monitorcontroller.cpp",
    "controller/alarmcontroller.cpp",
    "controller/alarmcontroller.h",
    "video/playbackthread.cpp",
    "video/playbackthread.h",
    "view/playbackview.cpp",
    "view/playbackview.h",
    "view/voiceview.cpp",
    "view/voiceview.h",
    "view/voiceview.ui",
    "view/settingview.cpp",
    "view/settingview.h",
    "view/loginwin.cpp",
    "view/loginwin.h",
    "view/loginwin.ui",
    "model/usermodel.cpp",
    "model/usermodel.h",
    "model/recordmodel.cpp",
    "model/recordmodel.h",
    "model/alarmmodel.cpp",
    "model/alarmmodel.h",
    "net/remoteclient.cpp",
    "net/remoteclient.h",
    "net/nfslauncher.cpp",
    "net/nfslauncher.h",
    "net/mqttbridge.cpp",
    "net/mqttbridge.h",
    "net/nas-mount.sh",
    "net/systemd/smarthome-nas.service",
]

def main():
    build = "--build" in sys.argv
    cli = paramiko.SSHClient()
    cli.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    cli.connect(HOST, username=USER, password=PWD, timeout=10)
    sftp = cli.open_sftp()

    def same_content(lp, rp):
        """内容一致就不上传 —— 否则每次 sftp.put 都会刷新 mtime，
        make 会把这些文件全部重编，ARM 上 -O2 一次就是十几分钟。"""
        try:
            rs = sftp.stat(rp)
        except IOError:
            return False
        if rs.st_size != os.path.getsize(lp):
            return False
        with open(lp, "rb") as f:
            local = f.read()
        with sftp.file(rp, "rb") as f:
            remote = f.read()
        return local == remote

    for f in FILES:
        lp = os.path.join(BASE, f.replace("/", os.sep))
        rp = REMOTE + "/" + f
        remote_dir = rp.rsplit("/", 1)[0]
        try:
            sftp.stat(remote_dir)
        except IOError:
            # 递归建目录
            parts, cur = remote_dir.strip("/").split("/"), ""
            for p in parts:
                cur += "/" + p
                try: sftp.stat(cur)
                except IOError: sftp.mkdir(cur)
        if same_content(lp, rp):
            print("[skip] %-42s 未变化" % f)
            continue
        sftp.put(lp, rp)
        print("[put] %-42s %d bytes" % (f, os.path.getsize(lp)))
    sftp.close()

    def run(c, tmo=900):
        _, o, e = cli.exec_command(c, timeout=tmo)
        out = o.read().decode("utf-8", "replace")
        err = e.read().decode("utf-8", "replace")
        return out, err

    if build:
        print("\n### stop service")
        print(run("systemctl stop smarthomemonitor; echo rc=$?")[0].strip())

        print("\n### qmake")
        o, e = run("cd %s && /usr/lib/qt5/bin/qmake SmartHomeMonitor.pro 2>&1 | tail -5; echo rc=$?" % REMOTE)
        print((o + e).strip())

        print("\n### make -j2 (可能几分钟)")
        o, e = run("cd %s && make -j2 2>&1 | tail -25; echo MAKE_RC=${PIPESTATUS[0]}" % REMOTE)
        print((o + e).strip())

        print("\n### error count")
        print(run("cd %s && make 2>&1 | grep -ci ' error' || true" % REMOTE)[0].strip())

        print("\n### binary")
        print(run("ls -l %s/bin/SmartHomeMonitor" % REMOTE)[0].strip())

    cli.close()

if __name__ == "__main__":
    main()
