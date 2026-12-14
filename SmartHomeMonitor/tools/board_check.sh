#!/bin/bash
# board_check.sh — SmartHomeMonitor 整机接线体检（板端运行，需 root）
#
# 用法：
#   ./board_check.sh        只读检查 + 极短脉冲（不吵、不动大电流）
#   ./board_check.sh -a     追加动作类：蜂鸣器响、继电器咔哒、风扇转、舵机动
#
# 判据来源：docs/SENSOR-BRINGUP.md 的「新接线总表（板子实测修订）」
# 目的：16 个模块全部接好后，一次确认没有引脚互扰、总线设备都在线。

G=/sys/class/gpio
PASS=0; FAIL=0; WARN=0
ok()   { echo "  [PASS] $*"; PASS=$((PASS+1)); }
ng()   { echo "  [FAIL] $*"; FAIL=$((FAIL+1)); }
warn() { echo "  [WARN] $*"; WARN=$((WARN+1)); }

gpio_prep() {   # $1=pin $2=in|out
    echo "$1" > $G/export 2>/dev/null
    echo "$2" > $G/gpio$1/direction 2>/dev/null
}

# ---------- 1. 输出类：写 1 读 1 / 写 0 读 0 ----------
echo "== 1. GPIO 输出（写后立即回读，0.12s 脉冲）"
out_test() {    # $1=pin $2=name
    local p=$1 n=$2 a b
    gpio_prep $p out
    echo 1 > $G/gpio$p/value 2>/dev/null; sleep 0.12; a=$(cat $G/gpio$p/value 2>/dev/null)
    echo 0 > $G/gpio$p/value 2>/dev/null; sleep 0.12; b=$(cat $G/gpio$p/value 2>/dev/null)
    if [ "$a" = "1" ] && [ "$b" = "0" ]; then ok "$n gpio$p 翻转正常"
    else ng "$n gpio$p 回读异常 (写1=$a 写0=$b)"; fi
}
out_test  18 "LED模块(CN3p26)"
out_test 128 "蜂鸣器"
echo 1 > $G/gpio128/value 2>/dev/null   # 蜂鸣器低触发：测完必须复位成 1（静音），否则会一直响
out_test 130 "继电器1(最左)"
out_test  25 "继电器2(中)"
out_test 121 "风扇(继电器T1/最右)"

# ---------- 2. 软件 I2C 总线：ADS1115 + OLED 应同时在 ----------
echo "== 2. 软件 I2C 总线（SCL=gpio117 CN3p29, SDA=gpio118 CN3p31）"
I2C_OUT=$(cd /root && timeout 25 ./i2c_scan 2>&1)
if echo "$I2C_OUT" | grep -q "0x48"; then ok "ADS1115 应答 0x48"; else ng "ADS1115 无应答（0x48）"; fi
if echo "$I2C_OUT" | grep -q "0x3[Cc]"; then ok "OLED 应答 0x3C"; else ng "OLED 无应答（0x3C）— 查 VCC/GND/SCL/SDA 四根线"; fi

# ---------- 3. ADS1115 四通道 ----------
echo "== 3. ADS1115 四路模拟量"
ADS_OUT=$(cd /root && timeout 30 ./ads1115_4ch 1 2>&1)
if echo "$ADS_OUT" | grep -q "A0"; then
    echo "$ADS_OUT" | grep -E "^[0-9]" | tail -1 | sed 's/^/    /'
    ok "四通道有读数"
else ng "四通道无读数"; fi

# ---------- 4. DHT11 ----------
echo "== 4. DHT11 温湿度（gpio119 CN3p16）"
gpio_prep 119 in      # 测桩依赖该脚已 export 为输入，首次运行必须补
DHT_OUT=$(cd /root && timeout 30 ./dht11_test 3 2>&1)
if echo "$DHT_OUT" | grep -q "湿度"; then
    echo "$DHT_OUT" | grep "湿度" | tail -1 | sed 's/^/    /'
    ok "温湿度读取成功"
else ng "温湿度读取失败（单总线时序，检查 gpio119 与 VCC）"; fi

# ---------- 5. HC-SR04 ----------
echo "== 5. HC-SR04 超声波（Trig=gpio27 CN3p7, Echo=gpio26 CN3p37 经分压）"
gpio_prep 27 out      # 测桩依赖这两个脚预先 export，缺了会全部读成"无回波"
gpio_prep 26 in
SR_OUT=$(cd /root && timeout 10 ./sr04_test 2>&1 | head -10)
echo "$SR_OUT" | grep -E "^[0-9]+ " | tail -3 | sed 's/^/    /'
NOECHO=$(echo "$SR_OUT" | grep -c "无回波")
OVER=$(echo "$SR_OUT"   | grep -c "超量程")
# 有效判据：至少 1 次距离落在 1~400cm（0.9ms~23ms 脉宽），"无回波/超量程"都不算
VALID=$(echo "$SR_OUT" | awk '/^[0-9]+ /{print $3}' | awk '$1+0>1 && $1+0<400' | wc -l)
if [ "$VALID" -ge 1 ]; then
    ok "测距有效（$VALID 次落在 1~400cm）"
elif [ "$OVER" -ge 1 ]; then
    ng "Echo 恒高（脉宽约 30000us 超时）— 不是距离，是 Echo 线悬空/短路，查 CN3 p37 与 1K+2K 分压"
else
    ng "全部无回波（$NOECHO 次）— Trig 已验通，优先查模块 5V 供电与 Echo 线"
fi

# ---------- 6. 人体红外 ----------
echo "== 6. HC-SR501 人体红外（gpio120 CN3p36）"
gpio_prep 120 in
PIR=$(cat $G/gpio120/value 2>/dev/null)
echo "    当前电平=$PIR（有人=1，无人=0）"
if [ "$PIR" = "0" ] || [ "$PIR" = "1" ]; then ok "可读（电平值由现场决定）"; else ng "读不到电平"; fi

# ---------- 7. 动作类（-a） ----------
if [ "$1" = "-a" ]; then
    echo "== 7. 动作类（看灯/听响/听咔哒/看转/看摆）"
    gpio_prep 18 out; echo 1 > $G/gpio18/value; sleep 1.5; echo 0 > $G/gpio18/value
    echo "    LED模块 亮灭 1 次（CN3p26）"
    gpio_prep 128 out
    for i in 1 2 3; do echo 0 > $G/gpio128/value; sleep 0.35; echo 1 > $G/gpio128/value; sleep 0.35; done
    echo "    蜂鸣器响 3 声"
    gpio_prep 121 out; echo 1 > $G/gpio121/value; sleep 4; echo 0 > $G/gpio121/value
    echo "    风扇经继电器T1 转 4 秒"
    for p in 130 25; do gpio_prep $p out; echo 1 > $G/gpio$p/value; sleep 1.5; echo 0 > $G/gpio$p/value; sleep 0.4; done
    echo "    继电器 1/2 路各吸合 1.5 秒"
    (cd /root && timeout 7 ./tm1637_test >/dev/null 2>&1); echo "    数码管显示 1234/8888/0000"
    (cd /root && timeout 6 ./servo_test  >/dev/null 2>&1); echo "    舵机 0/90/180"
    warn "动作类已跑完，请人工确认灯亮/响/咔哒/转/摆"
else
    echo "== 7. 动作类未跑（加 -a 参数）"
fi

# ---------- 汇总 ----------
echo
echo "================ 汇总：PASS=$PASS  FAIL=$FAIL  WARN=$WARN ================"
[ "$FAIL" -eq 0 ] && echo "结论：全部通过" || echo "结论：有 $FAIL 项未通过，见上面 [FAIL]"
exit 0
