// Shared version.dll proxy for DaVinci Resolve Windows x64 localizers.
// Loads sibling ColorPageLocalizer.dll and/or FairlightCompleteLocalizer.dll
// once Qt5Widgets.dll is present in Resolve.exe.
// Build x64 with /std:c++17 /utf-8 /EHsc /MT /LD and /DEF:src/win_version_proxy.def.
// Internal Proxy_* names avoid redefining the SDK's dllimport declarations.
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
INIT_ONCE g_localizerOnce = INIT_ONCE_STATIC_INIT;
std::atomic<bool> g_localizerScheduled{false};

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
    // Reuse if System32\version.dll is already mapped; otherwise load strictly from System32.
    HMODULE systemVersion = GetModuleHandleW(path);
    if (!systemVersion) {
        systemVersion = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    if (systemVersion) {
        for (int i = 0; i < ExportCount; ++i) {
            g_exports[i] = GetProcAddress(systemVersion, g_exportNames[i]);
        }
        // Retain the module while any forwarding pointer can be used.
    }
    return TRUE;
}

void loadSiblingLocalizer(const wchar_t *dirPath, std::size_t dirLen,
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

    // Suppress loader error dialogs on this worker only; do not alter host policy.
    DWORD previousMode = 0;
    const BOOL modeChanged = SetThreadErrorMode(
        GetThreadErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &previousMode);
    HMODULE localizer = LoadLibraryW(path);
    if (modeChanged) SetThreadErrorMode(previousMode, nullptr);
    if (!localizer) return;

    using Init = void (__cdecl *)(void);
    auto init = reinterpret_cast<Init>(GetProcAddress(localizer, initSymbol));
    if (init) {
        init();
        // Keep the module loaded: Qt callbacks and installed objects outlive us.
    } else {
        FreeLibrary(localizer);
    }
}

DWORD WINAPI loadLocalizers(LPVOID) {
    Sleep(150);
    wchar_t dirPath[32768] = {};
    const DWORD length = GetModuleFileNameW(g_proxyModule, dirPath, ARRAYSIZE(dirPath));
    if (length == 0 || length >= ARRAYSIZE(dirPath)) return 0;
    wchar_t *slash = std::wcsrchr(dirPath, L'\\');
    if (!slash) return 0;
    const std::size_t dirLen = static_cast<std::size_t>((slash + 1) - dirPath);

    loadSiblingLocalizer(dirPath, dirLen, L"ColorPageLocalizer.dll", "ColorPageLocalizerInit");
    loadSiblingLocalizer(dirPath, dirLen, L"FairlightCompleteLocalizer.dll", "FairlightCompleteLocalizerInit");
    return 0;
}

BOOL CALLBACK startLocalizer(PINIT_ONCE, PVOID, PVOID *) {
    g_localizerScheduled.store(true, std::memory_order_release);
    wchar_t path[32768] = {};
    const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (length == 0 || length >= ARRAYSIZE(path)) return TRUE;
    const wchar_t *base = std::wcsrchr(path, L'\\');
    base = base ? base + 1 : path;
    if (CompareStringOrdinal(base, -1, L"Resolve.exe", -1, TRUE) != CSTR_EQUAL) return TRUE;

    // Defer thread creation until Qt5Widgets.dll is already loaded in Resolve.exe,
    // avoiding early CRT/system DllMain initialization windows.
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&g_proxyModule), &pinned)) return TRUE;
    HANDLE worker = CreateThread(nullptr, 0, loadLocalizers, nullptr, 0, nullptr);
    if (worker) CloseHandle(worker);
    return TRUE;
}

template <typename Function>
Function resolveExport(ExportIndex index) {
    const DWORD previousError = GetLastError();
    InitOnceExecuteOnce(&g_systemOnce, loadSystemVersion, nullptr, nullptr);
    if (!g_localizerScheduled.load(std::memory_order_acquire) &&
        GetModuleHandleW(L"Qt5Widgets.dll") != nullptr) {
        InitOnceExecuteOnce(&g_localizerOnce, startLocalizer, nullptr, nullptr);
    }
    auto function = reinterpret_cast<Function>(g_exports[index]);
    SetLastError(function ? previousError : ERROR_PROC_NOT_FOUND);
    return function;
}

} // namespace

// Every wrapper has the SDK signature and calling convention. Explicit aliases
// in the .def file expose only the original public names.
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
    return "ColorPageLocalization-VersionProxy-v1";
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_proxyModule = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
