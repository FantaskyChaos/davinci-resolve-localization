// Shared version.dll proxy for DaVinci Resolve Windows x64 plugins.
// Loads sibling SplashCustomizer.dll, ColorPageLocalizer.dll,
// FairlightCompleteLocalizer.dll, and MainUiLocalizer.dll once Qt5Widgets.dll
// is present in Resolve.exe.
// Build x64 with /std:c++17 /utf-8 /EHsc /MT /LD and /DEF:src/win_version_proxy.def.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winver.h>
#include <atomic>
#include <cstddef>
#include <cwchar>

namespace {

HMODULE g_proxyModule = nullptr;
INIT_ONCE g_systemOnce = INIT_ONCE_STATIC_INIT;
INIT_ONCE g_loaderOnce = INIT_ONCE_STATIC_INIT;
std::atomic<bool> g_loaderScheduled{false};

enum ExportIndex {
    InfoA, InfoByHandle, InfoExA, InfoExW, SizeA, SizeExA, SizeExW, SizeW,
    InfoW, FindA, FindW, InstallA, InstallW, LanguageA, LanguageW, QueryA, QueryW,
    ExportCount
};
const char *const g_exportNames[ExportCount] = {
    "GetFileVersionInfoA", "GetFileVersionInfoByHandle", "GetFileVersionInfoExA",
    "GetFileVersionInfoExW", "GetFileVersionInfoSizeA", "GetFileVersionInfoSizeExA",
    "GetFileVersionInfoSizeExW", "GetFileVersionInfoSizeW", "GetFileVersionInfoW",
    "VerFindFileA", "VerFindFileW", "VerInstallFileA", "VerInstallFileW",
    "VerLanguageNameA", "VerLanguageNameW", "VerQueryValueA", "VerQueryValueW"
};
FARPROC g_exports[ExportCount] = {};

BOOL CALLBACK loadSystemVersion(PINIT_ONCE, PVOID, PVOID *) {
    wchar_t path[32768] = {};
    constexpr wchar_t suffix[] = L"\\version.dll";
    const UINT length = GetSystemDirectoryW(path, ARRAYSIZE(path));
    if (length == 0 || length + ARRAYSIZE(suffix) > ARRAYSIZE(path)) return TRUE;
    CopyMemory(path + length, suffix, sizeof(suffix));
    HMODULE systemVersion = GetModuleHandleW(path);
    if (!systemVersion) {
        systemVersion = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    if (systemVersion) {
        for (int i = 0; i < ExportCount; ++i) {
            g_exports[i] = GetProcAddress(systemVersion, g_exportNames[i]);
        }
    }
    return TRUE;
}

void loadSiblingPlugin(const wchar_t *dirPath, std::size_t dirLen,
                       const wchar_t *dllName, const char *initSymbol) {
    wchar_t path[32768] = {};
    const std::size_t nameLen = std::wcslen(dllName);
    if (dirLen == 0 || dirLen + nameLen + 1 > ARRAYSIZE(path)) return;
    CopyMemory(path, dirPath, dirLen * sizeof(wchar_t));
    CopyMemory(path + dirLen, dllName, (nameLen + 1) * sizeof(wchar_t));

    const DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return;
    }

    DWORD previousMode = 0;
    const BOOL modeChanged = SetThreadErrorMode(
        GetThreadErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &previousMode);
    HMODULE plugin = LoadLibraryW(path);
    if (modeChanged) SetThreadErrorMode(previousMode, nullptr);
    if (!plugin) return;

    using Init = void (__cdecl *)(void);
    auto init = reinterpret_cast<Init>(GetProcAddress(plugin, initSymbol));
    if (init) {
        init();
    } else {
        FreeLibrary(plugin);
    }
}

DWORD WINAPI loadPlugins(LPVOID) {
    Sleep(20);
    wchar_t dirPath[32768] = {};
    const DWORD length = GetModuleFileNameW(g_proxyModule, dirPath, ARRAYSIZE(dirPath));
    if (length == 0 || length >= ARRAYSIZE(dirPath)) return 0;
    wchar_t *slash = std::wcsrchr(dirPath, L'\\');
    if (!slash) return 0;
    const std::size_t dirLen = static_cast<std::size_t>((slash + 1) - dirPath);

    loadSiblingPlugin(dirPath, dirLen, L"FontSearchPicker.dll", "FontSearchPickerInit");
    loadSiblingPlugin(dirPath, dirLen, L"SplashCustomizer.dll", "SplashCustomizerInit");
    loadSiblingPlugin(dirPath, dirLen, L"ColorPageLocalizer.dll", "ColorPageLocalizerInit");
    loadSiblingPlugin(dirPath, dirLen, L"FairlightCompleteLocalizer.dll", "FairlightCompleteLocalizerInit");
    loadSiblingPlugin(dirPath, dirLen, L"MainUiLocalizer.dll", "MainUiLocalizerInit");
    return 0;
}

BOOL CALLBACK startLoader(PINIT_ONCE, PVOID, PVOID *) {
    g_loaderScheduled.store(true, std::memory_order_release);
    wchar_t path[32768] = {};
    const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (length == 0 || length >= ARRAYSIZE(path)) return TRUE;
    const wchar_t *base = std::wcsrchr(path, L'\\');
    base = base ? base + 1 : path;
    if (CompareStringOrdinal(base, -1, L"Resolve.exe", -1, TRUE) != CSTR_EQUAL) return TRUE;

    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&g_proxyModule), &pinned)) return TRUE;
    HANDLE worker = CreateThread(nullptr, 0, loadPlugins, nullptr, 0, nullptr);
    if (worker) CloseHandle(worker);
    return TRUE;
}

template <typename Function>
Function resolveExport(ExportIndex index) {
    const DWORD previousError = GetLastError();
    InitOnceExecuteOnce(&g_systemOnce, loadSystemVersion, nullptr, nullptr);
    if (!g_loaderScheduled.load(std::memory_order_acquire) &&
        GetModuleHandleW(L"Qt5Widgets.dll") != nullptr) {
        InitOnceExecuteOnce(&g_loaderOnce, startLoader, nullptr, nullptr);
    }
    auto function = reinterpret_cast<Function>(g_exports[index]);
    SetLastError(function ? previousError : ERROR_PROC_NOT_FOUND);
    return function;
}

} // namespace

extern "C" BOOL WINAPI Proxy_GetFileVersionInfoA(LPCSTR file, DWORD handle, DWORD length, LPVOID data) {
    auto fn = resolveExport<decltype(&GetFileVersionInfoA)>(InfoA);
    return fn ? fn(file, handle, length, data) : FALSE;
}

extern "C" BOOL WINAPI Proxy_GetFileVersionInfoByHandle(DWORD flags, HANDLE file, LPVOID *data, LPDWORD length) {
    using Function = BOOL (WINAPI *)(DWORD, HANDLE, LPVOID *, LPDWORD);
    auto fn = resolveExport<Function>(InfoByHandle);
    return fn ? fn(flags, file, data, length) : FALSE;
}

extern "C" BOOL WINAPI Proxy_GetFileVersionInfoExA(DWORD flags, LPCSTR file, DWORD handle, DWORD length, LPVOID data) {
    auto fn = resolveExport<decltype(&GetFileVersionInfoExA)>(InfoExA);
    return fn ? fn(flags, file, handle, length, data) : FALSE;
}

extern "C" BOOL WINAPI Proxy_GetFileVersionInfoExW(DWORD flags, LPCWSTR file, DWORD handle, DWORD length, LPVOID data) {
    auto fn = resolveExport<decltype(&GetFileVersionInfoExW)>(InfoExW);
    return fn ? fn(flags, file, handle, length, data) : FALSE;
}

extern "C" DWORD WINAPI Proxy_GetFileVersionInfoSizeA(LPCSTR file, LPDWORD handle) {
    auto fn = resolveExport<decltype(&GetFileVersionInfoSizeA)>(SizeA);
    return fn ? fn(file, handle) : 0;
}

extern "C" DWORD WINAPI Proxy_GetFileVersionInfoSizeExA(DWORD flags, LPCSTR file, LPDWORD handle) {
    auto fn = resolveExport<decltype(&GetFileVersionInfoSizeExA)>(SizeExA);
    return fn ? fn(flags, file, handle) : 0;
}

extern "C" DWORD WINAPI Proxy_GetFileVersionInfoSizeExW(DWORD flags, LPCWSTR file, LPDWORD handle) {
    auto fn = resolveExport<decltype(&GetFileVersionInfoSizeExW)>(SizeExW);
    return fn ? fn(flags, file, handle) : 0;
}

extern "C" DWORD WINAPI Proxy_GetFileVersionInfoSizeW(LPCWSTR file, LPDWORD handle) {
    auto fn = resolveExport<decltype(&GetFileVersionInfoSizeW)>(SizeW);
    return fn ? fn(file, handle) : 0;
}

extern "C" BOOL WINAPI Proxy_GetFileVersionInfoW(LPCWSTR file, DWORD handle, DWORD length, LPVOID data) {
    auto fn = resolveExport<decltype(&GetFileVersionInfoW)>(InfoW);
    return fn ? fn(file, handle, length, data) : FALSE;
}

extern "C" DWORD WINAPI Proxy_VerFindFileA(DWORD flags, LPCSTR file, LPCSTR winDir, LPCSTR appDir,
                                           LPSTR currentDir, PUINT currentLength, LPSTR destDir, PUINT destLength) {
    auto fn = resolveExport<decltype(&VerFindFileA)>(FindA);
    return fn ? fn(flags, file, winDir, appDir, currentDir, currentLength, destDir, destLength) : VFF_BUFFTOOSMALL;
}

extern "C" DWORD WINAPI Proxy_VerFindFileW(DWORD flags, LPCWSTR file, LPCWSTR winDir, LPCWSTR appDir,
                                           LPWSTR currentDir, PUINT currentLength, LPWSTR destDir, PUINT destLength) {
    auto fn = resolveExport<decltype(&VerFindFileW)>(FindW);
    return fn ? fn(flags, file, winDir, appDir, currentDir, currentLength, destDir, destLength) : VFF_BUFFTOOSMALL;
}

extern "C" DWORD WINAPI Proxy_VerInstallFileA(DWORD flags, LPCSTR source, LPCSTR dest, LPCSTR sourceDir,
                                              LPCSTR destDir, LPCSTR currentDir, LPSTR tempFile, PUINT tempLength) {
    auto fn = resolveExport<decltype(&VerInstallFileA)>(InstallA);
    return fn ? fn(flags, source, dest, sourceDir, destDir, currentDir, tempFile, tempLength) : VIF_CANNOTREADSRC;
}

extern "C" DWORD WINAPI Proxy_VerInstallFileW(DWORD flags, LPCWSTR source, LPCWSTR dest, LPCWSTR sourceDir,
                                              LPCWSTR destDir, LPCWSTR currentDir, LPWSTR tempFile, PUINT tempLength) {
    auto fn = resolveExport<decltype(&VerInstallFileW)>(InstallW);
    return fn ? fn(flags, source, dest, sourceDir, destDir, currentDir, tempFile, tempLength) : VIF_CANNOTREADSRC;
}

extern "C" DWORD WINAPI Proxy_VerLanguageNameA(DWORD language, LPSTR buffer, DWORD size) {
    auto fn = resolveExport<decltype(&VerLanguageNameA)>(LanguageA);
    return fn ? fn(language, buffer, size) : 0;
}

extern "C" DWORD WINAPI Proxy_VerLanguageNameW(DWORD language, LPWSTR buffer, DWORD size) {
    auto fn = resolveExport<decltype(&VerLanguageNameW)>(LanguageW);
    return fn ? fn(language, buffer, size) : 0;
}

extern "C" BOOL WINAPI Proxy_VerQueryValueA(LPCVOID block, LPCSTR subBlock, LPVOID *buffer, PUINT length) {
    auto fn = resolveExport<decltype(&VerQueryValueA)>(QueryA);
    return fn ? fn(block, subBlock, buffer, length) : FALSE;
}

extern "C" BOOL WINAPI Proxy_VerQueryValueW(LPCVOID block, LPCWSTR subBlock, LPVOID *buffer, PUINT length) {
    auto fn = resolveExport<decltype(&VerQueryValueW)>(QueryW);
    return fn ? fn(block, subBlock, buffer, length) : FALSE;
}

extern "C" const char *ColorPageVersionProxyMarker(void) {
    return "ResolveSharedVersionProxy-v2-Splash";
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_proxyModule = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
