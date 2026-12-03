# DaVinci Resolve 调色页面汉化补丁（macOS + Windows x64）

用于修复 DaVinci Resolve 中文界面下“调色”页面（Color Page）部分右键菜单与 HDR 色轮分区名称未汉化的问题。

## 平台支持与实现原理

- **macOS (`macOS 11.0+`, Universal `x86_64` + `arm64`)**
  - 构建脚本：[scripts/build_macos_release.py](scripts/build_macos_release.py)
  - 加载机制：往 `libBMDDavUI.dylib` 插入 `@rpath/ColorPageLocalizer.dylib` 加载命令，保留原文件备份并支持一键回滚。
- **Windows x64 (`Windows 10 / 11`)**
  - 构建脚本：[scripts/build_windows_release.py](scripts/build_windows_release.py)
  - 加载机制：零修改官方原文件。通过代理 `version.dll`（[src/win_version_proxy.cpp](src/win_version_proxy.cpp)）在确认宿主为 `Resolve.exe` 时异步加载同目录下的 `ColorPageLocalizer.dll`（[src/color_localizer.cpp](src/color_localizer.cpp)），并在 Qt 主线程挂载 `QTranslator` 与事件过滤器。
  - 目标 Qt ABI：基于 Windows DaVinci Resolve 自带的 `Qt 5.15.2` MSVC x64 编译。

## GitHub Actions 云端自动编译（Windows 版）

工作流文件位于 [.github/workflows/build-windows.yml](.github/workflows/build-windows.yml)：

1. 推送代码到 `main` 分支，或在 GitHub 仓库的 **Actions → Build Windows ColorPageLocalization** 页面点击 **Run workflow** 即可自动触发 Windows 编译。
2. 流程会在 `windows-latest` 上自动配置 MSVC x64、下载 Qt `5.15.2`（`win64_msvc2019_64`）、编译 `ColorPageLocalizer.dll` 与 `version.dll`、验证导出表与依赖、跑完单元测试并打包发布。
3. 编译完成后，在对应 Action 运行页面底部的 **Artifacts** 下载 `ColorPageLocalization-Windows-x64`（若推送 `v*` 标签，会自动创建 GitHub Release）。

## Windows 端安装与卸载

解压下载的 `-Windows-x64.zip` 后：
- 双击 `安装调色页面汉化.bat`（放行 UAC 管理员权限即可，不修改官方原文件）
- 双击 `卸载回滚调色汉化.bat`（仅移除本补丁放入的 `version.dll` 与 `ColorPageLocalizer.dll`）
- 双击 `检测补丁状态.bat`（查看 DaVinci Resolve 路径、`Qt5Core.dll` 版本及补丁状态）

## 本地测试

```bash
python3 -m unittest discover -s tests -v
```
