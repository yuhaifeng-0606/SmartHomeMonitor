# -*- coding: utf-8 -*-
"""板端增量编译 + 启动服务（避免长命令的引号问题）"""
import paramiko

c = paramiko.SSHClient()
c.set_missing_host_key_policy(paramiko.AutoAddPolicy())
c.connect('192.168.14.99', username='root', password='0606', timeout=20)

cmd = (
    'cd /root/SmartHomeMonitor && '
    'make -j2 >/tmp/b2.log 2>&1; echo RC=$?; '
    'grep -icE "error:" /tmp/b2.log; '
    'ls -l bin/SmartHomeMonitor; '
    'systemctl restart smarthomemonitor; sleep 5; systemctl is-active smarthomemonitor'
)
_, o, e = c.exec_command(cmd, timeout=900)
print(o.read().decode('utf-8', 'replace') + e.read().decode('utf-8', 'replace'))
c.close()
