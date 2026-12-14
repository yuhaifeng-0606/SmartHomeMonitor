@echo off
rem Internal worker - launched by start-nfs.bat, do not run directly.
rem arg %1 = PC LAN address (default 192.168.14.100)
rem
rem The powershell pipe is REQUIRED and not decorative:
rem   WinNFSd has an interactive command loop reading stdin. With stdin at EOF
rem   it spins at ~96% of one core and writes ~20MB/s into nfs.log (measured
rem   150MB in 30s, 680MB in 3min). A never-ending empty stream blocks that
rem   read -> 0% CPU, log stays 0. Do NOT replace with "< nul".

cd /d "%~dp0"
set "IFACE=%~1"
if "%IFACE%"=="" set "IFACE=192.168.14.100"

powershell -NoProfile -Command "while($true){Start-Sleep -Seconds 60}" | WinNFSd.exe -addr %IFACE% D:\Graduation_project\SmartHomeData /nas > nfs.log 2>&1
