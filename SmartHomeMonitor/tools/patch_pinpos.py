# -*- coding: utf-8 -*-
"""给 传感器照片.docx 的接线表补充排针位置（CN3/CN4 + pin 号）。
依赖：python-docx 0.5.0（tencent-docx venv 内）。
"""
import sys, io
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8')
from docx import Document

DOC = r'D:\Graduation_project\传感器照片.docx'

def set_cell(cell, text):
    """只改文本，保留第一个 run 的字体格式。"""
    ps = cell.paragraphs
    p0 = ps[0]
    if p0.runs:
        p0.runs[0].text = text
        for r in p0.runs[1:]:
            r.text = ''
    else:
        p0.add_run(text)
    for p in ps[1:]:
        for r in p.runs:
            r.text = ''

# (表号, 行号, 列号) -> 新文本
EDITS = [
    # ---------- T01 引脚分配总表 ----------
    (1, 1, 4, 'GPIO_1（CN4 pin9）'),
    (1, 2, 4, 'GPIO_2（CN3 pin13）'),
    (1, 3, 4, 'GPIO_3（CN3 pin11）'),
    (1, 4, 4, 'GPIO_4（CN4 pin4）'),
    (1, 5, 4, 'GPIO_5（CN4 pin3）'),
    (1, 6, 4, 'SNVS_TAMPER0（CN4 pin16）'),
    (1, 7, 4, 'SNVS_TAMPER1（CN4 pin17）'),
    (1, 8, 4, 'SNVS_TAMPER2（CN4 pin18）'),
    (1, 9, 4, 'GPIO_9（CN4 pin5）'),
    (1, 10, 4, 'GPIO_0（CN3 pin15）'),
    (1, 11, 4, 'SNVS_TAMPER3（CN4 pin19）'),
    (1, 12, 4, 'SNVS_TAMPER4（CN4 pin20）'),
    (1, 13, 4, 'SNVS_TAMPER5（CN4 pin21）'),
    (1, 14, 4, 'SNVS_TAMPER8（CN4 pin24）软件 PWM'),
    (1, 15, 4, 'SNVS_TAMPER6 / SNVS_TAMPER7（CN4 pin22 / pin23）软件 I2C'),
    (1, 16, 4, 'SNVS_TAMPER6 / SNVS_TAMPER7（CN4 pin22 / pin23）软件 I2C'),
    (1, 17, 4, 'ADS1115 A0（模块通道，数据经软件 I2C 上报）'),
    (1, 18, 4, 'ADS1115 A1（模块通道，数据经软件 I2C 上报）'),
    (1, 19, 4, 'ADS1115 A2（模块通道，数据经软件 I2C 上报）'),
    (1, 20, 4, 'ADS1115 A3（模块通道，数据经软件 I2C 上报）'),
    (1, 21, 4, 'UART2_RXD（CN3 pin23） / UART2_TXD（CN3 pin24）'),

    # ---------- T02 OLED ----------
    (2, 1, 1, 'GND（底板 GND 引脚）'),
    (2, 2, 1, '3V3（CN3 pin1）'),
    (2, 3, 1, 'SNVS_TAMPER6（CN4 pin22）'),
    (2, 4, 1, 'SNVS_TAMPER7（CN4 pin23）'),
    (2, 3, 2, '软件 I2C 时钟（原 I2C1_SCL 未引出排针）'),
    (2, 4, 2, '软件 I2C 数据（原 I2C1_SDA 未引出排针）'),

    # ---------- T03 DHT11 ----------
    (3, 1, 1, 'GND（底板 GND 引脚）'),
    (3, 2, 1, '3V3（CN3 pin1）'),
    (3, 3, 1, 'GPIO_1（CN4 pin9）'),

    # ---------- T04 火焰 HW-484 ----------
    (4, 1, 1, '3V3（CN3 pin1）'),
    (4, 2, 1, 'GND（底板 GND 引脚）'),

    # ---------- T05 MQ-2 ----------
    (5, 1, 1, '5V（CN3 pin2）'),
    (5, 2, 1, 'GND（底板 GND 引脚）'),

    # ---------- T06 雨滴 MH-RD ----------
    (6, 1, 1, '3V3（CN3 pin1）'),
    (6, 2, 1, 'GND（底板 GND 引脚）'),

    # ---------- T07 光敏 ----------
    (7, 1, 1, '3V3（CN3 pin1）'),
    (7, 2, 1, 'GND（底板 GND 引脚）'),

    # ---------- T08 人体红外 HC-SR501 ----------
    (8, 1, 1, '5V（CN3 pin2）'),
    (8, 2, 1, 'GPIO_2（CN3 pin13）'),
    (8, 3, 1, 'GND（底板 GND 引脚）'),

    # ---------- T09 超声波 HC-SR04 ----------
    (9, 1, 1, '5V（CN3 pin2）'),
    (9, 2, 1, 'GPIO_3（CN3 pin11）'),
    (9, 3, 1, '1K + 2K 分压 → GPIO_4（CN4 pin4）'),
    (9, 4, 1, 'GND（底板 GND 引脚）'),

    # ---------- T10 蜂鸣器 MH-FMD ----------
    (10, 1, 1, 'GND（底板 GND 引脚）'),
    (10, 2, 1, 'GPIO_5（CN4 pin3）'),
    (10, 3, 1, '3V3（CN3 pin1）或 5V（CN3 pin2，更响）'),

    # ---------- T11 LED ----------
    (11, 1, 1, 'GND（底板 GND 引脚）'),
    (11, 2, 1, '3V3（CN3 pin1）'),
    (11, 3, 1, 'SNVS_TAMPER0（CN4 pin16）'),
    (11, 3, 2, '高电平亮（原 GPIO_6 未引出排针）'),

    # ---------- T12 风扇 MOS ----------
    (12, 1, 1, '5V（CN3 pin2）'),
    (12, 2, 1, 'GND（底板 GND 引脚）'),
    (12, 3, 1, 'SNVS_TAMPER1（CN4 pin17）'),
    (12, 3, 2, '高电平转（原 GPIO_7 未引出排针）'),

    # ---------- T13 3 路继电器 ----------
    (13, 1, 1, '5V（CN3 pin2）'),
    (13, 2, 1, 'GND（底板 GND 引脚）'),
    (13, 3, 1, 'SNVS_TAMPER2（CN4 pin18）'),
    (13, 3, 2, '控制第 1 路（原 GPIO_8 未引出排针）'),
    (13, 4, 1, 'GPIO_9（CN4 pin5）'),
    (13, 5, 1, 'GPIO_0（CN3 pin15）'),

    # ---------- T14 数码管 TM1637 ----------
    (14, 1, 1, 'GND（底板 GND 引脚）'),
    (14, 2, 1, '3V3（CN3 pin1）'),
    (14, 3, 1, 'SNVS_TAMPER4（CN4 pin20）'),
    (14, 4, 1, 'SNVS_TAMPER3（CN4 pin19）'),

    # ---------- T15 红外接收 ----------
    (15, 1, 1, '3V3（CN3 pin1）'),
    (15, 2, 1, 'SNVS_TAMPER5（CN4 pin21）'),
    (15, 3, 1, 'GND（底板 GND 引脚）'),

    # ---------- T16 舵机 SG90 ----------
    (16, 1, 1, 'GND（底板 GND 引脚）'),
    (16, 2, 1, '独立 5V（外部电源正极）'),
    (16, 3, 1, 'SNVS_TAMPER8（CN4 pin24）'),
    (16, 3, 2, '50Hz 软件 PWM（原 pwm3.OUT 未引出排针）'),

    # ---------- T17 ESP-01S ----------
    (17, 1, 1, '3V3（CN3 pin1）'),
    (17, 2, 1, '3V3（CN3 pin1）'),
    (17, 3, 1, 'GND（底板 GND 引脚）'),
    (17, 4, 1, 'UART2_RXD（CN3 pin23）'),
    (17, 5, 1, 'UART2_TXD（CN3 pin24）'),

    # ---------- T20 ADS1115 ----------
    (20, 1, 1, '3V3（CN3 pin1）'),
    (20, 2, 1, 'GND（底板 GND 引脚）'),
    (20, 3, 1, 'SNVS_TAMPER6（CN4 pin22）'),
    (20, 4, 1, 'SNVS_TAMPER7（CN4 pin23）'),
    (20, 3, 2, '与 OLED 共用软件 I2C 时钟'),
    (20, 4, 2, '与 OLED 共用软件 I2C 数据'),
    (20, 5, 1, 'GND（底板 GND 引脚）'),
]

def main():
    d = Document(DOC)
    n = 0
    bad = []
    for ti, ri, ci, new in EDITS:
        t = d.tables[ti]
        cell = t.rows[ri].cells[ci]
        old = cell.text.strip()
        if old == new:
            continue
        set_cell(cell, new)
        n += 1
    d.save(DOC)
    print('已修改单元格:', n)
    # 复核：扫描残留占位符 / 未改引脚
    d2 = Document(DOC)
    for tk in ('@@T3@@', '@@T4@@', '@@T5@@', 'GPIO_6', 'GPIO_7', 'GPIO_8'):
        c = 0
        for t in d2.tables:
            for row in t.rows:
                for cell in row.cells:
                    if tk in cell.text:
                        c += 1
        print('残留 %-14s : %d' % (tk, c))

if __name__ == '__main__':
    main()
