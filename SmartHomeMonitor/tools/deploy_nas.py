# -*- coding: utf-8 -*-
"""部署 §3.6 PC 共享 → 板子挂载 到板子：脚本 + systemd unit + ini 增补"""
import os, paramiko, sys

HOST, USER, PWD = "192.168.14.99", "root", "0606"
BASE = r"D:\Graduation_project\SmartHomeMonitor"

FILES = [
    (BASE + r"\net\nas-mount.sh",                   "/usr/local/sbin/nas-mount.sh", 0o755),
    (BASE + r"\net\nas-mount.sh",                   "/root/SmartHomeMonitor/net/nas-mount.sh", 0o755),
    (BASE + r"\net\systemd\smarthome-nas.service",  "/etc/systemd/system/smarthome-nas.service", 0o644),
]

CMDS = [
    "chmod 755 /usr/local/sbin/nas-mount.sh",
    "ls -l /usr/local/sbin/nas-mount.sh /etc/systemd/system/smarthome-nas.service",
    "systemctl daemon-reload",
    "systemctl enable smarthome-nas.service 2>&1",
    "systemctl is-enabled smarthome-nas.service",
]

# ini 里补 [storage] 段（只追加，不动已有 [sync]）
INI_PATCH = r'''
# ---- 追加：DESIGN §3.6 存储落点（大文件不落 eMMC）----
grep -q '^\[storage\]' /root/SmartHomeMonitor/bin/config/network.ini || cat >> /root/SmartHomeMonitor/bin/config/network.ini <<'EOF'

[storage]
# 板端：PC 共享目录挂到哪儿（与 /usr/local/sbin/nas-mount.sh 一致）
nasRoot=/mnt/nas
# 板端：PC 的地址（连上 PC 后主程序会把真实 IP 写进 /run/smarthome/pc.ip，优先于这里）
pcHost=192.168.14.51
# 板端：PC 端 NFS 导出的共享名（WinNFSd 的导出别名）
pcShare=/nas
# PC 端：共享目录在本机的真实路径（回放页用它把 /mnt/nas/... 换成本地路径）
nasLocal=D:/Graduation_project/SmartHomeData
usbRoot=/media/usb0
force=none
EOF
echo "--- ini [storage] ---"; sed -n '/\[storage\]/,$p' /root/SmartHomeMonitor/bin/config/network.ini
'''

def main():
    cli = paramiko.SSHClient()
    cli.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    cli.connect(HOST, username=USER, password=PWD, timeout=10)
    sftp = cli.open_sftp()

    for local, remote, mode in FILES:
        if not os.path.exists(local):
            print("!! missing local:", local); sys.exit(1)
        sftp.put(local, remote)
        sftp.chmod(remote, mode)
        print("[put] %-58s -> %s" % (os.path.basename(local), remote))

    sftp.close()

    def run(c, tmo=60):
        _, o, e = cli.exec_command(c, timeout=tmo)
        out = o.read().decode("utf-8", "replace").strip()
        err = e.read().decode("utf-8", "replace").strip()
        return (out + ("\n[err] " + err if err else "")).strip()

    for c in CMDS:
        print("\n### " + c)
        print(run(c) or "(empty)")

    print("\n### ini 补 [storage]")
    print(run(INI_PATCH) or "(empty)")

    cli.close()

if __name__ == "__main__":
    main()
