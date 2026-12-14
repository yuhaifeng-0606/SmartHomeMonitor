# -*- coding: utf-8 -*-
"""探测可行挂载路径：板端 fuse/nfs 工具 + 编译机内核源码树"""
import paramiko

def probe(host, user, pwd, cmds, title):
    print("\n########## %s (%s) ##########" % (title, host))
    try:
        cli = paramiko.SSHClient()
        cli.set_missing_host_key_policy(paramiko.AutoAddPolicy())
        cli.connect(host, username=user, password=pwd, timeout=8)
    except Exception as e:
        print("!! 连接失败:", e)
        return
    for label, c in cmds:
        try:
            _, so, se = cli.exec_command(c, timeout=25)
            out = so.read().decode("utf-8", "replace").strip()
            err = se.read().decode("utf-8", "replace").strip()
            print("--- %s" % label)
            print(out or (err or "(empty)"))
            if out and err:
                print("[err]", err)
        except Exception as e:
            print("--- %s\n!! %s" % (label, e))
    cli.close()

# 板端：fuse / nfs 工具链
board = [
    ("fuse",        "grep -c fuse /proc/filesystems; ls -l /dev/fuse 2>&1"),
    ("nfs tools",   "which mount.nfs mount.nfs4; dpkg -l nfs-common 2>/dev/null | tail -1"),
    ("existing nfs","ls /mnt/nfs 2>&1 | head -5; mount | grep nfs"),
    ("mnt nas",     "ls -la /mnt/nas 2>&1 | head"),
    ("net tools",   "which curl wget smbclient python3 2>&1"),
    ("automount",   "systemctl list-units --type=automount --all --no-pager | head -10"),
    ("fstab",       "grep -v '^#' /etc/fstab | grep -v '^$'"),
]
probe("192.168.14.99", "root", "0606", board, "板子 i.MX6ULL")

# 编译机：内核源码树（找 cifs.ko 的可能）
build = [
    ("home",     "ls /home/embedfire"),
    ("src",      "ls /usr/src 2>&1"),
    ("opt",      "ls /opt 2>&1"),
    ("kernel",   "ls -d /home/embedfire/*linux* /home/embedfire/*kernel* /opt/*linux* 2>/dev/null"),
    ("cifs ko",  "find / -name 'cifs.ko' 2>/dev/null | head -5"),
    ("cross",    "ls /opt/gcc-arm-linux-gnueabihf-8.3.0/bin 2>/dev/null | head -3"),
]
probe("192.168.14.217", "root", "0606", build, "编译机 embfire")
