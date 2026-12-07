<#
.SYNOPSIS
    DaVinci Resolve 音效页面（Fairlight）汉化补丁 - Windows x64 安装 / 卸载 / 状态检查工具
#>
[CmdletBinding()]
param(
    [ValidateSet("install", "uninstall", "inspect", "status")]
    [string]$Action = "install",

    [string]$ResolveDir = "",

    [switch]$DryRun,

    [switch]$NoPause,

    [switch]$Elevated
)

$ErrorActionPreference = "Stop"
try {
    [Console]::OutputEncoding = [System.Text.Encoding]::UTF8
} catch {
    # Ignore if host does not expose a standard console output handle
}

if ($Action -eq "status") {
    $Action = "inspect"
}

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RootDir = Split-Path -Parent $ScriptDir
$PayloadDir = Join-Path $RootDir "payload"

$SrcProxyDll = Join-Path $PayloadDir "version.dll"
$SrcLocalizerDll = Join-Path $PayloadDir "FairlightCompleteLocalizer.dll"
$ProxyMarkerAscii = "ColorPageLocalization-VersionProxy-v1"
$ProxyExportMarker = "ColorPageVersionProxyMarker"
$LocalizerMarkerAscii = "FairlightCompleteLocalization-Localizer-v2"
$LocalizerExportMarker = "FairlightCompleteLocalizerMarker"

function Wait-IfInteractive {
    if (-not $NoPause) {
        Write-Host ""
        Read-Host "按回车键退出"
    }
}

function Test-IsAdmin {
    $currentPrincipal = New-Object Security.Principal.WindowsPrincipal(
        [Security.Principal.WindowsIdentity]::GetCurrent()
    )
    return $currentPrincipal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Test-DirWritable {
    param([string]$DirPath)
    try {
        $probe = Join-Path $DirPath (".fairlight_cn_write_test_" + [Guid]::NewGuid().ToString("N"))
        [System.IO.File]::WriteAllBytes($probe, [byte[]]@(0))
        Remove-Item -LiteralPath $probe -Force
        return $true
    } catch {
        return $false
    }
}

function Invoke-SelfElevate {
    param([string]$TargetDir)
    if ($Elevated -or (Test-IsAdmin) -or $DryRun -or ($Action -eq "inspect")) {
        return $false
    }
    if ($TargetDir -and (Test-DirWritable -DirPath $TargetDir)) {
        return $false
    }
    Write-Host "需要管理员权限写入 DaVinci Resolve 安装目录，正在请求 UAC 提权..." -ForegroundColor Yellow
    $scriptAbsPath = $MyInvocation.MyCommand.Path
    if (-not $scriptAbsPath) {
        $scriptAbsPath = Join-Path $ScriptDir "install_fairlight_cn_win.ps1"
    }
    $argParts = @(
        "-NoLogo",
        "-NoProfile",
        "-ExecutionPolicy", "Bypass",
        "-File", "`"$($scriptAbsPath.Replace('"', '\"'))`"",
        "-Action", $Action,
        "-Elevated"
    )
    if ($ResolveDir) {
        $argParts += @("-ResolveDir", "`"$($ResolveDir.Replace('"', '\"'))`"")
    }
    if ($NoPause) {
        $argParts += "-NoPause"
    }
    $argString = $argParts -join " "
    try {
        $proc = Start-Process -FilePath "powershell.exe" -ArgumentList $argString -WorkingDirectory $RootDir -Verb RunAs -Wait -PassThru
        if ($proc.ExitCode -ne 0) {
            Write-Host ""
            Write-Host "管理员窗口执行未完成（退出码: $($proc.ExitCode)）。" -ForegroundColor Red
            Wait-IfInteractive
        }
        exit $proc.ExitCode
    } catch {
        Write-Host "错误: 未能获取管理员权限（$($_.Exception.Message)），请右键脚本选择[以管理员身份运行]。" -ForegroundColor Red
        Wait-IfInteractive
        exit 1
    }
    return $true
}

function Find-ResolveDir {
    param([string]$ExplicitDir)

    if ($ExplicitDir) {
        $resolved = [System.IO.Path]::GetFullPath($ExplicitDir)
        if (-not (Test-Path (Join-Path $resolved "Resolve.exe"))) {
            throw "指定目录中未找到 Resolve.exe: $resolved"
        }
        return $resolved
    }

    $candidates = New-Object System.Collections.Generic.List[string]
    if ($env:ProgramFiles) {
        $candidates.Add((Join-Path $env:ProgramFiles "Blackmagic Design\DaVinci Resolve"))
    }
    $candidates.Add("C:\Program Files\Blackmagic Design\DaVinci Resolve")
    if (${env:ProgramFiles(x86)}) {
        $candidates.Add((Join-Path ${env:ProgramFiles(x86)} "Blackmagic Design\DaVinci Resolve"))
    }

    $regPaths = @(
        "HKLM:\SOFTWARE\Blackmagic Design\DaVinci Resolve",
        "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*"
    )
    foreach ($rp in $regPaths) {
        try {
            $items = Get-ItemProperty -Path $rp -ErrorAction SilentlyContinue
            foreach ($item in $items) {
                if ($item.DisplayName -and $item.DisplayName -notmatch "DaVinci Resolve") {
                    continue
                }
                foreach ($propName in @("InstallLocation", "InstallPath", "Path")) {
                    $val = $item.$propName
                    if ($val -and (Test-Path $val)) {
                        $candidates.Add($val.TrimEnd('\'))
                    }
                }
            }
        } catch {
            # Ignore inaccessible registry keys
        }
    }

    foreach ($dir in ($candidates | Select-Object -Unique)) {
        if ($dir -and (Test-Path (Join-Path $dir "Resolve.exe"))) {
            return $dir
        }
    }

    throw "未能自动定位 DaVinci Resolve 安装目录，请通过 -ResolveDir 参数手动指定。"
}

function Test-HasMarkers {
    param(
        [string]$DllPath,
        [string]$ExportMarker,
        [string]$AsciiMarker
    )
    if (-not (Test-Path $DllPath)) {
        return $false
    }
    $bytes = [System.IO.File]::ReadAllBytes($DllPath)
    $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
    return $ascii.Contains($AsciiMarker) -and $ascii.Contains($ExportMarker)
}

function Test-IsOurVersionProxy {
    param([string]$DllPath)
    if (Test-HasMarkers -DllPath $DllPath -ExportMarker $ProxyExportMarker -AsciiMarker $ProxyMarkerAscii) {
        return $true
    }
    if (-not (Test-Path $DllPath)) {
        return $false
    }
    $bytes = [System.IO.File]::ReadAllBytes($DllPath)
    $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
    $utf16 = [System.Text.Encoding]::Unicode.GetString($bytes)
    if ($ascii.Contains("ColorPageLocalizer.dll") -or $utf16.Contains("ColorPageLocalizer.dll") -or
        $ascii.Contains("ColorPageLocalizerInit") -or
        $ascii.Contains("FairlightCompleteLocalizer.dll") -or $utf16.Contains("FairlightCompleteLocalizer.dll") -or
        $ascii.Contains("FairlightCompleteLocalizerInit")) {
        return $true
    }
    return $false
}

function Test-IsSharedVersionProxy {
    param([string]$DllPath)
    if (-not (Test-Path $DllPath)) {
        return $false
    }
    $bytes = [System.IO.File]::ReadAllBytes($DllPath)
    $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
    return $ascii.Contains("ColorPageLocalizerInit") -and $ascii.Contains("FairlightCompleteLocalizerInit")
}

function Test-IsOurFairlightDll {
    param([string]$DllPath)
    if (Test-HasMarkers -DllPath $DllPath -ExportMarker $LocalizerExportMarker -AsciiMarker $LocalizerMarkerAscii) {
        return $true
    }
    if (-not (Test-Path $DllPath)) {
        return $false
    }
    $bytes = [System.IO.File]::ReadAllBytes($DllPath)
    $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
    return $ascii.Contains("FairlightCompleteLocalizerInit")
}

function Remove-PatchFileForce {
    param([string]$Path)
    if (Test-Path $Path) {
        try {
            $item = Get-Item -LiteralPath $Path -Force
            if ($item.Attributes -band [IO.FileAttributes]::ReadOnly) {
                $item.Attributes = $item.Attributes -band (-bnot [IO.FileAttributes]::ReadOnly)
            }
        } catch {
            # Best-effort attribute cleanup
        }
        Remove-Item -LiteralPath $Path -Force
    }
}

function Get-ResolveEnvironmentInfo {
    param([string]$TargetDir)

    $resolveExe = Join-Path $TargetDir "Resolve.exe"
    $qtCoreDll = Join-Path $TargetDir "Qt5Core.dll"
    $resolveVer = if (Test-Path $resolveExe) { (Get-Item $resolveExe).VersionInfo.FileVersion } else { "未知" }
    $qtVer = if (Test-Path $qtCoreDll) { (Get-Item $qtCoreDll).VersionInfo.FileVersion } else { "未找到" }

    return [PSCustomObject]@{
        TargetDir      = $TargetDir
        ResolveExe     = $resolveExe
        ResolveVer     = $resolveVer
        QtCoreDll      = $qtCoreDll
        QtCoreVer      = $qtVer
        TargetProxy    = Join-Path $TargetDir "version.dll"
        TargetFairlight = Join-Path $TargetDir "FairlightCompleteLocalizer.dll"
        TargetColor    = Join-Path $TargetDir "ColorPageLocalizer.dll"
    }
}

function Show-Status {
    param($Info)
    $proxyExists = Test-Path $Info.TargetProxy
    $proxyIsOurs = if ($proxyExists) { Test-IsOurVersionProxy $Info.TargetProxy } else { $false }
    $proxyIsShared = if ($proxyExists) { Test-IsSharedVersionProxy $Info.TargetProxy } else { $false }
    $flExists = Test-Path $Info.TargetFairlight
    $flIsOurs = if ($flExists) { Test-IsOurFairlightDll $Info.TargetFairlight } else { $false }
    $colorExists = Test-Path $Info.TargetColor

    $proxyDesc = if (-not $proxyExists) {
        "未安装"
    } elseif ($proxyIsShared) {
        "已安装 (共享代理: 支持调色 + 音效共存)"
    } elseif ($proxyIsOurs) {
        "已安装 (旧版单补丁代理，安装音效汉化时将自动升级为共享代理)"
    } else {
        "存在第三方 version.dll (非本补丁)"
    }

    $flDesc = if (-not $flExists) {
        "未安装"
    } elseif ($flIsOurs) {
        "已安装 (本汉化补丁)"
    } else {
        "存在第三方 FairlightCompleteLocalizer.dll (非本补丁)"
    }

    Write-Host "DaVinci Resolve 目录      : $($Info.TargetDir)"
    Write-Host "Resolve.exe 版本          : $($Info.ResolveVer)"
    Write-Host "Qt5Core.dll 版本          : $($Info.QtCoreVer)"
    Write-Host "version.dll 状态          : $proxyDesc"
    Write-Host "FairlightCompleteLocalizer: $flDesc"
    Write-Host "ColorPageLocalizer (共存) : $(if ($colorExists) { '已安装 (将保持共存)' } else { '未安装' })"
}

function Test-ResolveRunning {
    $procs = Get-Process -Name "Resolve" -ErrorAction SilentlyContinue
    if ($procs) {
        throw "检测到 DaVinci Resolve 正在运行，请先完全关闭 DaVinci Resolve 后再执行此操作。"
    }
}

try {
    $targetDir = Find-ResolveDir -ExplicitDir $ResolveDir
    $null = Invoke-SelfElevate -TargetDir $targetDir
    $info = Get-ResolveEnvironmentInfo -TargetDir $targetDir

    if ($Action -eq "inspect") {
        Show-Status -Info $info
        Wait-IfInteractive
        exit 0
    }

    if ($Action -eq "install") {
        if (-not (Test-Path $SrcProxyDll) -or -not (Test-Path $SrcLocalizerDll)) {
            throw "补丁文件缺失，请确认 payload 目录完整: $PayloadDir"
        }

        Write-Host "==========================================================" -ForegroundColor Cyan
        Write-Host "  DaVinci Resolve 音效页面（Fairlight）汉化补丁（Windows x64）" -ForegroundColor Cyan
        Write-Host "==========================================================" -ForegroundColor Cyan
        Show-Status -Info $info
        Write-Host ""

        if ($info.QtCoreVer -eq "未找到") {
            throw "未在目标目录找到 Qt5Core.dll，无法确认兼容性: $targetDir"
        }
        if ($info.QtCoreVer -notmatch "^5\.15\.") {
            Write-Host "警告: 当前达芬奇 Qt5Core.dll 版本为 $($info.QtCoreVer)，本补丁按 Qt 5.15.2 编译，若启动异常请执行卸载脚本还原。" -ForegroundColor Yellow
        }

        if ((Test-Path $info.TargetProxy) -and (-not (Test-IsOurVersionProxy $info.TargetProxy))) {
            throw "目标目录已存在非本补丁提供的 version.dll ($($info.TargetProxy))，为避免冲突已中止安装。"
        }
        if ((Test-Path $info.TargetFairlight) -and (-not (Test-IsOurFairlightDll $info.TargetFairlight))) {
            throw "目标目录已存在非本补丁提供的 FairlightCompleteLocalizer.dll ($($info.TargetFairlight))，为避免冲突已中止安装。"
        }

        Test-ResolveRunning

        if ($DryRun) {
            Write-Host "[DryRun] 校验通过，将复制共享 version.dll 与 FairlightCompleteLocalizer.dll 到: $targetDir" -ForegroundColor Green
            Wait-IfInteractive
            exit 0
        }

        if (-not (Test-DirWritable -DirPath $targetDir)) {
            throw "当前进程仍无权写入目标目录，请右键脚本选择[以管理员身份运行]。"
        }

        if (Test-Path $info.TargetFairlight) { Remove-PatchFileForce -Path $info.TargetFairlight }
        if (Test-Path $info.TargetProxy) { Remove-PatchFileForce -Path $info.TargetProxy }

        Copy-Item -Path $SrcLocalizerDll -Destination $info.TargetFairlight -Force
        Copy-Item -Path $SrcProxyDll -Destination $info.TargetProxy -Force

        Write-Host "安装成功！未修改任何达芬奇官方原文件。" -ForegroundColor Green
        if (Test-Path $info.TargetColor) {
            Write-Host "已自动启用共享 version.dll，与现有调色页面汉化补丁 (ColorPageLocalizer.dll) 完全共存。" -ForegroundColor Green
        }
        Write-Host "请启动 DaVinci Resolve，进入 Fairlight（音效）页面检查效果库、混音器菜单/槽位与内置插件界面。" -ForegroundColor Green
        Wait-IfInteractive
        exit 0
    }

    if ($Action -eq "uninstall") {
        Write-Host "==========================================================" -ForegroundColor Cyan
        Write-Host "  DaVinci Resolve 音效页面（Fairlight）汉化补丁（卸载还原）" -ForegroundColor Cyan
        Write-Host "==========================================================" -ForegroundColor Cyan
        Show-Status -Info $info
        Write-Host ""

        Test-ResolveRunning

        if (-not $DryRun -and (-not (Test-DirWritable -DirPath $targetDir))) {
            throw "当前进程仍无权写入目标目录，请右键脚本选择[以管理员身份运行]。"
        }

        $removedAny = $false

        if (Test-Path $info.TargetFairlight) {
            if (Test-IsOurFairlightDll $info.TargetFairlight) {
                if ($DryRun) {
                    Write-Host "[DryRun] 将移除本补丁 FairlightCompleteLocalizer.dll" -ForegroundColor Yellow
                } else {
                    Remove-PatchFileForce -Path $info.TargetFairlight
                }
                $removedAny = $true
            } else {
                Write-Host "提示: 检测到非本补丁的 FairlightCompleteLocalizer.dll，已跳过保留，未删除。" -ForegroundColor Yellow
            }
        }

        $colorStillInstalled = Test-Path $info.TargetColor
        if (Test-Path $info.TargetProxy) {
            if ($colorStillInstalled) {
                Write-Host "提示: 检测到调色页面汉化补丁 (ColorPageLocalizer.dll) 仍在，已保留共享代理 version.dll。" -ForegroundColor Cyan
            } elseif (Test-IsOurVersionProxy $info.TargetProxy) {
                if ($DryRun) {
                    Write-Host "[DryRun] 未检测到其他共存补丁，将移除本补丁 version.dll" -ForegroundColor Yellow
                } else {
                    Remove-PatchFileForce -Path $info.TargetProxy
                }
                $removedAny = $true
            } else {
                Write-Host "提示: 检测到第三方 version.dll，已跳过保留，未删除。" -ForegroundColor Yellow
            }
        }

        if ($removedAny) {
            Write-Host "卸载完成！音效页面汉化已安全移除。" -ForegroundColor Green
        } else {
            Write-Host "未检测到音效汉化补丁文件，无需清理。" -ForegroundColor Gray
        }
        Wait-IfInteractive
        exit 0
    }
} catch {
    Write-Host ""
    Write-Host "操作失败: $($_.Exception.Message)" -ForegroundColor Red
    Wait-IfInteractive
    exit 1
}
