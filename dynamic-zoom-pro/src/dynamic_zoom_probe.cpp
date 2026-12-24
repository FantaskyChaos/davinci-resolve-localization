// 只读探针 v0.2.0：聚焦检查器里的 UiEffectFilterWidget（动态缩放卡片）与 UiDynamicZoomEaseWidget
// 绝不修改任何界面行为、绝不吞掉任何事件、低频缓存不卡顿。
// 输出：~/Library/Application Support/ResolveDynamicZoomPro/probe_v2.log

#include <dispatch/dispatch.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QMetaMethod>
#include <QtCore/QMetaObject>
#include <QtCore/QMetaProperty>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtCore/QVariant>

#include <QtWidgets/qaction.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qwidget.h>

#include <cstdlib>

namespace dz_probe {

static bool g_installed = false;
static bool g_menuInstalled = false;
static bool g_dumpedVisible = false;
static QTimer *g_timer = nullptr;
static QPointer<QWidget> g_cachedDzCard;

static QString logFilePath() {
    QString base = QDir::homePath() + "/Library/Application Support/ResolveDynamicZoomPro";
    QDir().mkpath(base);
    return base + "/probe_v2.log";
}

static void appendLog(const QString &text) {
    QFile f(logFilePath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    QTextStream out(&f);
    out << text;
    out.flush();
}

static void dumpAllMeta(QTextStream &out, QObject *obj, const QString &indent) {
    const QMetaObject *mo = obj->metaObject();
    if (!mo) return;

    // 只打印本类及非 QWidget/QObject 基类的方法，避免刷屏
    const QMetaObject *cur = mo;
    while (cur) {
        const QByteArray cn = cur->className();
        if (cn == "QWidget" || cn == "QObject" || cn == "QFrame") break;
        out << indent << "  [class " << cn << "]\n";
        for (int i = cur->methodOffset(); i < cur->methodCount(); ++i) {
            const QMetaMethod m = cur->method(i);
            QString kind = "M";
            if (m.methodType() == QMetaMethod::Signal) kind = "SIG";
            else if (m.methodType() == QMetaMethod::Slot) kind = "SLOT";
            out << indent << "    " << kind << ": " << m.methodSignature()
                << " -> " << m.typeName() << "\n";
        }
        for (int i = cur->propertyOffset(); i < cur->propertyCount(); ++i) {
            const QMetaProperty p = cur->property(i);
            QString val;
            if (p.isReadable()) {
                val = p.read(obj).toString();
                if (val.size() > 64) val = val.left(64) + "...";
            }
            out << indent << "    PROP: " << p.name() << " (" << p.typeName() << ") = " << val << "\n";
        }
        cur = cur->superClass();
    }

    const auto dyn = obj->dynamicPropertyNames();
    for (const QByteArray &dn : dyn) {
        QString val = obj->property(dn.constData()).toString();
        if (val.size() > 64) val = val.left(64) + "...";
        out << indent << "    DYN: " << dn << " = " << val << "\n";
    }
}

static void dumpTree(QTextStream &out, QObject *obj, int depth, int maxDepth) {
    if (!obj || depth > maxDepth) return;
    const QString indent(depth * 2, ' ');
    const QString cls = QString::fromUtf8(obj->metaObject()->className());
    QString extra;
    if (auto *w = qobject_cast<QWidget *>(obj)) {
        extra = QString(" geom=(%1,%2 %3x%4) vis=%5 en=%6")
                    .arg(w->x()).arg(w->y()).arg(w->width()).arg(w->height())
                    .arg(w->isVisible() ? 1 : 0).arg(w->isEnabled() ? 1 : 0);
        if (w->property("text").isValid()) {
            extra += QString(" text=\"%1\"").arg(w->property("text").toString().left(40));
        }
        if (w->property("toolTip").isValid()) {
            const QString tt = w->property("toolTip").toString();
            if (!tt.isEmpty()) extra += QString(" tip=\"%1\"").arg(tt.left(40));
        }
        if (w->property("value").isValid()) {
            extra += QString(" val=%1").arg(w->property("value").toString());
        }
        if (!w->actions().isEmpty()) {
            QStringList acts;
            for (QAction *a : w->actions()) {
                if (a) acts.append(QString("%1(%2)").arg(a->text(), a->objectName()));
            }
            extra += QString(" actions=[%1]").arg(acts.join(", "));
        }
    }
    out << indent << "[" << depth << "] " << cls << " name=\"" << obj->objectName() << "\""
        << " ptr=0x" << QString::number(reinterpret_cast<quintptr>(obj), 16)
        << extra << "\n";

    if (cls.contains("DynamicZoom") ||
        cls.contains("EffectFilter") ||
        cls.contains("EffectParam") ||
        cls.contains("Preset") ||
        obj->objectName().contains("Preset", Qt::CaseInsensitive) ||
        obj->objectName().contains("Swap", Qt::CaseInsensitive)) {
        dumpAllMeta(out, obj, indent);
    }

    for (QObject *c : obj->children()) {
        dumpTree(out, c, depth + 1, maxDepth);
    }
}

static QWidget *findVisibleDynamicZoomCard() {
    if (g_cachedDzCard && g_cachedDzCard->isVisible()) {
        return g_cachedDzCard;
    }
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *top : tops) {
        if (!top) continue;
        const auto widgets = top->findChildren<QWidget *>();
        for (QWidget *w : widgets) {
            if (!w || !w->isVisible()) continue;
            if (QByteArray(w->metaObject()->className()) == "UiDynamicZoomEaseWidget") {
                // 向上找 UiEffectFilterWidget 卡片本体
                QWidget *p = w->parentWidget();
                for (int i = 0; i < 4 && p; ++i) {
                    if (QByteArray(p->metaObject()->className()) == "UiEffectFilterWidget") {
                        g_cachedDzCard = p;
                        return p;
                    }
                    p = p->parentWidget();
                }
                g_cachedDzCard = w;
                return w;
            }
        }
    }
    return nullptr;
}

static void runDump(const QString &reason) {
    QString buf;
    QTextStream out(&buf);
    out << "\n===== DYNAMIC ZOOM CARD PROBE [" << reason << "] "
        << QDateTime::currentDateTime().toString(Qt::ISODate) << " =====\n";

    QWidget *card = findVisibleDynamicZoomCard();
    if (!card) {
        out << "(未找到可见的动态缩放检查器卡片，请先在剪辑页选中视频片段并展开检查器的「动态缩放」)\n";
        appendLog(buf);
        return;
    }

    out << "\n--- CARD FULL SUBTREE ---\n";
    dumpTree(out, card, 0, 6);

    out << "\n--- CARD PARENT CHAIN (up to 4) ---\n";
    QObject *p = card->parent();
    for (int i = 0; i < 4 && p; ++i) {
        out << "  parent[" << i << "]: " << p->metaObject()->className()
            << " name=\"" << p->objectName() << "\""
            << " ptr=0x" << QString::number(reinterpret_cast<quintptr>(p), 16) << "\n";
        dumpAllMeta(out, p, "  ");
        p = p->parent();
    }

    // 顺便检查所有名为 Preset / Swap / DynamicZoom 的全局 QAction
    out << "\n--- GLOBAL DYNAMIC ZOOM ACTIONS ---\n";
    int actCount = 0;
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *top : tops) {
        if (!top) continue;
        const auto acts = top->findChildren<QAction *>();
        for (QAction *a : acts) {
            if (!a) continue;
            const QString n = a->objectName();
            const QString t = a->text();
            if (n.contains("DynamicZoom", Qt::CaseInsensitive) ||
                t.contains("Dynamic Zoom", Qt::CaseInsensitive) ||
                t.contains("动态缩放")) {
                ++actCount;
                out << "  ACT: name=\"" << n << "\" text=\"" << t
                    << "\" en=" << (a->isEnabled() ? 1 : 0)
                    << " chk=" << (a->isChecked() ? 1 : 0) << "\n";
            }
        }
    }
    out << "  (total=" << actCount << ")\n";
    out << "===== END PROBE =====\n";
    appendLog(buf);
}

static void installMenuAction() {
    if (g_menuInstalled) return;
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *w : tops) {
        if (!w) continue;
        const auto menus = w->findChildren<QMenu *>();
        for (QMenu *menu : menus) {
            const QString t = menu->title();
            if (!t.contains("Help", Qt::CaseInsensitive) && !t.contains("帮助")) continue;
            const char *propKey = "_df_dz_probe_menu_v2";
            if (menu->property(propKey).toBool()) {
                g_menuInstalled = true;
                return;
            }
            menu->setProperty(propKey, true);
            g_menuInstalled = true;
            QAction *act = menu->addAction("动态缩放探针 v2：导出检查器卡片结构");
            QObject::connect(act, &QAction::triggered, []() {
                runDump("manual-menu");
            });
            return;
        }
    }
}

static void installProbe() {
    if (g_installed) return;
    if (const char *dis = std::getenv("RESOLVE_DYNAMIC_ZOOM_PROBE_DISABLE")) {
        if (dis[0] == '1') return;
    }
    g_installed = true;

    appendLog(QString("\n[DynamicZoomProbe v0.2.0] loaded at %1\n")
                  .arg(QDateTime::currentDateTime().toString(Qt::ISODate)));

    g_timer = new QTimer(QCoreApplication::instance());
    g_timer->setInterval(1200);
    QObject::connect(g_timer, &QTimer::timeout, []() {
        installMenuAction();
        if (!g_dumpedVisible && findVisibleDynamicZoomCard()) {
            g_dumpedVisible = true;
            runDump("auto-on-dz-visible");
        }
    });
    g_timer->start();
}

static void scheduleMacInstall() {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 1200 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                       if (g_installed) return;
                       if (QCoreApplication::instance()) {
                           installProbe();
                       } else {
                           scheduleMacInstall();
                       }
                   });
}

__attribute__((constructor)) static void dynamic_zoom_probe_init() {
    scheduleMacInstall();
}

} // namespace dz_probe
