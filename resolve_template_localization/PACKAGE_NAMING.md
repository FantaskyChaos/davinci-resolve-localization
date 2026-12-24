# 中文化模板包发行命名规范

所有汉化发行包统一以**汉化包自身的迭代版本号**命名，**不在包名中写入 DaVinci Resolve 宿主版本号**（如 `21.1.1`、`21.2` 等；兼容基线仅记录在 `metadata.json` / `包内校验.json` 中）。

## 两条独立发行线

### 1. 官方模板纯汉化线（主线）

由主项目 `ResolveFusionTemplate` 维护，只包含语言、显示名称、排版与控件标签汉化；同一版本号同步提供两种命名形态：

- **纯中文命名版**：`Resolve-Fusion-Templates-V<版本号>.zh_CN.drfx`（例如 `Resolve-Fusion-Templates-V2.29.zh_CN.drfx`）
- **中英文对照版（双语）**：`Resolve-Fusion-Templates-V<版本号>-Bilingual.zh_CN.drfx`（例如 `Resolve-Fusion-Templates-V2.29-Bilingual.zh_CN.drfx`）

### 2. 定制版 / 音效联动升级线（独立通道）

由本工作区维护，作为独立增强通道演进（包含 SoundLink 音效联动、默认参数与行为增强等），不与纯汉化线共用版本序号，也不反向覆盖纯汉化版：

- **定制版**：`Resolve-Fusion-Templates-Custom-V<定制版本号>.zh_CN.drfx`

> 注：历史目录 `dist/resolve-template-localization/21.0.4/` 与早期的 `Templates汉化版_21.1.1*.drfx` 为早期迁入快照，不再作为现行发行命名依据。
