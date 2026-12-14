#!/bin/sh
# 智能家居 GPIO 复用（开机由 smarthome-pins.service 执行）
#
# 偏移换算（2026-12-08 用 CSI_DATA02/03/04 三条实测数据反推并验证）：
#   index = pin号 - 12
#   mux   = 0x020E0000 + index*4
#   conf  = mux + 0x288
#   mux=5 即 ALT5(GPIO)
#
# conf 位域提醒：PKE=bit12, PUE=bit13, PUS=bit15:14
#   0x10B0 = keeper（PUE=0），不是上拉！原注释写"100k 上拉"是错的
#   0x1B0B0 = HYS + 100K 上拉（PUE=1,PUS=10），开漏输出必须用这个
MM=0x020E0000

# --- CSI_DATA02/03/04 -> GPIO 119/120/121（人体红外 / DHT11 / 风扇继电器）---
busybox devmem $((MM+0x01BC)) 32 5
busybox devmem $((MM+0x0444)) 32 0x10B0
busybox devmem $((MM+0x01C0)) 32 5
busybox devmem $((MM+0x0448)) 32 0x10B0
busybox devmem $((MM+0x01C4)) 32 5
busybox devmem $((MM+0x044C)) 32 0x10B0

# --- 红外接收 UART2_CTS_B -> GPIO1_IO22（CN3 pin19）---
# 2026-12-08 实测：原 mux=1（ALT1）时 GPIO1_PSR bit22 恒读 0，
#   --irdump 一条码都解不出来且完全静默（readIrNec 第一步就超时 break）。
#   改成 ALT5 + 100K 上拉后 mux/conf 回读正确，但电平仍为 0 —— 说明外部
#   在把这根线拉低（模块未供电 / GND 错插到 pin19 / 模块损坏），属硬件。
busybox devmem $((MM+0x06C)) 32 5
busybox devmem $((MM+0x2F4)) 32 0x1B0B0

echo "smarthome pins ready: CSI 119/120/121 + UART2_CTS->GPIO1_IO22(IR)"
