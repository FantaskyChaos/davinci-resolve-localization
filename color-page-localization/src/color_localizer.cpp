#include <cstring>
#include <QtCore/QCoreApplication>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaObject>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QThread>
#include <QtCore/QTranslator>
#include <QtWidgets/qabstractbutton.h>
#include <QtWidgets/qaction.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qwidget.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cwchar>
#include <mutex>
#include <string>
#include <vector>
#else
#include <dispatch/dispatch.h>
#endif

#include "color_dict.generated.hpp"

namespace {

#ifdef _WIN32
// Defer Qt object construction until running directly on the Qt main thread.
static QHash<QString, QString> &windowsDict() {
    static QHash<QString, QString> dict;
    return dict;
}
#define g_dict windowsDict()
static HMODULE g_selfModule = nullptr;
static std::atomic<bool> g_initNeeded{false};
static std::atomic<bool> g_exiting{false};
static std::atomic<bool> g_doneAtomic{false};
static std::atomic<bool> g_wrongThread{false};
static std::atomic<bool> g_hookSawPing{false};
static std::atomic_flag g_inHook = ATOMIC_FLAG_INIT;
static std::mutex g_hookMutex;
static HHOOK g_msgHook = nullptr;
static_assert(std::atomic<bool>::is_always_lock_free, "DllMain requires lock-free flags");
#else
static QHash<QString, QString> g_dict;
#endif
static bool g_installed = false;

static void writeDiag(const char *msg) {
#ifdef _WIN32
    wchar_t tempPath[32768] = {};
    const DWORD length = GetTempPathW(static_cast<DWORD>(sizeof(tempPath) / sizeof(tempPath[0])), tempPath);
    std::wstring path = length > 0 && length < sizeof(tempPath) / sizeof(tempPath[0])
        ? std::wstring(tempPath, length) : std::wstring(L".\\");
    if (path.back() != L'\\' && path.back() != L'/') path += L'\\';
    path += L"color-page-localizer-status.txt";
    QFile f(QString::fromStdWString(path));
#else
    QFile f("/tmp/color-page-localizer-status.txt");
#endif
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(msg);
        f.write("\n");
    }
}

static void loadDict() {
    if (!g_dict.isEmpty()) return;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(
        QByteArray(reinterpret_cast<const char *>(COLOR_DICT_JSON_BYTES),
                   static_cast<int>(COLOR_DICT_JSON_LEN)), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return;
    const QJsonObject obj = doc.object();
    g_dict.reserve(obj.size());
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
        if (it.value().isString()) {
            g_dict.insert(it.key(), it.value().toString());
        }
    }
}

static bool isZhCnActive() {
    static thread_local bool checking = false;
    if (checking) return false;
    checking = true;
    const QString probe = QCoreApplication::translate("UiColorCanvasView", "Save as Shared Node");
    checking = false;
    return probe == QString::fromUtf8("另存为共享节点");
}

static QString lookupTranslation(const QString &text) {
    if (text.isEmpty()) return {};
    auto it = g_dict.constFind(text);
    if (it != g_dict.constEnd()) return it.value();

    // Try without '&' mnemonic
    if (text.contains('&')) {
        QString clean = text;
        clean.remove('&');
        it = g_dict.constFind(clean);
        if (it != g_dict.constEnd()) return it.value();
    }

    // Try without trailing "..." or "…"
    if (text.endsWith("...")) {
        const QString base = text.left(text.size() - 3);
        it = g_dict.constFind(base);
        if (it != g_dict.constEnd()) return it.value() + "...";
    }
    return {};
}

static bool isColorClassName(const char *cls) {
    if (!cls) return false;
    return std::strncmp(cls, "UiColor", 7) == 0 ||
           std::strncmp(cls, "UiNodeGraph", 11) == 0 ||
           std::strncmp(cls, "NodeGraph", 9) == 0 ||
           std::strncmp(cls, "UiGallery", 9) == 0 ||
           std::strncmp(cls, "ColorGallery", 12) == 0 ||
           std::strncmp(cls, "UiKeyframe", 10) == 0 ||
           std::strncmp(cls, "UiKeyFrame", 10) == 0 ||
           std::strncmp(cls, "UiSec", 5) == 0 ||
           std::strncmp(cls, "UiPri", 5) == 0;
}

static bool hasColorAncestor(QObject *obj) {
    for (QObject *cur = obj; cur; cur = cur->parent()) {
        if (isColorClassName(cur->metaObject()->className())) return true;
    }
    return false;
}

static bool isColorMenu(QMenu *menu) {
    if (!menu) return false;
    if (hasColorAncestor(menu)) return true;
    if (QWidget *focus = QApplication::focusWidget()) {
        if (hasColorAncestor(focus)) return true;
    }
    // Anchor check for parentless dynamically constructed Color menus
    for (QAction *act : menu->actions()) {
        const QString t = act->text();
        if (t == "Reset Node Grade" || t == "Add Node" || t == "Node Label" ||
            t == "Save as Shared Node" || t == QString::fromUtf8("另存为共享节点") ||
            t == QString::fromUtf8("节点缓存") || t == "Node Cache" ||
            t == "Grab Still" || t == QString::fromUtf8("抓取静帧")) {
            return true;
        }
    }
    return false;
}

static void retranslateMenu(QMenu *menu, int depth = 0) {
    if (!menu || depth > 4) return;
    const QString titleTr = lookupTranslation(menu->title());
    if (!titleTr.isEmpty() && menu->title() != titleTr) {
        menu->setTitle(titleTr);
    }
    for (QAction *act : menu->actions()) {
        if (!act || act->isSeparator()) continue;
        const QString tr = lookupTranslation(act->text());
        if (!tr.isEmpty() && act->text() != tr) {
            act->setText(tr);
        }
        if (QMenu *sub = act->menu()) {
            retranslateMenu(sub, depth + 1);
        }
    }
}

static bool isMissingContextMenuClass(const char *cls) {
    return cls && std::strstr(cls, "ContextMenuHelper") != nullptr;
}

class ColorContextFallbackTranslator final : public QTranslator {
public:
    explicit ColorContextFallbackTranslator(QObject *parent = nullptr) : QTranslator(parent) {}

    bool isEmpty() const override { return g_dict.isEmpty(); }

    QString translate(const char *context, const char *sourceText,
                      const char * /*disambiguation*/, int /*n*/) const override {
        if (!context || !sourceText) return {};
        // Only intercept refactored *ContextMenuHelper* classes missing from official zh_CN.qm.
        // Never hijack UiPrimary* / UiSec* / UiColorWheels* etc., which have exact context entries in official zh_CN.qm.
        if (!isMissingContextMenuClass(context)) return {};
        if (!isZhCnActive()) return {};
        return lookupTranslation(QString::fromUtf8(sourceText));
    }
};

static QString lookupHdrZoneTranslation(const QString &text) {
    if (text == "Global") return QString::fromUtf8("全局");
    if (text == "Black") return QString::fromUtf8("极暗");
    if (text == "Dark") return QString::fromUtf8("暗部");
    if (text == "Shadow") return QString::fromUtf8("阴影");
    if (text == "Light") return QString::fromUtf8("亮部");
    if (text == "Highlight") return QString::fromUtf8("高光");
    if (text == "Specular") return QString::fromUtf8("极亮");
    return {};
}

static void retranslateHdrWidget(QWidget *root) {
    if (!root) return;
    for (QLabel *lbl : root->findChildren<QLabel *>()) {
        const QString zh = lookupHdrZoneTranslation(lbl->text());
        if (!zh.isEmpty()) lbl->setText(zh);
    }
    for (QAbstractButton *btn : root->findChildren<QAbstractButton *>()) {
        const QString zh = lookupHdrZoneTranslation(btn->text());
        if (!zh.isEmpty()) btn->setText(zh);
    }
}

static bool isHdrGradeWidget(const QObject *obj) {
    if (!obj) return false;
    const char *cls = obj->metaObject()->className();
    return cls && std::strncmp(cls, "UiPrimaryHDRGrade", 17) == 0;
}

static bool isHdrGradeAncestor(const QObject *obj) {
    for (const QObject *cur = obj; cur; cur = cur->parent()) {
        if (std::strncmp(cur->metaObject()->className(), "UiPrimaryHDRGrade", 17) == 0) {
            return true;
        }
    }
    return false;
}

class ColorMenuEventFilter final : public QObject {
public:
    explicit ColorMenuEventFilter(QObject *parent = nullptr) : QObject(parent) {}

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        const QEvent::Type et = event->type();
        if (et == QEvent::Show) {
            if (auto *menu = qobject_cast<QMenu *>(watched)) {
                if (isZhCnActive() && isColorMenu(menu)) {
                    retranslateMenu(menu);
                }
            } else if (isHdrGradeWidget(watched)) {
                if (auto *w = qobject_cast<QWidget *>(watched)) {
                    if (isZhCnActive()) retranslateHdrWidget(w);
                }
            }
        } else if (et == QEvent::Paint || et == QEvent::LayoutRequest) {
            if (auto *lbl = qobject_cast<QLabel *>(watched)) {
                const QString zh = lookupHdrZoneTranslation(lbl->text());
                if (!zh.isEmpty() && isHdrGradeAncestor(lbl) && isZhCnActive()) {
                    lbl->setText(zh);
                }
            } else if (auto *btn = qobject_cast<QAbstractButton *>(watched)) {
                const QString zh = lookupHdrZoneTranslation(btn->text());
                if (!zh.isEmpty() && isHdrGradeAncestor(btn) && isZhCnActive()) {
                    btn->setText(zh);
                }
            }
        }
        return QObject::eventFilter(watched, event);
    }
};

static void tryInstall(void *) {
    if (g_installed) return;
    auto *app = QCoreApplication::instance();
    if (!app) {
#ifndef _WIN32
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC),
                       dispatch_get_main_queue(), ^{ tryInstall(nullptr); });
#endif
        return;
    }
    loadDict();
    if (g_dict.isEmpty()) {
        writeDiag("dict_empty");
        return;
    }
    auto *translator = new ColorContextFallbackTranslator(app);
    app->installTranslator(translator);
    auto *filter = new ColorMenuEventFilter(app);
    app->installEventFilter(filter);
    g_installed = true;
    writeDiag("installed");
}

#ifdef _WIN32
static void detachHook() {
    HHOOK hook = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_hookMutex);
        hook = g_msgHook;
        g_msgHook = nullptr;
    }
    if (hook) {
        UnhookWindowsHookEx(hook);
    }
}

static LRESULT CALLBACK mainThreadGetMsgHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code >= 0) {
        g_hookSawPing.store(true, std::memory_order_release);
        if (g_exiting.load(std::memory_order_acquire) ||
            g_doneAtomic.load(std::memory_order_acquire)) {
            detachHook();
        } else if (!g_inHook.test_and_set(std::memory_order_acquire)) {
            // Runs synchronously on the hooked GUI thread; no cross-thread QCoreApplication* access.
            auto *app = QCoreApplication::instance();
            if (app) {
                if (app->thread() == QThread::currentThread()) {
                    detachHook();
                    tryInstall(nullptr);
                    g_doneAtomic.store(true, std::memory_order_release);
                } else {
                    g_wrongThread.store(true, std::memory_order_release);
                    detachHook();
                }
            }
            g_inHook.clear(std::memory_order_release);
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

struct EnumWindowCtx {
    DWORD pid;
    DWORD qtThreadId;
    DWORD fallbackThreadId;
    const std::vector<DWORD> *rejected;
};

static BOOL CALLBACK enumProcessWindowsProc(HWND hwnd, LPARAM lParam) {
    auto *ctx = reinterpret_cast<EnumWindowCtx *>(lParam);
    DWORD winPid = 0;
    const DWORD tid = GetWindowThreadProcessId(hwnd, &winPid);
    if (winPid != ctx->pid || tid == 0) return TRUE;
    if (std::find(ctx->rejected->begin(), ctx->rejected->end(), tid) != ctx->rejected->end()) {
        return TRUE;
    }
    wchar_t cls[64] = {};
    if (GetClassNameW(hwnd, cls, 64) > 0 && std::wcsncmp(cls, L"Qt5", 3) == 0) {
        ctx->qtThreadId = tid;
        return FALSE;
    }
    if (ctx->fallbackThreadId == 0 && IsWindowVisible(hwnd)) {
        ctx->fallbackThreadId = tid;
    }
    return TRUE;
}

static DWORD WINAPI waitForGuiThreadAndHook(LPVOID) {
    const DWORD pid = GetCurrentProcessId();
    std::vector<DWORD> rejected;
    const ULONGLONG deadline = GetTickCount64() + 120000ULL;

    while (!g_exiting.load(std::memory_order_acquire) &&
           !g_doneAtomic.load(std::memory_order_acquire) &&
           GetTickCount64() < deadline) {
        EnumWindowCtx ctx{pid, 0, 0, &rejected};
        EnumWindows(enumProcessWindowsProc, reinterpret_cast<LPARAM>(&ctx));
        DWORD targetTid = ctx.qtThreadId ? ctx.qtThreadId : ctx.fallbackThreadId;
        if (targetTid == 0) {
            if (!rejected.empty()) {
                rejected.clear();
            }
            Sleep(100);
            continue;
        }

        g_wrongThread.store(false, std::memory_order_release);
        g_hookSawPing.store(false, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(g_hookMutex);
            if (!g_exiting.load(std::memory_order_acquire) &&
                !g_doneAtomic.load(std::memory_order_acquire) &&
                !g_msgHook) {
                g_msgHook = SetWindowsHookExW(WH_GETMESSAGE, mainThreadGetMsgHook, g_selfModule, targetTid);
            }
        }
        PostThreadMessageW(targetTid, WM_NULL, 0, 0);

        for (int i = 0; i < 20; ++i) {
            if (g_exiting.load(std::memory_order_acquire) ||
                g_doneAtomic.load(std::memory_order_acquire)) {
                detachHook();
                return 0;
            }
            if (g_wrongThread.load(std::memory_order_acquire)) {
                break;
            }
            Sleep(50);
        }

        if (g_wrongThread.load(std::memory_order_acquire) ||
            !g_hookSawPing.load(std::memory_order_acquire)) {
            detachHook();
            rejected.push_back(targetTid);
        }
    }
    detachHook();
    return 0;
}
#else
__attribute__((constructor)) static void color_localizer_init() {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 250 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{ tryInstall(nullptr); });
}
#endif

} // namespace

#ifdef _WIN32
extern "C" __declspec(dllexport) const char *ColorPageLocalizerMarker(void) {
    return "ColorPageLocalization-Localizer-v1";
}

extern "C" __declspec(dllexport) void ColorPageLocalizerInit(void) {
    if (g_exiting.load(std::memory_order_acquire) ||
        !g_initNeeded.exchange(false, std::memory_order_acq_rel)) return;
    // Pin DLL so installed QTranslator/eventFilter and hook code cannot be unmapped early.
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&g_exiting), &pinned)) return;
    HANDLE worker = CreateThread(nullptr, 0, waitForGuiThreadAndHook, nullptr, 0, nullptr);
    if (worker) CloseHandle(worker);
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_selfModule = module;
        DisableThreadLibraryCalls(module);
        g_initNeeded.store(true, std::memory_order_release);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_exiting.store(true, std::memory_order_release);
        // Never wait or unhook under the loader lock during process termination.
    }
    return TRUE;
}
#endif
