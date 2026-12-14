# -*- coding: utf-8 -*-
"""查板端编译进度：make/g++ 是否真在干活（看 CPU 和状态）"""
import paramiko

c = paramiko.SSHClient()
c.set_missing_host_key_policy(paramiko.AutoAddPolicy())
c.connect('192.168.14.99', username='root', password='0606', timeout=15)


def run(cmd, t=40):
    _, o, e = c.exec_command(cmd, timeout=t)
    return (o.read().decode('utf-8', 'replace') + e.read().decode('utf-8', 'replace')).strip()


print('--- 编译进程 ---')
print(run('ps -eo pid,stat,pcpu,etime,comm | grep -E "make|g\\+\\+" | grep -v grep | head -6'))
print('--- 日志尾 ---')
print(run('tail -2 /tmp/b2.log'))
print('--- 二进制 ---')
print(run('ls -l /root/SmartHomeMonitor/bin/SmartHomeMonitor'))
print('--- 服务 ---')
print(run('systemctl is-active smarthomemonitor'))
c.close()
