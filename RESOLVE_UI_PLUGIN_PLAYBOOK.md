# DaVinci Resolve 界面增强插件实战经验（Playbook）

> 沉淀自 [SubtitleTrackLock](file:///Users/hentaisparkguy/ClaudeCodeRoom/Fusion-Templete/subtitle-track-lock/src/subtitle_track_lock.cpp)（固定字幕轨高度 v0.1 → v0.7）与 [font-search-picker](file:///Users/hentaisparkguy/ClaudeCodeRoom/Fusion-Templete/font-search-picker/README.md) 的真实开发踩坑经验。
> 插件隔离、挂载与卸载规范请同时遵守 [PLUGIN_ISOLATION_GUIDE.md](file:///Users/hentaisparkguy/ClaudeCodeRoom/Fusion-Templete/PLUGIN_ISOLATION_GUIDE.md)。

---

## 一、核心心法

**先探测真实入口，再顺势借力原生逻辑；绝不跟达芬奇的排版引擎硬碰硬。**

达芬奇的界面改动大致分三档：
1. **🟢 最稳（推荐优先做）**：标准 Qt 控件增强、独立弹窗/悬浮面板、菜单开关、预设管理（如字体选择器）。
2. **🟡 可攻克（需先探测）**：隐藏在 `QGraphicsScene` 或内部控制器中的原生槽函数/分隔条联动（如固定字幕轨高度）。
3. **🔴 高风险（谨慎立项）**：无 Qt 暴露入口的纯自绘逻辑或需要逆向机器码偏移的改动（大版本升级易失效）。

---

## 二、标准四步法

1. **只读探针摸底**：不改任何行为、不吞任何事件，先把目标对象类名、`objectName`、层级、方法签名与信号槽导出日志。
2. **找原生重排入口**：优先找达芬奇自己负责排版和命中区的槽函数/分隔条，而不是强改子控件外观或硬锁尺寸。
3. **缓存句柄 + 低频补漏**：首次命中后缓存指针，运行时只做 O(1) 状态读取，避免在定时器里重复遍历全窗口。
4. **防抖收敛 + 边界保护**：留足取整容差、对齐一次即静止、触碰极限立刻复位退避、严格区分用户真实操作意图。

---

## 三、六条实战铁律（含真实反例）

### 1. 先查 `QGraphicsScene`，别只查 `parentWidget()`
- **踩坑**：`SubtitleTracksView` 和 `SubtitleTrackControlsView` 的 `parentWidget()` 都是 `null`，普通控件树里找不到外层容器和分隔条。
- **正解**：通过 `w->graphicsProxyWidget()` 与 `UiTiSequenceScene`（`QGraphicsScene`）的 `items()` 反查代理项和 `UiTiSequenceSceneSplitterHandle`。

### 2. 不要硬锁内层控件高度
- **踩坑（v0.1 ~ v0.2）**：对 `SubtitleTracksView` 硬设 `setMaximumHeight(40)` 后，上层外框仍按百分比撑高，导致字幕轨下方出现大片纯黑空隙且卡住拖拽。
- **正解（v0.5+）**：移动真正的字幕分隔条 `Y` 坐标，再调用原生槽函数 `OnSubtitleSplitterHandleYChanged()`，由达芬奇自己严丝合缝重排字幕区、分隔条与视频轨顶部。

### 3. 零卡顿：严禁高频遍历全窗口对象树
- **踩坑（v0.5）**：达芬奇主窗口有 **11 万+ 个界面对象**，在 120ms 定时器里重复遍历建立映射表会导致界面明显卡顿。
- **正解（v0.6+）**：用 `QPointer` 缓存 `scene / view / subProxy / subSplitter / subTracksView`，平时仅读几个属性值；仅在缓存为空或低频（约 2 秒）发现新视图时重新扫描。

### 4. 零抖动：容忍比例取整误差，对齐即 `settled`
- **踩坑（v0.5 ~ v0.6）**：
  - 设置低于达芬奇内部最小高度的值（如 `34 px`）时，调用槽函数会反向弹大（一路弹到 `318 px`），定时硬追形成死循环卡死；
  - 达芬奇内部按百分比取整（目标 `55 px` 只能停在 `57` 或 `58 px`），容差设得太死（`1.5 px`）导致 `57 ↔ 58` 无限抽搐。
- **正解（v0.7）**：
  - 限制安全最小高度（如 `>= 40 px`）；
  - 容差放宽到 `4 px`，且**对齐一次后标记 `settled = true`**；
  - 仅在视图总高度变化（如拉高/缩矮面板）、用户改菜单预设或偏差很大时重新触发一次；
  - 若调完后误差反而变大或未靠近目标，立刻复位 `oldY` 并退避，绝不连撞。

### 5. 防误伤：兼顾多视图（双轨/堆叠）与真实手势意图
- **多时间线纳管**：不要假设界面里只有一个 `UiTiSequenceScene`（双轨时间线会同时存在两套）；必须按 `scene` 精准配对各自的 `SubtitleTracksView` 和分隔条，全部纳管。
- **区分拖拽意图**：不能仅凭“鼠标按住期间字幕区高度变了”就保存新目标高度（否则拉整个时间线面板边缘时会被误覆盖）。**只有鼠标按下瞬间落在分隔条附近（如 `±14 px`）**，松手后才把新高度存为目标值。

### 6. 低频关键日志：平时零开销，排障秒定位
- 不在定时器循环里无条件打日志；只在**关键状态转换**（如 `TRACKED_TIMELINES`、`ADJUST`、`BACKOFF`、`USER_DRAG`）时记 1 行。
- 实测正常使用一分钟仅产生十几行（不到 1KB），对性能无感，但出现反弹、抖动、漏抓时看一眼就能定位根因。

---

## 四、新插件上线前自检清单

- [ ] 是否已确认目标在单窗口、双轨/堆叠时间线或多开场景下都能精准匹配？
- [ ] 是否缓存了核心 `QObject / QGraphicsObject` 指针，静止状态下零全树扫描？
- [ ] 是否有 `settled` / 死区保护，不存在与达芬奇取整或最小高度的拉锯抖动？
- [ ] 拖动过程中是否避免与原生交互抢控制权（松手后再收敛）？
- [ ] 是否遵循 [PLUGIN_ISOLATION_GUIDE.md](file:///Users/hentaisparkguy/ClaudeCodeRoom/Fusion-Templete/PLUGIN_ISOLATION_GUIDE.md) 的独立配置目录、禁用环境变量、属性前缀和增量挂载规范？
- [ ] 菜单中是否提供总开关，关掉后能立刻恢复达芬奇原本行为？

---

## 五、达芬奇内部数据与接口备忘（Resolve 21.2.2 实测）

### 1. 原生动态缩放预设存储（`DynamicZoomPresetsBA`）
- **位置**：`~/Resolve Projects/Users/guest/User.db` → 表 `SM_User` → 字段 `FieldsBlob`（`QDataStream` 顶层 Map，UTF-16BE 键名）。
- **编码**：单个预设值类型 `0x55`、内部版本 `2`，负载为 `0x81` + `zstd` 压缩帧，解压后固定 **106 字节**：
  - `ease`（`offset 5`）：`0=linear, 1=in, 2=out, 3=in_out`
  - `center_start (X, Y)`（`offset 24, 32`，小端 `double`）
  - `center_end (X, Y)`（`offset 50, 58`，小端 `double`）
  - `scale_start / scale_end`（`offset 82, 98`，小端 `double`，视野占比：`0.8` = 放大 `125%`）
- **注意**：达芬奇运行中将 `User.db` 缓存在内存，退出时才刷盘；写入前必须确认 Resolve 已退出并自动备份。
- **工具**：[native_dz_presets.py](file:///Users/hentaisparkguy/ClaudeCodeRoom/Fusion-Templete/dynamic-zoom-pro/src/native_dz_presets.py)

### 2. 检查器卡片嵌入经验（`UiEffectFilterWidget`）
- 达芬奇检查器可能同时存在多个同类型卡片实例（双轨/缓存），必须扫描并挂载所有**当前可见**的目标卡片，不能只缓存第 1 张。
- 撑开卡片外层高度时，必须同时锁定原卡片内层 `QFrame` 的 `maximumHeight`，否则多余高度会被纵向均分，在标题和原控件之间拉出大片黑空隙。
- 无公开导出符号的私有 C++ 结构（`Sm2Filter` / `UiActEffectParam`），遇到 `140MB` 纯无符号机器码时应果断止损，改用官方 Scripting API + 轻量表达式节点实现，稳定且易维护。
