# Resolve Fusion Template 工作区

此工作区维护不依赖 OGraf 的 Resolve/Fusion 模板工作。现有 `Edit/`、`Edit 2/` 是原始模板素材；迁入的工具和实验位于以下目录，未覆盖原始素材。

- `resolve_template_localization/`：Resolve 内置模板汉化、术语库、Film Strip 定制音效源码。
- `tools/`：汉化、审核、预览、SoundLink 构建与验证脚本；`fusion_author_metadata.py` 是原生 Fusion Setting 共用署名模块。
- `其他/Fusion检查器音效联动测试_InspectorSFXLink/`：V001/V002 Inspector 音效联动实验、测试工程和资源。
- `其他/桌面交互模板/ViccoVlog焦点01音效联动/`：基于 `Edit 2/Transitions/ViccoVlog/标准转场 V2/焦点 01.setting` 的快门音效联动版本。V001/V002 是原始实验快照，其中按钮脚本仍含旧机器路径；可移植构建输出在 V003，仍需 Resolve 实测。
- `dist/resolve-template-localization/21.0.4/`：已生成的 21.1.1 汉化和定制包及构建报告。历史发行包作为快照保存，不代表当前 Resolve 版本已验证。

从此工作区根目录运行工具。汉化构建时显式传入经核对版本和哈希的官方原始 `Templates.drfx`；具体命令和安装边界见 [`resolve_template_localization/README.md`](resolve_template_localization/README.md) 和 [`resolve_template_localization/INSTALL.md`](resolve_template_localization/INSTALL.md)。SoundLink 实现和资源随源码保存，构建脚本无需 OGraf 仓库；重新构建会覆盖本工作区相应版本的生成文件，因此先保留历史版本快照。Resolve 工程和用户模板目录不会因复制或静态测试自动改变。

OGraf Web Components、OGrafLoader Settings、图表、HUD 及依赖 OGraf 的相机对焦音效 V003 仍由 `OgrafReseach` 维护。不要按 `.setting` 扩展名决定归属；Fusion 包装的 OGrafLoader 仍属于 OGraf 项目。
