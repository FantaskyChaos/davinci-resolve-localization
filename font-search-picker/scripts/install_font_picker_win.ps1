#Requires -Version 5.1
param(
    [ValidateSet("install", "uninstall", "status")]
    [string]$Action = "install",
    [string]$ResolveDir = "C:\Program Files\Blackmagic Design\DaVinci Resolve"
)

$ErrorActionPreference = "Stop"
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$PayloadDir = Join-Path (Split-Path -Parent $ScriptDir) "payload"
$PluginDll = Join-Path $ResolveDir "FontSearchPicker.dll"
$ProxyDll = Join-Path $ResolveDir "version.dll"

if (-not (Test-Path (Join-Path $ResolveDir "Resolve.exe"))) {
    Write-Error "未找到 Resolve.exe：$ResolveDir，请通过 -ResolveDir 指定达芬奇安装目录。"
    exit 1
}

if ($Action -eq "status") {
    Write-Host "达芬奇目录: $ResolveDir"
    Write-Host "插件 DLL:   $(if (Test-Path $PluginDll) { '已安装' } else { '未安装' })"
    Write-Host "代理 DLL:   $(if (Test-Path $ProxyDll) { '已存在' } else { '未安装' })"
    exit 0
}

if ($Action -eq "install") {
    Copy-Item (Join-Path $PayloadDir "FontSearchPicker.dll") $PluginDll -Force
    Copy-Item (Join-Path $PayloadDir "version.dll") $ProxyDll -Force
    Write-Host "✓ 安装完成！请重启 DaVinci Resolve 生效。"
    exit 0
}

if ($Action -eq "uninstall") {
    if (Test-Path $PluginDll) { Remove-Item $PluginDll -Force }
    $others = @("SplashCustomizer.dll", "ColorPageLocalizer.dll", "FairlightCompleteLocalizer.dll", "MainUiLocalizer.dll")
    $hasOther = $false
    foreach ($o in $others) {
        if (Test-Path (Join-Path $ResolveDir $o)) { $hasOther = $true; break }
    }
    if (-not $hasOther -and (Test-Path $ProxyDll)) {
        Remove-Item $ProxyDll -Force
    }
    Write-Host "✓ 已卸载字体快速搜索插件（保留其他已安装补丁）。请重启 DaVinci Resolve。"
    exit 0
}
