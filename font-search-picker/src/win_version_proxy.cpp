// Shared version.dll proxy for DaVinci Resolve Windows x64 independent UI plugins.
// Scan DirtyFishPlugins first, then check legacy plugins beside Resolve.exe.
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
#include <set>
#include <string>
#include <cwchar>

namespace {

HMODULE g_proxyModule = nullptr;
INIT_ONCE g_systemOnce = INIT_ONCE_STATIC_INIT;
INIT_ONCE g_loaderOnce = INIT_ONCE_STATIC_INIT;
std::atomic<bool> g_exiting{false};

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

struct FilenameLess {
    bool operator()(const std::wstring &a, const std::wstring &b) const {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

bool loadPlugin(const wchar_t *path) {
    const DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;

    DWORD previousMode = 0;
    const BOOL modeChanged = SetThreadErrorMode(
        GetThreadErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &previousMode);
    HMODULE plugin = LoadLibraryExW(
        path, nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_APPLICATION_DIR |
        LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!plugin) {
        plugin = LoadLibraryW(path);
    }
    if (modeChanged) SetThreadErrorMode(previousMode, nullptr);
    if (!plugin) return false;

    using Init = void (__cdecl *)(void);
    for (const char *symbol : {"DirtyFishPluginInit", "FontSearchPickerInit", "SplashCustomizerInit"}) {
        if (auto init = reinterpret_cast<Init>(GetProcAddress(plugin, symbol))) {
            init();
            return true;
        }
    }
    FreeLibrary(plugin);
    return false;
}

DWORD WINAPI loadPlugins(LPVOID) {
    // Wait until DaVinci Resolve loads Qt5Widgets.dll so plugins work reliably
    // across Resolve 19 / 20 / 21 regardless of when version.dll is called.
    const ULONGLONG deadline = GetTickCount64() + 45000ULL;
    while (!g_exiting.load(std::memory_order_acquire) &&
           GetModuleHandleW(L"Qt5Widgets.dll") == nullptr) {
        if (GetTickCount64() >= deadline) return 0;
        Sleep(50);
    }
    if (g_exiting.load(std::memory_order_acquire)) return 0;

    wchar_t dirPath[32768] = {};
    const DWORD length = GetModuleFileNameW(g_proxyModule, dirPath, ARRAYSIZE(dirPath));
    if (length == 0 || length >= ARRAYSIZE(dirPath)) return 0;
    wchar_t *slash = std::wcsrchr(dirPath, L'\\');
    if (!slash) return 0;
    const std::wstring root(dirPath, slash + 1);
    const std::wstring plugins = root + L"DirtyFishPlugins\\";
    std::set<std::wstring, FilenameLess> loaded;
    auto tryLoad = [&](const std::wstring &dir, const wchar_t *name) {
        if (g_exiting.load(std::memory_order_acquire)) return;
        if (!loaded.count(name) && loadPlugin((dir + name).c_str())) loaded.insert(name);
    };

    WIN32_FIND_DATAW entry{};
    HANDLE search = FindFirstFileW((plugins + L"*.dll").c_str(), &entry);
    if (search != INVALID_HANDLE_VALUE) {
        do {
            if (g_exiting.load(std::memory_order_acquire)) break;
            if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) tryLoad(plugins, entry.cFileName);
        } while (FindNextFileW(search, &entry));
        FindClose(search);
    }
    tryLoad(root, L"FontSearchPicker.dll");
    tryLoad(root, L"SplashCustomizer.dll");
    return 0;
}

BOOL CALLBACK startLoader(PINIT_ONCE, PVOID, PVOID *) {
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
    InitOnceExecuteOnce(&g_loaderOnce, startLoader, nullptr, nullptr);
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
        // Kick off background plugin loader immediately on attach; worker waits
        // for Qt5Widgets.dll without blocking on loader lock.
        InitOnceExecuteOnce(&g_loaderOnce, startLoader, nullptr, nullptr);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_exiting.store(true, std::memory_order_release);
    }
    return TRUE;
}
