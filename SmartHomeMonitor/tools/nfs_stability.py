# -*- coding: utf-8 -*-
"""NFS 挂载稳定性观察：空闲 180s + 负载 60s，每 10s 探一次"""
import paramiko, time

cli = paramiko.SSHClient()
cli.set_missing_host_key_policy(paramiko.AutoAddPolicy())
cli.connect("192.168.14.99", username="root", password="0606", timeout=15)

def run(c, t=60):
    _, o, e = cli.exec_command(c, timeout=t)
    return (o.read().decode("utf-8", "replace") + e.read().decode("utf-8", "replace")).strip()

def probe():
    m = run("awk '$2==\"/mnt/nas\"{print \"MOUNTED\"}' /proc/mounts")
    w = run("echo ping > /mnt/nas/record/.hb && cat /mnt/nas/record/.hb && rm -f /mnt/nas/record/.hb")
    return ("M" if "MOUNTED" in m else "-"), ("RW" if "ping" in w else "ERR:" + w.splitlines()[0][:40] if w else "ERR")

print("=== 空闲观察 180s ===")
for i in range(18):
    m, w = probe()
    print("[%3ds] mount=%s  io=%s" % (i * 10, m, w), flush=True)
    time.sleep(10)

print("=== 负载观察：dd 256MB 写 /tmp + make -j2 编译压力 ===")
_, o, _ = cli.exec_command(
    "cd /root/SmartHomeMonitor && (dd if=/dev/zero of=/tmp/stress.bin bs=1M count=256 2>/dev/null &) ; "
    "(for i in $(seq 1 6); do touch core/storagepath.cpp; make -j2 >/dev/null 2>&1; done &) ; echo started", timeout=20)
print(o.read().decode().strip())
for i in range(6):
    time.sleep(10)
    m, w = probe()
    print("[load+%2ds] mount=%s  io=%s" % (i * 10, m, w), flush=True)

print("=== 负载后 ===")
for i in range(3):
    time.sleep(10)
    m, w = probe()
    print("[after+%2ds] mount=%s  io=%s" % (i * 10, m, w), flush=True)

run("rm -f /tmp/stress.bin")
cli.close()
