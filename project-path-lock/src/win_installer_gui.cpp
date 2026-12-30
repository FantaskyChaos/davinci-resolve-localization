// Native, single-file Windows installer for ProjectPathLock.
// The build embeds both DLLs as RCDATA resources, so this executable does not
// need a companion script, console window, or external payload directory.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <objidl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <winreg.h>

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <string>
#include <vector>

#if defined(__has_include)
#  if __has_include("win_installer_version.h")
#    include "win_installer_version.h"
#  endif
#endif

#ifndef PPL_VERSION
#define PPL_VERSION L"1.0.0"
#endif

namespace {

constexpr wchar_t kWindowClass[] = L"ProjectPathLockInstallerWindow";
constexpr wchar_t kWindowTitle[] = L"脏鱼达芬奇项目路径锁 安装程序";
constexpr wchar_t kDefaultResolveDir[] = L"C:\\Program Files\\Blackmagic Design\\DaVinci Resolve";
constexpr wchar_t kPluginDir[] = L"FantaSkyChaosPlugins";
constexpr wchar_t kLegacyPluginDir[] = L"DirtyFishPlugins";
constexpr wchar_t kPluginName[] = L"ProjectPathLock.dll";
constexpr wchar_t kBridgeName[] = L"resolve_path_bridge.exe";
constexpr wchar_t kProxyName[] = L"hid.dll";
constexpr wchar_t kLegacyProxyName[] = L"version.dll";
constexpr wchar_t kResolveName[] = L"Resolve.exe";
constexpr int kResourcePlugin = 101;
constexpr int kResourceProxy = 102;
constexpr int kResourceAvatar = 103;
constexpr int kResourceBridge = 104;
constexpr int kResourceAppIcon = 100;
constexpr UINT_PTR kStatusTimer = 1;
constexpr int kBrowseControlId = 2002;
constexpr int kInstallControlId = 2003;
constexpr int kUninstallControlId = 2004;

constexpr const wchar_t *kOtherPatches[] = {
    L"FontSearchPicker.dll",
    L"SplashCustomizer.dll",
    L"ColorPageLocalizer.dll",
    L"FairlightCompleteLocalizer.dll",
    L"MainUiLocalizer.dll",
};

HWND g_window = nullptr;
HWND g_directoryEdit = nullptr;
HWND g_browseButton = nullptr;
HWND g_installButton = nullptr;
HWND g_uninstallButton = nullptr;
HFONT g_font = nullptr;
HBRUSH g_editBrush = nullptr;
HICON g_iconLarge = nullptr;
HICON g_iconSmall = nullptr;
UINT g_dpi = 96;
HWND g_hoverButton = nullptr;
Gdiplus::Bitmap *g_avatar = nullptr;
IStream *g_avatarStream = nullptr;
ULONG_PTR g_gdiplusToken = 0;

enum class StatusKind { Installed, Ready, Running, Missing };
StatusKind g_statusKind = StatusKind::Missing;
std::wstring g_statusMessage;

int scale(int value) {
    return MulDiv(value, static_cast<int>(g_dpi), 96);
}

float scaleFloat(float value) {
    return value * static_cast<float>(g_dpi) / 96.0f;
}

std::wstring joinPath(const std::wstring &dir, const wchar_t *name) {
    if (dir.empty()) return std::wstring(name);
    std::wstring result = dir;
    while (!result.empty() && (result.back() == L'\\' || result.back() == L'/')) result.pop_back();
    result += L'\\';
    result += name;
    return result;
}

bool fileExists(const std::wstring &path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

bool directoryExists(const std::wstring &path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring trimPath(std::wstring path) {
    while (!path.empty() && (path.back() == L' ' || path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    return path;
}

std::wstring readRegistryString(HKEY root, const wchar_t *subKey, const wchar_t *valueName) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subKey, 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) {
        if (RegOpenKeyExW(root, subKey, 0, KEY_READ | KEY_WOW64_32KEY, &key) != ERROR_SUCCESS) return {};
    }
    DWORD type = 0;
    DWORD bytes = 0;
    std::wstring value;
    if (RegQueryValueExW(key, valueName, nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ) && bytes >= sizeof(wchar_t)) {
        value.resize(bytes / sizeof(wchar_t));
        if (RegQueryValueExW(key, valueName, nullptr, &type,
                             reinterpret_cast<LPBYTE>(value.data()), &bytes) == ERROR_SUCCESS) {
            while (!value.empty() && value.back() == L'\0') value.pop_back();
            if (type == REG_EXPAND_SZ) {
                wchar_t expanded[32768] = {};
                const DWORD n = ExpandEnvironmentStringsW(value.c_str(), expanded, ARRAYSIZE(expanded));
                if (n > 0 && n < ARRAYSIZE(expanded)) value.assign(expanded, n - 1);
            }
        } else {
            value.clear();
        }
    }
    RegCloseKey(key);
    return trimPath(value);
}

std::wstring findResolveDirectory() {
    const wchar_t *keys[] = {
        L"SOFTWARE\\Blackmagic Design\\DaVinci Resolve",
        L"SOFTWARE\\Blackmagic Design\\DaVinci Resolve Studio",
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DaVinci Resolve",
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DaVinci Resolve Studio",
    };
    const wchar_t *values[] = {L"InstallPath", L"InstallDir", L"InstallLocation", L"Path"};
    for (const auto *key : keys) {
        for (const auto *value : values) {
            for (const HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
                const std::wstring candidate = readRegistryString(root, key, value);
                if (directoryExists(candidate) && fileExists(joinPath(candidate, kResolveName))) return candidate;
            }
        }
    }
    return kDefaultResolveDir;
}

bool resolveIsRunning() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, kResolveName) == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

bool resourceBytes(int id, std::vector<unsigned char> &bytes) {
    HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!resource) return false;
    HGLOBAL loaded = LoadResource(nullptr, resource);
    if (!loaded) return false;
    const DWORD size = SizeofResource(nullptr, resource);
    const void *data = LockResource(loaded);
    if (!data || size == 0) return false;
    const auto *begin = static_cast<const unsigned char *>(data);
    bytes.assign(begin, begin + size);
    return true;
}

bool readFileBytes(const std::wstring &path, std::vector<unsigned char> &bytes) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file, &length) || length.QuadPart < 0 || length.QuadPart > 0x7fffffff) {
        CloseHandle(file);
        return false;
    }
    bytes.resize(static_cast<std::size_t>(length.QuadPart));
    DWORD total = 0;
    while (total < bytes.size()) {
        DWORD count = 0;
        const DWORD request = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - total, 1024 * 1024));
        if (!ReadFile(file, bytes.data() + total, request, &count, nullptr) || count == 0) {
            CloseHandle(file);
            bytes.clear();
            return false;
        }
        total += count;
    }
    CloseHandle(file);
    return true;
}

bool writeBytesAtomically(const std::wstring &target, const std::vector<unsigned char> &bytes) {
    const std::wstring temporary = target + L".ppl-stage-" + std::to_wstring(GetCurrentProcessId());
    SetFileAttributesW(target.c_str(), FILE_ATTRIBUTE_NORMAL);
    SetFileAttributesW(temporary.c_str(), FILE_ATTRIBUTE_NORMAL);
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                    written == bytes.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(temporary.c_str());
        return false;
    }
    if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        return false;
    }
    return true;
}

bool removeIfPresent(const std::wstring &path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    }
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) return false;
    if (attrs & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(path.c_str(), attrs & ~FILE_ATTRIBUTE_READONLY);
    return DeleteFileW(path.c_str()) != FALSE;
}

bool hasDllInDirectory(const std::wstring &dirPath) {
    WIN32_FIND_DATAW entry{};
    const auto pattern = joinPath(dirPath, L"*.dll");
    HANDLE search = FindFirstFileW(pattern.c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND;
    }
    do {
        if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            FindClose(search);
            return true;
        }
    } while (FindNextFileW(search, &entry));
    const DWORD error = GetLastError();
    FindClose(search);
    return error != ERROR_NO_MORE_FILES;
}

bool hasOtherPatch(const std::wstring &dir) {
    for (const auto *name : kOtherPatches) {
        if (fileExists(joinPath(dir, name))) return true;
    }
    return hasDllInDirectory(joinPath(dir, kPluginDir)) ||
           hasDllInDirectory(joinPath(dir, kLegacyPluginDir));
}

bool validResolveDirectory(const std::wstring &dir) {
    return directoryExists(dir) && fileExists(joinPath(dir, kResolveName));
}

bool isOwnLegacyVersionProxy(const std::wstring &path) {
    std::vector<unsigned char> data;
    if (!readFileBytes(path, data) || data.empty()) return false;
    static constexpr const char *kMarkers[] = {
        "ResolveSharedVersionProxy",
        "ColorPageVersionProxyMarker",
    };
    for (const char *marker : kMarkers) {
        const std::size_t len = std::strlen(marker);
        auto it = std::search(data.begin(), data.end(),
                              reinterpret_cast<const unsigned char *>(marker),
                              reinterpret_cast<const unsigned char *>(marker) + len);
        if (it != data.end()) return true;
    }
    return false;
}

int installFiles(const std::wstring &dir) {
    if (!validResolveDirectory(dir)) return 2;
    if (resolveIsRunning()) return 3;
    std::vector<unsigned char> plugin;
    std::vector<unsigned char> proxy;
    std::vector<unsigned char> bridge;
    if (!resourceBytes(kResourcePlugin, plugin) || !resourceBytes(kResourceProxy, proxy) ||
        !resourceBytes(kResourceBridge, bridge)) return 4;
    const auto pluginDir = joinPath(dir, kPluginDir);
    if (!CreateDirectoryW(pluginDir.c_str(), nullptr) && !directoryExists(pluginDir)) return 5;
    const auto pluginPath = joinPath(pluginDir, kPluginName);
    const auto bridgePath = joinPath(pluginDir, kBridgeName);
    const std::wstring proxyPath = joinPath(dir, kProxyName);
    const bool hadPlugin = fileExists(pluginPath);
    std::vector<unsigned char> previousPlugin;
    if (hadPlugin && !readFileBytes(pluginPath, previousPlugin)) return 5;
    if (!writeBytesAtomically(pluginPath, plugin)) return 5;
    if (!writeBytesAtomically(bridgePath, bridge)) {
        if (hadPlugin) writeBytesAtomically(pluginPath, previousPlugin);
        else DeleteFileW(pluginPath.c_str());
        return 5;
    }
    if (!writeBytesAtomically(proxyPath, proxy)) {
        if (hadPlugin) writeBytesAtomically(pluginPath, previousPlugin);
        else DeleteFileW(pluginPath.c_str());
        DeleteFileW(bridgePath.c_str());
        return 6;
    }
    if (!removeIfPresent(joinPath(dir, kPluginName))) return 5;
    const auto legacyPluginDir = joinPath(dir, kLegacyPluginDir);
    if (!removeIfPresent(joinPath(legacyPluginDir, kPluginName))) return 5;
    if (directoryExists(legacyPluginDir) && !hasDllInDirectory(legacyPluginDir)) {
        RemoveDirectoryW(legacyPluginDir.c_str());
    }
    const std::wstring legacyProxyPath = joinPath(dir, kLegacyProxyName);
    if (fileExists(legacyProxyPath) && isOwnLegacyVersionProxy(legacyProxyPath)) {
        removeIfPresent(legacyProxyPath);
    }
    return 0;
}

int uninstallFiles(const std::wstring &dir) {
    if (!validResolveDirectory(dir)) return 2;
    if (resolveIsRunning()) return 3;
    const auto pluginDir = joinPath(dir, kPluginDir);
    const auto legacyPluginDir = joinPath(dir, kLegacyPluginDir);
    if (!removeIfPresent(joinPath(pluginDir, kPluginName)) ||
        !removeIfPresent(joinPath(pluginDir, kBridgeName)) ||
        !removeIfPresent(joinPath(legacyPluginDir, kPluginName)) ||
        !removeIfPresent(joinPath(legacyPluginDir, kBridgeName)) ||
        !removeIfPresent(joinPath(dir, kPluginName))) return 5;
    if (directoryExists(legacyPluginDir) && !hasDllInDirectory(legacyPluginDir)) {
        RemoveDirectoryW(legacyPluginDir.c_str());
    }
    if (!hasOtherPatch(dir)) {
        if (!removeIfPresent(joinPath(dir, kProxyName))) return 6;
        RemoveDirectoryW(pluginDir.c_str());
        const std::wstring legacyProxyPath = joinPath(dir, kLegacyProxyName);
        if (fileExists(legacyProxyPath) && isOwnLegacyVersionProxy(legacyProxyPath)) {
            removeIfPresent(legacyProxyPath);
        }
    }
    return 0;
}

std::wstring selectedDirectory() {
    wchar_t buffer[32768] = {};
    const int length = GetWindowTextW(g_directoryEdit, buffer, ARRAYSIZE(buffer));
    return trimPath(std::wstring(buffer, length > 0 ? length : 0));
}

void updateStatus() {
    if (!g_directoryEdit) return;
    const std::wstring dir = selectedDirectory();
    if (!validResolveDirectory(dir)) {
        g_statusKind = StatusKind::Missing;
        g_statusMessage = L"未找到 Resolve.exe，请选择达芬奇安装目录";
    } else if (resolveIsRunning()) {
        g_statusKind = StatusKind::Running;
        g_statusMessage = L"检测到 Resolve.exe 正在运行，请关闭后再操作";
    } else {
        const bool installed = fileExists(joinPath(joinPath(dir, kPluginDir), kPluginName)) ||
                               fileExists(joinPath(joinPath(dir, kLegacyPluginDir), kPluginName)) ||
                               fileExists(joinPath(dir, kPluginName));
        g_statusKind = installed ? StatusKind::Installed : StatusKind::Ready;
        g_statusMessage = installed ? L"已安装 · Resolve.exe 当前未运行" : L"目录有效 · 尚未安装";
    }
    if (g_window) InvalidateRect(g_window, nullptr, FALSE);
}

void showOperationError(int code, bool interactive) {
    if (!interactive) return;
    const wchar_t *message = L"操作失败，请检查安装目录和文件权限。";
    if (code == 2) message = L"未找到 Resolve.exe，请选择包含 Resolve.exe 的达芬奇安装目录。";
    else if (code == 3) message = L"检测到达芬奇正在运行。请先保存工程并关闭 DaVinci Resolve。";
    else if (code == 4) message = L"安装器资源不完整，请重新下载安装器。";
    MessageBoxW(g_window, message, kWindowTitle, MB_OK | MB_ICONERROR);
}

void browseForDirectory() {
    bool uninitialize = false;
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(initialized)) uninitialize = true;
    if (SUCCEEDED(initialized) || initialized == RPC_E_CHANGED_MODE) {
        IFileOpenDialog *dialog = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&dialog)))) {
            DWORD options = 0;
            if (SUCCEEDED(dialog->GetOptions(&options))) {
                dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
            }
            dialog->SetTitle(L"请选择包含 Resolve.exe 的达芬奇安装目录");
            if (SUCCEEDED(dialog->Show(g_window))) {
                IShellItem *item = nullptr;
                if (SUCCEEDED(dialog->GetResult(&item))) {
                    PWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                        SetWindowTextW(g_directoryEdit, path);
                        CoTaskMemFree(path);
                    }
                    item->Release();
                }
            }
            dialog->Release();
            if (uninitialize) CoUninitialize();
            updateStatus();
            return;
        }
    }
    if (uninitialize) CoUninitialize();

    BROWSEINFOW info{};
    info.hwndOwner = g_window;
    info.lpszTitle = L"请选择包含 Resolve.exe 的达芬奇安装目录";
    info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    PIDLIST_ABSOLUTE list = SHBrowseForFolderW(&info);
    if (!list) return;
    wchar_t path[MAX_PATH] = {};
    if (SHGetPathFromIDListW(list, path)) SetWindowTextW(g_directoryEdit, path);
    CoTaskMemFree(list);
    updateStatus();
}

void runInteractiveInstall(bool uninstall) {
    const std::wstring dir = selectedDirectory();
    const int code = uninstall ? uninstallFiles(dir) : installFiles(dir);
    if (code != 0) {
        showOperationError(code, true);
    } else {
        MessageBoxW(g_window,
                    uninstall ? L"脏鱼达芬奇项目路径锁已卸载。共享组件已按共存补丁情况处理。"
                              : L"脏鱼达芬奇项目路径锁已安装或更新。请重启 DaVinci Resolve，在「帮助 → 脏鱼_FantaSkyChaos 插件」中使用。",
                    kWindowTitle, MB_OK | MB_ICONINFORMATION);
    }
    updateStatus();
}

void setControlFont(HWND control) {
    if (control && g_font) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
}

void updateControlFont() {
    HFONT newFont = CreateFontW(-scale(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    if (!newFont) return;
    HFONT oldFont = g_font;
    g_font = newFont;
    setControlFont(g_directoryEdit);
    if (oldFont) DeleteObject(oldFont);
}

void loadAvatarResource() {
    HRSRC resource = FindResourceW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(kResourceAvatar), RT_RCDATA);
    if (!resource) return;
    HGLOBAL loaded = LoadResource(GetModuleHandleW(nullptr), resource);
    const DWORD size = SizeofResource(GetModuleHandleW(nullptr), resource);
    const void *source = loaded ? LockResource(loaded) : nullptr;
    if (!source || size == 0) return;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!memory) return;
    void *destination = GlobalLock(memory);
    if (!destination) {
        GlobalFree(memory);
        return;
    }
    memcpy(destination, source, size);
    GlobalUnlock(memory);
    if (FAILED(CreateStreamOnHGlobal(memory, TRUE, &g_avatarStream))) {
        GlobalFree(memory);
        return;
    }
    g_avatar = Gdiplus::Bitmap::FromStream(g_avatarStream, FALSE);
    if (g_avatar && g_avatar->GetLastStatus() != Gdiplus::Ok) {
        delete g_avatar;
        g_avatar = nullptr;
    }
}

void addRoundedRect(Gdiplus::GraphicsPath &path, const Gdiplus::RectF &rect, float radius) {
    const float diameter = std::min(radius * 2.0f, std::min(rect.Width, rect.Height));
    if (diameter <= 0.0f) {
        path.AddRectangle(rect);
        return;
    }
    path.AddArc(rect.X, rect.Y, diameter, diameter, 180.0f, 90.0f);
    path.AddArc(rect.GetRight() - diameter, rect.Y, diameter, diameter, 270.0f, 90.0f);
    path.AddArc(rect.GetRight() - diameter, rect.GetBottom() - diameter, diameter, diameter, 0.0f, 90.0f);
    path.AddArc(rect.X, rect.GetBottom() - diameter, diameter, diameter, 90.0f, 90.0f);
    path.CloseFigure();
}

void drawRounded(Gdiplus::Graphics &graphics, const Gdiplus::RectF &rect, float radius,
                 const Gdiplus::Color &fillColor, const Gdiplus::Color &borderColor,
                 float borderWidth = 1.0f) {
    Gdiplus::GraphicsPath path;
    addRoundedRect(path, rect, radius);
    Gdiplus::SolidBrush fill(fillColor);
    graphics.FillPath(&fill, &path);
    if (borderWidth > 0.0f) {
        Gdiplus::Pen border(borderColor, borderWidth);
        graphics.DrawPath(&border, &path);
    }
}

void drawText(Gdiplus::Graphics &graphics, const std::wstring &text, float x, float y,
              float width, float height, float size, const Gdiplus::Color &color,
              bool bold = false, Gdiplus::StringAlignment alignment = Gdiplus::StringAlignmentNear) {
    Gdiplus::FontFamily family(L"Microsoft YaHei UI");
    Gdiplus::Font font(&family, size, bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular,
                       Gdiplus::UnitPixel);
    Gdiplus::SolidBrush brush(color);
    Gdiplus::StringFormat format;
    format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    format.SetAlignment(alignment);
    format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    graphics.DrawString(text.c_str(), -1, &font, Gdiplus::RectF(x, y, width, height), &format, &brush);
}

Gdiplus::Color statusFill() {
    switch (g_statusKind) {
    case StatusKind::Installed: return Gdiplus::Color(255, 31, 38, 35);
    case StatusKind::Ready: return Gdiplus::Color(255, 30, 35, 43);
    case StatusKind::Running: return Gdiplus::Color(255, 42, 36, 27);
    case StatusKind::Missing: return Gdiplus::Color(255, 43, 31, 33);
    }
    return Gdiplus::Color(255, 43, 31, 33);
}

Gdiplus::Color statusBorder() {
    switch (g_statusKind) {
    case StatusKind::Installed: return Gdiplus::Color(255, 45, 70, 59);
    case StatusKind::Ready: return Gdiplus::Color(255, 49, 61, 82);
    case StatusKind::Running: return Gdiplus::Color(255, 82, 66, 40);
    case StatusKind::Missing: return Gdiplus::Color(255, 86, 50, 55);
    }
    return Gdiplus::Color(255, 86, 50, 55);
}

Gdiplus::Color statusDot() {
    switch (g_statusKind) {
    case StatusKind::Installed: return Gdiplus::Color(255, 62, 180, 137);
    case StatusKind::Ready: return Gdiplus::Color(255, 74, 144, 226);
    case StatusKind::Running: return Gdiplus::Color(255, 229, 169, 59);
    case StatusKind::Missing: return Gdiplus::Color(255, 224, 90, 71);
    }
    return Gdiplus::Color(255, 224, 90, 71);
}

Gdiplus::Color statusTextColor() {
    switch (g_statusKind) {
    case StatusKind::Installed: return Gdiplus::Color(255, 205, 236, 224);
    case StatusKind::Ready: return Gdiplus::Color(255, 210, 224, 244);
    case StatusKind::Running: return Gdiplus::Color(255, 244, 223, 184);
    case StatusKind::Missing: return Gdiplus::Color(255, 245, 204, 199);
    }
    return Gdiplus::Color(255, 245, 204, 199);
}

void drawMainWindow(HDC target, const RECT &client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    HDC memory = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, std::max(1, width), std::max(1, height));
    if (!memory || !bitmap) {
        if (bitmap) DeleteObject(bitmap);
        if (memory) DeleteDC(memory);
        Gdiplus::Graphics graphics(target);
        graphics.Clear(Gdiplus::Color(255, 24, 24, 28));
        return;
    }
    HGDIOBJ oldBitmap = SelectObject(memory, bitmap);
    {
        Gdiplus::Graphics graphics(memory);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        graphics.Clear(Gdiplus::Color(255, 24, 24, 28));

        const float margin = static_cast<float>(scale(22));
        const float avatarSize = static_cast<float>(scale(46));
        const float avatarX = margin;
        const float avatarY = static_cast<float>(scale(17));
        if (g_avatar) {
            Gdiplus::GraphicsPath clip;
            const Gdiplus::RectF avatarRect(avatarX, avatarY, avatarSize, avatarSize);
            addRoundedRect(clip, avatarRect, static_cast<float>(scale(10)));
            graphics.SetClip(&clip);
            graphics.DrawImage(g_avatar, avatarRect);
            graphics.ResetClip();
            Gdiplus::Pen avatarBorder(Gdiplus::Color(255, 60, 60, 72), static_cast<float>(scale(1)));
            graphics.DrawPath(&avatarBorder, &clip);
        }

        const float badgeWidth = static_cast<float>(scale(120));
        const float badgeHeight = static_cast<float>(scale(26));
        const float badgeX = static_cast<float>(width) - margin - badgeWidth;
        const float badgeY = static_cast<float>(scale(22));
        drawRounded(graphics, Gdiplus::RectF(badgeX, badgeY, badgeWidth, badgeHeight),
                    static_cast<float>(scale(13)), Gdiplus::Color(255, 37, 37, 45),
                    Gdiplus::Color(255, 58, 58, 70), static_cast<float>(scale(1)));
        drawText(graphics, std::wstring(L"v") + PPL_VERSION + L" · Win x64",
                 badgeX + static_cast<float>(scale(4)), badgeY, badgeWidth - static_cast<float>(scale(8)),
                 badgeHeight, scaleFloat(11.0f), Gdiplus::Color(255, 210, 210, 222), false,
                 Gdiplus::StringAlignmentCenter);

        const float textX = avatarX + avatarSize + static_cast<float>(scale(14));
        const float textWidth = badgeX - textX - static_cast<float>(scale(10));
        drawText(graphics, L"脏鱼达芬奇项目路径锁", textX, static_cast<float>(scale(15)), textWidth,
                 static_cast<float>(scale(30)), static_cast<float>(scale(19)),
                 Gdiplus::Color(255, 245, 245, 250), true);
        drawText(graphics, L"自动锁定项目目录 · 外置硬盘离线防拉垃圾 · 散落素材一键归位",
                 textX, static_cast<float>(scale(43)), textWidth + static_cast<float>(scale(24)), static_cast<float>(scale(22)),
                 scaleFloat(11.5f), Gdiplus::Color(255, 142, 142, 158));

        const float statusY = static_cast<float>(scale(82));
        const float statusHeight = static_cast<float>(scale(38));
        drawRounded(graphics, Gdiplus::RectF(margin, statusY, static_cast<float>(width) - margin * 2.0f,
                                              statusHeight), static_cast<float>(scale(8)),
                    statusFill(), statusBorder(), static_cast<float>(scale(1)));
        Gdiplus::SolidBrush dot(statusDot());
        const float dotSize = static_cast<float>(scale(8));
        graphics.FillEllipse(&dot, margin + static_cast<float>(scale(14)),
                             statusY + (statusHeight - dotSize) / 2.0f, dotSize, dotSize);
        drawText(graphics, g_statusMessage, margin + static_cast<float>(scale(33)), statusY,
                 static_cast<float>(width) - margin * 2.0f - static_cast<float>(scale(45)), statusHeight,
                 static_cast<float>(scale(12)), statusTextColor());

        const float cardY = static_cast<float>(scale(133));
        const float cardHeight = static_cast<float>(scale(88));
        drawRounded(graphics, Gdiplus::RectF(margin, cardY, static_cast<float>(width) - margin * 2.0f,
                                              cardHeight), static_cast<float>(scale(8)),
                    Gdiplus::Color(255, 33, 33, 39), Gdiplus::Color(255, 50, 50, 60),
                    static_cast<float>(scale(1)));
        drawText(graphics, L"DaVinci Resolve 安装目录", margin + static_cast<float>(scale(14)),
                 cardY + static_cast<float>(scale(7)), static_cast<float>(scale(300)),
                 static_cast<float>(scale(24)), static_cast<float>(scale(12)),
                 Gdiplus::Color(255, 190, 190, 202), true);

        const float editX = margin + static_cast<float>(scale(14));
        const float editY = cardY + static_cast<float>(scale(38));
        const float browseX = static_cast<float>(width) - margin - static_cast<float>(scale(80));
        const float editWidth = browseX - static_cast<float>(scale(10)) - editX;
        const float editHeight = static_cast<float>(scale(32));
        drawRounded(graphics, Gdiplus::RectF(editX - static_cast<float>(scale(2)), editY - static_cast<float>(scale(1)),
                                              editWidth + static_cast<float>(scale(4)), editHeight + static_cast<float>(scale(2))),
                    static_cast<float>(scale(5)), Gdiplus::Color(255, 22, 22, 26),
                    Gdiplus::Color(255, 58, 58, 70), static_cast<float>(scale(1)));

        const float buttonY = static_cast<float>(height - scale(88));
        const float buttonHeight = static_cast<float>(scale(40));
        const float buttonGap = static_cast<float>(scale(12));
        const float buttonWidth = static_cast<float>(width) - margin * 2.0f - buttonGap;
        const float installWidth = buttonWidth * 0.58f;
        const float uninstallWidth = buttonWidth - installWidth;
        const float dividerY = static_cast<float>(height - scale(34));
        Gdiplus::Pen divider(Gdiplus::Color(255, 40, 40, 48), static_cast<float>(scale(1)));
        graphics.DrawLine(&divider, margin, dividerY, static_cast<float>(width) - margin, dividerY);
        const float footerRightW = static_cast<float>(scale(130));
        const float footerLeftW = static_cast<float>(width) - margin * 2.0f - footerRightW - static_cast<float>(scale(8));
        drawText(graphics, L"独立插件 · 装入 FantaSkyChaosPlugins，与脏鱼汉化包互不冲突",
                 margin, static_cast<float>(height - scale(28)), footerLeftW,
                 static_cast<float>(scale(18)), scaleFloat(11.0f),
                 Gdiplus::Color(255, 118, 118, 134));
        drawText(graphics, L"单文件版 · 无需脚本", static_cast<float>(width) - margin - footerRightW,
                 static_cast<float>(height - scale(28)), footerRightW,
                 static_cast<float>(scale(18)), scaleFloat(11.0f),
                 Gdiplus::Color(255, 118, 118, 134), false, Gdiplus::StringAlignmentFar);
    }
    BitBlt(target, 0, 0, width, height, memory, 0, 0, SRCCOPY);
    SelectObject(memory, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(memory);
}

void drawButton(const DRAWITEMSTRUCT *item) {
    if (!item || !item->hwndItem) return;
    const bool primary = item->CtlID == kInstallControlId;
    const bool browse = item->CtlID == kBrowseControlId;
    const bool disabled = (item->itemState & ODS_DISABLED) != 0;
    const bool pressed = (item->itemState & ODS_SELECTED) != 0;
    const bool hovered = g_hoverButton == item->hwndItem;
    Gdiplus::Graphics graphics(item->hDC);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    // Paint parent surface behind rounded corners so no white system background bleeds through.
    graphics.Clear(browse ? Gdiplus::Color(255, 33, 33, 39) : Gdiplus::Color(255, 24, 24, 28));
    Gdiplus::Color fill(255, 38, 38, 46), edge(255, 60, 60, 72), foreground(255, 212, 212, 224);
    if (primary) {
        fill = disabled ? Gdiplus::Color(255, 80, 52, 49)
                        : pressed ? Gdiplus::Color(255, 200, 77, 60)
                                  : hovered ? Gdiplus::Color(255, 235, 107, 89)
                                            : Gdiplus::Color(255, 224, 90, 71);
        edge = fill;
        foreground = disabled ? Gdiplus::Color(255, 170, 154, 151) : Gdiplus::Color(255, 255, 255, 255);
    } else {
        fill = disabled ? Gdiplus::Color(255, 35, 35, 41)
                        : pressed ? Gdiplus::Color(255, 43, 43, 52)
                                  : hovered ? Gdiplus::Color(255, 48, 48, 58)
                                            : Gdiplus::Color(255, 38, 38, 46);
        edge = Gdiplus::Color(255, 60, 60, 72);
        if (disabled) foreground = Gdiplus::Color(255, 120, 120, 132);
    }
    const float width = static_cast<float>(item->rcItem.right - item->rcItem.left - 1);
    const float height = static_cast<float>(item->rcItem.bottom - item->rcItem.top - 1);
    drawRounded(graphics, Gdiplus::RectF(0.5f, 0.5f, width, height), static_cast<float>(scale(7)),
                fill, edge, static_cast<float>(scale(1)));
    const wchar_t *label = primary ? L"一键安装 / 更新" : (browse ? L"浏览…" : L"卸载还原");
    drawText(graphics, label, 0.0f, 0.0f, width, height, static_cast<float>(scale(primary ? 14 : 13)),
             foreground, primary || browse, Gdiplus::StringAlignmentCenter);
}

LRESULT CALLBACK buttonSubclassProc(HWND control, UINT message, WPARAM wParam, LPARAM lParam,
                                    UINT_PTR subclassId, DWORD_PTR referenceData) {
    (void)subclassId;
    (void)referenceData;
    if (message == WM_ERASEBKGND) {
        return 1;
    } else if (message == WM_MOUSEMOVE) {
        if (g_hoverButton != control) {
            g_hoverButton = control;
            InvalidateRect(control, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, control, 0};
        TrackMouseEvent(&tracking);
    } else if (message == WM_MOUSELEAVE) {
        if (g_hoverButton == control) {
            g_hoverButton = nullptr;
            InvalidateRect(control, nullptr, FALSE);
        }
    } else if (message == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    } else if (message == WM_NCDESTROY) {
        if (g_hoverButton == control) g_hoverButton = nullptr;
        RemoveWindowSubclass(control, buttonSubclassProc, 1);
    }
    return DefSubclassProc(control, message, wParam, lParam);
}

void setupButton(HWND button) {
    if (button) SetWindowSubclass(button, buttonSubclassProc, 1, 0);
}

void layoutControls(int width, int height) {
    const int margin = scale(22);
    const int cardY = scale(133);
    const int editX = margin + scale(14);
    const int editY = cardY + scale(38);
    const int browseX = width - margin - scale(80);
    const int editWidth = browseX - scale(10) - editX;
    const int editHeight = scale(32);
    const int buttonY = height - scale(88);
    const int buttonGap = scale(12);
    const int buttonWidth = width - margin * 2 - buttonGap;
    const int installWidth = static_cast<int>(buttonWidth * 0.58);
    const int editInnerH = scale(20);
    const int editInnerY = editY + std::max(0, (editHeight - editInnerH) / 2);
    if (g_directoryEdit) SetWindowPos(g_directoryEdit, nullptr, editX, editInnerY, std::max(scale(100), editWidth),
                                      editInnerH, SWP_NOZORDER);
    if (g_browseButton) SetWindowPos(g_browseButton, nullptr, browseX, editY, scale(80), editHeight, SWP_NOZORDER);
    if (g_installButton) SetWindowPos(g_installButton, nullptr, margin, buttonY, installWidth,
                                      scale(40), SWP_NOZORDER);
    if (g_uninstallButton) SetWindowPos(g_uninstallButton, nullptr, margin + installWidth + buttonGap,
                                        buttonY, buttonWidth - installWidth, scale(40), SWP_NOZORDER);
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE: {
        g_window = hwnd;
        using GetDpiForWindowFn = UINT(WINAPI *)(HWND);
        auto getDpi = reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
        if (getDpi) g_dpi = getDpi(hwnd);
        if (g_dpi == 0) g_dpi = 96;
        HINSTANCE instance = GetModuleHandleW(nullptr);
        g_iconLarge = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(kResourceAppIcon), IMAGE_ICON,
                                                     scale(32), scale(32),
                                                     LR_DEFAULTCOLOR));
        g_iconSmall = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(kResourceAppIcon), IMAGE_ICON,
                                                     scale(16), scale(16),
                                                     LR_DEFAULTCOLOR));
        if (g_iconLarge) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(g_iconLarge));
        if (g_iconSmall) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(g_iconSmall));
        const BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
        DwmSetWindowAttribute(hwnd, 19, &dark, sizeof(dark));

        g_editBrush = CreateSolidBrush(RGB(22, 22, 26));
        updateControlFont();
        g_directoryEdit = CreateWindowExW(0, L"EDIT", findResolveDirectory().c_str(),
                                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                          0, 0, 1, 1, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(2001)),
                                          instance, nullptr);
        g_browseButton = CreateWindowExW(0, L"BUTTON", L"浏览…", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                         0, 0, 1, 1, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kBrowseControlId)),
                                         instance, nullptr);
        g_installButton = CreateWindowExW(0, L"BUTTON", L"一键安装 / 更新", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                          0, 0, 1, 1, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kInstallControlId)),
                                          instance, nullptr);
        g_uninstallButton = CreateWindowExW(0, L"BUTTON", L"卸载还原", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                            0, 0, 1, 1, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kUninstallControlId)),
                                            instance, nullptr);
        setControlFont(g_directoryEdit);
        setupButton(g_browseButton);
        setupButton(g_installButton);
        setupButton(g_uninstallButton);
        SendMessageW(g_directoryEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                     MAKELONG(scale(8), scale(6)));
        loadAvatarResource();
        SetTimer(hwnd, kStatusTimer, 1000, nullptr);
        updateStatus();
        return 0;
    }
    case WM_SIZE:
        layoutControls(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(hwnd, &paint);
        RECT client{};
        GetClientRect(hwnd, &client);
        drawMainWindow(dc, client);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_CTLCOLOREDIT:
        SetTextColor(reinterpret_cast<HDC>(wParam), RGB(226, 226, 236));
        SetBkColor(reinterpret_cast<HDC>(wParam), RGB(22, 22, 26));
        return reinterpret_cast<LRESULT>(g_editBrush);
    case WM_DRAWITEM:
        drawButton(reinterpret_cast<const DRAWITEMSTRUCT *>(lParam));
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kBrowseControlId:
            browseForDirectory();
            return 0;
        case kInstallControlId:
            runInteractiveInstall(false);
            return 0;
        case kUninstallControlId:
            runInteractiveInstall(true);
            return 0;
        case 2001:
            if (HIWORD(wParam) == EN_CHANGE) updateStatus();
            return 0;
        default:
            break;
        }
        break;
    case WM_TIMER:
        if (wParam == kStatusTimer) updateStatus();
        return 0;
    case WM_DPICHANGED: {
        g_dpi = HIWORD(wParam);
        if (g_dpi == 0) g_dpi = 96;
        const RECT *suggested = reinterpret_cast<const RECT *>(lParam);
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        updateControlFont();
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    }
    case WM_DESTROY:
        KillTimer(hwnd, kStatusTimer);
        if (g_font) DeleteObject(g_font);
        if (g_editBrush) DeleteObject(g_editBrush);
        if (g_iconLarge) DestroyIcon(g_iconLarge);
        if (g_iconSmall) DestroyIcon(g_iconSmall);
        delete g_avatar;
        g_avatar = nullptr;
        if (g_avatarStream) g_avatarStream->Release();
        g_avatarStream = nullptr;
        PostQuitMessage(0);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        }
        break;
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

int runVerify(const wchar_t *operation, const wchar_t *directory) {
    if (!directory || !*directory) return 2;
    const std::wstring dir = trimPath(directory);
    const bool install = _wcsicmp(operation, L"--verify-install") == 0;
    const bool uninstall = _wcsicmp(operation, L"--verify-uninstall") == 0;
    if (!install && !uninstall) return 2;
    const int code = install ? installFiles(dir) : uninstallFiles(dir);
    if (code != 0) return code;
    const bool plugin = fileExists(joinPath(joinPath(dir, kPluginDir), kPluginName));
    const bool bridge = fileExists(joinPath(joinPath(dir, kPluginDir), kBridgeName));
    const bool legacy = fileExists(joinPath(dir, kPluginName));
    if (install && (!plugin || !bridge || legacy || !fileExists(joinPath(dir, kProxyName)))) return 7;
    if (uninstall && (plugin || bridge || legacy)) return 8;
    if (uninstall && !hasOtherPatch(dir) && fileExists(joinPath(dir, kProxyName))) return 9;
    return 0;
}

int runGui(HINSTANCE instance, int showCommand) {
    Gdiplus::GdiplusStartupInput gdiplusInput;
    if (Gdiplus::GdiplusStartup(&g_gdiplusToken, &gdiplusInput, nullptr) != Gdiplus::Ok) return 1;
    using GetDpiForSystemFn = UINT(WINAPI *)();
    auto getDpi = reinterpret_cast<GetDpiForSystemFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem"));
    if (getDpi) g_dpi = getDpi();
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    WNDCLASSEXW cls{sizeof(cls)};
    cls.hInstance = instance;
    cls.lpfnWndProc = windowProc;
    cls.lpszClassName = kWindowClass;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = nullptr;
    if (!RegisterClassExW(&cls)) {
        Gdiplus::GdiplusShutdown(g_gdiplusToken);
        return 1;
    }
    HWND window = CreateWindowExW(0, kWindowClass, kWindowTitle,
                                 WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                 0, 0, scale(592), scale(365),
                                 nullptr, nullptr, instance, nullptr);
    if (!window) {
        UnregisterClassW(kWindowClass, instance);
        Gdiplus::GdiplusShutdown(g_gdiplusToken);
        return 1;
    }
    RECT windowRect{};
    GetWindowRect(window, &windowRect);
    MONITORINFO monitor{sizeof(monitor)};
    const POINT primaryPoint{0, 0};
    if (GetMonitorInfoW(MonitorFromPoint(primaryPoint, MONITOR_DEFAULTTOPRIMARY), &monitor)) {
        const int x = monitor.rcWork.left + ((monitor.rcWork.right - monitor.rcWork.left) -
                      (windowRect.right - windowRect.left)) / 2;
        const int y = monitor.rcWork.top + ((monitor.rcWork.bottom - monitor.rcWork.top) -
                      (windowRect.bottom - windowRect.top)) / 2;
        SetWindowPos(window, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    ShowWindow(window, showCommand);
    UpdateWindow(window);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    const int exitCode = static_cast<int>(message.wParam);
    UnregisterClassW(kWindowClass, instance);
    Gdiplus::GdiplusShutdown(g_gdiplusToken);
    return exitCode;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int result = 0;
    if (argv && argc >= 3 &&
        (_wcsicmp(argv[1], L"--verify-install") == 0 || _wcsicmp(argv[1], L"--verify-uninstall") == 0)) {
        result = runVerify(argv[1], argv[2]);
    } else {
        result = runGui(instance, showCommand);
    }
    if (argv) LocalFree(argv);
    return result;
}
