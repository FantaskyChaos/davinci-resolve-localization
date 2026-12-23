// Unified hid.dll proxy for DaVinci Resolve Windows x64.
// Proxies System32\hid.dll (statically imported by Resolve.exe) and loads:
//   1. Independent UI plugins in FantaSkyChaosPlugins\*.dll (and legacy DirtyFishPlugins\*.dll)
//   2. Coexisting localization modules beside Resolve.exe (ColorPage / Fairlight / MainUi)
//   3. Legacy standalone DLLs beside Resolve.exe if not already loaded from plugin directories
// Build x64 with /std:c++17 /utf-8 /EHsc /MT /LD plus generated win_hid_proxy_thunks.obj
// and /DEF:win_hid_proxy.def.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <cstddef>
#include <cwchar>
#include <set>
#include <string>

#include "win_hid_proxy_exports.generated.hpp"

extern "C" {
FARPROC g_hidExports[kHidExportCount] = {};
}

namespace {

HMODULE g_proxyModule = nullptr;
INIT_ONCE g_systemOnce = INIT_ONCE_STATIC_INIT;
INIT_ONCE g_loaderOnce = INIT_ONCE_STATIC_INIT;
std::atomic<bool> g_exiting{false};

// Embedded marker for installer/coexistence identification.
const char kUnifiedHidProxyMarker[] = "FantaSkyChaosUnifiedHidProxy-v1";

struct FilenameLess {
    bool operator()(const std::wstring &a, const std::wstring &b) const {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

BOOL CALLBACK loadSystemHid(PINIT_ONCE, PVOID, PVOID *) {
    // An absolute System32 path avoids ever re-entering this local hid.dll proxy.
    wchar_t path[32768] = {};
    constexpr wchar_t suffix[] = L"\\hid.dll";
    const UINT length = GetSystemDirectoryW(path, ARRAYSIZE(path));
    if (length == 0 || length + ARRAYSIZE(suffix) > ARRAYSIZE(path)) return TRUE;
    CopyMemory(path + length, suffix, sizeof(suffix));
    HMODULE systemHid = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (systemHid) {
        for (int i = 0; i < kHidExportCount; ++i) {
            g_hidExports[i] = GetProcAddress(systemHid, kHidExportNames[i]);
        }
    }
    return TRUE;
}

bool loadModuleWithSymbols(const wchar_t *path, const char *const *symbols, std::size_t symbolCount) {
    const DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;

    DWORD previousMode = 0;
    const BOOL modeChanged = SetThreadErrorMode(
        GetThreadErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &previousMode);
    HMODULE mod = LoadLibraryExW(
        path, nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_APPLICATION_DIR |
        LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod) {
        mod = LoadLibraryW(path);
    }
    if (modeChanged) SetThreadErrorMode(previousMode, nullptr);
    if (!mod) return false;

    using InitFn = void (__cdecl *)(void);
    for (std::size_t i = 0; i < symbolCount; ++i) {
        if (auto init = reinterpret_cast<InitFn>(GetProcAddress(mod, symbols[i]))) {
            init();
            return true;
        }
    }
    FreeLibrary(mod);
    return false;
}

DWORD WINAPI loadAllPlugins(LPVOID) {
    // Reference marker so the linker retains it in the binary.
    if (kUnifiedHidProxyMarker[0] == '\0') return 0;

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

    // 1. Coexisting localization DLLs beside Resolve.exe (if installed).
    struct LocalizerSpec {
        const wchar_t *file;
        const char *init;
    };
    const LocalizerSpec localizers[] = {
        {L"ColorPageLocalizer.dll", "ColorPageLocalizerInit"},
        {L"FairlightCompleteLocalizer.dll", "FairlightCompleteLocalizerInit"},
        {L"MainUiLocalizer.dll", "MainUiLocalizerInit"},
    };
    for (const auto &loc : localizers) {
        if (g_exiting.load(std::memory_order_acquire)) return 0;
        const char *sym = loc.init;
        loadModuleWithSymbols((root + loc.file).c_str(), &sym, 1);
    }

    // 2. Independent UI plugins in FantaSkyChaosPlugins\*.dll (plus legacy DirtyFishPlugins\*.dll).
    static const char *const kPluginSymbols[] = {
        "FantaSkyChaosPluginInit",
        "DirtyFishPluginInit",
        "FontSearchPickerInit",
        "SplashCustomizerInit",
    };
    std::set<std::wstring, FilenameLess> loaded;
    auto tryLoadPlugin = [&](const std::wstring &dir, const wchar_t *name) {
        if (g_exiting.load(std::memory_order_acquire)) return;
        if (!loaded.count(name) &&
            loadModuleWithSymbols((dir + name).c_str(), kPluginSymbols, ARRAYSIZE(kPluginSymbols))) {
            loaded.insert(name);
        }
    };

    const std::wstring pluginDirs[] = {
        root + L"FantaSkyChaosPlugins\\",
        root + L"DirtyFishPlugins\\",
    };
    for (const std::wstring &pluginsDir : pluginDirs) {
        WIN32_FIND_DATAW entry{};
        HANDLE search = FindFirstFileW((pluginsDir + L"*.dll").c_str(), &entry);
        if (search != INVALID_HANDLE_VALUE) {
            do {
                if (g_exiting.load(std::memory_order_acquire)) break;
                if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                    tryLoadPlugin(pluginsDir, entry.cFileName);
                }
            } while (FindNextFileW(search, &entry));
            FindClose(search);
        }
    }

    // 3. Legacy standalone DLLs beside Resolve.exe.
    tryLoadPlugin(root, L"FontSearchPicker.dll");
    tryLoadPlugin(root, L"SplashCustomizer.dll");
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
    HANDLE worker = CreateThread(nullptr, 0, loadAllPlugins, nullptr, 0, nullptr);
    if (worker) CloseHandle(worker);
    return TRUE;
}

} // namespace

extern "C" void *resolveHidExport(int index) {
    const DWORD previousError = GetLastError();
    InitOnceExecuteOnce(&g_systemOnce, loadSystemHid, nullptr, nullptr);
    InitOnceExecuteOnce(&g_loaderOnce, startLoader, nullptr, nullptr);
    void *fn = (index >= 0 && index < kHidExportCount) ? reinterpret_cast<void *>(g_hidExports[index]) : nullptr;
    SetLastError(previousError);
    return fn;
}

extern "C" BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_proxyModule = module;
        DisableThreadLibraryCalls(module);
        // Kick off background loader immediately on attach; worker waits for
        // Qt5Widgets.dll without blocking on loader lock.
        InitOnceExecuteOnce(&g_loaderOnce, startLoader, nullptr, nullptr);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_exiting.store(true, std::memory_order_release);
    }
    return TRUE;
}
