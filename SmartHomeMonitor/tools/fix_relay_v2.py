# -*- coding: utf-8 -*-
"""按厂家说明 + 用户红线标注修正 3.12 继电器节：
   触发电平 = 高电平（3.3~7V）；T3=第1路(最左)、T2=第2路、T1=第3路(最右)
"""
import sys, io
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8')
from docx import Document
from docx.oxml.ns import qn

DOC = r'D:\Graduation_project\传感器照片.docx'

ROWS = [
    ('第 1 针  RGND', 'GND（底板 GND 引脚）', '电源负极，说明书写明 GND 与 RGND 同为负极'),
    ('第 2 针  VCC', '5V（CN3 pin2）', '电源正极，必须 5V'),
    ('第 3 针  GND', 'GND（底板 GND 引脚）', '逻辑地，与 RGND 同接'),
    ('第 4 针  T3', 'GPIO_0（CN3 pin15）', '控制第 1 路（最左边那只继电器）'),
    ('第 5 针  T2', 'GPIO_9（CN4 pin5）', '控制第 2 路（中间那只）'),
    ('第 6 针  T1', 'SNVS_TAMPER2（CN4 pin18）', '控制第 3 路（最右边那只）'),
]


def set_cell_text(cell, text):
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


def set_para(p, text):
    if p.runs:
        p.runs[0].text = text
        for r in p.runs[1:]:
            r.text = ''
    else:
        p.add_run(text)


def main():
    d = Document(DOC)

    # ---------- 1. 表格 6 行说明列 ----------
    t = d.tables[13]
    assert len(t.rows) == 7, len(t.rows)
    for i, row in enumerate(ROWS, start=1):
        for j, v in enumerate(row):
            set_cell_text(t.rows[i].cells[j], v)
    print('表格已更新 6 行')

    # ---------- 2. 段文字 ----------
    repl = {
        '控制侧（6 针，板上丝印从左到右）：RGND | VCC | GND | T3 | T2 | T1':
            '控制侧（6 针，板上丝印从左到右）：RGND | VCC | GND | T3 | T2 | T1'
            '　→　触发电平为「高电平触发」，3.3V 即可触发，输出 1 吸合、输出 0 释放。',

        '负载侧：3 组端子，每组 3 孔，两侧丝印 NC / NO，中间为 COM（公共端）':
            '负载侧：3 组端子，每组 3 孔，左侧丝印 NC（常闭）、右侧丝印 NO（常开），中间孔为 COM（公共端，无丝印）。'
            '注意 T 号与继电器位置是反的：T3 带最左边那只、T2 带中间、T1 带最右边，接线别按数字顺位对应。',

        '触发电平要用实测确定（这块板是光耦/三极管驱动，不同批次极性可能相反）：先给 T1 输出低电平，听继电器有无「咔」声；再输出高电平试一次，哪种动就按哪种写程序。同时用万用表蜂鸣档测 COM-NO，吸合时导通、释放时断开。T1/T2/T3 与三只继电器的左右对应关系同样用这个方法逐路确认，别照抄丝印顺序。':
            '电气规格（厂家说明）：供电 5V；触发电平 5V 版本为 3.3V~7V；触发电流 3~5mA，'
            '所以 GPIO 必须工作在推挽输出（不能是开漏），否则驱动不动。'
            '触点容量 AC 0~250V / DC 0~30V、0~3A；板载光耦隔离 + 三极管蓄力驱动。'
            '每路带控制指示灯：高电平吸合时灯亮，断开不亮——上电后先看灯，比听声音更直观。'
            '验证某一路：把对应 GPIO 输出 1，灯亮且继电器「咔」一声；再用万用表蜂鸣档测该路 COM 与 NO，应导通；输出 0 时 COM 与 NC 导通。',
    }
    n = 0
    for p in d.paragraphs:
        if p.text.strip() in repl:
            set_para(p, repl[p.text.strip()])
            n += 1
    print('段落已改:', n)

    # ---------- 3. 总表 T01：继电器 3 行的路号 + 脚位对齐 ----------
    t1 = d.tables[1]
    # 行 8=继电器1路, 9=继电器2路, 10=继电器3路
    set_cell_text(t1.rows[8].cells[4], 'GPIO_0（CN3 pin15，T3）')
    set_cell_text(t1.rows[9].cells[4], 'GPIO_9（CN4 pin5，T2）')
    set_cell_text(t1.rows[10].cells[4], 'SNVS_TAMPER2（CN4 pin18，T1）')
    print('总表 3 行已改')

    # ---------- 4. 附录 A.3 ----------
    for tb in d.tables:
        hdr = [c.text.strip() for c in tb.rows[0].cells]
        if hdr[:2] != ['功能', '排针位置']:
            continue
        for row in tb.rows[1:]:
            cells = row.cells
            name = cells[0].text.strip()
            if name == '继电器 T1':
                set_cell_text(cells[0], '继电器 T1（第 3 路）')
            elif name == '继电器 T2':
                set_cell_text(cells[0], '继电器 T2（第 2 路）')
            elif name == '继电器 T3':
                set_cell_text(cells[0], '继电器 T3（第 1 路）')
        print('附录 A.3 已同步')

    d.save(DOC)
    print('saved')

    # ---------- 复核 ----------
    d2 = Document(DOC)
    t = d2.tables[13]
    print('--- 继电器表 ---')
    for r in t.rows:
        print(' | '.join(c.text.strip() for c in r.cells))
    print('--- 总表继电器 3 行 ---')
    for i in (8, 9, 10):
        c = d2.tables[1].rows[i].cells
        print(' | '.join(x.text.strip() for x in c))


if __name__ == '__main__':
    main()
