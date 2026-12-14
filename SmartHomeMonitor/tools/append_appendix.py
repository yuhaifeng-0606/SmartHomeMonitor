# -*- coding: utf-8 -*-
"""给 传感器照片.docx 追加附录 A：CN3/CN4 排针位置速查 + 面包板拓线。
依赖：真 python-docx（主环境 1.2.0）。
"""
import sys, io
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8')
from docx import Document
from docx.shared import Pt
from docx.oxml.ns import qn
from docx.oxml import OxmlElement

DOC = r'D:\Graduation_project\传感器照片.docx'

# ---------------- 排针数据（原理图第 5 页，2X20PIN-M 双列） ----------------
# (奇脚, 奇信号, 偶脚, 偶信号)
CN3 = [
    (1, '3V3（丝印）', 2, '5V（丝印）'),
    (3, 'UART5_RXD', 4, '—'),
    (5, 'UART5_TXD', 6, '—'),
    (7, 'UART3_RTS', 8, 'UART3_TXD'),
    (9, '—', 10, 'UART3_RXD'),
    (11, 'GPIO_3', 12, 'CSI_DATA5'),
    (13, 'GPIO_2', 14, '—'),
    (15, 'GPIO_0', 16, 'CSI_DATA2'),
    (17, '—', 18, '—'),
    (19, 'UART2_CTS', 20, 'CSI_PIXCLK'),
    (21, 'UART2_RTS', 22, 'CSI_MCLK'),
    (23, 'UART2_RXD', 24, 'UART2_TXD'),
    (25, '—', 26, 'UART1_CTS'),
    (27, 'UART4_RXD', 28, 'UART4_TXD'),
    (29, 'CSI_DATA0', 30, '—'),
    (31, 'CSI_DATA1', 32, '—'),
    (33, 'CSI_HSYNC', 34, 'CSI_VSYNC'),
    (35, 'CSI_DATA4', 36, 'CSI_DATA3'),
    (37, 'UART3_CTS', 38, 'CSI_DATA6'),
    (39, '—', 40, 'CSI_DATA7'),
]

CN4 = [
    (1, 'UART1_TXD', 2, 'UART1_RXD'),
    (3, 'GPIO_5', 4, 'GPIO_4'),
    (5, 'GPIO_9', 6, 'SPDIF_TX'),
    (7, 'UART1_RTS', 8, '—'),
    (9, 'GPIO_1', 10, 'NRST'),
    (11, 'ONOFF', 12, 'PMIC_STBY_REQ'),
    (13, 'PMIC_ON_REQ', 14, 'BOOT_MODE0'),
    (15, 'BOOT_MODE1', 16, 'SNVS_TAMPER0'),
    (17, 'SNVS_TAMPER1', 18, 'SNVS_TAMPER2'),
    (19, 'SNVS_TAMPER3', 20, 'SNVS_TAMPER4'),
    (21, 'SNVS_TAMPER5', 22, 'SNVS_TAMPER6'),
    (23, 'SNVS_TAMPER7', 24, 'SNVS_TAMPER8'),
    (25, 'CLK1_N', 26, '—'),
    (27, 'CLK1_P', 28, 'SAI2_MCLK'),
    (29, 'SAI2_RXD', 30, 'SAI2_SYNC'),
    (31, 'SAI2_BCLK', 32, 'SAI2_TXD'),
    (33, 'ENET2_RXD0', 34, 'ENET2_CRS_DV'),
    (35, 'ENET2_RXD1', 36, 'ENET2_TXD0'),
    (37, 'ENET2_RXER', 38, 'ENET2_TXD1'),
    (39, 'ENET2_TX_CLK', 40, 'ENET2_TXEN'),
]

# 本项目实际占用
USED = [
    ('DHT11 数据', 'CN4 pin9', 'GPIO_1', '单总线'),
    ('HC-SR501 输出', 'CN3 pin13', 'GPIO_2', '高电平=有人'),
    ('HC-SR04 Trig', 'CN3 pin11', 'GPIO_3', '3.3V 可直接驱动'),
    ('HC-SR04 Echo', 'CN4 pin4', 'GPIO_4', '经 1K+2K 分压后接入'),
    ('MH-FMD 蜂鸣器', 'CN4 pin3', 'GPIO_5', '低电平响'),
    ('LED 模块 IN', 'CN4 pin16', 'SNVS_TAMPER0', '高电平亮'),
    ('风扇 MOS 驱动', 'CN4 pin17', 'SNVS_TAMPER1', '高电平转'),
    ('继电器 IN1', 'CN4 pin18', 'SNVS_TAMPER2', '第 1 路'),
    ('继电器 IN2', 'CN4 pin5', 'GPIO_9', '第 2 路'),
    ('继电器 IN3', 'CN3 pin15', 'GPIO_0', '第 3 路'),
    ('TM1637 CLK', 'CN4 pin19', 'SNVS_TAMPER3', '类 I2C 时序'),
    ('TM1637 DIO', 'CN4 pin20', 'SNVS_TAMPER4', '类 I2C 时序'),
    ('HX1838 红外接收', 'CN4 pin21', 'SNVS_TAMPER5', '解调输出'),
    ('OLED SCL', 'CN4 pin22', 'SNVS_TAMPER6', '软件 I2C'),
    ('OLED/ADS1115 SDA', 'CN4 pin23', 'SNVS_TAMPER7', '软件 I2C'),
    ('SG90 舵机 PWM', 'CN4 pin24', 'SNVS_TAMPER8', '50Hz 软件 PWM'),
    ('ESP-01S TX→板 RX', 'CN3 pin23', 'UART2_RXD', '/dev/ttymxc1'),
    ('ESP-01S RX←板 TX', 'CN3 pin24', 'UART2_TXD', '/dev/ttymxc1'),
    ('3.3V 电源', 'CN3 pin1', '3V3', '丝印标注，上电前实测确认'),
    ('5V 电源', 'CN3 pin2', '5V', '丝印标注，上电前实测确认'),
]

# 未引出信号
NOEXPORT = [
    ('I2C1_SCL / I2C1_SDA', 'CN3/CN4 未引出（仅见于第 6 页 LCD-FPC J13）',
     'OLED 与 ADS1115 改用 CN4 pin22 / pin23 软件 I2C（bit-bang）'),
    ('I2C2_SCL / I2C2_SDA', 'CN3/CN4 未引出',
     '本项目不用；如需使用参考第 4 页网络名追线'),
    ('pwm3.OUT / pwm7.OUT / pwm8.OUT', 'CN3/CN4 未引出',
     '舵机改用 CN4 pin24 软件 PWM，50Hz、脉宽 0.5~2.5ms'),
    ('GPIO_6 / GPIO_7 / GPIO_8', '底板网络名存在，但排针上找不到对应脚',
     'LED/风扇/继电器 1 已改派为 SNVS_TAMPER0/1/2（CN4 pin16/17/18）'),
    ('SAI1 / ecspi3 / ADC', '第 5 页有功能名，未标物理 pin 号（疑为 Arduino 兼容排针，图面被裁切）',
     '本项目不使用；若要用请按实物丝印确认后再接线'),
]

# ---------------- 工具函数 ----------------
def set_borders(tbl, color='CBCDD1', sz='4'):
    tblPr = tbl._tbl.tblPr
    for old in tblPr.findall(qn('w:tblBorders')):
        tblPr.remove(old)
    b = OxmlElement('w:tblBorders')
    for edge in ('top', 'left', 'bottom', 'right', 'insideH', 'insideV'):
        e = OxmlElement('w:' + edge)
        e.set(qn('w:val'), 'single')
        e.set(qn('w:sz'), sz)
        e.set(qn('w:space'), '0')
        e.set(qn('w:color'), color)
        b.append(e)
    tblPr.append(b)


def shade(cell, fill):
    tcPr = cell._tc.get_or_add_tcPr()
    shd = OxmlElement('w:shd')
    shd.set(qn('w:val'), 'clear')
    shd.set(qn('w:color'), 'auto')
    shd.set(qn('w:fill'), fill)
    tcPr.append(shd)


def put(cell, text, bold=False, size=9):
    cell.text = ''
    p = cell.paragraphs[0]
    r = p.add_run(str(text))
    r.font.size = Pt(size)
    r.font.bold = bold
    r.font.name = '宋体'
    r._element.rPr.rFonts.set(qn('w:eastAsia'), '宋体')


def add_table(doc, header, rows, widths, size=9):
    t = doc.add_table(rows=len(rows) + 1, cols=len(header))
    t.autofit = False
    set_borders(t)
    for i, w in enumerate(widths):
        t.columns[i].width = Pt(w / 20.0)
    for j, h in enumerate(header):
        c = t.rows[0].cells[j]
        put(c, h, bold=True, size=size)
        shade(c, 'EDF2F9')
    for i, row in enumerate(rows, start=1):
        for j, v in enumerate(row):
            put(t.rows[i].cells[j], v, size=size)
    return t


def para(doc, text, bold=False, size=10.5, style=None):
    p = doc.add_paragraph(style=style) if style else doc.add_paragraph()
    r = p.add_run(text)
    r.font.size = Pt(size)
    r.font.bold = bold
    r.font.name = '宋体'
    r._element.rPr.rFonts.set(qn('w:eastAsia'), '宋体')
    return p


def main():
    d = Document(DOC)
    # 去掉文末空段落，避免附录前多空行
    while d.paragraphs and not d.paragraphs[-1].text.strip():
        el = d.paragraphs[-1]._element
        el.getparent().remove(el)

    para(d, '附录 A  排针位置速查（CN3 / CN4）', bold=True, size=16, style='Heading 1')
    para(d, 'EBF6ULL S1 Mini 底板把可用 IO 引到 CN3、CN4 两组 2X20PIN-M 双列排针（2.54 mm，每组 40 脚）。'
            '奇数脚排一列、偶数脚排一列，pin1 在丝印 "CN3 / CN4" 那一端。'
            '第三章接线表里写的 "（CN4 pin9）" 就是指本附录的物理位置，可直接在排针上数脚。')

    para(d, 'A.1  CN3 引脚表（40 脚）', bold=True, size=13, style='Heading 2')
    rows = [(str(a), b, str(c), e) for a, b, c, e in CN3]
    add_table(d, ['pin', '信号', 'pin', '信号'], rows, [800, 3300, 800, 3300])
    d.add_paragraph()

    para(d, 'A.2  CN4 引脚表（40 脚）', bold=True, size=13, style='Heading 2')
    rows = [(str(a), b, str(c), e) for a, b, c, e in CN4]
    add_table(d, ['pin', '信号', 'pin', '信号'], rows, [800, 3300, 800, 3300])
    d.add_paragraph()

    para(d, 'A.3  本项目占用一览（面包板接线对照）', bold=True, size=13, style='Heading 2')
    add_table(d, ['功能', '排针位置', '网络名', '备注'], USED, [2300, 1500, 2100, 2300])
    d.add_paragraph()

    para(d, 'A.4  未引出到 CN3/CN4 的信号及替代方案', bold=True, size=13, style='Heading 2')
    para(d, '判定依据：原理图第 4 页的网络名后有 "[5]" 角标表示"在第 5 页排针引出"；'
            'I2C1/I2C2/pwm3/pwm7/pwm8 均无该角标，第 5 页也确实找不到对应 pin 号，故认定为未引出。')
    add_table(d, ['原计划信号', '实际情况', '替代方案'], NOEXPORT, [2200, 2700, 3300])
    d.add_paragraph()

    para(d, 'A.5  面包板拓线步骤', bold=True, size=13, style='Heading 2')
    steps = [
        '1) 先拉电源：CN3 pin1 → 面包板红线轨（3.3V）；CN3 pin2 → 第二条红线轨（5V）。两条轨不要连通。',
        '2) 拉地线：从底板 GND 引一根到面包板蓝线轨，作为全系统公共地。',
        '3) 万用表蜂鸣档自检：3V3 对 GND 不导通、5V 对 GND 不导通、两根红线轨之间不导通。',
        '4) 按 A.3 表逐根杜邦线（母对母）把信号引到面包板独立列，每根线单独占一列，不要跨同一列两孔。',
        '5) 传感器模块 VCC 严格按第三章各表标注选 3V3 或 5V：MQ-2 / HC-SR501 / HC-SR04 / 风扇 / 继电器必须 5V；'
        'OLED / ADS1115 / DHT11 / 数码管 / 光敏 / 火焰 / 雨滴 / 红外接收 / ESP-01S 用 3V3。',
        '6) 所有模块 GND 必须回到同一根蓝线轨（共地），否则 ADS1115 读数会漂。',
        '7) 每接完一个模块，先测该信号脚对 GND 电压，确认在 0~3.3V 范围内再上电。',
        '8) 全部接完再上电，按第六章自检清单逐项验证。',
    ]
    for s in steps:
        para(d, s)

    para(d, 'A.6  三点必须实测确认', bold=True, size=13, style='Heading 2')
    notes = [
        '① CN3 pin1 = 3V3、pin2 = 5V 是依据排针下方丝印 "3V3 / 5V" 推定，首次上电前必须用万用表实测，接反会烧模块。',
        '② 原理图里 GND 用接地符号表示、没有网络名文字，所以排针表里查不到 GND 脚号；'
        '实物请用万用表蜂鸣档，一端点 DC 座负极（或板载 GND 测试点），逐脚找出导通的脚。',
        '③ SNVS_TAMPER0~8 属于 i.MX6ULL 的 GPIO5（掉电保持域），Linux 下编号为 128~136；'
        '该组引脚部分带 SNVS 功能限制，接管前先用 devmem2 或设备树确认未被占用。',
    ]
    for s in notes:
        para(d, s)

    d.save(DOC)

    # ---- 复核 ----
    d2 = Document(DOC)
    print('保存完成')
    print('段落数:', len(d2.paragraphs), ' 表格数:', len(d2.tables))
    print('新增表格数:', len(d2.tables) - 22)


if __name__ == '__main__':
    main()
