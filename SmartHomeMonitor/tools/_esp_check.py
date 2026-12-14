# -*- coding: utf-8 -*-
"""临时停服务，读 12 秒 UART2，看 ESP 心跳/重启，再恢复服务"""
import paramiko
import time

c = paramiko.SSHClient()
c.set_missing_host_key_policy(paramiko.AutoAddPolicy())
c.connect('192.168.14.99', username='root', password='0606', timeout=15)


def run(cmd, t=40):
    _, o, e = c.exec_command(cmd, timeout=t)
    return (o.read().decode('utf-8', 'replace') + e.read().decode('utf-8', 'replace')).strip()


print('停服务...')
run('systemctl stop smarthomemonitor')
time.sleep(1)
print('--- 12 秒串口 ---')
print(run('stty -F /dev/ttymxc1 115200 raw -echo -ixon -crtscts 2>/dev/null; '
          'timeout 12 cat /dev/ttymxc1 | strings -n 4 | head -20; echo END', 40))
print('恢复服务...')
run('systemctl start smarthomemonitor; sleep 4; systemctl is-active smarthomemonitor')
c.close()
