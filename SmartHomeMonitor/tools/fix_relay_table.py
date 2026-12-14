# -*- coding: utf-8 -*-
"""按新照片重建 3.12 继电器接线表（RGND VCC GND T3 T2 T1），并同步总表/附录/PROGRESS。
"""
import sys, io
sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding='utf-8')
from docx import Document
from docx.shared import Pt
from docx.oxml.ns import qn
from docx.oxml import OxmlElement
from copy import deepcopy

DOC = r'D:\Graduation_project\传感器照片.docx'

# 新接线表（按板上丝印物理顺序，从左到右）
ROWS = [
    ('第 1 针  RGND', 'GND（底板 GND 引脚）', '继电器侧地，与 GND 同接公共地'),
    ('第 2 针  VCC', '5V（CN3 pin2）', '线圈供电，必须 5V'),
    ('第 3 针  GND', 'GND（底板 GND 引脚）', '逻辑地'),
    ('第 4 针  T3', 'GPIO_0（CN3 pin15）', '控制第 3 路'),
    ('第 5 针  T2', 'GPIO_9（CN4 pin5）', '控制第 2 路'),
    ('第 6 针  T1', 'SNVS_TAMPER2（CN4 pin18）', '控制第 1 路'),
]
HEADER = ['控制侧（从左数）', '接开发板', '说明']
W3 = [1650, 3450, 3150]


def set_borders(tbl):
    tblPr = tbl._tbl.tblPr
    for old in tblPr.findall(qn('w:tblBorders')):
        tblPr.remove(old)
    b = OxmlElement('w:tblBorders')
    for edge in ('top', 'left', 'bottom', 'right', 'insideH', 'insideV'):
        e = OxmlElement('w:' + edge)
        e.set(qn('w:val'), 'single')
        e.set(qn('w:sz'), '4')
        e.set(qn('w:space'), '0')
        e.set(qn('w:color'), 'CBCDD1')
        b.append(e)
    tblPr.append(b)
    for old in tblPr.findall(qn('w:tblW')):
        tblPr.remove(old)
    tw = OxmlElement('w:tblW')
    tw.set(qn('w:w'), '5000'); tw.set(qn('w:type'), 'pct')
    tblPr.insert(0, tw)
    for old in tblPr.findall(qn('w:tblLayout')):
        tblPr.remove(old)
    tl = OxmlElement('w:tblLayout'); tl.set(qn('w:type'), 'autofit')
    tblPr.append(tl)


def shade(cell, fill):
    tcPr = cell._tc.get_or_add_tcPr()
    shd = OxmlElement('w:shd')
    shd.set(qn('w:val'), 'clear'); shd.set(qn('w:color'), 'auto'); shd.set(qn('w:fill'), fill)
    tcPr.append(shd)


def put(cell, text, bold=False):
    cell.text = ''
    r = cell.paragraphs[0].add_run(str(text))
    r.font.size = Pt(9)
    r.font.bold = bold
    r.font.name = '宋体'
    r._element.rPr.rFonts.set(qn('w:eastAsia'), '宋体')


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


def main():
    d = Document(DOC)

    # ---------- 1. 重建 T13 继电器表 ----------
    old = d.tables[13]
    new = d.add_table(rows=len(ROWS) + 1, cols=3)
    set_borders(new)
    for i, w in enumerate(W3):
        new.columns[i].width = Pt(w / 20.0)
    for j, h in enumerate(HEADER):
        c = new.rows[0].cells[j]
        put(c, h, bold=True)
        shade(c, 'EDF2F9')
    for i, row in enumerate(ROWS, start=1):
        for j, v in enumerate(row):
            put(new.rows[i].cells[j], v)
    # 挪到旧表位置并删除旧表
    old._tbl.addnext(new._tbl)
    old._tbl.getparent().remove(old._tbl)
    print('T13 已重建为 %d 行' % (len(ROWS) + 1))

    # ---------- 2. 改 3.12 前后说明文字 ----------
    repl = {
        '控制侧：VCC GND IN1 IN2 IN3':
            '控制侧（6 针，板上丝印从左到右）：RGND | VCC | GND | T3 | T2 | T1',
        '负载侧：每路 3 个端子 COM NO NC':
            '负载侧：3 组端子，每组 3 孔，两侧丝印 NC / NO，中间为 COM（公共端）',
        '多数模块为低电平触发（IN 拉低吸合），接好后先用万用表蜂鸣档确认 COM-NO 通断方向。':
            '触发电平要用实测确定（这块板是光耦/三极管驱动，不同批次极性可能相反）：'
            '先给 T1 输出低电平，听继电器有无「咔」声；再输出高电平试一次，哪种动就按哪种写程序。'
            '同时用万用表蜂鸣档测 COM-NO，吸合时导通、释放时断开。'
            'T1/T2/T3 与三只继电器的左右对应关系同样用这个方法逐路确认，别照抄丝印顺序。',
    }
    n = 0
    for p in d.paragraphs:
        t = p.text.strip()
        if t in repl:
            set_cell_text(p, repl[t]) if False else None
            # 段落改写：保留首个 run 格式
            if p.runs:
                p.runs[0].text = repl[t]
                for r in p.runs[1:]:
                    r.text = ''
            else:
                p.add_run(repl[t])
            n += 1
    print('说明段落已改:', n)

    # ---------- 3. 总表 T01 三行加 T1/T2/T3 ----------
    t1 = d.tables[1]
    chg = [
        (8, 'SNVS_TAMPER2（CN4 pin18，T1）'),
        (9, 'GPIO_9（CN4 pin5，T2）'),
        (10, 'GPIO_0（CN3 pin15，T3）'),
    ]
    for ri, v in chg:
        set_cell_text(t1.rows[ri].cells[4], v)
    print('总表已改 3 行')

    # ---------- 4. 附录 A.3 ----------
    for ti in range(len(d.tables)):
        t = d.tables[ti]
        hdr = [c.text.strip() for c in t.rows[0].cells]
        if hdr[:2] != ['功能', '排针位置']:
            continue
        for row in t.rows[1:]:
            cells = row.cells
            name = cells[0].text.strip()
            if name.startswith('继电器 IN1'):
                set_cell_text(cells[0], '继电器 T1')
            elif name.startswith('继电器 IN2'):
                set_cell_text(cells[0], '继电器 T2')
            elif name.startswith('继电器 IN3'):
                set_cell_text(cells[0], '继电器 T3')
        print('附录 A.3 已同步')

    d.save(DOC)
    print('saved')

    # ---------- 复核 ----------
    d2 = Document(DOC)
    t = d2.tables[13]
    print('--- 新继电器表 ---')
    for r in t.rows:
        print(' | '.join(c.text.strip() for c in r.cells))


if __name__ == '__main__':
    main()
