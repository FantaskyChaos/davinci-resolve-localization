# DaVinci Resolve 音效页面（Fairlight）汉化工程（macOS 通用版）

本目录参照 `color-page-localization/` 的 macOS 11.0+ Universal 编译架构，并采用 **Apple 原生 `.pkg` 安装包 + 终端备用脚本** 方式封包，彻底规避 macOS 13+「App 管理」权限对自制 `.app` 修改 `/Applications` 的拦截。

## 目录结构

- `data/`：`fairlight-complete-localization-v1.json` 与 `plugin-ui-map-21.2.0.json`
- `src/`：6 个无探针 C++ 本地化模块
- `scripts/`：
  - `build_macos_release.py`：编译 `arm64 + x86_64` Universal dylib，生成 `1. 安装音效页面汉化.pkg`、`2. 卸载还原音效汉化.pkg`、终端备用脚本与 `.dmg`
  - `install_fairlight_cn.py`：单文件原子热更新 `libBMDAudioPlugins.dylib`（支持 `ResolvePython` / `/usr/bin/python3` 3.9 与三补丁共存）
  - `macho_load.py`：Mach-O 双架构 `LC_LOAD_DYLIB` 注入工具
- `tests/`：`test_macos_fairlight_release.py`

## 覆盖与兼容性说明

- **外层四入口 + 共用 Qt 标签**：支持 macOS 11.0+ Apple Silicon (`arm64`) 与 Intel (`x86_64`)；
- **8 个 Fairlight FX 插件内部 99 处纯英文控件**：在 `arm64` 的 DaVinci Resolve `21.2.0` 与 `21.2.1` 上通过严格虚表与函数序言校验精确激活，完整保留全部官方中文译文；其他架构或未验证偏移版本将自动安全降级，仅运行外层与标准 Qt 标签，绝不误改内存。
- **三补丁共存**：仅修改 `Contents/Libraries/libBMDAudioPlugins.dylib` 并安装 `FairlightCompleteLocalizer.dylib`，与调色补丁（`libBMDDavUI.dylib`）及 Fusion 模板补丁互不干扰。

## 编译与测试命令

```sh
python3 -B scripts/build_macos_release.py
/usr/bin/python3 -B -m unittest -v tests/test_macos_fairlight_release.py
```
