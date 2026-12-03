from pathlib import Path

from docx import Document
from docx.enum.section import WD_SECTION
from docx.enum.table import WD_CELL_VERTICAL_ALIGNMENT, WD_TABLE_ALIGNMENT
from docx.enum.text import WD_ALIGN_PARAGRAPH
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from docx.shared import Inches, Pt, RGBColor


OUT = Path("resolve_template_localization/DaVinci_Resolve_模板中文化包安装说明.docx")


def set_cell_shading(cell, fill):
    tc_pr = cell._tc.get_or_add_tcPr()
    shd = tc_pr.find(qn("w:shd"))
    if shd is None:
        shd = OxmlElement("w:shd")
        tc_pr.append(shd)
    shd.set(qn("w:fill"), fill)


def set_cell_border(cell, color="D9D9D9", size="6"):
    tc = cell._tc
    tc_pr = tc.get_or_add_tcPr()
    borders = tc_pr.first_child_found_in("w:tcBorders")
    if borders is None:
        borders = OxmlElement("w:tcBorders")
        tc_pr.append(borders)
    for edge in ("top", "left", "bottom", "right", "insideH", "insideV"):
        tag = "w:" + edge
        element = borders.find(qn(tag))
        if element is None:
            element = OxmlElement(tag)
            borders.append(element)
        element.set(qn("w:val"), "single")
        element.set(qn("w:sz"), size)
        element.set(qn("w:space"), "0")
        element.set(qn("w:color"), color)


def set_cell_margins(cell, top=110, start=140, bottom=110, end=140):
    tc = cell._tc
    tc_pr = tc.get_or_add_tcPr()
    margins = tc_pr.first_child_found_in("w:tcMar")
    if margins is None:
        margins = OxmlElement("w:tcMar")
        tc_pr.append(margins)
    for side, value in (("top", top), ("start", start), ("bottom", bottom), ("end", end)):
        node = margins.find(qn(f"w:{side}"))
        if node is None:
            node = OxmlElement(f"w:{side}")
            margins.append(node)
        node.set(qn("w:w"), str(value))
        node.set(qn("w:type"), "dxa")


def set_run_font(run, name="Source Han Sans CN", size=None, bold=None, color=None):
    run.font.name = name
    run._element.get_or_add_rPr().rFonts.set(qn("w:ascii"), name)
    run._element.get_or_add_rPr().rFonts.set(qn("w:hAnsi"), name)
    run._element.get_or_add_rPr().rFonts.set(qn("w:eastAsia"), name)
    run._element.get_or_add_rPr().rFonts.set(qn("w:cs"), name)
    if size is not None:
        run.font.size = Pt(size)
    if bold is not None:
        run.bold = bold
    if color is not None:
        run.font.color.rgb = RGBColor(*color)


def style_paragraph(paragraph, before=0, after=6, line=1.18):
    fmt = paragraph.paragraph_format
    fmt.space_before = Pt(before)
    fmt.space_after = Pt(after)
    fmt.line_spacing = line


def add_body(doc, text, bold_prefix=None):
    p = doc.add_paragraph()
    style_paragraph(p, after=7)
    if bold_prefix and text.startswith(bold_prefix):
        r = p.add_run(bold_prefix)
        set_run_font(r, size=10.5, bold=True)
        r = p.add_run(text[len(bold_prefix):])
        set_run_font(r, size=10.5)
    else:
        r = p.add_run(text)
        set_run_font(r, size=10.5)
    return p


def add_code(doc, text):
    p = doc.add_paragraph()
    p.paragraph_format.left_indent = Inches(0.22)
    p.paragraph_format.right_indent = Inches(0.12)
    p.paragraph_format.space_before = Pt(2)
    p.paragraph_format.space_after = Pt(6)
    p.paragraph_format.line_spacing = 1.0
    r = p.add_run(text)
    set_run_font(r, name="Menlo", size=9.2, color=(45, 45, 45))
    return p


def add_heading(doc, text, level=1):
    p = doc.add_paragraph(style=f"Heading {level}")
    style_paragraph(p, before=12 if level == 1 else 8, after=5, line=1.05)
    r = p.add_run(text)
    set_run_font(r, size=14 if level == 1 else 11.5, bold=True, color=(0, 0, 0))
    return p


def add_path_table(doc):
    table = doc.add_table(rows=1, cols=2)
    table.alignment = WD_TABLE_ALIGNMENT.CENTER
    table.autofit = False
    table.columns[0].width = Inches(1.25)
    table.columns[1].width = Inches(5.75)
    headers = ["系统", "官方内置包路径"]
    for i, text in enumerate(headers):
        cell = table.rows[0].cells[i]
        set_cell_shading(cell, "1F4E78")
        set_cell_border(cell)
        set_cell_margins(cell)
        cell.vertical_alignment = WD_CELL_VERTICAL_ALIGNMENT.CENTER
        p = cell.paragraphs[0]
        p.alignment = WD_ALIGN_PARAGRAPH.LEFT
        style_paragraph(p, after=0, line=1.0)
        r = p.add_run(text)
        set_run_font(r, size=10, bold=True, color=(255, 255, 255))
    rows = [
        ("Windows", r"C:\Program Files\Blackmagic Design\DaVinci Resolve\Fusion\Templates\Templates.drfx"),
        ("macOS", "/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Resources/Fusion/Templates/Templates.drfx"),
    ]
    for system, path in rows:
        cells = table.add_row().cells
        for cell in cells:
            set_cell_border(cell)
            set_cell_margins(cell, top=130, bottom=130)
            cell.vertical_alignment = WD_CELL_VERTICAL_ALIGNMENT.CENTER
        set_cell_shading(cells[0], "EAF2F8")
        p = cells[0].paragraphs[0]
        style_paragraph(p, after=0, line=1.0)
        r = p.add_run(system)
        set_run_font(r, size=10.5, bold=True)
        p = cells[1].paragraphs[0]
        style_paragraph(p, after=0, line=1.0)
        r = p.add_run(path)
        set_run_font(r, name="Menlo", size=8.8)
    doc.add_paragraph()


def add_bullet(doc, text):
    p = doc.add_paragraph(style="List Bullet")
    style_paragraph(p, after=3, line=1.1)
    r = p.add_run(text)
    set_run_font(r, size=10.5)
    return p


def build():
    doc = Document()
    section = doc.sections[0]
    section.top_margin = Inches(0.72)
    section.bottom_margin = Inches(0.68)
    section.left_margin = Inches(0.82)
    section.right_margin = Inches(0.82)

    normal = doc.styles["Normal"]
    normal.font.name = "Source Han Sans CN"
    normal._element.rPr.rFonts.set(qn("w:eastAsia"), "Source Han Sans CN")
    normal._element.rPr.rFonts.set(qn("w:cs"), "Source Han Sans CN")
    normal.font.size = Pt(10.5)
    for style_name in ("Title", "Heading 1", "Heading 2"):
        style = doc.styles[style_name]
        style.font.name = "Source Han Sans CN"
        style._element.rPr.rFonts.set(qn("w:eastAsia"), "Source Han Sans CN")
        style._element.rPr.rFonts.set(qn("w:cs"), "Source Han Sans CN")
        style.font.color.rgb = RGBColor(0, 0, 0)

    p = doc.add_paragraph(style="Title")
    p.alignment = WD_ALIGN_PARAGRAPH.LEFT
    style_paragraph(p, after=6, line=1.0)
    r = p.add_run("DaVinci Resolve 内置模板中文化包安装说明")
    set_run_font(r, size=21, bold=True, color=(0, 0, 0))

    p = doc.add_paragraph()
    style_paragraph(p, after=12, line=1.15)
    r = p.add_run("适用于 DaVinci Resolve 21.0.4 / 21.0.40005。请先按本页最前面的官方内置包路径定位文件，再根据需要选择直接替换或用户级安装。")
    set_run_font(r, size=10.5, color=(70, 70, 70))

    add_heading(doc, "一 先找到官方内置模板包", 1)
    add_body(doc, "以下是 Resolve 安装目录中的官方原始 Templates.drfx。Windows 和 macOS 用户分别使用对应的一行。")
    add_path_table(doc)
    add_body(doc, "如果 Resolve 安装在其他磁盘或自定义目录，只需将路径前面的安装目录替换为实际位置。Windows 可以在资源管理器中粘贴路径；macOS 可以右键 DaVinci Resolve.app，选择“显示包内容”，再进入 Contents/Resources/Fusion/Templates。")

    add_heading(doc, "二 直接替换官方内置包", 1)
    add_body(doc, "这种方式会让 Resolve 直接读取中文化后的内置模板，适合已经完成测试、希望所有用户默认看到中文模板的部署。操作前必须关闭 Resolve，并保留官方原始包备份。")
    add_heading(doc, "Windows 操作步骤", 2)
    for text in [
        "退出 DaVinci Resolve，并确认任务管理器中没有残留 Resolve 进程。",
        "复制官方 Templates.drfx，改名为 Templates.drfx.original.21.0.4，保存在同一目录或其他安全位置。",
        "将中文化包改名为 Templates.drfx。",
        "用管理员权限打开资源管理器，或使用管理员 PowerShell，把新的 Templates.drfx 复制到官方内置包路径。",
        "重新启动 Resolve，等待模板扫描完成。",
    ]:
        add_bullet(doc, text)
    add_code(doc, r"C:\Program Files\Blackmagic Design\DaVinci Resolve\Fusion\Templates\Templates.drfx")
    add_heading(doc, "macOS 操作步骤", 2)
    for text in [
        "退出 DaVinci Resolve。",
        "复制官方 Templates.drfx，改名为 Templates.drfx.original.21.0.4，保存在同一目录或其他安全位置。",
        "将中文化包改名为 Templates.drfx。",
        "把新文件复制到 DaVinci Resolve.app/Contents/Resources/Fusion/Templates/，按系统提示输入管理员密码。",
        "重新启动 Resolve，等待模板扫描完成。",
    ]:
        add_bullet(doc, text)
    add_code(doc, "/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Resources/Fusion/Templates/Templates.drfx")
    add_body(doc, "macOS 说明：如果应用位于 sealed read-only system volume，系统可能拒绝覆盖应用包；如果复制成功，应用签名状态可能显示 a sealed resource is missing or invalid。此时使用后面的用户级安装方式。")

    add_heading(doc, "三 推荐的用户级安装方式", 1)
    add_body(doc, "用户级安装不改动 Resolve 应用文件，适合试用、审核和以后更新。官方文档列出的用户模板目录如下。")
    table = doc.add_table(rows=1, cols=2)
    table.alignment = WD_TABLE_ALIGNMENT.CENTER
    table.autofit = False
    table.columns[0].width = Inches(1.25)
    table.columns[1].width = Inches(5.75)
    for i, text in enumerate(("系统", "用户级模板目录")):
        cell = table.rows[0].cells[i]
        set_cell_shading(cell, "5B6573")
        set_cell_border(cell)
        set_cell_margins(cell)
        p = cell.paragraphs[0]
        style_paragraph(p, after=0, line=1.0)
        r = p.add_run(text)
        set_run_font(r, size=10, bold=True, color=(255, 255, 255))
    for system, path in [
        ("Windows", "%APPDATA%\\Blackmagic Design\\DaVinci Resolve\\Support\\Fusion\\Templates\\"),
        ("macOS", "~/Library/Application Support/Blackmagic Design/DaVinci Resolve/Fusion/Templates/"),
    ]:
        cells = table.add_row().cells
        for cell in cells:
            set_cell_border(cell)
            set_cell_margins(cell, top=120, bottom=120)
            cell.vertical_alignment = WD_CELL_VERTICAL_ALIGNMENT.CENTER
        set_cell_shading(cells[0], "F0F3F6")
        p = cells[0].paragraphs[0]
        style_paragraph(p, after=0, line=1.0)
        set_run_font(p.add_run(system), size=10.5, bold=True)
        p = cells[1].paragraphs[0]
        style_paragraph(p, after=0, line=1.0)
        set_run_font(p.add_run(path), name="Menlo", size=8.8)
    doc.add_paragraph()
    for text in [
        "完全退出 Resolve。",
        "将 Templates.drfx 拖入 Fusion 页面的 Effects Library 模板区域。",
        "等待导入完成后重新启动 Resolve。",
        "如果拖拽无效，可以把 Templates.drfx 复制到对应用户级 Fusion/Templates/根目录，再重新启动 Resolve。",
    ]:
        add_bullet(doc, text)

    add_heading(doc, "四 安装后的检查", 1)
    add_body(doc, "启动 Resolve 后，建议按以下顺序抽查：")
    for text in [
        "Edit 页面中的 Titles、Transitions、Generators、Effects。",
        "Fusion 页面中的 Backgrounds、Particles、Shaders、Styled Text、Motion Graphics 和 Tools。",
        "翻页丨Page Curl 是否显示，缩略图是否正常。",
        "模板是否可以插入时间线，Inspector 控件是否显示中文且仍可调节。",
        "不同持续时间、正向和反向播放是否正常。",
        "关闭并重新打开项目后，模板是否仍然存在。",
    ]:
        add_bullet(doc, text)

    add_heading(doc, "五 手动安装已解包模板", 1)
    add_body(doc, "只有在拿到 .setting 和 .png 文件而不是 .drfx 包时，才需要手动复制。文件必须放进正确的分类目录。")
    add_code(doc, "Windows: %APPDATA%\\Blackmagic Design\\DaVinci Resolve\\Support\\Fusion\\Templates\\Edit\\Titles\\")
    add_code(doc, "macOS: ~/Library/Application Support/Blackmagic Design/DaVinci Resolve/Fusion/Templates/Edit/Titles/")
    add_body(doc, "Transitions、Generators、Effects 和 Fusion 其他分类也要使用对应的子目录。缩略图必须和对应 .setting 放在同一目录，例如：")
    add_code(doc, "翻页丨Page Curl.setting\n翻页丨Page Curl.small.png\n翻页丨Page Curl.wide.png")

    add_heading(doc, "六 卸载和恢复官方版本", 1)
    add_body(doc, "用户级安装：关闭 Resolve，删除用户级模板目录中本次导入的中文模板，再启动 Resolve。")
    add_body(doc, "直接替换官方包：关闭 Resolve，把之前保存的 Templates.drfx.original.21.0.4 复制回官方内置包路径，然后重新启动 Resolve。Resolve 更新后如果恢复了官方文件，可再次执行用户级安装。")

    add_heading(doc, "七 常见问题", 1)
    for text in [
        "模板没有出现：确认 Resolve 已完全退出并重新启动，检查 .setting 是否位于正确的 Edit/<分类> 或 Fusion/<分类> 目录。",
        "缩略图丢失：检查 .png 是否与对应 .setting 同目录，文件名是否完全对应。",
        "中文显示为方框：检查系统是否安装了支持中文的字体。Windows 和 macOS 没有共同保证预装的中文字体，模板可能需要使用对应平台字体。",
        "更新 Resolve 后中文化消失：应用更新可能恢复官方 Templates.drfx，请保留独立中文包和官方原始备份，更新后重新安装。",
    ]:
        add_bullet(doc, text)

    footer = section.footer.paragraphs[0]
    footer.alignment = WD_ALIGN_PARAGRAPH.CENTER
    style_paragraph(footer, before=3, after=0, line=1.0)
    r = footer.add_run("DaVinci Resolve 21.0.4 模板中文化安装说明")
    set_run_font(r, size=8.5, color=(110, 110, 110))

    OUT.parent.mkdir(parents=True, exist_ok=True)
    doc.save(OUT)
    print(OUT)


if __name__ == "__main__":
    build()
