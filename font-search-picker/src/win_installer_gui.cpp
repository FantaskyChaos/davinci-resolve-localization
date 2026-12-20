// Native, single-file Windows installer for FontSearchPicker.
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

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <winreg.h>

#include <algorithm>
#include <cwchar>
#include <initializer_list>
#include <string>
#include <vector>

#if defined(__has_include)
#  if __has_include("win_installer_version.h")
#    include "win_installer_version.h"
#  endif
#endif

#ifndef FONT_PICKER_VERSION
#define FONT_PICKER_VERSION L"1.1.9"
#endif

namespace {

constexpr wchar_t kWindowClass[] = L"FontSearchPickerInstallerWindow";
constexpr wchar_t kWindowTitle[] = L"脏鱼达芬奇字体选择器";
constexpr wchar_t kDefaultResolveDir[] = L"C:\\Program Files\\Blackmagic Design\\DaVinci Resolve";
constexpr wchar_t kPluginDir[] = L"DirtyFishPlugins";
constexpr wchar_t kPluginName[] = L"FontSearchPicker.dll";
constexpr wchar_t kProxyName[] = L"version.dll";
constexpr wchar_t kResolveName[] = L"Resolve.exe";
constexpr int kResourcePlugin = 101;
constexpr int kResourceProxy = 102;
constexpr UINT_PTR kStatusTimer = 1;

constexpr const wchar_t *kOtherPatches[] = {
    L"SplashCustomizer.dll",
    L"ColorPageLocalizer.dll",
    L"FairlightCompleteLocalizer.dll",
    L"MainUiLocalizer.dll",
};

HWND g_window = nullptr;
HWND g_directoryEdit = nullptr;
HWND g_statusLabel = nullptr;
HWND g_browseButton = nullptr;
HWND g_installButton = nullptr;
HWND g_uninstallButton = nullptr;
HFONT g_font = nullptr;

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
    const std::wstring temporary = target + L".fontpicker-stage-" + std::to_wstring(GetCurrentProcessId());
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

bool hasOtherPatch(const std::wstring &dir) {
    for (const auto *name : kOtherPatches) {
        if (fileExists(joinPath(dir, name))) return true;
    }
    WIN32_FIND_DATAW entry{};
    const auto pattern = joinPath(joinPath(dir, kPluginDir), L"*.dll");
    HANDLE search = FindFirstFileW(pattern.c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND;
    }
    // Keep the proxy if enumeration fails before we can confirm the slot is empty.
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

bool validResolveDirectory(const std::wstring &dir) {
    return directoryExists(dir) && fileExists(joinPath(dir, kResolveName));
}

int installFiles(const std::wstring &dir) {
    if (!validResolveDirectory(dir)) return 2;
    if (resolveIsRunning()) return 3;
    std::vector<unsigned char> plugin;
    std::vector<unsigned char> proxy;
    if (!resourceBytes(kResourcePlugin, plugin) || !resourceBytes(kResourceProxy, proxy)) return 4;
    const auto pluginDir = joinPath(dir, kPluginDir);
    if (!CreateDirectoryW(pluginDir.c_str(), nullptr) && !directoryExists(pluginDir)) return 5;
    const auto pluginPath = joinPath(pluginDir, kPluginName);
    const std::wstring proxyPath = joinPath(dir, kProxyName);
    const bool hadPlugin = fileExists(pluginPath);
    std::vector<unsigned char> previousPlugin;
    if (hadPlugin && !readFileBytes(pluginPath, previousPlugin)) return 5;
    if (!writeBytesAtomically(pluginPath, plugin)) return 5;
    if (!writeBytesAtomically(proxyPath, proxy)) {
        if (hadPlugin) writeBytesAtomically(pluginPath, previousPlugin);
        else DeleteFileW(pluginPath.c_str());
        return 6;
    }
    if (!removeIfPresent(joinPath(dir, kPluginName))) return 5;
    return 0;
}

int uninstallFiles(const std::wstring &dir) {
    if (!validResolveDirectory(dir)) return 2;
    if (resolveIsRunning()) return 3;
    const auto pluginDir = joinPath(dir, kPluginDir);
    if (!removeIfPresent(joinPath(pluginDir, kPluginName)) ||
        !removeIfPresent(joinPath(dir, kPluginName))) return 5;
    if (!hasOtherPatch(dir)) {
        if (!removeIfPresent(joinPath(dir, kProxyName))) return 6;
        RemoveDirectoryW(pluginDir.c_str());
    }
    return 0;
}

std::wstring selectedDirectory() {
    wchar_t buffer[32768] = {};
    const int length = GetWindowTextW(g_directoryEdit, buffer, ARRAYSIZE(buffer));
    return trimPath(std::wstring(buffer, length > 0 ? length : 0));
}

void setStatus(const std::wstring &text) {
    if (g_statusLabel) SetWindowTextW(g_statusLabel, text.c_str());
}

std::wstring statusText(const std::wstring &dir) {
    if (!validResolveDirectory(dir)) {
        return L"状态：未找到 Resolve.exe，请选择达芬奇安装目录。";
    }
    const bool installed = fileExists(joinPath(joinPath(dir, kPluginDir), kPluginName)) ||
                           fileExists(joinPath(dir, kPluginName));
    const bool proxy = fileExists(joinPath(dir, kProxyName));
    std::wstring status = installed ? L"状态：已安装" : L"状态：未安装";
    status += proxy ? L"，共享组件已存在" : L"，共享组件未安装";
    status += resolveIsRunning() ? L"。检测到 Resolve.exe 正在运行。" : L"。Resolve.exe 当前未运行。";
    return status;
}

void updateStatus() {
    if (g_directoryEdit) setStatus(statusText(selectedDirectory()));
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
                    uninstall ? L"脏鱼达芬奇字体选择器已卸载。共享组件已按共存补丁情况处理。"
                              : L"脏鱼达芬奇字体选择器已安装或更新。请重启 DaVinci Resolve 后使用。",
                    kWindowTitle, MB_OK | MB_ICONINFORMATION);
    }
    updateStatus();
}

void setControlFont(HWND control) {
    if (control && g_font) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
}

void layoutControls(int width, int height) {
    const int margin = 18;
    const int editY = 68;
    const int buttonY = std::max(125, height - 62);
    if (g_directoryEdit) SetWindowPos(g_directoryEdit, nullptr, margin, editY, std::max(120, width - 132), 28, SWP_NOZORDER);
    if (g_browseButton) SetWindowPos(g_browseButton, nullptr, width - 100, editY, 82, 28, SWP_NOZORDER);
    if (g_statusLabel) SetWindowPos(g_statusLabel, nullptr, margin, 105, width - margin * 2, 24, SWP_NOZORDER);
    if (g_installButton) SetWindowPos(g_installButton, nullptr, margin, buttonY, 150, 34, SWP_NOZORDER);
    if (g_uninstallButton) SetWindowPos(g_uninstallButton, nullptr, margin + 162, buttonY, 150, 34, SWP_NOZORDER);
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE: {
        g_window = hwnd;
        g_font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        HWND title = CreateWindowExW(0, L"STATIC", L"脏鱼达芬奇字体选择器",
                                     WS_CHILD | WS_VISIBLE, 18, 16, 430, 28, hwnd, nullptr,
                                     GetModuleHandleW(nullptr), nullptr);
        HWND version = CreateWindowExW(0, L"STATIC", (std::wstring(L"版本 v") + FONT_PICKER_VERSION).c_str(),
                                       WS_CHILD | WS_VISIBLE, 18, 42, 430, 20, hwnd, nullptr,
                                       GetModuleHandleW(nullptr), nullptr);
        g_directoryEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", findResolveDirectory().c_str(),
                                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                          18, 68, 320, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(2001)),
                                          GetModuleHandleW(nullptr), nullptr);
        g_browseButton = CreateWindowExW(0, L"BUTTON", L"浏览…", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                         350, 68, 82, 28, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(2002)),
                                         GetModuleHandleW(nullptr), nullptr);
        g_statusLabel = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
                                        18, 105, 430, 24, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        g_installButton = CreateWindowExW(0, L"BUTTON", L"一键安装 / 更新", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                          18, 145, 150, 34, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(2003)),
                                          GetModuleHandleW(nullptr), nullptr);
        g_uninstallButton = CreateWindowExW(0, L"BUTTON", L"一键卸载还原", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                            180, 145, 150, 34, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(2004)),
                                            GetModuleHandleW(nullptr), nullptr);
        for (HWND control : {title, version, g_directoryEdit, g_browseButton, g_statusLabel, g_installButton, g_uninstallButton}) {
            setControlFont(control);
        }
        SetTimer(hwnd, kStatusTimer, 1000, nullptr);
        updateStatus();
        return 0;
    }
    case WM_SIZE:
        layoutControls(LOWORD(lParam), HIWORD(lParam));
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case 2002:
            browseForDirectory();
            return 0;
        case 2003:
            runInteractiveInstall(false);
            return 0;
        case 2004:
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
    case WM_DESTROY:
        KillTimer(hwnd, kStatusTimer);
        PostQuitMessage(0);
        return 0;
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
    const bool legacy = fileExists(joinPath(dir, kPluginName));
    if (install && (!plugin || legacy || !fileExists(joinPath(dir, kProxyName)))) return 7;
    if (uninstall && (plugin || legacy)) return 8;
    if (uninstall && !hasOtherPatch(dir) && fileExists(joinPath(dir, kProxyName))) return 9;
    return 0;
}

int runGui(HINSTANCE instance, int showCommand) {
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    WNDCLASSEXW cls{sizeof(cls)};
    cls.hInstance = instance;
    cls.lpfnWndProc = windowProc;
    cls.lpszClassName = kWindowClass;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    cls.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    if (!RegisterClassExW(&cls)) return 1;
    HWND window = CreateWindowExW(0, kWindowClass, kWindowTitle,
                                 WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                 CW_USEDEFAULT, CW_USEDEFAULT, 520, 225,
                                 nullptr, nullptr, instance, nullptr);
    if (!window) return 1;
    ShowWindow(window, showCommand);
    UpdateWindow(window);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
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
