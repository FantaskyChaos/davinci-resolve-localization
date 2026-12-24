// 只读探针：扫描 DaVinci Resolve 中与字幕轨道高度 / 时间线缩放相关的 Qt 对象与信号槽
// 绝不修改任何界面布局或吞掉任何事件，仅将只读结果写入：
//   ~/Library/Application Support/ResolveSubtitleTrackLock/probe.log

#include <dispatch/dispatch.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QMetaMethod>
#include <QtCore/QMetaObject>
#include <QtCore/QMetaProperty>
#include <QtCore/QObject>
#include <QtCore/QSet>
#include <QtCore/QStandardPaths>
#include <QtCore/QString>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtCore/QVariant>

#include <QtWidgets/qaction.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qwidget.h>

#include <cstdlib>

namespace subtitle_probe {

static bool g_installed = false;

static QString logFilePath() {
    QString base = QDir::homePath() + "/Library/Application Support/ResolveSubtitleTrackLock";
    QDir().mkpath(base);
    return base + "/probe.log";
}

static void appendLog(const QString &text) {
    QFile file(logFilePath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return;
    }
    QTextStream out(&file);
    out << text;
    out.flush();
}

static bool isInterestingName(const QByteArray &name) {
    const QByteArray lower = name.toLower();
    return lower.contains("subtitle") ||
           lower.contains("clipheight") ||
           lower.contains("trackheight") ||
           lower.contains("verticallayout") ||
           lower.contains("changescale") ||
           lower.contains("timelinezoom") ||
           lower.contains("trackheader") ||
           lower.contains("sequenceview");
}

static void dumpMeta(QTextStream &out, QObject *obj, int depth) {
    if (!obj) return;
    const QMetaObject *mo = obj->metaObject();
    if (!mo) return;

    const QByteArray cls = mo->className();
    const QString objName = obj->objectName();

    bool interestingObj = isInterestingName(cls) || isInterestingName(objName.toUtf8());
    QStringList matchedMethods;
    QStringList matchedProps;

    const int methodCount = mo->methodCount();
    for (int i = 0; i < methodCount; ++i) {
        const QMetaMethod m = mo->method(i);
        const QByteArray sig = m.methodSignature();
        if (isInterestingName(sig)) {
            QString kind = "M";
            if (m.methodType() == QMetaMethod::Signal) kind = "SIG";
            else if (m.methodType() == QMetaMethod::Slot) kind = "SLOT";
            matchedMethods.append(QString("%1:%2").arg(kind, QString::fromUtf8(sig)));
        }
    }

    const int propCount = mo->propertyCount();
    for (int i = 0; i < propCount; ++i) {
        const QMetaProperty p = mo->property(i);
        const QByteArray pname = p.name();
        if (isInterestingName(pname)) {
            QString valStr;
            if (p.isReadable()) {
                valStr = p.read(obj).toString();
                if (valStr.size() > 64) valStr = valStr.left(64) + "...";
            }
            matchedProps.append(QString("%1=%2").arg(QString::fromUtf8(pname), valStr));
        }
    }

    if (interestingObj || !matchedMethods.isEmpty() || !matchedProps.isEmpty()) {
        QString geomInfo;
        if (auto *w = qobject_cast<QWidget *>(obj)) {
            const QRect g = w->geometry();
            geomInfo = QString(" geom=(%1,%2 %3x%4) minH=%5 maxH=%6 vis=%7")
                           .arg(g.x()).arg(g.y()).arg(g.width()).arg(g.height())
                           .arg(w->minimumHeight()).arg(w->maximumHeight())
                           .arg(w->isVisible() ? 1 : 0);
        }
        out << QString("%1[d=%2] %3 name=\"%4\"%5\n")
                   .arg(QString(qMin(depth, 20), ' '))
                   .arg(depth)
                   .arg(QString::fromUtf8(cls))
                   .arg(objName)
                   .arg(geomInfo);
        for (const QString &m : matchedMethods) {
            out << QString("  %1  method %2\n").arg(QString(qMin(depth, 20), ' '), m);
        }
        for (const QString &p : matchedProps) {
            out << QString("  %1  prop   %2\n").arg(QString(qMin(depth, 20), ' '), p);
        }
    }
}

static void walkTree(QTextStream &out, QObject *obj, int depth, QSet<QObject *> &seen, int &visited) {
    if (!obj || depth > 40 || seen.contains(obj) || visited > 50000) return;
    seen.insert(obj);
    ++visited;

    dumpMeta(out, obj, depth);

    const auto children = obj->children();
    for (QObject *c : children) {
        walkTree(out, c, depth + 1, seen, visited);
    }
}

static void runProbeDump(const QString &reason) {
    QString buf;
    QTextStream out(&buf);
    out << "\n===== SUBTITLE TRACK PROBE [" << reason << "] "
        << QDateTime::currentDateTime().toString(Qt::ISODate) << " =====\n";

    QSet<QObject *> seen;
    int visited = 0;

    if (auto *app = QCoreApplication::instance()) {
        walkTree(out, app, 0, seen, visited);
    }
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *w : tops) {
        walkTree(out, w, 0, seen, visited);
    }

    out << "===== END PROBE (visited=" << visited << ") =====\n";
    appendLog(buf);
}

static void installMenuAction() {
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *w : tops) {
        const auto menus = w->findChildren<QMenu *>();
        for (QMenu *menu : menus) {
            const QString t = menu->title();
            if (t.contains("Help", Qt::CaseInsensitive) || t.contains("帮助")) {
                const char *propKey = "_df_subtitle_probe_action";
                if (menu->property(propKey).toBool()) return;
                menu->setProperty(propKey, true);
                QAction *probeAct = menu->addAction("字幕轨探针：导出当前结构");
                QObject::connect(probeAct, &QAction::triggered, []() {
                    runProbeDump("manual-menu");
                });
                return;
            }
        }
    }
}

static void installProbe() {
    if (g_installed) return;
    if (const char *dis = std::getenv("RESOLVE_SUBTITLE_TRACK_PROBE_DISABLE")) {
        if (dis[0] == '1') return;
    }
    g_installed = true;

    appendLog(QString("\n[SubtitleTrackProbe] loaded at %1\n")
                  .arg(QDateTime::currentDateTime().toString(Qt::ISODate)));

    QTimer::singleShot(5000, []() {
        installMenuAction();
        runProbeDump("startup-5s");
    });
    QTimer::singleShot(15000, []() {
        installMenuAction();
    });
}

static void scheduleMacInstall() {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 1500 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                       if (g_installed) return;
                       if (QCoreApplication::instance()) {
                           installProbe();
                       } else {
                           scheduleMacInstall();
                       }
                   });
}

__attribute__((constructor)) static void subtitle_track_probe_init() {
    scheduleMacInstall();
}

} // namespace subtitle_probe
