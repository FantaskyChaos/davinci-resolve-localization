# Film Strip 组合音效 V001（单模板确认版）

Inspector 的“音效轨道”控制两段音效的目标轨道，默认 A7。拖动范围为 A1–A8，手动输入范围为 A1–A999。勾选“添加到空轨道”后，会从现有音轨中寻找能容纳两段音效的空轨道；找不到时自动创建轨道。

- Start 的首帧对齐转场首帧。
- 转场尾帧对齐 End 的“尾帧减 24 帧”，因此 End 尾帧位于转场尾帧后 24 帧。
- End 覆盖重叠的 Start：裁掉 Start 被覆盖的尾部，两段在所选同一音轨拼接。
- WAV 长度直接从 PCM 数据与字节速率读取，避免 Resolve 的空 Frames 或已取整 Duration 导致错位。
- 插入范围使用 Resolve 的结束边界语义，避免两个音效各少一帧；Start 最少保留 2 帧。极短转场的必要重叠会让 End 暂时使用上一轨来保证这两帧 Start。
- 两个自动插入的音频片段默认 `AudioVolume = -13 dB`，并在写入后读回确认。
- 重新同步和删除使用实例归属信息；Marker 冲突时避开占用帧，Marker 拒绝写入时保留音频并用片段名关联。

安装测试版时，将完整展开文件夹安装到用户 Fusion/Templates/Edit/Transitions/FSC_FilmStrip_SFX/。
Resolve 可同时索引 Templates 根目录中的 .drfx 和展开目录，二者并存会显示重复条目。
本机使用展开目录时，不再把该单模板 .drfx 放入 Templates 根目录。

当前版本已同时构建独立确认版和整合后的完整汉化定制包。新增属性需重新插入模板后检查；旧时间线实例的属性定义不会随源文件更新。

构建：`python3 tools/build_film_strip_sfx_standalone.py`。
Lua 5.1 行为验证：安装开发测试依赖 lupa 后，运行 `python3 -m unittest tools.test_film_strip_sfx_engine tools.test_film_strip_sfx_custom -v`。

包含源码和 API 模拟行为测试，仍需在 Resolve 中确认实际 Inspector、插入范围与听感。
