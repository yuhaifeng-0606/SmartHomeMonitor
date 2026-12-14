@echo off
chcp 65001 >nul
setlocal
set CLI="D:\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
set FQBN=esp8266:esp8266:generic
set OUT=D:\Graduation_project\_esp8266_pkgs\build
set SKETCH=D:\Graduation_project\SmartHomeMonitor\firmware\esp01s_mqtt_bridge
set PORT=COM11

echo ============================================
echo  ESP-01S 一键编译 + 烧录
echo  前置：GPIO0 必须接 GND，然后重新上电
echo ============================================
echo.

echo [1/2] 编译...
%CLI% compile --fqbn %FQBN% --output-dir "%OUT%" "%SKETCH%"
if not exist "%OUT%\esp01s_mqtt_bridge.ino.bin" (
    echo.
    echo [失败] 没有生成 bin 文件，编译出错
    pause
    exit /b 1
)
echo [OK] 编译完成
echo.

echo [2/2] 烧录到 %PORT% ...
%CLI% upload -p %PORT% --fqbn %FQBN% --input-dir "%OUT%"
if errorlevel 1 (
    echo.
    echo [失败] 烧录失败。检查：
    echo   1) GPIO0 是否接到 GND
    echo   2) 断电再上电，进入烧录模式
    echo   3) CH340 的 3.3V 供电是否够（ESP 峰值 300mA）
    echo   4) 串口监视器是否占用 COM11
    pause
    exit /b 1
)

echo.
echo ============================================
echo  烧录成功
echo  现在：拔掉 GPIO0-GND 那根线，重新上电
echo ============================================
pause
