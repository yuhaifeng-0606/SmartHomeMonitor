# -*- coding: utf-8 -*-
"""探测板端 NAS 挂载能力（cifs 内核模块 / mount.cifs / 现有挂载点）"""
import sys, paramiko

HOST = "192.168.14.99"
USER = "root"
PWD  = "0606"

CMDS = [
    ("board sn",      "cat /sys/class/mmc_host/mmc1/mmc1:0001/serial 2>/dev/null"),
    ("kernel",        "uname -r"),
    ("cifs module",   "ls -l /lib/modules/$(uname -r)/kernel/fs/cifs/cifs.ko 2>/dev/null || echo NO_CIFS_KO"),
    ("cifs modprobe", "modprobe cifs 2>&1; lsmod | grep -c cifs"),
    ("mount.cifs",    "which mount.cifs || ls -l /sbin/mount.cifs 2>/dev/null || echo NO_MOUNT_CIFS"),
    ("cifs-utils pkg","dpkg -l cifs-utils 2>/dev/null | tail -2"),
    ("nfs support",   "grep -c nfs /proc/filesystems"),
    ("mounts",        "mount | grep -E 'cifs|nfs|nas' || echo NONE"),
    ("mnt dirs",      "ls -ld /mnt /mnt/nas /media/usb0 2>&1"),
    ("free space",    "df -h / /mnt 2>/dev/null | head -6"),
    ("user nobody",   "id nobody 2>&1"),
]

def run(cli, c):
    stdin, stdout, stderr = cli.exec_command(c, timeout=20)
    out = stdout.read().decode("utf-8", "replace").strip()
    err = stderr.read().decode("utf-8", "replace").strip()
    return (out + ("\n[stderr] " + err if err else "")).strip()

cli = paramiko.SSHClient()
cli.set_missing_host_key_policy(paramiko.AutoAddPolicy())
cli.connect(HOST, username=USER, password=PWD, timeout=8)
for label, cmd in CMDS:
    print("=== %-16s | %s" % (label, cmd))
    print(run(cli, cmd) or "(empty)")
cli.close()
