# DaVinci Resolve 启动图自定义补丁（macOS + Windows x64）

自由替换 DaVinci Resolve 启动加载画面与「关于」窗口的底图，完整保留官方原有的标题、版本号、实时加载进度文字、版权排版、圆角与外阴影。支持**随时开关**与**随时在软件内换图**，零修改官方主程序。

## 核心特性

- **原版分层排版完美保留**：仅替换底层背景图片区域，自动按原版比例居中裁切、套用原版圆角与外阴影；上层的 `DaVinci Resolve STUDIO` 标题、左下角实时加载进度和版权声明保持原汁原味。
- **软件内随时开关与换图**：在达芬奇顶部菜单栏 **「帮助 → 自定义启动图」**（英文界面为 `Help → Custom Splash Screen`）中随时操作：
  - **启用自定义启动图**：一键开关，关闭即恢复官方原图；
  - **更换启动图片…**：弹出系统原生选图窗口，任选 PNG / JPG / WebP / BMP，立即生效并自动弹出预览；
  - **左侧文字保护渐变**：默认开启，自动在左侧叠加原版同款柔和暗部渐变，保证白色标题和加载字清晰可读；
  - **立即预览当前启动图**：无需重启达芬奇即可弹窗预览实际效果；
  - **恢复官方默认启动图**：一键还原。
- **零修改官方主程序 & 多补丁共存**：
  - **macOS (macOS 11+ Universal `arm64` + `x86_64`)**：挂载至 `libBMDDavUI.dylib`，支持与调色 / Fairlight / 主界面汉化补丁无损共存，卸载时精准摘除自身、不伤其他补丁。
  - **Windows x64**：零修改 `Resolve.exe`，通过共享 `version.dll` 代理同时加载本补丁与其他已安装的汉化补丁。

## 配置文件位置

- **macOS**：`~/Library/Application Support/ResolveSplashCustomizer/config.json`
- **Windows**：`%APPDATA%\ResolveSplashCustomizer\config.json`

## macOS 本地构建与安装

```bash
python3 scripts/build_macos_release.py
sudo python3 scripts/install_splash_macos.py install --apply
```

常用命令行工具（无需打开达芬奇也可换图/开关）：

```bash
python3 scripts/install_splash_macos.py status
python3 scripts/install_splash_macos.py set-image ~/Pictures/my_splash.png
python3 scripts/install_splash_macos.py toggle --off
sudo python3 scripts/install_splash_macos.py rollback --apply
```
