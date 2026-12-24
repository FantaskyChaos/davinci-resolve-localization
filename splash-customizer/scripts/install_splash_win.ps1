param(
    [Parameter(Mandatory = $true)]
    [ValidateSet("install", "uninstall", "status")]
    [string]$Action,

    [string]$ResolveDir = ""
)

$ErrorActionPreference = "Stop"

function Find-ResolveDir {
    param([string]$Explicit)
    if ($Explicit -and (Test-Path (Join-Path $Explicit "Resolve.exe"))) {
        return $Explicit
    }
    $candidates = @(
        "C:\Program Files\Blackmagic Design\DaVinci Resolve",
        "D:\Program Files\Blackmagic Design\DaVinci Resolve"
    )
    foreach ($c in $candidates) {
        if (Test-Path (Join-Path $c "Resolve.exe")) {
            return $c
        }
    }
    throw "未找到 DaVinci Resolve 安装目录，请通过 -ResolveDir 手动指定包含 Resolve.exe 的目录。"
}

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$PayloadDir = Join-Path (Split-Path -Parent $ScriptDir) "payload"
$TargetDir = Find-ResolveDir -Explicit $ResolveDir

$DllTarget = Join-Path $TargetDir "SplashCustomizer.dll"
$ImgTarget = Join-Path $TargetDir "default_splash.png"
$ProxyTarget = Join-Path $TargetDir "version.dll"
$ConfigDir = Join-Path $env:APPDATA "ResolveSplashCustomizer"
$ConfigFile = Join-Path $ConfigDir "config.json"

if ($Action -eq "status") {
    Write-Host "DaVinci Resolve 目录: $TargetDir"
    Write-Host "SplashCustomizer.dll: $(Test-Path $DllTarget)"
    Write-Host "version.dll 代理:     $(Test-Path $ProxyTarget)"
    Write-Host "配置文件:             $ConfigFile (存在=$(Test-Path $ConfigFile))"
    exit 0
}

if ($Action -eq "install") {
    $running = Get-Process -Name "Resolve" -ErrorAction SilentlyContinue
    if ($running) {
        throw "检测到 DaVinci Resolve 正在运行，请先完全退出后再安装。"
    }
    Copy-Item -Force (Join-Path $PayloadDir "SplashCustomizer.dll") $DllTarget
    Copy-Item -Force (Join-Path $PayloadDir "version.dll") $ProxyTarget
    $defaultImgSrc = Join-Path $PayloadDir "default_splash.png"
    if (Test-Path $defaultImgSrc) {
        Copy-Item -Force $defaultImgSrc $ImgTarget
    }

    if (-not (Test-Path $ConfigDir)) {
        New-Item -ItemType Directory -Force -Path $ConfigDir | Out-Null
    }
    if (-not (Test-Path $ConfigFile)) {
        $cfg = @{
            enabled = $true
            imagePath = $ImgTarget
            leftGradient = $true
            gradientStrength = 0.85
        } | ConvertTo-Json -Depth 4
        Set-Content -Path $ConfigFile -Value $cfg -Encoding UTF8
    }

    Write-Host "安装成功！启动 DaVinci Resolve 后，可在顶部菜单「帮助 → 自定义启动图」中随时开关或更换图片。"
    exit 0
}

if ($Action -eq "uninstall") {
    $running = Get-Process -Name "Resolve" -ErrorAction SilentlyContinue
    if ($running) {
        throw "检测到 DaVinci Resolve 正在运行，请先完全退出后再卸载。"
    }
    if (Test-Path $DllTarget) { Remove-Item -Force $DllTarget }
    if (Test-Path $ImgTarget) { Remove-Item -Force $ImgTarget }

    # 仅在没有其他同类本地化补丁共存时移除共享 version.dll 代理
    $otherPlugins = @(
        "ColorPageLocalizer.dll",
        "FairlightCompleteLocalizer.dll",
        "MainUiLocalizer.dll"
    ) | Where-Object { Test-Path (Join-Path $TargetDir $_) }

    if ($otherPlugins.Count -eq 0 -and (Test-Path $ProxyTarget)) {
        Remove-Item -Force $ProxyTarget
    }

    Write-Host "卸载完成！（零修改官方 Resolve.exe，已安全保留其他共存补丁）"
    exit 0
}
