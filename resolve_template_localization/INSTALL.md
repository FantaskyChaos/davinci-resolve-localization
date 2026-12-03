# DaVinci Resolve 内置模板中文化包安装说明

适用对象：DaVinci Resolve 21.0.4 / 21.0.40005 中文化模板包。

正式安装包文件命名为：

```text
Templates汉化版_【版本号】.drfx
```

例如 DaVinci Resolve 21.1.1：

```text
Templates汉化版_21.1.1.drfx
```

唯一的定制版使用：

```text
Templates汉化版_21.1.1_定制版.drfx
```

`.drfx` 本质上是 DaVinci Resolve 使用的模板压缩包，不要用普通解压软件先解压再随意改变目录结构。

## 推荐安装方式：用户级安装

这种方式不会改动 DaVinci Resolve 的应用文件，也不需要管理员权限，适合日常使用和测试。

### Windows

当前用户的 Fusion 模板目录是：

```text
C:\Users\<用户名>\AppData\Roaming\Blackmagic Design\DaVinci Resolve\Support\Fusion\Templates\
```

也可以在资源管理器地址栏直接输入：

```text
%APPDATA%\Blackmagic Design\DaVinci Resolve\Support\Fusion\Templates
```

### macOS

当前用户的 Fusion 模板目录是：

```text
/Users/<用户名>/Library/Application Support/Blackmagic Design/DaVinci Resolve/Fusion/Templates/
```

在 Finder 中选择“前往”→“前往文件夹…”，输入：

```text
~/Library/Application Support/Blackmagic Design/DaVinci Resolve/Fusion/Templates/
```

`Library` 默认隐藏，使用“前往文件夹”最方便。

### 安装步骤

1. 完全退出 DaVinci Resolve，包括后台仍在运行的 Resolve 进程。
2. 备份当前用户模板目录中已有的同名文件或文件夹。
3. 打开 Fusion 页面和 Effects Library。
4. 将 `Templates.drfx` 拖入 Fusion Effects Library 的模板区域，等待 Resolve 完成导入。
5. 重新启动 DaVinci Resolve。
6. 在 Edit 页面检查以下分类：

   - Titles
   - Transitions
   - Generators
   - Effects

7. 在 Fusion 页面检查对应的 Fusion 分类，例如 Backgrounds、Particles、Shaders、Styled Text、Motion Graphics 和 Tools。

如果拖拽导入没有反应，也可以把 `.drfx` 文件复制到上面的用户级 `Fusion/Templates/` 根目录，然后重启 Resolve。Resolve 会在启动时重新扫描模板。

## 手动安装已解包模板

只有在安装包明确要求手动复制 `.setting` 文件时才使用这种方式。目录结构必须保留：

### Windows

```text
%APPDATA%\Blackmagic Design\DaVinci Resolve\Support\Fusion\Templates\Edit\Titles\
%APPDATA%\Blackmagic Design\DaVinci Resolve\Support\Fusion\Templates\Edit\Transitions\
%APPDATA%\Blackmagic Design\DaVinci Resolve\Support\Fusion\Templates\Edit\Generators\
%APPDATA%\Blackmagic Design\DaVinci Resolve\Support\Fusion\Templates\Edit\Effects\
%APPDATA%\Blackmagic Design\DaVinci Resolve\Support\Fusion\Templates\Fusion\Tools\
%APPDATA%\Blackmagic Design\DaVinci Resolve\Support\Fusion\Templates\Fusion\Backgrounds\
```

### macOS

```text
~/Library/Application Support/Blackmagic Design/DaVinci Resolve/Fusion/Templates/Edit/Titles/
~/Library/Application Support/Blackmagic Design/DaVinci Resolve/Fusion/Templates/Edit/Transitions/
~/Library/Application Support/Blackmagic Design/DaVinci Resolve/Fusion/Templates/Edit/Generators/
~/Library/Application Support/Blackmagic Design/DaVinci Resolve/Fusion/Templates/Edit/Effects/
~/Library/Application Support/Blackmagic Design/DaVinci Resolve/Fusion/Templates/Fusion/Tools/
~/Library/Application Support/Blackmagic Design/DaVinci Resolve/Fusion/Templates/Fusion/Backgrounds/
```

`.setting` 文件必须放在正确的 `Edit/<分类>` 或 `Fusion/<分类>` 目录中。不要把 Edit 模板直接放在 `Templates/Edit/` 根目录，否则 Resolve 可能不会在正确的 Edit 分类中显示它。

缩略图应与对应的 `.setting` 文件放在同一目录，并保持文件名对应关系。例如：

```text
翻页丨Page Curl.setting
翻页丨Page Curl.small.png
翻页丨Page Curl.wide.png
```

## 官方内置模板包的位置

这些位置是 Resolve 安装目录里的官方原始包，不是推荐的日常安装目录。

### Windows

```text
C:\Program Files\Blackmagic Design\DaVinci Resolve\Fusion\Templates\Templates.drfx
```

如果 Resolve 安装在其他磁盘，只需替换前面的安装目录。

### macOS

```text
/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Resources/Fusion/Templates/Templates.drfx
```

在 Finder 中右键 DaVinci Resolve.app，选择“显示包内容”，然后进入：

```text
Contents/Resources/Fusion/Templates/
```

## 直接替换官方内置包（高级方式）

直接替换只适合已经完成用户级测试的版本。应用更新可能覆盖修改，macOS 还可能因为应用签名或系统密封卷限制而拒绝写入。

### Windows

1. 退出 DaVinci Resolve。
2. 复制官方文件，建立带日期的备份，例如：

   ```text
   Templates.drfx.original.21.0.4
   ```

3. 确认新包已经通过用户级安装测试。
4. 用管理员权限打开资源管理器或 PowerShell。
5. 将新的 `Templates.drfx` 复制到：

   ```text
   C:\Program Files\Blackmagic Design\DaVinci Resolve\Fusion\Templates\
   ```

6. 确认 Windows 提示时选择“继续”或输入管理员凭据。
7. 启动 Resolve，等待模板扫描完成。
8. 抽查 Titles、Transitions、Generators、Effects 和 Fusion 分类。

### macOS

1. 退出 DaVinci Resolve。
2. 先备份：

   ```text
   /Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Resources/Fusion/Templates/Templates.drfx
   ```

3. 将新包复制为同目录下的 `Templates.drfx`。
4. 如果 Finder 无法写入，使用管理员授权的终端命令完成复制。
5. 启动 Resolve，等待模板扫描完成。
6. 抽查主要分类并确认模板可以插入时间线、缩略图正常、Inspector 参数可调节。

修改 `.app` 内资源后，应用签名状态可能显示 `a sealed resource is missing or invalid`。这是修改应用资源产生的预期结果；如果系统位于 sealed read-only volume，管理员密码也可能无法覆盖写入，此时使用用户级安装方式。

## 验证安装是否成功

安装后至少检查：

1. `翻页丨Page Curl` 是否显示在 Transitions 中。
2. 缩略图是否正常显示。
3. 模板能否插入时间线。
4. Inspector 中属性名称是否显示中文。
5. 卷曲角度、滚动量、阴影柔化等参数是否仍然可以调节。
6. 不同持续时间、正向和反向转场是否正常。
7. 重启 Resolve 后模板是否仍然存在。
8. 原有外部 `.drfx` 模板是否仍能正常使用。

## 卸载中文化包

### 用户级安装

关闭 Resolve 后，删除用户模板目录中本次导入的中文模板文件或对应中文模板目录，然后重新启动 Resolve。

### 直接替换官方包

关闭 Resolve 后，将备份文件复制回官方路径：

```text
C:\Program Files\Blackmagic Design\DaVinci Resolve\Fusion\Templates\Templates.drfx
```

或：

```text
/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Resources/Fusion/Templates/Templates.drfx
```

恢复后重新启动 Resolve。若 Resolve 已经更新，优先使用安装程序的“修复”或重新安装来恢复官方资源。

## 常见问题

### 模板没有出现

确认 Resolve 已完全退出后重新启动，并检查模板是否放在正确的用户目录。`.setting` 文件必须位于正确的分类目录，不能只放在 `Templates/` 根目录。

### 模板显示但缩略图丢失

检查 `.png` 文件是否与 `.setting` 文件在同一目录，并检查文件名是否完全对应。

### 中文显示为方框

模板所指定的字体可能不包含中文。Windows 和 macOS 没有共同保证预装的中文字体；需要安装指定的 CJK 字体，或使用对应平台字体版本：Windows 使用 `Microsoft YaHei UI`，macOS 使用 `PingFang SC`。

### 更新 Resolve 后中文化消失

应用更新可能恢复官方 `Templates.drfx`。保留独立的中文 `.drfx`、原始包备份和版本记录，更新后重新执行用户级安装。
