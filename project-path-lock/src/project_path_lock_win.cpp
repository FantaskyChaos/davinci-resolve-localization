// 脏鱼项目路径锁（ProjectPathLock）Windows x64 原生 Qt 插件
// 遵循 PLUGIN_ISOLATION_GUIDE.md / resolve-plugin-dev 规范：
//   - 插件路径：FantaSkyChaosPlugins\ProjectPathLock.dll（由统一 hid.dll 底座加载）
//   - 导出入口：FantaSkyChaosPluginInit（兼容 DirtyFishPluginInit / ProjectPathLockInit）
//   - 配置目录：%APPDATA%\ResolveProjectPathLock\
//   - 禁用环境变量：RESOLVE_PROJECT_PATH_LOCK_DISABLE=1
//   - Qt 属性前缀：_df_ppl_*

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbt.h>
#include <shellapi.h>

#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaObject>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QProcessEnvironment>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtCore/QVariant>

#include <QtGui/QDesktopServices>
#include <QtGui/QFont>
#include <QtGui/QPixmap>
#include <QtGui/QPalette>
#include <QtCore/QUrl>

#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QAction>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMenu>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <atomic>
#include <cstdlib>
#include <functional>

#include "dirty_fish_avatar_data.h"

namespace project_path_lock {

static HMODULE g_selfModule = nullptr;

struct PluginState {
    bool enabled = true;
    bool autoInferEnabled = true;
    bool offlineProtectEnabled = true;
    bool lockWorkingFolders = true;
    bool lockDeliverOutput = true;
    bool redirectFileDialogs = true;
    bool syncProxyLocation = true;

    QString subdirCacheClip = QStringLiteral("10_Cache/CacheClip");
    QString subdirProxy = QStringLiteral("10_Cache/Proxy");
    QString subdirGallery = QStringLiteral("10_Cache/Gallery");
    QString subdirOutput = QStringLiteral("09_Output");
    QString subdirSubtitles = QStringLiteral("08_Subtitles");
    QString subdirFootages = QStringLiteral("02_Footages");
    QString subdirRenderInPlace = QStringLiteral("07_RInP");
    QString subdirStillExport = QStringLiteral("06_AI/IN");
    bool subdirCacheClipEnabled = true;
    bool subdirProxyEnabled = true;
    bool subdirGalleryEnabled = true;
    bool subdirOutputEnabled = true;
    bool subdirSubtitlesEnabled = true;
    bool subdirFootagesEnabled = true;
    bool subdirRenderInPlaceEnabled = true;
    bool subdirStillExportEnabled = true;

    QString status = QStringLiteral("idle");
    QString projectId;
    QString projectName;
    QString currentPage;
    QString projectRoot;
    QString volumeRoot;
    QString resolvedOutput;
    QString resolvedSubtitles;
    QString resolvedFootages;
    QString resolvedRenderInPlace;
    QString resolvedStillExport;

    bool suppressDialogRedirect = false;
};

static std::atomic<bool> g_initScheduled{false};
static bool g_installed = false;
static bool g_menuInstalled = false;
static bool g_bridgeBusy = false;
static bool g_pendingForceSync = false;

static PluginState g_state;
static QProcess *g_bridgeProc = nullptr;
static QByteArray g_stdoutBuf;
static QTimer *g_syncTimer = nullptr;
static QTimer *g_deliverBtnTimer = nullptr;
static QPointer<QLabel> g_toastLabel;
static QTimer *g_toastTimer = nullptr;
static QPointer<QPushButton> g_deliverResetBtn;

static QPointer<QAction> g_enableAct;
static QPointer<QAction> g_statusInfoAct;
static QPointer<QAction> g_rootInfoAct;
static QPointer<QAction> g_resetDeliverAct;
static QPointer<QAction> g_bindManualAct;
static QPointer<QAction> g_syncNowAct;
static QPointer<QAction> g_unbindAct;
static QPointer<QAction> g_openFootagesAct;
static QPointer<QAction> g_openOutputAct;
static QPointer<QAction> g_openRenderAct;
static QPointer<QAction> g_openStillAct;
static QPointer<QAction> g_openSubtitlesAct;

static QString g_lastCommandName;

static QString moduleDirPath() {
    wchar_t buf[32768] = {};
    HMODULE mod = g_selfModule;
    if (!mod) {
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&moduleDirPath),
            &mod);
    }
    if (mod) {
        DWORD len = GetModuleFileNameW(mod, buf, ARRAYSIZE(buf));
        if (len > 0 && len < ARRAYSIZE(buf)) {
            return QFileInfo(QString::fromWCharArray(buf, static_cast<int>(len))).absolutePath();
        }
    }
    return QCoreApplication::applicationDirPath();
}

static QString configDirPath() {
    QString base = qEnvironmentVariable("APPDATA");
    if (base.isEmpty()) {
        base = QDir::homePath() + QStringLiteral("/AppData/Roaming");
    }
    const QString full = QDir::cleanPath(base + QStringLiteral("/ResolveProjectPathLock"));
    QDir().mkpath(full);
    return full;
}

static QString configFilePath() {
    return configDirPath() + QStringLiteral("/config.json");
}

static QString logFilePath() {
    return configDirPath() + QStringLiteral("/plugin.log");
}

static void appendLog(const QString &line) {
    QFile f(logFilePath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    QTextStream out(&f);
    out.setCodec("UTF-8");
    out << QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd hh:mm:ss.zzz"))
        << " " << line << "\n";
    out.flush();
}

static bool locateBridgeCommand(QString &program, QStringList &args) {
    const QString modDir = moduleDirPath();
    const QString cfgDir = configDirPath();
    const QStringList exeCandidates = {
        modDir + QStringLiteral("/resolve_path_bridge.exe"),
        cfgDir + QStringLiteral("/resolve_path_bridge.exe"),
    };
    for (const QString &cand : exeCandidates) {
        if (QFileInfo::exists(cand)) {
            program = cand;
            args.clear();
            return true;
        }
    }
    const QStringList pyCandidates = {
        modDir + QStringLiteral("/resolve_path_bridge.py"),
        cfgDir + QStringLiteral("/resolve_path_bridge.py"),
    };
    for (const QString &pyScript : pyCandidates) {
        if (QFileInfo::exists(pyScript)) {
            QString pyExe = QStandardPaths::findExecutable(QStringLiteral("python"));
            if (pyExe.isEmpty()) pyExe = QStandardPaths::findExecutable(QStringLiteral("python3"));
            if (!pyExe.isEmpty()) {
                program = pyExe;
                args = QStringList() << QStringLiteral("-u") << pyScript;
                return true;
            }
        }
    }
    return false;
}

static void loadLocalConfig() {
    QFile f(configFilePath());
    if (!f.open(QIODevice::ReadOnly)) return;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return;
    const QJsonObject obj = doc.object();

    if (obj.contains("enabled")) g_state.enabled = obj.value("enabled").toBool(true);
    if (obj.contains("autoInferEnabled")) g_state.autoInferEnabled = obj.value("autoInferEnabled").toBool(true);
    if (obj.contains("offlineProtectEnabled")) g_state.offlineProtectEnabled = obj.value("offlineProtectEnabled").toBool(true);
    if (obj.contains("lockWorkingFolders")) g_state.lockWorkingFolders = obj.value("lockWorkingFolders").toBool(true);
    if (obj.contains("lockDeliverOutput")) g_state.lockDeliverOutput = obj.value("lockDeliverOutput").toBool(true);
    if (obj.contains("redirectFileDialogs")) g_state.redirectFileDialogs = obj.value("redirectFileDialogs").toBool(true);
    if (obj.contains("syncProxyLocation")) g_state.syncProxyLocation = obj.value("syncProxyLocation").toBool(true);

    const QJsonObject enabled = obj.value("subdirEnabled").toObject();
    g_state.subdirCacheClipEnabled = enabled.value("cacheClip").toBool(true);
    g_state.subdirProxyEnabled = enabled.value("proxy").toBool(true);
    g_state.subdirGalleryEnabled = enabled.value("gallery").toBool(true);
    g_state.subdirOutputEnabled = enabled.value("output").toBool(true);
    g_state.subdirSubtitlesEnabled = enabled.value("subtitles").toBool(true);
    g_state.subdirFootagesEnabled = enabled.value("footages").toBool(true);
    g_state.subdirRenderInPlaceEnabled = enabled.value("renderInPlace").toBool(true);
    g_state.subdirStillExportEnabled = enabled.value("stillExport").toBool(true);

    const QJsonObject sub = obj.value("subdirs").toObject();
    if (!sub.isEmpty()) {
        g_state.subdirCacheClip = sub.value("cacheClip").toString(QStringLiteral("10_Cache/CacheClip"));
        g_state.subdirProxy = sub.value("proxy").toString(QStringLiteral("10_Cache/Proxy"));
        g_state.subdirGallery = sub.value("gallery").toString(QStringLiteral("10_Cache/Gallery"));
        g_state.subdirOutput = sub.value("output").toString(QStringLiteral("09_Output"));
        g_state.subdirSubtitles = sub.value("subtitles").toString(QStringLiteral("08_Subtitles"));
        g_state.subdirFootages = sub.value("footages").toString(QStringLiteral("02_Footages"));
        g_state.subdirRenderInPlace = sub.value("renderInPlace").toString(QStringLiteral("07_RInP"));
        g_state.subdirStillExport = sub.value("stillExport").toString(QStringLiteral("06_AI/IN"));
    }
}

static void saveLocalConfig() {
    QJsonObject obj;
    QFile rf(configFilePath());
    if (rf.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(rf.readAll());
        if (doc.isObject()) obj = doc.object();
        rf.close();
    }

    obj["enabled"] = g_state.enabled;
    obj["autoInferEnabled"] = g_state.autoInferEnabled;
    obj["offlineProtectEnabled"] = g_state.offlineProtectEnabled;
    obj["lockWorkingFolders"] = g_state.lockWorkingFolders;
    obj["lockDeliverOutput"] = g_state.lockDeliverOutput;
    obj["redirectFileDialogs"] = g_state.redirectFileDialogs;
    obj["syncProxyLocation"] = g_state.syncProxyLocation;

    QJsonObject enabled;
    enabled["cacheClip"] = g_state.subdirCacheClipEnabled;
    enabled["proxy"] = g_state.subdirProxyEnabled;
    enabled["gallery"] = g_state.subdirGalleryEnabled;
    enabled["output"] = g_state.subdirOutputEnabled;
    enabled["subtitles"] = g_state.subdirSubtitlesEnabled;
    enabled["footages"] = g_state.subdirFootagesEnabled;
    enabled["renderInPlace"] = g_state.subdirRenderInPlaceEnabled;
    enabled["stillExport"] = g_state.subdirStillExportEnabled;
    obj["subdirEnabled"] = enabled;

    QJsonObject sub = obj.value("subdirs").toObject();
    sub["cacheClip"] = g_state.subdirCacheClip;
    sub["proxy"] = g_state.subdirProxy;
    sub["gallery"] = g_state.subdirGallery;
    sub["output"] = g_state.subdirOutput;
    sub["subtitles"] = g_state.subdirSubtitles;
    sub["footages"] = g_state.subdirFootages;
    sub["renderInPlace"] = g_state.subdirRenderInPlace;
    sub["stillExport"] = g_state.subdirStillExport;
    obj["subdirs"] = sub;

    QSaveFile wf(configFilePath());
    if (!wf.open(QIODevice::WriteOnly)) return;
    wf.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    wf.commit();
}

static void showToast(const QString &msg, int durationMs = 3800) {
    if (msg.trimmed().isEmpty()) return;
    QWidget *parent = QApplication::activeWindow();
    if (!parent) {
        const auto tops = QApplication::topLevelWidgets();
        for (QWidget *w : tops) {
            if (w && w->isVisible() && w->width() > 600 && w->height() > 400) {
                parent = w;
                break;
            }
        }
    }
    if (!parent) return;

    if (!g_toastLabel) {
        QLabel *lbl = new QLabel(parent);
        lbl->setProperty("_df_ppl_toast", true);
        lbl->setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        lbl->setAttribute(Qt::WA_ShowWithoutActivating, true);
        lbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        lbl->setStyleSheet(QStringLiteral(
            "QLabel {"
            "  background-color: rgba(12, 29, 40, 240);"
            "  color: #F3F8FB;"
            "  border: 1px solid rgba(56, 224, 198, 175);"
            "  border-radius: 8px;"
            "  padding: 10px 16px;"
            "  font-size: 13px;"
            "  font-weight: 500;"
            "}"));
        g_toastLabel = lbl;
    }

    g_toastLabel->setText(QString::fromUtf8("🔒 脏鱼路径锁：") + msg);
    g_toastLabel->adjustSize();

    const QPoint topRight = parent->mapToGlobal(QPoint(parent->width(), 0));
    const int x = topRight.x() - g_toastLabel->width() - 28;
    const int y = topRight.y() + 56;
    g_toastLabel->move(x, y);
    g_toastLabel->show();
    g_toastLabel->raise();

    if (!g_toastTimer) {
        g_toastTimer = new QTimer(QCoreApplication::instance());
        g_toastTimer->setSingleShot(true);
        QObject::connect(g_toastTimer, &QTimer::timeout, []() {
            if (g_toastLabel) g_toastLabel->hide();
        });
    }
    g_toastTimer->start(durationMs);
}

static QString statusLabelZh(const QString &st) {
    if (st == QLatin1String("online")) return QString::fromUtf8("已锁定（在线）");
    if (st == QLatin1String("offline_protected")) return QString::fromUtf8("离线保护中（已暂关缓存）");
    if (st == QLatin1String("unbound")) return QString::fromUtf8("待绑定（拖入主素材锚点目录中的素材自动识别）");
    if (st == QLatin1String("template_skipped")) return QString::fromUtf8("模板项目（已自动跳过）");
    if (st == QLatin1String("disabled")) return QString::fromUtf8("已暂停");
    return QString::fromUtf8("未检测到打开的项目");
}

static void refreshMenuInfo() {
    if (g_enableAct) g_enableAct->setChecked(g_state.enabled);
    if (g_statusInfoAct) {
        const QString pName = g_state.projectName.isEmpty() ? QString::fromUtf8("—") : g_state.projectName;
        g_statusInfoAct->setText(QString::fromUtf8("当前项目：%1  [%2]").arg(pName, statusLabelZh(g_state.status)));
    }
    if (g_rootInfoAct) {
        if (g_state.projectRoot.isEmpty()) {
            g_rootInfoAct->setText(QString::fromUtf8("绑定目录：未绑定"));
        } else {
            QString shortRoot = QDir::toNativeSeparators(g_state.projectRoot);
            if (shortRoot.length() > 54) {
                shortRoot = QString::fromUtf8("…") + shortRoot.right(52);
            }
            g_rootInfoAct->setText(QString::fromUtf8("绑定目录：%1").arg(shortRoot));
        }
    }
    if (g_resetDeliverAct) {
        const bool canResetDeliver = g_state.enabled && g_state.status == QLatin1String("online") &&
            g_state.subdirOutputEnabled && !g_state.resolvedOutput.isEmpty();
        g_resetDeliverAct->setEnabled(canResetDeliver);
    }
    if (g_unbindAct) {
        g_unbindAct->setEnabled(!g_state.projectId.isEmpty() && !g_state.projectRoot.isEmpty());
    }
    if (g_openFootagesAct) g_openFootagesAct->setEnabled(g_state.subdirFootagesEnabled);
    if (g_openOutputAct) g_openOutputAct->setEnabled(g_state.subdirOutputEnabled);
    if (g_openRenderAct) g_openRenderAct->setEnabled(g_state.subdirRenderInPlaceEnabled);
    if (g_openStillAct) g_openStillAct->setEnabled(g_state.subdirStillExportEnabled);
    if (g_openSubtitlesAct) g_openSubtitlesAct->setEnabled(g_state.subdirSubtitlesEnabled);
}

static void sendBridgeCommand(const QJsonObject &cmdObj);
static void updateDeliverResetOverlay();

static void requestResetDeliverTarget() {
    if (g_state.status != QLatin1String("online") || g_state.projectRoot.isEmpty()) {
        showToast(QString::fromUtf8("当前项目尚未绑定在线目录，无法指回导出目录"));
        return;
    }
    if (!g_state.subdirOutputEnabled || g_state.resolvedOutput.isEmpty()) {
        showToast(QString::fromUtf8("交付导出目录未启用"));
        return;
    }
    QJsonObject req;
    req["cmd"] = QStringLiteral("apply_deliver_target");
    req["targetDir"] = g_state.resolvedOutput;
    sendBridgeCommand(req);
}

static QWidget *findResolveMainWindow() {
    QWidget *best = nullptr;
    qint64 bestArea = 0;
    for (QWidget *w : QApplication::topLevelWidgets()) {
        if (!w || !w->isVisible() || w->width() < 800 || w->height() < 500) continue;
        const Qt::WindowType wt = w->windowType();
        if (wt == Qt::Dialog || wt == Qt::Sheet || wt == Qt::Popup ||
            wt == Qt::Tool || wt == Qt::ToolTip || wt == Qt::SplashScreen) {
            continue;
        }
        const qint64 area = static_cast<qint64>(w->width()) * static_cast<qint64>(w->height());
        if (area > bestArea) {
            bestArea = area;
            best = w;
        }
    }
    return best;
}

static QWidget *findDeliverHostContainer(QAbstractButton *browseBtn, QWidget *win) {
    if (!browseBtn || !win) return nullptr;
    QWidget *cur = browseBtn->parentWidget();
    QWidget *best = nullptr;
    for (int depth = 0; cur && cur != win && depth < 8; ++depth, cur = cur->parentWidget()) {
        if (!cur->isVisible()) return nullptr;
        const QPoint rel = browseBtn->mapTo(cur, QPoint(0, 0));
        if (rel.y() >= 34 && cur->width() >= browseBtn->width() + 40 &&
            cur->width() <= static_cast<int>(win->width() * 0.65)) {
            best = cur;
            break;
        }
    }
    return best;
}

static QAbstractButton *findDeliverBrowseButton(QWidget *win, QWidget **outHost) {
    if (outHost) *outHost = nullptr;
    if (!win) return nullptr;
    const int maxX = static_cast<int>(win->width() * 0.48);
    const int maxY = static_cast<int>(win->height() * 0.48);
    QAbstractButton *bestBtn = nullptr;
    QWidget *bestHost = nullptr;
    int bestScore = -1;

    const QList<QAbstractButton *> buttons = win->findChildren<QAbstractButton *>();
    for (QAbstractButton *btn : buttons) {
        if (!btn || !btn->isVisible()) continue;
        if (btn->property("_df_ppl_deliver_reset_btn").toBool()) continue;
        const int bw = btn->width();
        const int bh = btn->height();
        if (bw < 28 || bw > 180 || bh < 14 || bh > 46) continue;

        QString text = btn->text().trimmed();
        text.remove('&');
        text.remove(QStringLiteral("..."));
        text.remove(QString::fromUtf8("…"));
        text = text.trimmed().toLower();
        if (text != QLatin1String("browse") &&
            text != QString::fromUtf8("浏览") &&
            text != QString::fromUtf8("瀏覽")) {
            continue;
        }

        const QPoint topLeft = btn->mapTo(win, QPoint(0, 0));
        if (topLeft.x() < 0 || topLeft.y() < 0 || topLeft.x() > maxX || topLeft.y() > maxY) {
            continue;
        }

        QWidget *host = findDeliverHostContainer(btn, win);
        if (!host) continue;

        int score = 1000 - topLeft.y();
        const QList<QLineEdit *> edits = host->findChildren<QLineEdit *>();
        for (QLineEdit *ed : edits) {
            if (!ed || !ed->isVisible()) continue;
            const QPoint edPos = ed->mapTo(win, QPoint(0, 0));
            if (qAbs(edPos.y() - topLeft.y()) <= 16 && edPos.x() < topLeft.x()) {
                score += 500;
                break;
            }
        }
        if (score > bestScore) {
            bestScore = score;
            bestBtn = btn;
            bestHost = host;
        }
    }
    if (outHost) *outHost = bestHost;
    return bestBtn;
}

static void updateDeliverResetOverlay() {
    const bool shouldShow = g_state.enabled &&
        g_state.status == QLatin1String("online") &&
        g_state.subdirOutputEnabled &&
        !g_state.resolvedOutput.isEmpty() &&
        g_state.currentPage.compare(QLatin1String("deliver"), Qt::CaseInsensitive) == 0;

    if (!shouldShow) {
        if (g_deliverResetBtn) g_deliverResetBtn->hide();
        if (g_deliverBtnTimer && g_deliverBtnTimer->isActive()) g_deliverBtnTimer->stop();
        return;
    }

    QWidget *win = findResolveMainWindow();
    QWidget *host = nullptr;
    QAbstractButton *browseBtn = win ? findDeliverBrowseButton(win, &host) : nullptr;
    if (!win || !browseBtn || !host || QApplication::activeModalWidget() != nullptr) {
        if (g_deliverResetBtn) g_deliverResetBtn->hide();
        if (!g_deliverBtnTimer) {
            g_deliverBtnTimer = new QTimer(QCoreApplication::instance());
            g_deliverBtnTimer->setInterval(500);
            QObject::connect(g_deliverBtnTimer, &QTimer::timeout, []() {
                updateDeliverResetOverlay();
            });
        }
        if (!g_deliverBtnTimer->isActive()) g_deliverBtnTimer->start();
        return;
    }

    if (!g_deliverResetBtn || g_deliverResetBtn->parentWidget() != host) {
        if (g_deliverResetBtn) g_deliverResetBtn->deleteLater();
        auto *btn = new QPushButton(QString::fromUtf8("↩ 导出目录"), host);
        btn->setObjectName(QStringLiteral("DFPPLDeliverResetBtn"));
        btn->setProperty("_df_ppl_deliver_reset_btn", true);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setStyleSheet(QStringLiteral(
            "QPushButton {"
            "  background-color: rgba(24, 34, 40, 238);"
            "  color: #D9F2EE;"
            "  border: 1px solid rgba(56, 206, 184, 195);"
            "  border-radius: 12px;"
            "  font-size: 11px;"
            "  font-weight: 600;"
            "  padding: 0px 4px;"
            "}"
            "QPushButton:hover {"
            "  background-color: rgba(31, 118, 108, 248);"
            "  color: #FFFFFF;"
            "  border: 1px solid #4EEAD4;"
            "}"
            "QPushButton:pressed {"
            "  background-color: rgba(22, 88, 80, 250);"
            "}"
        ));
        QObject::connect(btn, &QPushButton::clicked, []() {
            requestResetDeliverTarget();
        });
        g_deliverResetBtn = btn;
    }

    g_deliverResetBtn->setToolTip(
        QString::fromUtf8("一键将交付输出位置指回项目导出目录：\n%1")
            .arg(QDir::toNativeSeparators(g_state.resolvedOutput)));

    const QPoint brTopLeft = browseBtn->mapTo(host, QPoint(0, 0));
    const int btnW = qBound(76, browseBtn->width(), 96);
    const int btnH = qBound(22, browseBtn->height(), 28);
    const int x = brTopLeft.x() + browseBtn->width() - btnW;
    int y = brTopLeft.y() - btnH - 10;

    int bestDy = 1000;
    int alignedY = y;
    const QList<QWidget *> siblings = host->findChildren<QWidget *>();
    for (QWidget *sib : siblings) {
        if (!sib || !sib->isVisible() || sib == browseBtn || sib == g_deliverResetBtn) continue;
        if (sib->width() < 80 || sib->height() < 16 || sib->height() > 36) continue;
        const QPoint sPos = sib->mapTo(host, QPoint(0, 0));
        const int dy = brTopLeft.y() - sPos.y();
        if (dy >= 20 && dy <= 52 && sPos.x() < brTopLeft.x() &&
            sPos.x() + sib->width() <= x + 4 && dy < bestDy) {
            bestDy = dy;
            alignedY = sPos.y() + (sib->height() - btnH) / 2;
        }
    }
    y = alignedY;
    if (y < 4 || x < 4) {
        g_deliverResetBtn->hide();
        return;
    }

    g_deliverResetBtn->setGeometry(x, y, btnW, btnH);
    g_deliverResetBtn->show();
    g_deliverResetBtn->raise();

    if (!g_deliverBtnTimer) {
        g_deliverBtnTimer = new QTimer(QCoreApplication::instance());
        g_deliverBtnTimer->setInterval(500);
        QObject::connect(g_deliverBtnTimer, &QTimer::timeout, []() {
            updateDeliverResetOverlay();
        });
    }
    if (!g_deliverBtnTimer->isActive()) {
        g_deliverBtnTimer->start();
    }
}

static void requestSync(bool force) {
    if (!g_state.enabled && !force) {
        g_state.status = QStringLiteral("disabled");
        refreshMenuInfo();
        updateDeliverResetOverlay();
        return;
    }
    if (g_bridgeBusy) {
        if (force) g_pendingForceSync = true;
        return;
    }
    QJsonObject req;
    req["cmd"] = QStringLiteral("sync");
    req["force"] = force;
    sendBridgeCommand(req);
}

static QString formatSizeBytes(qint64 bytes) {
    if (bytes >= 1024LL * 1024 * 1024) {
        return QString::number(bytes / (1024.0 * 1024.0 * 1024.0), 'f', 2) + QStringLiteral(" GB");
    }
    if (bytes >= 1024LL * 1024) {
        return QString::number(bytes / (1024.0 * 1024.0), 'f', 1) + QStringLiteral(" MB");
    }
    if (bytes >= 1024LL) {
        return QString::number(bytes / 1024.0, 'f', 1) + QStringLiteral(" KB");
    }
    return QString::number(bytes) + QStringLiteral(" B");
}

static void handleBridgeResponse(const QJsonObject &resp) {
    g_bridgeBusy = false;
    const QString cmd = g_lastCommandName;
    g_lastCommandName.clear();
    QWidget *parent = QApplication::activeWindow();

    if (cmd == QLatin1String("scan_orphans")) {
        const QJsonArray items = resp.value("items").toArray();
        if (items.isEmpty()) {
            QMessageBox::information(parent, QString::fromUtf8("清理本机残留缓存"),
                QString::fromUtf8("未在本机默认缓存目录（Videos\\CacheClip）中发现属于已绑定外置硬盘项目的残留缓存。"));
            return;
        }
        qint64 totalBytes = 0;
        QStringList lines;
        QJsonArray ids;
        for (const QJsonValue &v : items) {
            const QJsonObject it = v.toObject();
            const qint64 sz = static_cast<qint64>(it.value("sizeBytes").toDouble(0));
            totalBytes += sz;
            ids.append(it.value("projectId").toString());
            lines << QString::fromUtf8("• %1（%2）").arg(it.value("projectName").toString(), formatSizeBytes(sz));
        }
        const QString msg = QString::fromUtf8(
            "检测到 %1 个外置硬盘项目在本机残留的缓存（合计 %2）：\n\n%3\n\n确认删除这些本机残留缓存吗？（不会影响外置硬盘上的缓存）")
            .arg(items.size()).arg(formatSizeBytes(totalBytes), lines.join("\n"));
        if (QMessageBox::question(parent, QString::fromUtf8("清理本机残留缓存"), msg, QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes) {
            QJsonObject cleanReq;
            cleanReq["cmd"] = QStringLiteral("clean_orphans");
            cleanReq["projectIds"] = ids;
            sendBridgeCommand(cleanReq);
        }
        return;
    }

    if (cmd == QLatin1String("clean_orphans")) {
        const int cnt = resp.value("removedCount").toInt(0);
        const qint64 freed = static_cast<qint64>(resp.value("freedBytes").toDouble(0));
        showToast(QString::fromUtf8("已清理 %1 个本机残留缓存，释放 %2").arg(cnt).arg(formatSizeBytes(freed)));
        appendLog(QStringLiteral("CLEAN_ORPHANS count=%1 freed=%2").arg(cnt).arg(freed));
        return;
    }

    if (cmd == QLatin1String("scan_external_media")) {
        if (!resp.value("ok").toBool()) {
            QMessageBox::information(parent, QString::fromUtf8("检查项目外散落素材"),
                QString::fromUtf8("当前项目尚未绑定有效目录，暂时无法检查素材路径。"));
            return;
        }
        const QJsonArray items = resp.value("items").toArray();
        if (items.isEmpty()) {
            QMessageBox::information(parent, QString::fromUtf8("检查项目外散落素材"),
                QString::fromUtf8("所有素材均已规范存放在当前项目目录内。"));
            return;
        }
        QStringList paths;
        for (const QJsonValue &value : items) {
            paths << QDir::toNativeSeparators(value.toString());
        }
        const bool truncated = resp.value("truncated").toBool();
        QString message = QString::fromUtf8("发现 %1 个项目外散落素材，可直接一键挪入项目并自动重链接，避免脱机：\n\n%2")
            .arg(resp.value("count").toInt(items.size()))
            .arg(paths.mid(0, 25).join("\n"));
        if (paths.size() > 25 || truncated) {
            message += QString::fromUtf8("\n…（共 %1 个文件）").arg(resp.value("count").toInt(items.size()));
        }

        QMessageBox box(parent);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(QString::fromUtf8("检查项目外散落素材"));
        box.setText(message);

        const QString footageLabel = g_state.subdirFootages.isEmpty()
            ? QString::fromUtf8("主素材目录") : g_state.subdirFootages;
        const bool canUseFootageDir = g_state.subdirFootagesEnabled && !g_state.resolvedFootages.isEmpty();
        QPushButton *btnAuto = nullptr;
        if (canUseFootageDir) {
            btnAuto = box.addButton(QString::fromUtf8("一键挪到 %1").arg(footageLabel), QMessageBox::AcceptRole);
        }
        QPushButton *btnOther = box.addButton(QString::fromUtf8("挪到其他文件夹…"), QMessageBox::ActionRole);
        box.addButton(QString::fromUtf8("暂不处理"), QMessageBox::RejectRole);
        box.exec();

        QString targetDir;
        if (btnAuto && box.clickedButton() == btnAuto) {
            targetDir = g_state.resolvedFootages;
        } else if (box.clickedButton() == btnOther) {
            g_state.suppressDialogRedirect = true;
            targetDir = QFileDialog::getExistingDirectory(
                parent,
                QString::fromUtf8("选择外部散落素材的归位目录"),
                g_state.projectRoot);
            g_state.suppressDialogRedirect = false;
        }

        if (!targetDir.isEmpty()) {
            QJsonObject relocReq;
            relocReq["cmd"] = QStringLiteral("relocate_external_media");
            relocReq["projectId"] = g_state.projectId;
            relocReq["targetDir"] = targetDir;
            relocReq["files"] = items;
            sendBridgeCommand(relocReq);
        }
        return;
    }

    if (cmd == QLatin1String("relocate_external_media")) {
        if (!resp.value("ok").toBool()) {
            QMessageBox::critical(parent, QString::fromUtf8("外部散落素材归位结果"),
                QString::fromUtf8("归位失败：%1").arg(resp.value("error").toString()));
        } else {
            const int moved = resp.value("movedCount").toInt();
            const int relinked = resp.value("relinkedCount").toInt();
            const QString targetDir = QDir::toNativeSeparators(resp.value("targetDir").toString());
            const int failedCount = resp.value("failed").toArray().size();
            QString msg = QString::fromUtf8("已将 %1 个散落素材移动到：\n%2\n\n已自动重链接媒体池片段数：%3")
                .arg(moved).arg(targetDir).arg(relinked);
            if (failedCount > 0) {
                msg += QString::fromUtf8("\n（另有 %1 个文件移动失败，请检查权限）").arg(failedCount);
            }
            QMessageBox::information(parent, QString::fromUtf8("外部散落素材归位结果"), msg);
        }
        return;
    }

    if (cmd == QLatin1String("apply_deliver_target")) {
        if (resp.value("ok").toBool()) {
            const QString targetDir = resp.value("targetDir").toString();
            const QString folderName = QFileInfo(targetDir).fileName();
            showToast(QString::fromUtf8("已将交付输出目录指回：%1").arg(folderName.isEmpty() ? targetDir : folderName));
            appendLog(QStringLiteral("DELIVER_TARGET_RESET -> ") + targetDir);
        } else {
            const QString err = resp.value("error").toString();
            if (err == QLatin1String("not_on_deliver_page")) {
                showToast(QString::fromUtf8("请先切换到交付页，再点击指回项目导出目录"));
            } else {
                showToast(QString::fromUtf8("指回项目导出目录失败，请确认当前项目已绑定"));
            }
            appendLog(QStringLiteral("DELIVER_TARGET_RESET_FAILED err=") + err);
        }
        return;
    }

    if (cmd == QLatin1String("unbind_current")) {
        g_state.projectRoot.clear();
        g_state.volumeRoot.clear();
        g_state.status = QStringLiteral("unbound");
        refreshMenuInfo();
        updateDeliverResetOverlay();
        showToast(QString::fromUtf8("已解除当前项目路径绑定"));
        return;
    }

    if (cmd == QLatin1String("sync") || cmd == QLatin1String("bind_manual")) {
        const QString prevProjId = g_state.projectId;
        const QString prevStatus = g_state.status;

        g_state.status = resp.value("status").toString(QStringLiteral("idle"));
        g_state.projectId = resp.value("projectId").toString();
        g_state.projectName = resp.value("projectName").toString();
        g_state.currentPage = resp.value("currentPage").toString();
        g_state.projectRoot = resp.value("projectRoot").toString();
        g_state.volumeRoot = resp.value("volumeRoot").toString();

        const QJsonObject subdirs = resp.value("subdirs").toObject();
        g_state.resolvedOutput = subdirs.value("output").toString();
        g_state.resolvedSubtitles = subdirs.value("subtitles").toString();
        g_state.resolvedFootages = subdirs.value("footages").toString();
        g_state.resolvedRenderInPlace = subdirs.value("renderInPlace").toString();
        g_state.resolvedStillExport = subdirs.value("stillExport").toString();

        const QJsonArray changed = resp.value("changedSettings").toArray();
        if (!changed.isEmpty() || prevStatus != g_state.status || prevProjId != g_state.projectId) {
            QStringList chList;
            for (const QJsonValue &v : changed) chList << v.toString();
            appendLog(QStringLiteral("SYNC status=%1 proj=%2 root=%3 changed=[%4]")
                .arg(g_state.status, g_state.projectName, g_state.projectRoot, chList.join(", ")));
        }

        const QString toast = resp.value("toast").toString();
        if (!toast.isEmpty()) {
            showToast(toast);
        }

        if (g_syncTimer) {
            const int desiredMs = (g_state.status == QLatin1String("unbound")) ? 2000 : 3000;
            if (g_syncTimer->interval() != desiredMs) {
                g_syncTimer->setInterval(desiredMs);
            }
        }

        refreshMenuInfo();
        updateDeliverResetOverlay();
    }

    if (g_pendingForceSync) {
        g_pendingForceSync = false;
        requestSync(true);
    }
}

static bool ensureBridgeRunning() {
    if (g_bridgeProc && g_bridgeProc->state() == QProcess::Running) {
        return true;
    }
    QString program;
    QStringList args;
    if (!locateBridgeCommand(program, args)) {
        appendLog(QStringLiteral("BRIDGE_MISSING dir=%1").arg(moduleDirPath()));
        return false;
    }

    if (!g_bridgeProc) {
        g_bridgeProc = new QProcess(QCoreApplication::instance());
        QObject::connect(g_bridgeProc, &QProcess::readyReadStandardOutput, []() {
            if (!g_bridgeProc) return;
            g_stdoutBuf.append(g_bridgeProc->readAllStandardOutput());
            while (true) {
                const int nl = g_stdoutBuf.indexOf('\n');
                if (nl < 0) break;
                const QByteArray line = g_stdoutBuf.left(nl).trimmed();
                g_stdoutBuf.remove(0, nl + 1);
                if (line.isEmpty()) continue;
                QJsonParseError err{};
                const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
                if (err.error == QJsonParseError::NoError && doc.isObject()) {
                    handleBridgeResponse(doc.object());
                } else {
                    g_bridgeBusy = false;
                }
            }
        });
        QObject::connect(g_bridgeProc,
                         QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                         [](int code, QProcess::ExitStatus) {
                             g_bridgeBusy = false;
                             appendLog(QStringLiteral("BRIDGE_EXIT code=%1").arg(code));
                         });
    }

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
    env.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
    env.insert(QStringLiteral("RESOLVE_INSTALL_DIR"), QCoreApplication::applicationDirPath());
    g_bridgeProc->setProcessEnvironment(env);

    g_bridgeProc->start(program, args);
    if (!g_bridgeProc->waitForStarted(3500)) {
        appendLog(QStringLiteral("BRIDGE_START_FAILED program=%1").arg(program));
        return false;
    }
    appendLog(QStringLiteral("BRIDGE_STARTED %1").arg(program));
    return true;
}

static void sendBridgeCommand(const QJsonObject &cmdObj) {
    if (!ensureBridgeRunning()) return;
    g_bridgeBusy = true;
    g_lastCommandName = cmdObj.value("cmd").toString();
    QByteArray line = QJsonDocument(cmdObj).toJson(QJsonDocument::Compact);
    line.append('\n');
    g_bridgeProc->write(line);
}

static bool pathIsInsideRoot(const QString &candidate, const QString &root) {
    if (candidate.isEmpty() || root.isEmpty()) return false;
    const QString c = QDir::cleanPath(candidate).toLower();
    const QString r = QDir::cleanPath(root).toLower();
    return c == r || c.startsWith(r + QLatin1Char('/'));
}

static void openProjectFolder(const QString &label, const QString &path) {
    if (g_state.status != QLatin1String("online") || path.isEmpty() || !QDir(path).exists()) {
        QMessageBox::information(
            QApplication::activeWindow(),
            QString::fromUtf8("在资源管理器中打开项目目录"),
            g_state.projectRoot.isEmpty()
                ? QString::fromUtf8("当前项目尚未绑定目录。")
                : QString::fromUtf8("%1当前不可用，请确认项目目录在线。\n%2").arg(label, QDir::toNativeSeparators(path)));
        return;
    }
    const QString nativePath = QDir::toNativeSeparators(path);
    const std::wstring wpath = nativePath.toStdWString();
    const HINSTANCE res = ShellExecuteW(nullptr, L"open", wpath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(res) <= 32) {
        QMessageBox::information(
            QApplication::activeWindow(),
            QString::fromUtf8("在资源管理器中打开项目目录"),
            QString::fromUtf8("无法打开%1。\n%2").arg(label, nativePath));
    }
}

// ============================================================
// Windows Qt QFileDialog 智能默认目录重定向
// ============================================================

static bool isStillExportWin(const QString &combined, const QStringList &filters) {
    static const QRegularExpression excluded(
        QStringLiteral(R"(subtitle|caption|字幕|\b(srt|vtt|ass|edl|xml|fcpxml|aaf|drp|drt|otio|mp4|mov|mxf|avi|mkv)\b)"));
    if (excluded.match(combined).hasMatch()) return false;
    static const QRegularExpression imageExt(
        QStringLiteral(R"(\b(png|jpg|jpeg|tif|tiff|dpx|exr|bmp|tga|j2c|cin|drx)\b)"));
    for (const QString &f : filters) {
        const QString lower = f.toLower();
        if (excluded.match(lower).hasMatch()) return false;
        if (imageExt.match(lower).hasMatch()) return true;
    }
    return combined.contains(QStringLiteral("still")) || combined.contains(QString::fromUtf8("静帧")) ||
           combined.contains(QStringLiteral("current frame")) || combined.contains(QString::fromUtf8("当前帧"));
}

static QString pickQtDialogTargetDirectory(QFileDialog *dlg) {
    if (!dlg || !g_state.enabled || !g_state.redirectFileDialogs || g_state.suppressDialogRedirect) {
        return QString();
    }
    if (g_state.status != QLatin1String("online") || g_state.projectRoot.isEmpty()) {
        return QString();
    }
    const bool isOpen = (dlg->acceptMode() == QFileDialog::AcceptOpen);
    const bool dirOnly = (dlg->fileMode() == QFileDialog::Directory || dlg->fileMode() == QFileDialog::DirectoryOnly);
    const QString title = dlg->windowTitle().toLower();
    const QStringList filters = dlg->nameFilters();
    const QString combined = (title + QLatin1Char(' ') + filters.join(QLatin1Char(' '))).toLower();
    const QString currentDir = dlg->directory().absolutePath();

    if (isOpen && (combined.contains(QStringLiteral("relink")) || combined.contains(QString::fromUtf8("重新链接")) ||
                   combined.contains(QString::fromUtf8("重新连接")) || combined.contains(QString::fromUtf8("重新定位")))) {
        return g_state.projectRoot;
    }

    if (g_state.currentPage.compare(QLatin1String("deliver"), Qt::CaseInsensitive) == 0) {
        if (!combined.contains(QStringLiteral("subtitle")) && !combined.contains(QString::fromUtf8("字幕")) &&
            !combined.contains(QStringLiteral(".srt")) && !combined.contains(QStringLiteral(".ass")) &&
            !combined.contains(QStringLiteral("caption"))) {
            const bool stillDlg = !isOpen && isStillExportDialog(combined, filters);
            if (!stillDlg) {
                return QString();
            }
        }
    }

    if (isOpen && dirOnly && g_state.currentPage != QLatin1String("deliver")) {
        const bool excluded = combined.contains(QStringLiteral("subtitle")) || combined.contains(QString::fromUtf8("字幕")) ||
            combined.contains(QStringLiteral("import")) || combined.contains(QStringLiteral("relink")) ||
            combined.contains(QStringLiteral("media")) || combined.contains(QStringLiteral("storage")) ||
            combined.contains(QString::fromUtf8("导入")) || combined.contains(QString::fromUtf8("重新链接")) ||
            combined.contains(QString::fromUtf8("媒体")) || combined.contains(QString::fromUtf8("存储")) ||
            combined.contains(QString::fromUtf8("素材"));
        const bool explicitRip = combined.contains(QStringLiteral("render in place")) ||
            combined.contains(QStringLiteral("renderinplace")) || combined.contains(QString::fromUtf8("原位渲染"));
        const bool targetPrompt = combined.contains(QStringLiteral("target directory")) ||
            combined.contains(QStringLiteral("select folder")) || combined.contains(QString::fromUtf8("目标文件夹")) ||
            combined.contains(QString::fromUtf8("选择文件夹")) || combined.contains(QString::fromUtf8("文件目标"));
        if (g_state.subdirRenderInPlaceEnabled && !excluded && (explicitRip || targetPrompt)) {
            if (!g_state.resolvedRenderInPlace.isEmpty() && !pathIsInsideRoot(currentDir, g_state.resolvedRenderInPlace)) {
                QDir().mkpath(g_state.resolvedRenderInPlace);
                return g_state.resolvedRenderInPlace;
            }
            return QString();
        }
    }

    const bool stillExport = !isOpen && isStillExportWin(combined, filters);
    if (stillExport) {
        if (!g_state.subdirStillExportEnabled || g_state.resolvedStillExport.isEmpty()) return QString();
        if (pathIsInsideRoot(currentDir, g_state.resolvedStillExport)) return QString();
        QDir().mkpath(g_state.resolvedStillExport);
        return g_state.resolvedStillExport;
    }

    if (!isOpen) {
        const QStringList backupExts = {
            QStringLiteral(".drp"), QStringLiteral(".drt"), QStringLiteral(".xml"),
            QStringLiteral(".fcpxml"), QStringLiteral(".edl"), QStringLiteral(".otio"), QStringLiteral(".aaf")
        };
        for (const QString &ext : backupExts) {
            if (combined.contains(ext)) return g_state.projectRoot;
        }
        const QStringList backupHeaders = {
            QStringLiteral("export project"), QStringLiteral("save project"), QStringLiteral("export timeline"),
            QString::fromUtf8("导出项目"), QString::fromUtf8("导出工程"), QString::fromUtf8("保存项目"),
            QString::fromUtf8("保存工程"), QString::fromUtf8("导出时间线"), QString::fromUtf8("项目备份")
        };
        for (const QString &kw : backupHeaders) {
            if (title.contains(kw)) return g_state.projectRoot;
        }
    }

    if (pathIsInsideRoot(currentDir, g_state.projectRoot)) {
        return QString();
    }

    if (combined.contains(QStringLiteral("subtitle")) || combined.contains(QString::fromUtf8("字幕")) ||
        combined.contains(QStringLiteral(".srt")) || combined.contains(QStringLiteral(".ass")) ||
        combined.contains(QStringLiteral("caption"))) {
        if (!g_state.subdirSubtitlesEnabled) return QString();
        if (!g_state.resolvedSubtitles.isEmpty() && QDir(g_state.resolvedSubtitles).exists()) {
            return g_state.resolvedSubtitles;
        }
        return g_state.projectRoot;
    }

    if (isOpen && !dirOnly && g_state.subdirFootagesEnabled && g_state.currentPage != QLatin1String("deliver")) {
        if (!g_state.resolvedFootages.isEmpty() && QDir(g_state.resolvedFootages).exists()) {
            return g_state.resolvedFootages;
        }
        return g_state.projectRoot;
    }

    if (!isOpen) {
        if (!g_state.subdirOutputEnabled) return QString();
        if (!g_state.resolvedOutput.isEmpty()) {
            QDir().mkpath(g_state.resolvedOutput);
            return g_state.resolvedOutput;
        }
        return g_state.projectRoot;
    }

    return QString();
}

class DialogRedirectFilter : public QObject {
public:
    explicit DialogRedirectFilter(QObject *parent = nullptr) : QObject(parent) {}

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (event && event->type() == QEvent::Show) {
            if (auto *dlg = qobject_cast<QFileDialog *>(watched)) {
                if (!dlg->property("_df_ppl_redirected").toBool()) {
                    dlg->setProperty("_df_ppl_redirected", true);
                    const QString target = pickQtDialogTargetDirectory(dlg);
                    if (!target.isEmpty()) {
                        dlg->setDirectory(target);
                        appendLog(QStringLiteral("DIALOG_REDIRECT -> ") + target);
                    }
                }
            }
        }
        return QObject::eventFilter(watched, event);
    }
};

class DeviceChangeFilter : public QAbstractNativeEventFilter {
public:
    bool nativeEventFilter(const QByteArray &eventType, void *message, long *) override {
        if (eventType != "windows_generic_MSG" && eventType != "windows_dispatcher_MSG") {
            return false;
        }
        MSG *msg = static_cast<MSG *>(message);
        if (msg && msg->message == WM_DEVICECHANGE) {
            if (msg->wParam == DBT_DEVICEARRIVAL || msg->wParam == DBT_DEVICEREMOVECOMPLETE) {
                appendLog(msg->wParam == DBT_DEVICEARRIVAL
                    ? QStringLiteral("VOLUME_MOUNTED")
                    : QStringLiteral("VOLUME_UNMOUNTED"));
                QTimer::singleShot(800, QCoreApplication::instance(), []() {
                    requestSync(false);
                });
            }
        }
        return false;
    }
};

static DialogRedirectFilter *g_dialogFilter = nullptr;
static DeviceChangeFilter *g_deviceFilter = nullptr;

// ============================================================
// 深海玻璃风设置弹窗（Qt 原生跨平台实现）
// ============================================================

static void openSettingsDialog() {
    QDialog dlg(QApplication::activeWindow());
    dlg.setWindowTitle(QString::fromUtf8("脏鱼项目路径锁"));
    dlg.setFixedSize(656, 760);
    dlg.setWindowFlag(Qt::WindowContextHelpButtonHint, false);

    dlg.setStyleSheet(QStringLiteral(
        "QDialog {"
        "  background: qlineargradient(x1:0, y1:0, x2:0.2, y2:1, stop:0 #0F2634, stop:0.5 #091721, stop:1 #07121B);"
        "  color: #F4F9FC;"
        "  font-family: 'Microsoft YaHei UI', 'Segoe UI', sans-serif;"
        "}"
        "QFrame#bannerCard {"
        "  background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 rgba(32,68,86,210), stop:0.55 rgba(18,44,58,200), stop:1 rgba(24,78,88,215));"
        "  border: 1px solid rgba(145,235,242,110);"
        "  border-radius: 14px;"
        "}"
        "QFrame#glassCard {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 rgba(24,50,66,185), stop:1 rgba(13,28,39,205));"
        "  border: 1px solid rgba(145,235,242,88);"
        "  border-radius: 14px;"
        "}"
        "QLineEdit {"
        "  background-color: rgba(8, 19, 28, 190);"
        "  color: #F4F9FC;"
        "  border: 1px solid rgba(120, 210, 224, 90);"
        "  border-radius: 8px;"
        "  padding: 5px 10px;"
        "  font-size: 12px;"
        "}"
        "QLineEdit:focus {"
        "  border: 1px solid #26D8BA;"
        "}"
        "QLineEdit:disabled {"
        "  background-color: rgba(8, 19, 28, 85);"
        "  color: rgba(180, 204, 216, 100);"
        "  border: 1px solid rgba(120, 210, 224, 38);"
        "}"
        "QCheckBox {"
        "  color: #F4F9FC;"
        "  font-size: 12px;"
        "  spacing: 8px;"
        "}"
        "QCheckBox::indicator {"
        "  width: 18px;"
        "  height: 18px;"
        "  border-radius: 5px;"
        "  border: 1px solid rgba(130, 222, 232, 130);"
        "  background-color: rgba(10, 24, 34, 180);"
        "}"
        "QCheckBox::indicator:checked {"
        "  background-color: #20C6A8;"
        "  border: 1px solid #6CF5DE;"
        "}"
        "QPushButton#pillLink {"
        "  background-color: rgba(25, 62, 78, 190);"
        "  color: #9EEFE2;"
        "  border: 1px solid rgba(90, 228, 208, 120);"
        "  border-radius: 11px;"
        "  padding: 3px 12px;"
        "  font-size: 11px;"
        "  font-weight: 600;"
        "}"
        "QPushButton#pillLink:hover {"
        "  background-color: rgba(34, 88, 106, 220);"
        "  color: #FFFFFF;"
        "}"
        "QPushButton#secondaryBtn {"
        "  background-color: rgba(28, 52, 66, 190);"
        "  color: #DCEAF0;"
        "  border: 1px solid rgba(140, 210, 224, 95);"
        "  border-radius: 10px;"
        "  padding: 8px 20px;"
        "  font-size: 13px;"
        "}"
        "QPushButton#secondaryBtn:hover {"
        "  background-color: rgba(38, 68, 86, 220);"
        "}"
        "QPushButton#primaryBtn {"
        "  background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #1BB79B, stop:1 #28DFC0);"
        "  color: #062126;"
        "  border: 1px solid #7BF8E3;"
        "  border-radius: 10px;"
        "  padding: 8px 22px;"
        "  font-size: 13px;"
        "  font-weight: 700;"
        "}"
        "QPushButton#primaryBtn:hover {"
        "  background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #23CBAE, stop:1 #38F0D1);"
        "}"));

    auto *rootLayout = new QVBoxLayout(&dlg);
    rootLayout->setContentsMargins(18, 16, 18, 16);
    rootLayout->setSpacing(12);

    // 1. 顶部品牌横幅
    auto *banner = new QFrame(&dlg);
    banner->setObjectName(QStringLiteral("bannerCard"));
    banner->setFixedHeight(92);
    auto *bannerLayout = new QHBoxLayout(banner);
    bannerLayout->setContentsMargins(16, 12, 16, 12);
    bannerLayout->setSpacing(14);

    auto *avatarLbl = new QLabel(banner);
    avatarLbl->setFixedSize(64, 64);
    QPixmap avatarPix;
    avatarPix.loadFromData(kDirtyFishAvatarPng, static_cast<unsigned int>(kDirtyFishAvatarPngLen), "PNG");
    if (!avatarPix.isNull()) {
        avatarLbl->setPixmap(avatarPix.scaled(64, 64, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
    }
    avatarLbl->setStyleSheet(QStringLiteral("border: 1px solid rgba(95,238,218,160); border-radius: 12px; background: #0C1F2B;"));
    bannerLayout->addWidget(avatarLbl);

    auto *titleCol = new QVBoxLayout();
    titleCol->setSpacing(6);
    auto *titleRow = new QHBoxLayout();
    titleRow->setSpacing(10);
    auto *titleLbl = new QLabel(QString::fromUtf8("脏鱼项目路径锁"), banner);
    titleLbl->setStyleSheet(QStringLiteral("font-size: 18px; font-weight: 700; color: #F4F9FC; background: transparent;"));
    titleRow->addWidget(titleLbl);

    auto *badgeBtn = new QPushButton(QString::fromUtf8("Made By 脏鱼_FantaSkyChaos"), banner);
    badgeBtn->setObjectName(QStringLiteral("pillLink"));
    badgeBtn->setCursor(Qt::PointingHandCursor);
    badgeBtn->setToolTip(QString::fromUtf8("访问 脏鱼_FantaSkyChaos 的 B 站主页"));
    QObject::connect(badgeBtn, &QPushButton::clicked, []() {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://space.bilibili.com/2139948")));
    });
    titleRow->addWidget(badgeBtn);
    titleRow->addStretch();
    titleCol->addLayout(titleRow);

    auto *subLbl = new QLabel(QString::fromUtf8("一次设置，通用于你的所有项目；所有子目录均相对于当前项目根目录。"), banner);
    subLbl->setStyleSheet(QStringLiteral("font-size: 12px; color: #9EB8C6; background: transparent;"));
    titleCol->addWidget(subLbl);
    bannerLayout->addLayout(titleCol);
    rootLayout->addWidget(banner);

    // 2. 目录模板卡片
    auto *dirsCard = new QFrame(&dlg);
    dirsCard->setObjectName(QStringLiteral("glassCard"));
    auto *dirsLayout = new QVBoxLayout(dirsCard);
    dirsLayout->setContentsMargins(16, 12, 16, 14);
    dirsLayout->setSpacing(8);

    auto makeHeader = [](const QString &title, const QString &hint, const QString &accentHex, QWidget *parent) {
        auto *row = new QHBoxLayout();
        auto *bar = new QFrame(parent);
        bar->setFixedSize(4, 16);
        bar->setStyleSheet(QStringLiteral("background-color: %1; border-radius: 2px;").arg(accentHex));
        auto *t = new QLabel(title, parent);
        t->setStyleSheet(QStringLiteral("font-size: 14px; font-weight: 700; color: #F4F9FC; background: transparent;"));
        auto *h = new QLabel(hint, parent);
        h->setStyleSheet(QStringLiteral("font-size: 11px; color: #9EB8C6; background: transparent;"));
        row->addWidget(bar);
        row->addSpacing(6);
        row->addWidget(t);
        row->addStretch();
        row->addWidget(h);
        return row;
    };
    dirsLayout->addLayout(makeHeader(
        QString::fromUtf8("目录模板"), QString::fromUtf8("勾选启用 · 相对项目根目录"),
        QStringLiteral("#26D8BA"), dirsCard));

    auto *grid = new QGridLayout();
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(7);

    struct DirRowHandles {
        QCheckBox *cb = nullptr;
        QLineEdit *ed = nullptr;
    };
    auto addDirRow = [&](int row, const QString &label, const QString &val, bool checked, bool isAnchor = false) -> DirRowHandles {
        auto *cb = new QCheckBox(label, dirsCard);
        cb->setChecked(checked);
        cb->setMinimumWidth(220);
        auto *ed = new QLineEdit(val, dirsCard);
        ed->setEnabled(checked);
        if (isAnchor) {
            cb->setStyleSheet(QStringLiteral(
                "QCheckBox { color: #FFD9AC; font-weight: 700; }"
                "QCheckBox::indicator { border: 1px solid rgba(255, 168, 76, 170); background-color: rgba(42, 24, 11, 200); }"
                "QCheckBox::indicator:checked { background-color: #F59430; border: 1px solid #FFD8A0; }"
            ));
            ed->setStyleSheet(QStringLiteral(
                "QLineEdit {"
                "  background-color: rgba(66, 36, 14, 210);"
                "  color: #FFD9AC;"
                "  font-weight: 700;"
                "  border: 1px solid rgba(255, 168, 76, 165);"
                "  border-radius: 7px;"
                "  padding: 5px 10px;"
                "}"
                "QLineEdit:disabled { color: rgba(255, 217, 172, 95); background-color: rgba(42, 24, 11, 100); }"
            ));
        }
        QObject::connect(cb, &QCheckBox::toggled, ed, &QLineEdit::setEnabled);
        grid->addWidget(cb, row, 0);
        grid->addWidget(ed, row, 1);
        return {cb, ed};
    };

    // 按项目目录编号升序排列，主素材锚点（02_Footages）置顶并用暖橙色高亮标识
    auto rFootages = addDirRow(0, QString::fromUtf8("主素材锚点 (Footages)"), g_state.subdirFootages, g_state.subdirFootagesEnabled, true);
    auto rStill = addDirRow(1, QString::fromUtf8("静帧导出 (Still Export)"), g_state.subdirStillExport, g_state.subdirStillExportEnabled);
    auto rRender = addDirRow(2, QString::fromUtf8("原位渲染 (Render in Place)"), g_state.subdirRenderInPlace, g_state.subdirRenderInPlaceEnabled);
    auto rSubtitles = addDirRow(3, QString::fromUtf8("字幕弹窗 (Subtitles)"), g_state.subdirSubtitles, g_state.subdirSubtitlesEnabled);
    auto rOutput = addDirRow(4, QString::fromUtf8("交付导出 (Deliver)"), g_state.subdirOutput, g_state.subdirOutputEnabled);
    auto rCache = addDirRow(5, QString::fromUtf8("缓存目录 (CacheClip)"), g_state.subdirCacheClip, g_state.subdirCacheClipEnabled);
    auto rProxy = addDirRow(6, QString::fromUtf8("代理媒体 (Proxy)"), g_state.subdirProxy, g_state.subdirProxyEnabled);
    auto rGallery = addDirRow(7, QString::fromUtf8("画廊静帧 (Gallery)"), g_state.subdirGallery, g_state.subdirGalleryEnabled);
    dirsLayout->addLayout(grid);
    rootLayout->addWidget(dirsCard);

    // 3. 智能行为开关卡片
    auto *behCard = new QFrame(&dlg);
    behCard->setObjectName(QStringLiteral("glassCard"));
    auto *behLayout = new QVBoxLayout(behCard);
    behLayout->setContentsMargins(16, 12, 16, 14);
    behLayout->setSpacing(9);
    behLayout->addLayout(makeHeader(
        QString::fromUtf8("智能行为开关"), QString::fromUtf8("自动化保护与弹窗路由"),
        QStringLiteral("#F59430"), behCard));

    auto addBeh = [&](const QString &text, bool checked) -> QCheckBox * {
        auto *cb = new QCheckBox(text, behCard);
        cb->setChecked(checked);
        behLayout->addWidget(cb);
        return cb;
    };
    auto *cbAutoInfer = addBeh(QString::fromUtf8("自动从主素材锚点目录反推项目根目录（跳过模板与全局音效/图片库）"), g_state.autoInferEnabled);
    auto *cbOffline = addBeh(QString::fromUtf8("外置硬盘未连接时自动暂关渲染缓存（插盘后自动归位并恢复）"), g_state.offlineProtectEnabled);
    auto *cbDeliver = addBeh(QString::fromUtf8("首次进入交付页自动指向项目导出目录（之后尊重手动修改）"), g_state.lockDeliverOutput);
    auto *cbDialog = addBeh(QString::fromUtf8("系统保存/打开弹窗默认定位到当前项目对应目录"), g_state.redirectFileDialogs);
    rootLayout->addWidget(behCard);

    // 4. 底部操作栏
    auto *footRow = new QHBoxLayout();
    auto *footLbl = new QLabel(QString::fromUtf8("脏鱼 · DaVinci Resolve 工作流工具"), &dlg);
    footLbl->setStyleSheet(QStringLiteral("font-size: 11px; color: #9EB8C6; background: transparent;"));
    footRow->addWidget(footLbl);
    footRow->addStretch();

    auto *cancelBtn = new QPushButton(QString::fromUtf8("取消"), &dlg);
    cancelBtn->setObjectName(QStringLiteral("secondaryBtn"));
    QObject::connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);

    auto *saveBtn = new QPushButton(QString::fromUtf8("保存并立即同步"), &dlg);
    saveBtn->setObjectName(QStringLiteral("primaryBtn"));
    saveBtn->setDefault(true);
    QObject::connect(saveBtn, &QPushButton::clicked, &dlg, &QDialog::accept);

    footRow->addWidget(cancelBtn);
    footRow->addSpacing(8);
    footRow->addWidget(saveBtn);
    rootLayout->addLayout(footRow);

    if (dlg.exec() == QDialog::Accepted) {
        g_state.subdirCacheClip = rCache.ed->text().trimmed();
        g_state.subdirProxy = rProxy.ed->text().trimmed();
        g_state.subdirGallery = rGallery.ed->text().trimmed();
        g_state.subdirOutput = rOutput.ed->text().trimmed();
        g_state.subdirSubtitles = rSubtitles.ed->text().trimmed();
        g_state.subdirFootages = rFootages.ed->text().trimmed();
        g_state.subdirRenderInPlace = rRender.ed->text().trimmed();
        g_state.subdirStillExport = rStill.ed->text().trimmed();

        g_state.subdirCacheClipEnabled = rCache.cb->isChecked();
        g_state.subdirProxyEnabled = rProxy.cb->isChecked();
        g_state.subdirGalleryEnabled = rGallery.cb->isChecked();
        g_state.subdirOutputEnabled = rOutput.cb->isChecked();
        g_state.subdirSubtitlesEnabled = rSubtitles.cb->isChecked();
        g_state.subdirFootagesEnabled = rFootages.cb->isChecked();
        g_state.subdirRenderInPlaceEnabled = rRender.cb->isChecked();
        g_state.subdirStillExportEnabled = rStill.cb->isChecked();

        g_state.autoInferEnabled = cbAutoInfer->isChecked();
        g_state.offlineProtectEnabled = cbOffline->isChecked();
        g_state.lockDeliverOutput = cbDeliver->isChecked();
        g_state.redirectFileDialogs = cbDialog->isChecked();

        saveLocalConfig();
        requestSync(true);
        showToast(QString::fromUtf8("设置已保存并立即同步"));
    }
}

static void bindCurrentProjectManually() {
    QWidget *parent = QApplication::activeWindow();
    const QString startDir = g_state.projectRoot.isEmpty() ? QDir::homePath() : g_state.projectRoot;
    g_state.suppressDialogRedirect = true;
    const QString chosen = QFileDialog::getExistingDirectory(
        parent,
        QString::fromUtf8("选择当前项目的根目录（包含已配置目录模板的文件夹）"),
        startDir);
    g_state.suppressDialogRedirect = false;

    if (chosen.isEmpty()) return;
    QJsonObject req;
    req["cmd"] = QStringLiteral("bind_manual");
    req["projectId"] = g_state.projectId;
    req["projectName"] = g_state.projectName;
    req["projectRoot"] = QDir::toNativeSeparators(chosen);
    sendBridgeCommand(req);
    showToast(QString::fromUtf8("已手动绑定项目目录：") + QFileInfo(chosen).fileName());
}

static void installMenuAction() {
    if (g_menuInstalled) return;
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *w : tops) {
        if (!w) continue;
        const auto menus = w->findChildren<QMenu *>();
        for (QMenu *menu : menus) {
            const QString t = menu->title();
            if (!t.contains(QStringLiteral("Help"), Qt::CaseInsensitive) && !t.contains(QString::fromUtf8("帮助"))) {
                continue;
            }
            const char *propKey = "_df_ppl_menu_installed";
            if (menu->property(propKey).toBool()) {
                g_menuInstalled = true;
                return;
            }
            menu->setProperty(propKey, true);
            g_menuInstalled = true;

            const QString headerTitle = QString::fromUtf8("脏鱼_FantaSkyChaos 插件");
            bool hasSection = false;
            for (QAction *a : menu->actions()) {
                if (!a) continue;
                if (a->objectName() == QLatin1String("FantaSkyChaosPluginSectionHeader") ||
                    a->property("_fsc_plugin_section_header").toBool() ||
                    a->text() == headerTitle) {
                    hasSection = true;
                    break;
                }
            }
            if (!hasSection) {
                if (QAction *sep = menu->addSeparator()) {
                    sep->setObjectName(QLatin1String("FantaSkyChaosPluginSectionSep"));
                    sep->setProperty("_fsc_plugin_section_sep", true);
                }
                if (QAction *header = menu->addAction(headerTitle)) {
                    header->setObjectName(QLatin1String("FantaSkyChaosPluginSectionHeader"));
                    header->setProperty("_fsc_plugin_section_header", true);
                    header->setEnabled(false);
                }
            }

            QMenu *sub = menu->addMenu(QString::fromUtf8("脏鱼项目路径锁"));

            QAction *enableAct = sub->addAction(QString::fromUtf8("启用项目路径锁"));
            enableAct->setCheckable(true);
            enableAct->setChecked(g_state.enabled);
            g_enableAct = enableAct;
            QObject::connect(enableAct, &QAction::triggered, [](bool checked) {
                g_state.enabled = checked;
                saveLocalConfig();
                if (g_state.enabled) {
                    requestSync(true);
                    showToast(QString::fromUtf8("已开启项目路径锁"));
                } else {
                    g_state.status = QStringLiteral("disabled");
                    refreshMenuInfo();
                    updateDeliverResetOverlay();
                    showToast(QString::fromUtf8("已暂停项目路径锁（恢复达芬奇原样）"));
                }
            });

            sub->addSeparator();

            QAction *statusInfo = sub->addAction(QString::fromUtf8("当前项目：检测中…"));
            statusInfo->setEnabled(false);
            g_statusInfoAct = statusInfo;

            QAction *rootInfo = sub->addAction(QString::fromUtf8("绑定目录：未绑定"));
            rootInfo->setEnabled(false);
            g_rootInfoAct = rootInfo;

            sub->addSeparator();

            QAction *resetDeliverAct = sub->addAction(QString::fromUtf8("一键将交付目录指回项目导出目录"));
            g_resetDeliverAct = resetDeliverAct;
            QObject::connect(resetDeliverAct, &QAction::triggered, []() {
                requestResetDeliverTarget();
            });

            QAction *bindAct = sub->addAction(QString::fromUtf8("手动指定当前项目根目录…"));
            g_bindManualAct = bindAct;
            QObject::connect(bindAct, &QAction::triggered, []() {
                bindCurrentProjectManually();
            });

            QAction *syncNowAct = sub->addAction(QString::fromUtf8("立即同步所有目录"));
            g_syncNowAct = syncNowAct;
            QObject::connect(syncNowAct, &QAction::triggered, []() {
                requestSync(true);
                showToast(QString::fromUtf8("正在同步当前项目全部目录…"), 2000);
            });

            QAction *unbindAct = sub->addAction(QString::fromUtf8("解除当前项目绑定"));
            g_unbindAct = unbindAct;
            QObject::connect(unbindAct, &QAction::triggered, []() {
                if (g_state.projectId.isEmpty()) return;
                QJsonObject req;
                req["cmd"] = QStringLiteral("unbind_current");
                req["projectId"] = g_state.projectId;
                sendBridgeCommand(req);
            });

            sub->addSeparator();

            QAction *settingsAct = sub->addAction(QString::fromUtf8("自定义目录模板与选项…"));
            QObject::connect(settingsAct, &QAction::triggered, []() {
                openSettingsDialog();
            });

            QAction *cleanAct = sub->addAction(QString::fromUtf8("清理本机残留孤儿缓存…"));
            QObject::connect(cleanAct, &QAction::triggered, []() {
                QJsonObject req;
                req["cmd"] = QStringLiteral("scan_orphans");
                sendBridgeCommand(req);
            });

            QMenu *openMenu = sub->addMenu(QString::fromUtf8("在资源管理器中打开当前项目目录"));
            const auto addFolderAction = [openMenu](const QString &title, const QString &label,
                                                    const std::function<QString()> &pathFn) {
                QAction *action = openMenu->addAction(title);
                QObject::connect(action, &QAction::triggered, [label, pathFn]() {
                    openProjectFolder(label, pathFn());
                });
            };
            addFolderAction(QString::fromUtf8("项目根目录"), QString::fromUtf8("项目根目录"), [] { return g_state.projectRoot; });
            addFolderAction(QString::fromUtf8("主素材目录"), QString::fromUtf8("主素材目录"), [] { return g_state.resolvedFootages; });
            g_openFootagesAct = openMenu->actions().last();
            addFolderAction(QString::fromUtf8("交付导出目录"), QString::fromUtf8("交付导出目录"), [] { return g_state.resolvedOutput; });
            g_openOutputAct = openMenu->actions().last();
            addFolderAction(QString::fromUtf8("原位渲染目录"), QString::fromUtf8("原位渲染目录"), [] { return g_state.resolvedRenderInPlace; });
            g_openRenderAct = openMenu->actions().last();
            addFolderAction(QString::fromUtf8("静帧导出目录"), QString::fromUtf8("静帧导出目录"), [] { return g_state.resolvedStillExport; });
            g_openStillAct = openMenu->actions().last();
            addFolderAction(QString::fromUtf8("字幕目录"), QString::fromUtf8("字幕目录"), [] { return g_state.resolvedSubtitles; });
            g_openSubtitlesAct = openMenu->actions().last();

            QAction *scanExternalAct = sub->addAction(QString::fromUtf8("检查项目外散落素材…"));
            QObject::connect(scanExternalAct, &QAction::triggered, []() {
                QJsonObject req;
                req["cmd"] = QStringLiteral("scan_external_media");
                req["projectId"] = g_state.projectId;
                sendBridgeCommand(req);
            });

            refreshMenuInfo();
            return;
        }
    }
}

static void installPluginOnMainThread() {
    if (g_installed) return;
    if (qEnvironmentVariable("RESOLVE_PROJECT_PATH_LOCK_DISABLE") == QLatin1String("1")) {
        return;
    }
    auto *app = QCoreApplication::instance();
    if (!app) return;
    g_installed = true;
    loadLocalConfig();

    if (!g_dialogFilter) {
        g_dialogFilter = new DialogRedirectFilter(app);
        app->installEventFilter(g_dialogFilter);
    }
    if (!g_deviceFilter) {
        g_deviceFilter = new DeviceChangeFilter();
        app->installNativeEventFilter(g_deviceFilter);
    }

    QObject::connect(app, &QCoreApplication::aboutToQuit, []() {
        if (g_bridgeProc && g_bridgeProc->state() == QProcess::Running) {
            g_bridgeProc->write("{\"cmd\":\"quit\"}\n");
            g_bridgeProc->waitForFinished(800);
            if (g_bridgeProc->state() == QProcess::Running) {
                g_bridgeProc->terminate();
            }
        }
    });

    g_syncTimer = new QTimer(app);
    g_syncTimer->setInterval(2500);
    QObject::connect(g_syncTimer, &QTimer::timeout, []() {
        installMenuAction();
        requestSync(false);
    });
    g_syncTimer->start();

    QTimer::singleShot(1200, app, []() {
        installMenuAction();
        requestSync(true);
    });
}

static DWORD WINAPI bootstrapThread(LPVOID) {
    const ULONGLONG deadline = GetTickCount64() + 45000ULL;
    while (GetTickCount64() < deadline) {
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(app, []() {
                installPluginOnMainThread();
            }, Qt::QueuedConnection);
            return 0;
        }
        Sleep(100);
    }
    return 0;
}

static void triggerInit() {
    bool expected = false;
    if (!g_initScheduled.compare_exchange_strong(expected, true)) return;
    if (QCoreApplication *app = QCoreApplication::instance()) {
        QMetaObject::invokeMethod(app, []() {
            installPluginOnMainThread();
        }, Qt::QueuedConnection);
        return;
    }
    HANDLE h = CreateThread(nullptr, 0, bootstrapThread, nullptr, 0, nullptr);
    if (h) CloseHandle(h);
}

} // namespace project_path_lock

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        project_path_lock::g_selfModule = hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}

extern "C" {
__declspec(dllexport) void __cdecl FantaSkyChaosPluginInit(void) {
    project_path_lock::triggerInit();
}
__declspec(dllexport) void __cdecl DirtyFishPluginInit(void) {
    project_path_lock::triggerInit();
}
__declspec(dllexport) void __cdecl ProjectPathLockInit(void) {
    project_path_lock::triggerInit();
}
}
