# Resolve 内置模板中文化

`tools/resolve_template_localize.py` 针对 DaVinci Resolve 的
`Templates.drfx` 生成可复现的中文化包。工具只修改用户可见字符串和模板展示文件名，
保留 Fusion 节点 ID、表达式、`SourceOp`、`FuID` 与技术资源路径。

正式发行包统一命名为：

```text
Templates汉化版_【版本号】.drfx
```

例如 DaVinci Resolve 21.1.1 对应：`Templates汉化版_21.1.1.drfx`。

项目固定只有两个发行包：纯汉化版 `Templates汉化版_版本号.drfx`，以及唯一的定制版
`Templates汉化版_版本号_定制版.drfx`。完整规范见
[PACKAGE_NAMING.md](PACKAGE_NAMING.md)。构建定制发行名时使用 `--edition custom`。

同名但不同类别的模板使用 `template_name_overrides.json` 按分类覆盖展示名，
优先于全局词库。例如 Effects 的 `Digital Glitch` 为“数字故障”，Titles 的同名
模板为“数字故障·标题条”。模板与各尺寸缩略图采用同一规则，避免跨分类误用译名。

修正现有中文包的命名、保留既有属性翻译和默认文字/字体时，可以使用：

```bash
python3 tools/resolve_template_localize.py correct-names \
  --source dist/resolve-template-localization/21.0.4/Templates.drfx.localized \
  --output dist/resolve-template-localization/21.0.4/Templates汉化版_21.1.1.drfx
```

此命令不重译 Setting，不修改应用；要求输出为新文件，并验证所有归档成员内容
逐字节不变，只修正已审核的分类专属文件名，同时生成 `.report.json` 报告。

```bash
python3 tools/resolve_template_localize.py init
python3 tools/resolve_template_localize.py scan
python3 tools/resolve_template_localize.py pilot
python3 tools/resolve_template_localize.py build
```

术语审核不需要手工编辑 JSON。启动本地审核台：

```bash
python3 tools/resolve_template_review.py
```

然后打开 `http://127.0.0.1:8765/`。审核台按分类、Setting、字段和状态筛选完整属性索引；
在中文框输入译名后点“确认”，或用“保留英文”处理内部名/专有名词。批量按钮只作用于当前筛选结果。
“保存并重新生成中文包”会把结果写回 `resolve_template_localization/glossary.json`，并调用同一套版本与哈希校验的构建工具生成全量包。

默认优先使用保存的官方原始包：

```text
/Users/hentaisparkguy/Library/Application Support/Blackmagic Design/DaVinci Resolve/Codex Backups/Page Curl Rename 2026-09-07/Templates.drfx.original
```

输出目录为 `dist/resolve-template-localization/21.0.4/`，包含中文 `.drfx`、元数据、
替换日志、未知词清单和分类映射。Resolve 的 canonical `Edit/Titles`、
`Edit/Transitions` 等根目录不会重命名，因为这些路径承担模板类型契约；分类的中文显示
映射记录在 `category-map.json`，避免中文技术路径导致模板不被识别。

只有在试点/全量包经 Resolve 实测通过后，才使用：

```bash
python3 tools/resolve_template_localize.py replace \
  --output dist/resolve-template-localization/21.0.4/Templates汉化版_21.1.1.drfx
```

`replace` 会先校验版本和原包 SHA-256，创建带版本号的备份，再通过 macOS 管理员授权
覆盖应用包；哈希不匹配时默认阻断。

面向最终用户的 Windows/macOS 安装、验证、卸载和恢复说明见 [INSTALL.md](INSTALL.md)。
