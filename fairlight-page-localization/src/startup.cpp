#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QMetaObject>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#else
#include <dispatch/dispatch.h>
#endif
#include <cstdlib>

extern "C" void fsc_effect_name_scan();
extern "C" void fsc_mixer_menu_scan();
extern "C" void fsc_mixer_menu_start();
extern "C" void fsc_panel_heading_scan();
extern "C" void fsc_panel_heading_start();
extern "C" void fsc_mixer_slot_scan();
extern "C" void fsc_mixer_slot_start();
extern "C" void fsc_preset_localizer_scan();
extern "C" void fsc_preset_localizer_start();
extern "C" void fsc_plugin_ui_localizer_scan();

static QTimer *timer = nullptr;

static bool auditEnabled() {
#ifdef _WIN32
    return false;
#else
    const char *flag = std::getenv("FAIRLIGHT_LOCALIZER_AUDIT");
    return flag && flag[0] == '1' && flag[1] == '\0';
#endif
}

static void diagnostic(const char *state) {
#ifdef _WIN32
    (void)state;
#else
    if (!auditEnabled()) return;
    QFile file("/tmp/fairlight-slot-startup.txt");
    if (file.open(QIODevice::WriteOnly)) file.write(state);
#endif
}

static void scan() {
    static bool first_scan = true;
    if (first_scan) { diagnostic("first scan"); first_scan = false; }
    fsc_effect_name_scan();
    fsc_mixer_menu_scan();
    fsc_panel_heading_scan();
    fsc_mixer_slot_scan();
    fsc_preset_localizer_scan();
    fsc_plugin_ui_localizer_scan();
}

#ifdef _WIN32
static std::atomic<bool> g_initCalled{false};
static std::atomic<bool> g_started{false};

static void startOnMainThread() {
    if (timer) return;
    auto *app = QCoreApplication::instance();
    if (!app || app->thread() != QThread::currentThread()) return;
    if (g_started.exchange(true, std::memory_order_acq_rel)) return;
    fsc_mixer_menu_start();
    fsc_panel_heading_start();
    fsc_mixer_slot_start();
    fsc_preset_localizer_start();
    timer = new QTimer(app);
    QObject::connect(timer, &QTimer::timeout, [] { scan(); });
    timer->start(500);
    scan();
}

static DWORD WINAPI bootstrapThread(LPVOID) {
    for (int attempt = 0; attempt < 600; ++attempt) {
        if (g_started.load(std::memory_order_acquire)) return 0;
        auto *app = QCoreApplication::instance();
        if (app && app->thread()) {
            QMetaObject::invokeMethod(app, [] { startOnMainThread(); }, Qt::QueuedConnection);
            // Wait briefly and check if main thread executed startOnMainThread.
            Sleep(500);
            if (g_started.load(std::memory_order_acquire)) return 0;
        } else {
            Sleep(100);
        }
    }
    return 0;
}

extern "C" __declspec(dllexport) void __cdecl FairlightCompleteLocalizerInit(void) {
    if (g_initCalled.exchange(true, std::memory_order_acq_rel)) return;
    auto *app = QCoreApplication::instance();
    if (app && app->thread() == QThread::currentThread()) {
        startOnMainThread();
        return;
    }
    HANDLE worker = CreateThread(nullptr, 0, bootstrapThread, nullptr, 0, nullptr);
    if (worker) CloseHandle(worker);
}

extern "C" __declspec(dllexport) const char * __cdecl FairlightCompleteLocalizerMarker(void) {
    return "FairlightCompleteLocalization-Localizer-v2";
}
#else
static void start(void *) {
    if (timer) return;
    auto *app = QCoreApplication::instance();
    if (!app) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC),
                       dispatch_get_main_queue(), ^{ start(nullptr); });
        return;
    }
    fsc_mixer_menu_start();
    fsc_panel_heading_start();
    fsc_mixer_slot_start();
    fsc_preset_localizer_start();
    timer = new QTimer(app);
    QObject::connect(timer, &QTimer::timeout, [] { scan(); });
    timer->start(500);
    diagnostic("timer started");
}

__attribute__((constructor)) static void install_scanner() {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{ start(nullptr); });
}
#endif
