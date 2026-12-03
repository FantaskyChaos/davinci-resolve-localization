# macOS 通用版（arm64 + x86_64）编译与封包规范

> 本文档记录 DaVinci Resolve 20.x / 21.x macOS 汉化补丁的完整编译、双架构合并、签名与 `.app` / `.dmg` 封包方法，可直接复用于 **调色（Color）**、**音效（Fairlight）** 与 **Fusion** 页面。

---

## 一、工具链与 Qt 5.15.2 头文件依赖

1. **编译器与系统工具**（Xcode Command Line Tools 自带，无需额外安装 Homebrew Qt）：
   - `clang++` / `clang`
   - `lipo`（合并 `arm64` 与 `x86_64` 为 Universal Binary）
   - `codesign`（ad-hoc 签名与严格验签）
   - `osacompile` + `hdiutil`（打包 `.app` 与 `.dmg`）
2. **Qt 5.15.2 头文件目录**（与 Resolve 21.x 内嵌 `libQt5Core.5.dylib` / `libQt5Widgets.5.dylib` ABI 一致）：
   - `QtCore`：`/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/native-localization-probe-2026-10-09/deps/include`
   - `QtWidgets`：`/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/fairlight-fx-localization-research-2026-10-23/pilot-r3/include`
   - **注意**：源码中 `QtWidgets` 头文件需使用小写文件名（如 `<QtWidgets/qmenu.h>`、`<QtWidgets/qaction.h>`、`<QtWidgets/qlabel.h>`），避免 macOS 大小写不敏感路径碰撞内部私有头。

---

## 二、核心载荷 `.dylib` 编译命令（Universal 双架构）

采用 `-undefined dynamic_lookup`，在运行时直接解析 Resolve 进程已加载的 `libQt5Core.5.dylib` 与 `libQt5Widgets.5.dylib` 符号，**零静态链接 Qt 体积**，支持 macOS 11.0+：

```sh
QT_CORE_INC="/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/native-localization-probe-2026-10-09/deps/include"
QT_WIDGETS_INC="/Users/hentaisparkguy/Documents/ResolveFusionTemplate/validation/fairlight-fx-localization-research-2026-10-23/pilot-r3/include"

# 1. 编译 arm64（Apple Silicon）
clang++ -std=c++17 -O2 -mmacosx-version-min=11.0 -arch arm64 \
  -dynamiclib -undefined dynamic_lookup \
  -I"$QT_CORE_INC" -I"$QT_WIDGETS_INC" \
  src/color_localizer.cpp -o /tmp/Payload.arm64.dylib

# 2. 编译 x86_64（Intel Mac）
clang++ -std=c++17 -O2 -mmacosx-version-min=11.0 -arch x86_64 \
  -dynamiclib -undefined dynamic_lookup \
  -I"$QT_CORE_INC" -I"$QT_WIDGETS_INC" \
  src/color_localizer.cpp -o /tmp/Payload.x86_64.dylib

# 3. 合并为 Universal Binary 并签名
lipo -create /tmp/Payload.arm64.dylib /tmp/Payload.x86_64.dylib -output payload/ColorPageLocalizer.dylib
rm -f /tmp/Payload.arm64.dylib /tmp/Payload.x86_64.dylib
codesign --force --sign - payload/ColorPageLocalizer.dylib
```

### 校验命令
```sh
file payload/ColorPageLocalizer.dylib          # 确认同时包含 x86_64 与 arm64
nm -u payload/ColorPageLocalizer.dylib         # 确认仅引用标准 Qt5 / C++ / Foundation 符号
codesign --verify --strict payload/ColorPageLocalizer.dylib
```

---

## 三、原生 `.app` 弹窗安装器与 `.dmg` 封包

项目已内置一键自动化脚本 [build_macos_release.py](file:///Users/hentaisparkguy/ClaudeCodeRoom/Fusion-Templete/color-page-localization/scripts/build_macos_release.py)，内部流程如下（Fairlight / Fusion 可直接照搬）：

1. **原生启动器编译**（Universal）：`clang -O2 -mmacosx-version-min=11.0 -arch arm64 -arch x86_64 src/launcher.c`（调用 `osascript` / TCC 终端兜底）。
2. **GUI 脚本与资源内嵌**：将 `installer_gui.applescript`、`payload/*.dylib`、`scripts/install_*.py`、`scripts/macho_load.py` 与图标 `applet.icns` 全部放入 `安装器.app/Contents/Resources/`。
3. **只读兼容铁律**：从 `.dmg` 挂载运行时目录为只读，所有 Python 调用必须加 **`python3 -B`**（禁止生成 `__pycache__`），临时/备份/报告统一写到 `/Applications/DaVinci Resolve/` 或 `/tmp`。
4. **整包签名与压制 DMG**：
   ```sh
   codesign --force --deep --sign - "build/dmg_stage/安装器.app"
   codesign --verify --deep --strict "build/dmg_stage/安装器.app"
   hdiutil create -volname "卷标名" -srcfolder "build/dmg_stage" -ov -format UDZO "输出.dmg"
   ```

---

## 四、三补丁共存注入规范（重要）

为确保 **Color / Fairlight / Fusion** 三个补丁在同一套 `DaVinci Resolve.app` 中互不踩踏：

| 补丁模块 | 注入目标 / 修改点 | 载荷文件名 |
| --- | --- | --- |
| **调色（Color）** | `Contents/Libraries/libBMDDavUI.dylib`（`LC_LOAD_DYLIB`） | `@rpath/ColorPageLocalizer.dylib` |
| **音效（Fairlight）** | `Contents/Libraries/libBMDAudioPlugins.dylib`（`LC_LOAD_DYLIB`） | `@rpath/FairlightCompleteLocalizer.dylib` |
| **Fusion** | `Contents/Libraries/Fusion/libfusionsystem.dylib`（`0x96` 外挂 `.qm` 槽位） | 外挂 `.qm` |

- **安装器通用要求**：注入前克隆完整 `.app`（`ditto --clone`）备份；写入 `LC_LOAD_DYLIB` 后重签整包时**必须保留**原始权限与 Hardened Runtime：
  ```sh
  codesign --force --deep --sign - --preserve-metadata=identifier,entitlements,flags,runtime "DaVinci Resolve.app"
  ```
- **不要假设原厂签名未改**：任意后安装的补丁都必须兼容前一个补丁留下的 `adhoc` 有效签名。
