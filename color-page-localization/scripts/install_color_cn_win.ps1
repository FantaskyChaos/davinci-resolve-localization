<#
.SYNOPSIS
    DaVinci Resolve 调色页面汉化补丁 - Windows x64 安装 / 卸载 / 检测工具
#>
[CmdletBinding()]
param(
    [ValidateSet("install", "uninstall", "status")]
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

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$RootDir = Split-Path -Parent $ScriptDir
$PayloadDir = Join-Path $RootDir "payload"

$SrcProxyDll = Join-Path $PayloadDir "version.dll"
$SrcLocalizerDll = Join-Path $PayloadDir "ColorPageLocalizer.dll"
$ProxyMarkerAscii = "ColorPageLocalization-VersionProxy-v1"
$ProxyExportMarker = "ColorPageVersionProxyMarker"
$LocalizerMarkerAscii = "ColorPageLocalization-Localizer-v1"
$LocalizerExportMarker = "ColorPageLocalizerMarker"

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

function Invoke-SelfElevate {
    if ($Elevated -or (Test-IsAdmin) -or $DryRun -or ($Action -eq "status")) {
        return $false
    }
    Write-Host "需要管理员权限写入 DaVinci Resolve 安装目录，正在请求 UAC 提权..." -ForegroundColor Yellow
    $scriptAbsPath = $MyInvocation.MyCommand.Path
    if (-not $scriptAbsPath) {
        $scriptAbsPath = Join-Path $ScriptDir "install_color_cn_win.ps1"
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
    # Legacy v1.0 proxy DLLs lack the v1 marker but reference ColorPageLocalizer.dll in UTF-16LE / ASCII.
    $bytes = [System.IO.File]::ReadAllBytes($DllPath)
    $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
    $utf16 = [System.Text.Encoding]::Unicode.GetString($bytes)
    if ($ascii.Contains("ColorPageLocalizer.dll") -or $utf16.Contains("ColorPageLocalizer.dll") -or
        $ascii.Contains("ColorPageLocalizerInit")) {
        return $true
    }
    $legacyManifest = Join-Path (Split-Path -Parent $DllPath) "ColorPageCN-install.json"
    return (Test-Path $legacyManifest)
}

function Test-IsOurLocalizerDll {
    param([string]$DllPath)
    if (Test-HasMarkers -DllPath $DllPath -ExportMarker $LocalizerExportMarker -AsciiMarker $LocalizerMarkerAscii) {
        return $true
    }
    if (-not (Test-Path $DllPath)) {
        return $false
    }
    # Legacy v1.0 localizer DLLs lack the v1 marker but contain these internal symbols/strings.
    $bytes = [System.IO.File]::ReadAllBytes($DllPath)
    $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
    return $ascii.Contains("UiColorCanvasView") -or
           $ascii.Contains("ColorContextFallbackTranslator") -or
           $ascii.Contains("color-page-localizer-status.txt") -or
           $ascii.Contains("ColorPageLocalizerInit")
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

function Remove-LegacyArtifacts {
    param([string]$TargetDir)
    foreach ($name in @("ColorPageCN-install.json", ".ColorPageLocalizer.dll.staging", ".version.dll.staging")) {
        $p = Join-Path $TargetDir $name
        if (Test-Path $p) {
            Remove-PatchFileForce -Path $p
        }
    }
}

function Get-ResolveEnvironmentInfo {
    param([string]$TargetDir)

    $resolveExe = Join-Path $TargetDir "Resolve.exe"
    $qtCoreDll = Join-Path $TargetDir "Qt5Core.dll"
    $resolveVer = if (Test-Path $resolveExe) { (Get-Item $resolveExe).VersionInfo.FileVersion } else { "未知" }
    $qtVer = if (Test-Path $qtCoreDll) { (Get-Item $qtCoreDll).VersionInfo.FileVersion } else { "未找到" }

    return [PSCustomObject]@{
        TargetDir    = $TargetDir
        ResolveExe   = $resolveExe
        ResolveVer   = $resolveVer
        QtCoreDll    = $qtCoreDll
        QtCoreVer    = $qtVer
        TargetProxy  = Join-Path $TargetDir "version.dll"
        TargetLocal  = Join-Path $TargetDir "ColorPageLocalizer.dll"
    }
}

function Show-Status {
    param($Info)
    $proxyExists = Test-Path $Info.TargetProxy
    $proxyIsOurs = if ($proxyExists) { Test-IsOurVersionProxy $Info.TargetProxy } else { $false }
    $localExists = Test-Path $Info.TargetLocal
    $localIsOurs = if ($localExists) { Test-IsOurLocalizerDll $Info.TargetLocal } else { $false }

    Write-Host "DaVinci Resolve 目录: $($Info.TargetDir)"
    Write-Host "Resolve.exe 版本    : $($Info.ResolveVer)"
    Write-Host "Qt5Core.dll 版本    : $($Info.QtCoreVer)"
    Write-Host "version.dll 状态    : $(if (-not $proxyExists) { '未安装' } elseif ($proxyIsOurs) { '已安装 (本汉化补丁)' } else { '存在第三方 version.dll (非本补丁)' })"
    Write-Host "ColorPageLocalizer  : $(if (-not $localExists) { '未安装' } elseif ($localIsOurs) { '已安装 (本汉化补丁)' } else { '存在第三方 ColorPageLocalizer.dll (非本补丁)' })"
}

function Test-ResolveRunning {
    $procs = Get-Process -Name "Resolve" -ErrorAction SilentlyContinue
    if ($procs) {
        throw "检测到 DaVinci Resolve 正在运行，请先完全关闭 DaVinci Resolve 后再执行此操作。"
    }
}

try {
    $null = Invoke-SelfElevate

    $targetDir = Find-ResolveDir -ExplicitDir $ResolveDir
    $info = Get-ResolveEnvironmentInfo -TargetDir $targetDir

    if ($Action -eq "status") {
        Show-Status -Info $info
        Wait-IfInteractive
        exit 0
    }

    if ($Action -eq "install") {
        if (-not (Test-Path $SrcProxyDll) -or -not (Test-Path $SrcLocalizerDll)) {
            throw "补丁文件缺失，请确认 payload 目录完整: $PayloadDir"
        }

        Write-Host "==================================================" -ForegroundColor Cyan
        Write-Host "  DaVinci Resolve 调色页面汉化补丁（Windows x64）" -ForegroundColor Cyan
        Write-Host "==================================================" -ForegroundColor Cyan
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
        if ((Test-Path $info.TargetLocal) -and (-not (Test-IsOurLocalizerDll $info.TargetLocal))) {
            throw "目标目录已存在非本补丁提供的 ColorPageLocalizer.dll ($($info.TargetLocal))，为避免冲突已中止安装。"
        }

        Test-ResolveRunning

        if ($DryRun) {
            Write-Host "[DryRun] 校验通过，将复制 version.dll 与 ColorPageLocalizer.dll 到: $targetDir" -ForegroundColor Green
            Wait-IfInteractive
            exit 0
        }

        if (-not (Test-IsAdmin)) {
            throw "当前进程仍未获得管理员权限，请右键脚本选择[以管理员身份运行]。"
        }

        Remove-LegacyArtifacts -TargetDir $targetDir
        if (Test-Path $info.TargetLocal) { Remove-PatchFileForce -Path $info.TargetLocal }
        if (Test-Path $info.TargetProxy) { Remove-PatchFileForce -Path $info.TargetProxy }

        Copy-Item -Path $SrcLocalizerDll -Destination $info.TargetLocal -Force
        Copy-Item -Path $SrcProxyDll -Destination $info.TargetProxy -Force

        Write-Host "安装成功！未修改任何达芬奇官方原文件。" -ForegroundColor Green
        Write-Host "请启动 DaVinci Resolve，切换为简体中文界面后进入调色页面检查右键菜单。" -ForegroundColor Green
        Wait-IfInteractive
        exit 0
    }

    if ($Action -eq "uninstall") {
        Write-Host "==================================================" -ForegroundColor Cyan
        Write-Host "  DaVinci Resolve 调色页面汉化补丁（卸载还原）" -ForegroundColor Cyan
        Write-Host "==================================================" -ForegroundColor Cyan
        Show-Status -Info $info
        Write-Host ""

        Test-ResolveRunning

        if (-not (Test-IsAdmin)) {
            throw "当前进程仍未获得管理员权限，请右键脚本选择[以管理员身份运行]。"
        }

        $removedAny = $false
        $fairlightStillInstalled = Test-Path (Join-Path $targetDir "FairlightCompleteLocalizer.dll")
        if (Test-Path $info.TargetProxy) {
            if ($fairlightStillInstalled) {
                Write-Host "提示: 检测到音效页面汉化补丁 (FairlightCompleteLocalizer.dll) 仍在，已保留共享代理 version.dll。" -ForegroundColor Cyan
            } elseif (Test-IsOurVersionProxy $info.TargetProxy) {
                if ($DryRun) {
                    Write-Host "[DryRun] 将移除本补丁 version.dll" -ForegroundColor Yellow
                } else {
                    Remove-PatchFileForce -Path $info.TargetProxy
                }
                $removedAny = $true
            } else {
                Write-Host "提示: 检测到第三方 version.dll，已跳过保留，未删除。" -ForegroundColor Yellow
            }
        }

        if (Test-Path $info.TargetLocal) {
            if (Test-IsOurLocalizerDll $info.TargetLocal) {
                if ($DryRun) {
                    Write-Host "[DryRun] 将移除本补丁 ColorPageLocalizer.dll" -ForegroundColor Yellow
                } else {
                    Remove-PatchFileForce -Path $info.TargetLocal
                }
                $removedAny = $true
            } else {
                Write-Host "提示: 检测到非本补丁的 ColorPageLocalizer.dll，已跳过保留，未删除。" -ForegroundColor Yellow
            }
        }

        if (-not $DryRun) {
            Remove-LegacyArtifacts -TargetDir $targetDir
        }

        if ($removedAny) {
            Write-Host "卸载完成！DaVinci Resolve 已还原为官方原版状态。" -ForegroundColor Green
        } else {
            Write-Host "未检测到本补丁文件，无需清理。" -ForegroundColor Gray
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
