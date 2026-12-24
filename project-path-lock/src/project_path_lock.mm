// 脏鱼项目路径锁（ProjectPathLock v1.0.0）
// 遵循 PLUGIN_ISOLATION_GUIDE.md / resolve-plugin-dev 规范：
//   - 动态库：@rpath/ProjectPathLock.dylib（增量挂载到 libBMDDavUI.dylib）
//   - 配置目录：~/Library/Application Support/ResolveProjectPathLock/
//   - 禁用环境变量：RESOLVE_PROJECT_PATH_LOCK_DISABLE=1
//   - Qt 属性前缀：_df_ppl_*

#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#include <dispatch/dispatch.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QSaveFile>
#include <QtCore/QString>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtCore/QVariant>

#include <QtWidgets/qaction.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qfiledialog.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qmessagebox.h>
#include <QtWidgets/qwidget.h>

#include <cstdlib>
#include <dlfcn.h>

namespace project_path_lock {

struct PluginState {
    bool enabled = true;
    bool autoInferEnabled = true;
    bool offlineProtectEnabled = true;
    bool lockWorkingFolders = true;
    bool lockDeliverOutput = true;
    bool redirectFileDialogs = true;
    bool syncProxyLocation = true;

    QString subdirCacheClip = "10_Cache/CacheClip";
    QString subdirProxy = "10_Cache/Proxy";
    QString subdirGallery = "10_Cache/Gallery";
    QString subdirOutput = "09_Output";
    QString subdirSubtitles = "08_Subtitles";
    QString subdirFootages = "02_Footages";

    // 运行时同步状态
    QString status = "idle"; // idle | disabled | no_project | template_skipped | unbound | online | offline_protected
    QString projectId;
    QString projectName;
    QString currentPage;
    QString projectRoot;
    QString volumeRoot;
    QString resolvedOutput;
    QString resolvedSubtitles;
    QString resolvedFootages;

    bool deliverManualOverride = false;
    bool suppressDialogRedirect = false;
};

static bool g_installed = false;
static bool g_menuInstalled = false;
static bool g_bridgeBusy = false;
static bool g_pendingForceSync = false;
static bool g_swizzled = false;

static PluginState g_state;
static QProcess *g_bridgeProc = nullptr;
static QByteArray g_stdoutBuf;
static QTimer *g_syncTimer = nullptr;
static id g_mountObserver = nil;
static id g_unmountObserver = nil;
static QPointer<QLabel> g_toastLabel;
static QTimer *g_toastTimer = nullptr;

// 菜单项句柄
static QPointer<QAction> g_enableAct;
static QPointer<QAction> g_statusInfoAct;
static QPointer<QAction> g_rootInfoAct;
static QPointer<QAction> g_overrideInfoAct;
static QPointer<QAction> g_bindManualAct;
static QPointer<QAction> g_syncNowAct;
static QPointer<QAction> g_unbindAct;

static QString configDirPath() {
    QString base = QDir::homePath() + "/Library/Application Support/ResolveProjectPathLock";
    QDir().mkpath(base);
    return base;
}

static QString configFilePath() {
    return configDirPath() + "/config.json";
}

static QString logFilePath() {
    return configDirPath() + "/plugin.log";
}

static void appendLog(const QString &line) {
    QFile f(logFilePath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    QTextStream out(&f);
    out << QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss.zzz") << " " << line << "\n";
    out.flush();
}

static QString locateBridgeScript() {
    const QString userCopy = configDirPath() + "/resolve_path_bridge.py";
    if (QFileInfo::exists(userCopy)) return userCopy;

    Dl_info info{};
    if (dladdr((void *)&locateBridgeScript, &info) && info.dli_fname) {
        QFileInfo fi(QString::fromUtf8(info.dli_fname));
        const QString sibling = fi.absolutePath() + "/resolve_path_bridge.py";
        if (QFileInfo::exists(sibling)) return sibling;
    }
    return userCopy;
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

    const QJsonObject sub = obj.value("subdirs").toObject();
    if (!sub.isEmpty()) {
        g_state.subdirCacheClip = sub.value("cacheClip").toString("10_Cache/CacheClip");
        g_state.subdirProxy = sub.value("proxy").toString("10_Cache/Proxy");
        g_state.subdirGallery = sub.value("gallery").toString("10_Cache/Gallery");
        g_state.subdirOutput = sub.value("output").toString("09_Output");
        g_state.subdirSubtitles = sub.value("subtitles").toString("08_Subtitles");
        g_state.subdirFootages = sub.value("footages").toString("02_Footages");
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

    QJsonObject sub = obj.value("subdirs").toObject();
    sub["cacheClip"] = g_state.subdirCacheClip;
    sub["proxy"] = g_state.subdirProxy;
    sub["gallery"] = g_state.subdirGallery;
    sub["output"] = g_state.subdirOutput;
    sub["subtitles"] = g_state.subdirSubtitles;
    sub["footages"] = g_state.subdirFootages;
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
        lbl->setStyleSheet(
            "QLabel {"
            "  background-color: rgba(24, 26, 31, 232);"
            "  color: #F3F5F8;"
            "  border: 1px solid rgba(90, 175, 255, 160);"
            "  border-radius: 8px;"
            "  padding: 10px 16px;"
            "  font-size: 13px;"
            "  font-weight: 500;"
            "}");
        g_toastLabel = lbl;
    }

    g_toastLabel->setText("🔒 脏鱼路径锁：" + msg);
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
    if (st == "online") return "已锁定（在线）";
    if (st == "offline_protected") return "离线保护中（已暂关缓存）";
    if (st == "unbound") return "待绑定（拖入 02_Footages 自动识别）";
    if (st == "template_skipped") return "模板项目（已自动跳过）";
    if (st == "disabled") return "已暂停";
    return "未检测到打开的项目";
}

static void refreshMenuInfo() {
    if (g_enableAct) g_enableAct->setChecked(g_state.enabled);
    if (g_statusInfoAct) {
        const QString pName = g_state.projectName.isEmpty() ? "—" : g_state.projectName;
        g_statusInfoAct->setText(QString("当前项目：%1  [%2]").arg(pName, statusLabelZh(g_state.status)));
    }
    if (g_rootInfoAct) {
        if (g_state.projectRoot.isEmpty()) {
            g_rootInfoAct->setText("绑定目录：未绑定");
        } else {
            QString shortRoot = g_state.projectRoot;
            if (shortRoot.length() > 54) {
                shortRoot = "…" + shortRoot.right(52);
            }
            g_rootInfoAct->setText(QString("绑定目录：%1").arg(shortRoot));
        }
    }
    if (g_overrideInfoAct) {
        g_overrideInfoAct->setVisible(g_state.deliverManualOverride);
        if (g_state.deliverManualOverride) {
            g_overrideInfoAct->setText("交付目录：本次手动浏览放行中（点“立即同步”恢复）");
        }
    }
    if (g_unbindAct) {
        g_unbindAct->setEnabled(!g_state.projectId.isEmpty() && !g_state.projectRoot.isEmpty());
    }
}

static void sendBridgeCommand(const QJsonObject &cmdObj);

static void requestSync(bool force) {
    if (!g_state.enabled && !force) {
        g_state.status = "disabled";
        refreshMenuInfo();
        return;
    }
    if (g_bridgeBusy) {
        if (force) g_pendingForceSync = true;
        return;
    }
    QJsonObject req;
    req["cmd"] = "sync";
    req["force"] = force;
    req["deliverManualOverride"] = g_state.deliverManualOverride;
    sendBridgeCommand(req);
}

static QString formatSizeBytes(qint64 bytes) {
    if (bytes >= 1024LL * 1024 * 1024) {
        return QString::number(bytes / (1024.0 * 1024.0 * 1024.0), 'f', 2) + " GB";
    }
    if (bytes >= 1024LL * 1024) {
        return QString::number(bytes / (1024.0 * 1024.0), 'f', 1) + " MB";
    }
    if (bytes >= 1024LL) {
        return QString::number(bytes / 1024.0, 'f', 1) + " KB";
    }
    return QString::number(bytes) + " B";
}

static QString g_lastCommandName;

static void handleBridgeResponse(const QJsonObject &resp) {
    g_bridgeBusy = false;
    const QString cmd = g_lastCommandName;
    g_lastCommandName.clear();

    if (cmd == "scan_orphans") {
        const QJsonArray items = resp.value("items").toArray();
        QWidget *parent = QApplication::activeWindow();
        if (items.isEmpty()) {
            QMessageBox::information(parent, "清理本机残留缓存",
                "未在本机 ~/Movies/CacheClip 中发现属于已绑定外置硬盘项目的残留缓存。");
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
            lines << QString("• %1（%2）").arg(it.value("projectName").toString(), formatSizeBytes(sz));
        }
        const QString msg = QString("检测到 %1 个外置硬盘项目在本机残留的缓存（合计 %2）：\n\n%3\n\n确认删除这些本机残留缓存吗？（不会影响外置硬盘上的缓存）")
            .arg(items.size()).arg(formatSizeBytes(totalBytes), lines.join("\n"));
        if (QMessageBox::question(parent, "清理本机残留缓存", msg, QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes) {
            QJsonObject cleanReq;
            cleanReq["cmd"] = "clean_orphans";
            cleanReq["projectIds"] = ids;
            sendBridgeCommand(cleanReq);
        }
        return;
    }

    if (cmd == "clean_orphans") {
        const int cnt = resp.value("removedCount").toInt(0);
        const qint64 freed = static_cast<qint64>(resp.value("freedBytes").toDouble(0));
        showToast(QString("已清理 %1 个本机残留缓存，释放 %2").arg(cnt).arg(formatSizeBytes(freed)));
        appendLog(QString("CLEAN_ORPHANS count=%1 freed=%2").arg(cnt).arg(freed));
        return;
    }

    if (cmd == "unbind_current") {
        g_state.projectRoot.clear();
        g_state.volumeRoot.clear();
        g_state.status = "unbound";
        g_state.deliverManualOverride = false;
        refreshMenuInfo();
        showToast("已解除当前项目路径绑定");
        return;
    }

    if (cmd == "sync" || cmd == "bind_manual") {
        const QString prevProjId = g_state.projectId;
        const QString prevPage = g_state.currentPage;
        const QString prevStatus = g_state.status;

        g_state.status = resp.value("status").toString("idle");
        g_state.projectId = resp.value("projectId").toString();
        g_state.projectName = resp.value("projectName").toString();
        g_state.currentPage = resp.value("currentPage").toString();
        g_state.projectRoot = resp.value("projectRoot").toString();
        g_state.volumeRoot = resp.value("volumeRoot").toString();

        const QJsonObject subdirs = resp.value("subdirs").toObject();
        g_state.resolvedOutput = subdirs.value("output").toString();
        g_state.resolvedSubtitles = subdirs.value("subtitles").toString();
        g_state.resolvedFootages = subdirs.value("footages").toString();

        // 切换项目或离开再进入交付页时，恢复交付目录锁定
        if ((!prevProjId.isEmpty() && prevProjId != g_state.projectId) ||
            (prevPage != "deliver" && g_state.currentPage == "deliver")) {
            if (g_state.deliverManualOverride) {
                g_state.deliverManualOverride = false;
                appendLog("DELIVER_OVERRIDE_RESET project_or_page_changed");
            }
        }

        const QJsonArray changed = resp.value("changedSettings").toArray();
        if (!changed.isEmpty() || prevStatus != g_state.status || prevProjId != g_state.projectId) {
            QStringList chList;
            for (const QJsonValue &v : changed) chList << v.toString();
            appendLog(QString("SYNC status=%1 proj=%2 root=%3 changed=[%4]")
                .arg(g_state.status, g_state.projectName, g_state.projectRoot, chList.join(", ")));
        }

        const QString toast = resp.value("toast").toString();
        if (!toast.isEmpty()) {
            showToast(toast);
        }

        // 动态调整轮询间隔：待绑定 2 秒，已稳定 3 秒
        if (g_syncTimer) {
            const int desiredMs = (g_state.status == "unbound") ? 2000 : 3000;
            if (g_syncTimer->interval() != desiredMs) {
                g_syncTimer->setInterval(desiredMs);
            }
        }

        refreshMenuInfo();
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
    const QString scriptPath = locateBridgeScript();
    if (!QFileInfo::exists(scriptPath)) {
        appendLog("BRIDGE_MISSING " + scriptPath);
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
                             appendLog(QString("BRIDGE_EXIT code=%1").arg(code));
                         });
    }

    QString pythonBin = "/usr/bin/python3";
    if (!QFileInfo::exists(pythonBin)) {
        pythonBin = "/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Resources/ResolvePython/ResolvePython";
    }
    g_bridgeProc->start(pythonBin, QStringList() << "-u" << scriptPath);
    if (!g_bridgeProc->waitForStarted(2500)) {
        appendLog("BRIDGE_START_FAILED");
        return false;
    }
    appendLog("BRIDGE_STARTED " + scriptPath);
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

// ============================================================
// macOS NSSavePanel / NSOpenPanel 智能默认目录重定向
// ============================================================

static bool pathIsInsideRoot(const QString &candidate, const QString &root) {
    if (candidate.isEmpty() || root.isEmpty()) return false;
    const QString c = QDir::cleanPath(candidate);
    const QString r = QDir::cleanPath(root);
    return c == r || c.startsWith(r + "/");
}

static QString pickDialogTargetDirectory(NSSavePanel *panel) {
    if (!g_state.enabled || !g_state.redirectFileDialogs || g_state.suppressDialogRedirect) {
        return QString();
    }
    if (g_state.status != "online" || g_state.projectRoot.isEmpty()) {
        return QString();
    }

    const BOOL isOpenPanel = [panel isKindOfClass:[NSOpenPanel class]];
    NSString *nsTitle = panel.title ?: @"";
    NSString *nsPrompt = panel.prompt ?: @"";
    NSString *nsNameField = panel.nameFieldStringValue ?: @"";
    const QString combined = (QString::fromNSString(nsTitle) + " " +
                              QString::fromNSString(nsPrompt) + " " +
                              QString::fromNSString(nsNameField)).toLower();

    // 若用户在交付页点击“浏览”选导出目录，标记本次手动放行，避免之后被强行弹回
    if (isOpenPanel && g_state.currentPage == "deliver") {
        NSOpenPanel *op = (NSOpenPanel *)panel;
        if (op.canChooseDirectories && !op.canChooseFiles) {
            g_state.deliverManualOverride = true;
            appendLog("DELIVER_MANUAL_BROWSE_DETECTED override=true");
            refreshMenuInfo();
            if (!g_state.resolvedOutput.isEmpty() && QDir(g_state.resolvedOutput).exists()) {
                return g_state.resolvedOutput;
            }
            return g_state.projectRoot;
        }
    }

    // 检查弹窗当前目录：如果已经在当前项目根目录下，尊重用户位置不强改
    if (panel.directoryURL && panel.directoryURL.isFileURL) {
        const QString curDir = QString::fromNSString(panel.directoryURL.path ?: @"");
        if (pathIsInsideRoot(curDir, g_state.projectRoot)) {
            return QString();
        }
    }

    // 1. 字幕类导入/导出 -> 08_Subtitles
    if (combined.contains("subtitle") || combined.contains("字幕") ||
        combined.contains(".srt") || combined.contains(".ass") || combined.contains("caption")) {
        if (!g_state.resolvedSubtitles.isEmpty() && QDir(g_state.resolvedSubtitles).exists()) {
            return g_state.resolvedSubtitles;
        }
        return g_state.projectRoot;
    }

    // 2. 保存/导出类面板（非 OpenPanel）-> 09_Output
    if (!isOpenPanel) {
        if (!g_state.resolvedOutput.isEmpty()) {
            QDir().mkpath(g_state.resolvedOutput);
            return g_state.resolvedOutput;
        }
        return g_state.projectRoot;
    }

    // 3. 打开/导入素材类面板 -> 02_Footages（存在时）
    if (combined.contains("import") || combined.contains("media") ||
        combined.contains("导入") || combined.contains("媒体") || combined.contains("素材")) {
        if (!g_state.resolvedFootages.isEmpty() && QDir(g_state.resolvedFootages).exists()) {
            return g_state.resolvedFootages;
        }
        return g_state.projectRoot;
    }

    return QString();
}

static void applyPanelRedirectIfNeeded(NSSavePanel *panel) {
    if (!panel) return;
    const QString target = pickDialogTargetDirectory(panel);
    if (target.isEmpty()) return;
    NSURL *url = [NSURL fileURLWithPath:target.toNSString() isDirectory:YES];
    if (url) {
        panel.directoryURL = url;
        appendLog("DIALOG_REDIRECT -> " + target);
    }
}

static IMP g_origRunModal = nullptr;
static IMP g_origBeginSheet = nullptr;
static IMP g_origBeginHandler = nullptr;

static NSModalResponse swizzled_runModal(id self, SEL _cmd) {
    applyPanelRedirectIfNeeded((NSSavePanel *)self);
    return ((NSModalResponse (*)(id, SEL))g_origRunModal)(self, _cmd);
}

static void swizzled_beginSheet(id self, SEL _cmd, NSWindow *win, void (^handler)(NSModalResponse)) {
    applyPanelRedirectIfNeeded((NSSavePanel *)self);
    ((void (*)(id, SEL, NSWindow *, void (^)(NSModalResponse)))g_origBeginSheet)(self, _cmd, win, handler);
}

static void swizzled_beginHandler(id self, SEL _cmd, void (^handler)(NSModalResponse)) {
    applyPanelRedirectIfNeeded((NSSavePanel *)self);
    ((void (*)(id, SEL, void (^)(NSModalResponse)))g_origBeginHandler)(self, _cmd, handler);
}

static void installCocoaDialogHooks() {
    if (g_swizzled) return;
    g_swizzled = true;
    Class cls = [NSSavePanel class];
    if (Method m = class_getInstanceMethod(cls, @selector(runModal))) {
        g_origRunModal = method_setImplementation(m, (IMP)swizzled_runModal);
    }
    if (Method m = class_getInstanceMethod(cls, @selector(beginSheetModalForWindow:completionHandler:))) {
        g_origBeginSheet = method_setImplementation(m, (IMP)swizzled_beginSheet);
    }
    if (Method m = class_getInstanceMethod(cls, @selector(beginWithCompletionHandler:))) {
        g_origBeginHandler = method_setImplementation(m, (IMP)swizzled_beginHandler);
    }
}

// ============================================================
// 配置管理弹窗与顶部菜单
// ============================================================

static void openSettingsDialog() {
    @autoreleasepool {
        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = @"脏鱼项目路径锁 — 目录模板与开关设置";
        alert.informativeText = @"所有子目录均相对于当前项目的根目录自动创建与锁定：";
        [alert addButtonWithTitle:@"保存并立即同步"];
        [alert addButtonWithTitle:@"取消"];

        NSView *container = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 440, 296)];

        auto makeRow = [&](CGFloat y, NSString *labelStr, const QString &val) -> NSTextField * {
            NSTextField *lbl = [NSTextField labelWithString:labelStr];
            lbl.frame = NSMakeRect(0, y + 3, 170, 20);
            lbl.font = [NSFont systemFontOfSize:12];
            [container addSubview:lbl];

            NSTextField *ed = [[NSTextField alloc] initWithFrame:NSMakeRect(176, y, 260, 24)];
            ed.stringValue = val.toNSString();
            ed.font = [NSFont systemFontOfSize:12];
            [container addSubview:ed];
            return ed;
        };

        NSTextField *edCache = makeRow(266, @"缓存子目录 (CacheClip):", g_state.subdirCacheClip);
        NSTextField *edProxy = makeRow(236, @"代理/媒体子目录 (Proxy):", g_state.subdirProxy);
        NSTextField *edGallery = makeRow(206, @"画廊静帧子目录 (Gallery):", g_state.subdirGallery);
        NSTextField *edOutput = makeRow(176, @"交付导出子目录 (Deliver):", g_state.subdirOutput);
        NSTextField *edSubtitles = makeRow(146, @"字幕弹窗子目录 (Subtitles):", g_state.subdirSubtitles);
        NSTextField *edFootages = makeRow(116, @"主素材锚点目录 (Footages):", g_state.subdirFootages);

        auto makeCheck = [&](CGFloat y, NSString *title, bool checked) -> NSButton * {
            NSButton *cb = [NSButton checkboxWithTitle:title target:nil action:nil];
            cb.frame = NSMakeRect(0, y, 436, 20);
            cb.state = checked ? NSControlStateValueOn : NSControlStateValueOff;
            cb.font = [NSFont systemFontOfSize:12];
            [container addSubview:cb];
            return cb;
        };

        NSButton *cbAutoInfer = makeCheck(84, @"自动从 02_Footages 反推项目根目录（跳过模板与全局音效/图片库）", g_state.autoInferEnabled);
        NSButton *cbOffline = makeCheck(58, @"外置硬盘未连接时自动暂关渲染缓存（插盘后自动归位并恢复）", g_state.offlineProtectEnabled);
        NSButton *cbDeliver = makeCheck(32, @"锁定交付页导出目录（切预设自动钉回，手动浏览本次放行）", g_state.lockDeliverOutput);
        NSButton *cbDialog = makeCheck(6, @"系统保存/打开弹窗默认定位到当前项目对应目录", g_state.redirectFileDialogs);

        alert.accessoryView = container;
        if ([alert runModal] == NSAlertFirstButtonReturn) {
            g_state.subdirCacheClip = QString::fromNSString(edCache.stringValue).trimmed();
            g_state.subdirProxy = QString::fromNSString(edProxy.stringValue).trimmed();
            g_state.subdirGallery = QString::fromNSString(edGallery.stringValue).trimmed();
            g_state.subdirOutput = QString::fromNSString(edOutput.stringValue).trimmed();
            g_state.subdirSubtitles = QString::fromNSString(edSubtitles.stringValue).trimmed();
            g_state.subdirFootages = QString::fromNSString(edFootages.stringValue).trimmed();

            g_state.autoInferEnabled = (cbAutoInfer.state == NSControlStateValueOn);
            g_state.offlineProtectEnabled = (cbOffline.state == NSControlStateValueOn);
            g_state.lockDeliverOutput = (cbDeliver.state == NSControlStateValueOn);
            g_state.redirectFileDialogs = (cbDialog.state == NSControlStateValueOn);

            saveLocalConfig();
            requestSync(true);
            showToast("设置已保存并立即同步");
        }
    }
}

static void bindCurrentProjectManually() {
    QWidget *parent = QApplication::activeWindow();
    const QString startDir = g_state.projectRoot.isEmpty() ? "/Volumes" : g_state.projectRoot;
    g_state.suppressDialogRedirect = true;
    const QString chosen = QFileDialog::getExistingDirectory(
        parent,
        "选择当前项目的根目录（包含 02_Footages / 09_Output 的文件夹）",
        startDir);
    g_state.suppressDialogRedirect = false;

    if (chosen.isEmpty()) return;
    g_state.deliverManualOverride = false;
    QJsonObject req;
    req["cmd"] = "bind_manual";
    req["projectId"] = g_state.projectId;
    req["projectName"] = g_state.projectName;
    req["projectRoot"] = chosen;
    sendBridgeCommand(req);
    showToast("已手动绑定项目目录：" + QFileInfo(chosen).fileName());
}

static void installMenuAction() {
    if (g_menuInstalled) return;
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *w : tops) {
        if (!w) continue;
        const auto menus = w->findChildren<QMenu *>();
        for (QMenu *menu : menus) {
            const QString t = menu->title();
            if (!t.contains("Help", Qt::CaseInsensitive) && !t.contains("帮助")) {
                continue;
            }
            const char *propKey = "_df_ppl_menu_installed";
            if (menu->property(propKey).toBool()) {
                g_menuInstalled = true;
                return;
            }
            menu->setProperty(propKey, true);
            g_menuInstalled = true;

            QMenu *sub = menu->addMenu("脏鱼项目路径锁");

            QAction *enableAct = sub->addAction("启用项目路径锁");
            enableAct->setCheckable(true);
            enableAct->setChecked(g_state.enabled);
            g_enableAct = enableAct;
            QObject::connect(enableAct, &QAction::triggered, [](bool checked) {
                g_state.enabled = checked;
                saveLocalConfig();
                if (g_state.enabled) {
                    requestSync(true);
                    showToast("已开启项目路径锁");
                } else {
                    g_state.status = "disabled";
                    refreshMenuInfo();
                    showToast("已暂停项目路径锁（恢复达芬奇原样）");
                }
            });

            sub->addSeparator();

            QAction *statusInfo = sub->addAction("当前项目：检测中…");
            statusInfo->setEnabled(false);
            g_statusInfoAct = statusInfo;

            QAction *rootInfo = sub->addAction("绑定目录：未绑定");
            rootInfo->setEnabled(false);
            g_rootInfoAct = rootInfo;

            QAction *overrideInfo = sub->addAction("");
            overrideInfo->setEnabled(false);
            overrideInfo->setVisible(false);
            g_overrideInfoAct = overrideInfo;

            sub->addSeparator();

            QAction *bindAct = sub->addAction("手动指定当前项目根目录…");
            g_bindManualAct = bindAct;
            QObject::connect(bindAct, &QAction::triggered, []() {
                bindCurrentProjectManually();
            });

            QAction *syncNowAct = sub->addAction("立即同步所有目录（恢复交付锁定）");
            g_syncNowAct = syncNowAct;
            QObject::connect(syncNowAct, &QAction::triggered, []() {
                g_state.deliverManualOverride = false;
                requestSync(true);
                showToast("正在同步当前项目全部目录…", 2000);
            });

            QAction *unbindAct = sub->addAction("解除当前项目绑定");
            g_unbindAct = unbindAct;
            QObject::connect(unbindAct, &QAction::triggered, []() {
                if (g_state.projectId.isEmpty()) return;
                QJsonObject req;
                req["cmd"] = "unbind_current";
                req["projectId"] = g_state.projectId;
                sendBridgeCommand(req);
            });

            sub->addSeparator();

            QAction *settingsAct = sub->addAction("自定义目录模板与选项…");
            QObject::connect(settingsAct, &QAction::triggered, []() {
                openSettingsDialog();
            });

            QAction *cleanAct = sub->addAction("清理本机残留孤儿缓存…");
            QObject::connect(cleanAct, &QAction::triggered, []() {
                QJsonObject req;
                req["cmd"] = "scan_orphans";
                sendBridgeCommand(req);
            });

            refreshMenuInfo();
            return;
        }
    }
}

static void installPlugin() {
    if (g_installed) return;
    if (const char *dis = std::getenv("RESOLVE_PROJECT_PATH_LOCK_DISABLE")) {
        if (dis[0] == '1') return;
    }
    g_installed = true;
    loadLocalConfig();
    installCocoaDialogHooks();

    // 监听 macOS 原生磁盘挂载/卸载通知，插拔外置硬盘 800ms 后立刻同步归位或触发离线保护
    NSNotificationCenter *wsCenter = [[NSWorkspace sharedWorkspace] notificationCenter];
    g_mountObserver = [wsCenter addObserverForName:NSWorkspaceDidMountNotification
                                            object:nil
                                             queue:[NSOperationQueue mainQueue]
                                        usingBlock:^(NSNotification *note) {
                                            NSString *vol = note.userInfo[NSWorkspaceVolumeLocalizedNameKey] ?: @"";
                                            appendLog("VOLUME_MOUNTED " + QString::fromNSString(vol));
                                            QTimer::singleShot(800, QCoreApplication::instance(), []() {
                                                requestSync(false);
                                            });
                                        }];
    g_unmountObserver = [wsCenter addObserverForName:NSWorkspaceDidUnmountNotification
                                              object:nil
                                               queue:[NSOperationQueue mainQueue]
                                          usingBlock:^(NSNotification *note) {
                                              NSString *vol = note.userInfo[NSWorkspaceVolumeLocalizedNameKey] ?: @"";
                                              appendLog("VOLUME_UNMOUNTED " + QString::fromNSString(vol));
                                              QTimer::singleShot(500, QCoreApplication::instance(), []() {
                                                  requestSync(false);
                                              });
                                          }];

    // 退出时优雅关闭常驻 Python 桥
    QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, []() {
        if (g_bridgeProc && g_bridgeProc->state() == QProcess::Running) {
            g_bridgeProc->write("{\"cmd\":\"quit\"}\n");
            g_bridgeProc->waitForFinished(800);
            if (g_bridgeProc->state() == QProcess::Running) {
                g_bridgeProc->terminate();
            }
        }
    });

    g_syncTimer = new QTimer(QCoreApplication::instance());
    g_syncTimer->setInterval(2500);
    QObject::connect(g_syncTimer, &QTimer::timeout, []() {
        installMenuAction();
        requestSync(false);
    });
    g_syncTimer->start();

    QTimer::singleShot(1200, QCoreApplication::instance(), []() {
        installMenuAction();
        requestSync(true);
    });
}

static void scheduleMacInstall() {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 1500 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                       if (g_installed) return;
                       if (QCoreApplication::instance()) {
                           installPlugin();
                       } else {
                           scheduleMacInstall();
                       }
                   });
}

__attribute__((constructor)) static void project_path_lock_init() {
    scheduleMacInstall();
}

} // namespace project_path_lock
