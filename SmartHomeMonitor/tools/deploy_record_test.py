# -*- coding: utf-8 -*-
"""上传 main.cpp 并重编板端（含 --recordtest）"""
import paramiko

BASE = r"D:\Graduation_project\SmartHomeMonitor"
HOST, USER, PWD = "192.168.14.99", "root", "0606"

cli = paramiko.SSHClient()
cli.set_missing_host_key_policy(paramiko.AutoAddPolicy())
cli.connect(HOST, username=USER, password=PWD, timeout=25, banner_timeout=60, auth_timeout=60)

sftp = cli.open_sftp()
sftp.put(BASE + r"\main.cpp", "/root/SmartHomeMonitor/main.cpp")
sftp.close()
print("[put] main.cpp")

cmd = ("systemctl stop smarthomemonitor; "
       "cd /root/SmartHomeMonitor && rm -f main.o && make 2>&1 | grep -E 'error:|warning:|SmartHomeMonitor' | tail -6; "
       "ls -l bin/SmartHomeMonitor")
_, o, e = cli.exec_command(cmd, timeout=400)
print(o.read().decode("utf-8", "replace"))
print(e.read().decode("utf-8", "replace"))
cli.close()
