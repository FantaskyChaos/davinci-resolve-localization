#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QTimer>
#include <dispatch/dispatch.h>
#include <cstdlib>

extern "C" void fsc_effect_name_scan();
extern "C" void fsc_mixer_menu_scan();
extern "C" void fsc_mixer_menu_start();
extern "C" void fsc_panel_heading_scan();
extern "C" void fsc_panel_heading_start();
extern "C" void fsc_mixer_slot_scan();
extern "C" void fsc_mixer_slot_start();
extern "C" void fsc_plugin_ui_localizer_scan();

static QTimer *timer = nullptr;

static bool auditEnabled() {
    const char *flag = std::getenv("FAIRLIGHT_LOCALIZER_AUDIT");
    return flag && flag[0] == '1' && flag[1] == '\0';
}

static void diagnostic(const char *state) {
    if (!auditEnabled()) return;
    QFile file("/tmp/fairlight-slot-startup.txt");
    if (file.open(QIODevice::WriteOnly)) file.write(state);
}

static void scan() {
    static bool first_scan = true;
    if (first_scan) { diagnostic("first scan"); first_scan = false; }
    fsc_effect_name_scan();
    fsc_mixer_menu_scan();
    fsc_panel_heading_scan();
    fsc_mixer_slot_scan();
    fsc_plugin_ui_localizer_scan();
}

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
    timer = new QTimer(app);
    QObject::connect(timer, &QTimer::timeout, [] { scan(); });
    timer->start(500);
    diagnostic("timer started");
}

__attribute__((constructor)) static void install_scanner() {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{ start(nullptr); });
}
