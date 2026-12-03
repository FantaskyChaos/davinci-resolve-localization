# Resolve 21.0.4 中文化首发记录

基线：DaVinci Resolve 21.0.4 / 21.0.40005，官方原始 `Templates.drfx`，SHA-256
`24df09de4a19f40dd953bd123b9d1de657cd28c268a430585f879eb6a3c1cf12`。

已完成：

- 417 个 `.setting`、3,473 个缩略图完成扫描。
- 生成 `Edit/Transitions` 试点包和全量中文化包。
- 试点包被 Resolve 扫描，日志显示模板总数由 1,855 增加至 1,899，未发现由该包引起的加载失败。
- 自动结构审计确认 417 个设置文件的内部节点结构、表达式和连接未改变；差异限于可见字符串和展示文件名。
- `Page Curl` 已验证为 `翻页丨Page Curl`，Inspector 可见字段包括“卷曲角度”“滚动量”“着色”“阴影柔化”等。

产物目录：

```text
dist/resolve-template-localization/21.0.4/
```

当前环境的 `/Applications` 位于 macOS sealed read-only system volume，无法通过管理员授权再次覆盖应用包；
因此没有执行全量内置包替换。工具会在这种环境下严格阻断 `replace`，避免报告一个未发生的替换结果。

代码签名校验对已修改过的应用包会报告 `a sealed resource is missing or invalid`；这是修改 `.app` 资源的预期副作用。

## 续作记录（接手 CodeX 未完成部分）

- 将剩余 1,318 个未翻译的用户可见字符串全部处理完毕：1,177 个译为中文（模板展示名 + Inspector 属性标签），141 个内部节点名/技术标识/缩略图资源按审核台策略标记为「保留英文」。
- 术语库 `glossary.json` 由 337 条增至 1,655 条（1,514 approved + 141 keep_english）；新增数据文件 `glossary_additions_21.0.4.py` 与合并脚本 `tools/merge_glossary_additions.py`，合并前备份为 `glossary.json.bak-before-takeover`。
- 重新生成全量中文包：`translatedFields` 1,108 → 3,051，`renamedFiles` 1,586 → 3,782，`unknownCount` 1,318 → 141（即全部为「保留英文」项）。
- 结构审计复验通过：417 个 `.setting` 全部与原始包逐字节比对（归一化可见字符串字段后 0 处差异），节点 ID、表达式、连接未变；zip 校验、无重复成员、无非 `.setting/.png` 的中文技术路径。
- 分类根目录与 `replace` 的 sealed-volume 阻断限制保持不变。
