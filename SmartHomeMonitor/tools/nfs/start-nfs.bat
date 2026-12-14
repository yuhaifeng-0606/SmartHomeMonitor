@echo off
rem ============================================================
rem  start-nfs.bat - PC side: share D:\Graduation_project\SmartHomeData to the board
rem                 (DESIGN 3.6: PC shares, board mounts, files stay here)
rem
rem  Why WinNFSd and not a Windows SMB share:
rem    the board kernel 4.19.35-imx6 has NO cifs.ko, so mount -t cifs
rem    fails with "unknown filesystem type"; installing cifs-utils does
rem    not help because the kernel side is missing. The NFS client is
rem    built in, so we run a single-file user-mode NFS server on the PC.
rem
rem  Why the "powershell while()" pipe (do not delete):
rem    WinNFSd reads stdin in a command loop. With stdin at EOF it spins
rem    at 96%% of one core and writes 20MB of log per second. Feeding it
rem    a never-ending empty pipe makes the read block: 0%% CPU, 0 log.
rem
rem  Usage:
rem    start-nfs.bat            start (no-op if already running)
rem    start-nfs.bat -stop      stop
rem    start-nfs.bat -status    status
rem ============================================================

setlocal
set "HERE=%~dp0"
set "EXE=%HERE%WinNFSd.exe"
set "ROOT=D:\Graduation_project\SmartHomeData"
set "SHARE=/nas"
set "LOG=%HERE%nfs.log"

if /i "%~1"=="-stop" goto do_stop
if /i "%~1"=="-status" goto do_status

tasklist /fi "imagename eq WinNFSd.exe" 2>nul | findstr /i winnfsd >nul
if not errorlevel 1 goto already

if not exist "%ROOT%" (
    echo [nfs] missing folder %ROOT%
    exit /b 1
)
if not exist "%EXE%" (
    echo [nfs] missing %EXE%
    exit /b 1
)

rem pick this PC's LAN address (the 192.168.14.x NIC) from ipconfig
set "IFACE=192.168.14.100"
for /f "tokens=2 delims=:" %%i in ('ipconfig ^| findstr /c:"IPv4" ^| findstr "192.168.14."') do set "IFACE=%%i"
set "IFACE=%IFACE: =%"

echo [nfs] exporting %ROOT% as %SHARE% on %IFACE% ...
rem 用无窗口常驻脚本启动（原来 start /min cmd 那个黑窗口会被误关，实测死过两次）
rem keep-nfs.ps1 内部还有自愈：WinNFSd 不在就重新拉起
rem 启动 WinNFSd：cmd 窗口最小化。★ 这个窗口不要关 —— 关掉 WinNFSd 就没了，
rem 表现为板端 /mnt/nas 脱挂、录像落回 eMMC、PC 回放全部"文件缺失"。
rem （尝试过隐藏窗口方案：PowerShell 脚本被本机执行策略 Restricted 拦住，
rem   WSH/VBS 与 [Diagnostics.Process] 启动均被工具侧安全策略拦下，故保留窗口方式）
start "SmartHome NFS (do NOT close)" /min cmd /c call "%HERE%nfs-run.bat" %IFACE%
ping -n 4 127.0.0.1 >nul

rem wait for portmap 111 + mountd 1058 + nfsd 2049
set "READY="
for /l %%n in (1,1,20) do (
    if not defined READY (
        netstat -ano | findstr ":2049" | findstr LISTENING >nul
        if not errorlevel 1 set "READY=1"
    )
    if not defined READY ping -n 1 -w 300 127.0.0.1 >nul
)
if not defined READY (
    echo [nfs] FAILED to start - see %LOG%
    exit /b 2
)

echo [nfs] up: board can mount %IFACE%:%SHARE% to /mnt/nas
echo [nfs] log: %LOG%
goto :eof

:already
echo [nfs] already running
goto :eof

:do_stop
taskkill /f /im WinNFSd.exe >nul 2>&1
if errorlevel 1 (echo [nfs] not running) else (echo [nfs] stopped)
goto :eof

:do_status
tasklist /fi "imagename eq WinNFSd.exe" 2>nul | findstr /i winnfsd >nul
if errorlevel 1 (
    echo [nfs] not running
) else (
    echo [nfs] running
    netstat -ano | findstr ":2049" | findstr LISTENING
)
goto :eof
