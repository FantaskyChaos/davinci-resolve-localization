// 动态变换（Dynamic Transform）地基探针 v0.1
// 绝不修改任何检查器布局、绝不撑开或遮挡任何原版控件！
// 仅在顶部「帮助」菜单提供两个测试项：
//   1. 导出「变换」与「动态缩放」卡片结构（含折叠态 IsExpanded 与关键帧按钮）
//   2. 测试「100% 剪辑页原生变换自动 K 帧」（跳首帧打点 1.0 → 跳尾帧打点 1.15，零 Fusion 节点）
// 日志写入：~/Library/Application Support/ResolveDynamicTransform/foundation.log

#include <dispatch/dispatch.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QMetaMethod>
#include <QtCore/QMetaObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtCore/QVariant>

#include <QtWidgets/qabstractbutton.h>
#include <QtWidgets/qaction.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qwidget.h>

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>

namespace dt_probe {

static bool g_installed = false;
static bool g_menuInstalled = false;
static QTimer *g_timer = nullptr;

static QString logFilePath() {
    QString base = QDir::homePath() + "/Library/Application Support/ResolveDynamicTransform";
    QDir().mkpath(base);
    return base + "/foundation.log";
}

static void appendLog(const QString &text) {
    QFile f(logFilePath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    QTextStream out(&f);
    out << text;
    out.flush();
}

static QString cardSummary(QWidget *card) {
    QStringList labels;
    const auto kids = card->findChildren<QWidget *>();
    for (QWidget *k : kids) {
        if (!k) continue;
        if (k->property("text").isValid()) {
            const QString t = k->property("text").toString().trimmed();
            if (!t.isEmpty() && t.size() <= 20 && !labels.contains(t)) {
                labels.append(t);
                if (labels.size() >= 8) break;
            }
        }
    }
    return labels.join(", ");
}

static bool isTransformCard(QWidget *card) {
    const QString s = cardSummary(card);
    return (s.contains("缩放") && (s.contains("位置") || s.contains("旋转") || s.contains("锚点"))) ||
           (s.contains("Zoom") && (s.contains("Position") || s.contains("Rotation") || s.contains("Anchor")));
}

static bool isDynamicZoomCard(QWidget *card) {
    const auto kids = card->findChildren<QWidget *>();
    for (QWidget *k : kids) {
        if (k && QByteArray(k->metaObject()->className()) == "UiDynamicZoomEaseWidget") {
            return true;
        }
    }
    return false;
}

static void dumpCardDetail(QTextStream &out, const QString &tag, QWidget *card) {
    out << "\n--- " << tag << " ptr=0x"
        << QString::number(reinterpret_cast<quintptr>(card), 16)
        << " geom=(" << card->x() << "," << card->y() << " "
        << card->width() << "x" << card->height() << ")"
        << " vis=" << (card->isVisible() ? 1 : 0)
        << " en=" << (card->isEnabled() ? 1 : 0)
        << " labels=[" << cardSummary(card) << "] ---\n";

    // 打印向上 4 层父容器的折叠属性（彻底搞清折叠 vs 展开的准确判断！）
    QObject *p = card->parent();
    for (int i = 0; i < 4 && p; ++i) {
        QString extra;
        if (auto *pw = qobject_cast<QWidget *>(p)) {
            extra = QString(" geom=(%1,%2 %3x%4) vis=%5")
                        .arg(pw->x()).arg(pw->y()).arg(pw->width()).arg(pw->height())
                        .arg(pw->isVisible() ? 1 : 0);
        }
        out << "  parent[" << i << "]: " << p->metaObject()->className()
            << " name=\"" << p->objectName() << "\"" << extra
            << " IsExpanded=" << p->property("IsExpanded").toString()
            << " heightChange=" << p->property("heightChange").toString()
            << " PseudoStyle=" << p->property("PseudoStyleClassName").toString() << "\n";
        p = p->parent();
    }

    // 找卡片内的所有 UiKeyframeWidgetContainer（每个参数行旁边的关键帧菱形容器）
    const auto kids = card->findChildren<QWidget *>();
    int kfIdx = 0;
    for (QWidget *k : kids) {
        if (!k) continue;
        const QByteArray cn = k->metaObject()->className();
        if (cn == "UiKeyframeWidgetContainer") {
            ++kfIdx;
            QString rowLabel;
            if (QWidget *rowParent = k->parentWidget()) {
                for (QWidget *sib : rowParent->findChildren<QWidget *>()) {
                    if (sib && sib->property("text").isValid()) {
                        const QString t = sib->property("text").toString().trimmed();
                        if (!t.isEmpty()) { rowLabel = t; break; }
                    }
                }
            }
            const auto btns = k->findChildren<QAbstractButton *>();
            out << "  KF#" << kfIdx << " parent="
                << (k->parentWidget() ? k->parentWidget()->metaObject()->className() : "null")
                << " row=\"" << rowLabel << "\""
                << " vis=" << (k->isVisible() ? 1 : 0)
                << " btns=" << btns.size() << "\n";
            for (int bi = 0; bi < btns.size(); ++bi) {
                QAbstractButton *b = btns[bi];
                out << "    btn[" << bi << "] " << b->metaObject()->className()
                    << " name=\"" << b->objectName() << "\""
                    << " geom=(" << b->x() << "," << b->y() << " " << b->width() << "x" << b->height() << ")"
                    << " chkable=" << (b->isCheckable() ? 1 : 0)
                    << " chked=" << (b->isChecked() ? 1 : 0)
                    << " en=" << (b->isEnabled() ? 1 : 0)
                    << " vis=" << (b->isVisible() ? 1 : 0)
                    << " tip=\"" << b->toolTip() << "\"\n";
            }
        }
    }
}

static void runStructureDump() {
    QString buf;
    QTextStream out(&buf);
    out << "\n===== FOUNDATION DUMP " << QDateTime::currentDateTime().toString(Qt::ISODate) << " =====\n";

    int trCount = 0, dzCount = 0;
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *top : tops) {
        if (!top) continue;
        const auto widgets = top->findChildren<QWidget *>();
        for (QWidget *w : widgets) {
            if (!w || QByteArray(w->metaObject()->className()) != "UiEffectFilterWidget") continue;
            if (isTransformCard(w)) {
                ++trCount;
                dumpCardDetail(out, QString("TRANSFORM#%1").arg(trCount), w);
            } else if (isDynamicZoomCard(w)) {
                ++dzCount;
                dumpCardDetail(out, QString("DYNAMIC_ZOOM#%1").arg(dzCount), w);
            }
        }
    }
    out << "\nTotal: transformCards=" << trCount << ", dynamicZoomCards=" << dzCount << "\n";
    out << "===== END DUMP =====\n";
    appendLog(buf);
}

static QWidget *findVisibleTransformCard() {
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *top : tops) {
        if (!top) continue;
        const auto widgets = top->findChildren<QWidget *>();
        for (QWidget *w : widgets) {
            if (!w || !w->isVisible() || w->width() < 200) continue;
            if (QByteArray(w->metaObject()->className()) != "UiEffectFilterWidget") continue;
            if (isTransformCard(w)) return w;
        }
    }
    return nullptr;
}

static void runPyAsync(const QString &scriptArgs, std::function<void(const QString &)> onDone) {
    const QString script = "/Users/hentaisparkguy/ClaudeCodeRoom/Fusion-Templete/dynamic-zoom-pro/src/native_transform_kf_test.py";
    const std::string cmd = QString("/usr/bin/python3 \"%1\" %2 2>&1").arg(script, scriptArgs).toStdString();
    dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        std::string out;
        if (FILE *pipe = popen(cmd.c_str(), "r")) {
            char buf[512];
            while (fgets(buf, sizeof(buf), pipe)) out += buf;
            pclose(pipe);
        }
        const QString qout = QString::fromStdString(out).trimmed();
        dispatch_async(dispatch_get_main_queue(), ^{
            if (onDone) onDone(qout);
        });
    });
}

static void clickZoomKeyframeBtn(QWidget *trCard, QTextStream &out) {
    if (!trCard) return;
    // 优先点击 UiEffectParamZoomWidget 内的关键帧菱形按钮（btn[1], checkable=1）
    const auto kids = trCard->findChildren<QWidget *>();
    for (QWidget *k : kids) {
        if (!k || QByteArray(k->metaObject()->className()) != "UiEffectParamZoomWidget") continue;
        const auto btns = k->findChildren<QAbstractButton *>();
        for (QAbstractButton *b : btns) {
            if (b && b->isCheckable() && b->isEnabled()) {
                if (!b->isChecked()) {
                    b->click();
                    out << "Clicked Zoom KF btn (was unchecked -> now " << (b->isChecked() ? 1 : 0) << ")\n";
                } else {
                    out << "Zoom KF btn already checked at this frame\n";
                }
                return;
            }
        }
    }
    const bool ok = QMetaObject::invokeMethod(trCard, "HandleAddDelMasterKeyframe",
                                              Qt::DirectConnection, Q_ARG(bool, true));
    out << "Fallback HandleAddDelMasterKeyframe(true) -> ok=" << (ok ? 1 : 0) << "\n";
}

static void setZoomWidgetValue(QWidget *trCard, double val, QTextStream &out) {
    if (!trCard) return;
    const auto kids = trCard->findChildren<QWidget *>();
    for (QWidget *k : kids) {
        if (!k || QByteArray(k->metaObject()->className()) != "UiEffectParamZoomWidget") continue;
        // 打印一次子控件清单，看清数值输入控件的真实类型
        const auto subs = k->findChildren<QWidget *>();
        int setCount = 0;
        for (QWidget *s : subs) {
            if (!s) continue;
            const QByteArray scn = s->metaObject()->className();
            if (auto *le = qobject_cast<QLineEdit *>(s)) {
                out << "  LineEdit " << scn << " old=\"" << le->text() << "\" -> " << val << "\n";
                le->setText(QString::number(val, 'f', 3));
                QMetaObject::invokeMethod(le, "editingFinished");
                QMetaObject::invokeMethod(le, "returnPressed");
                ++setCount;
                break; // Zoom默认联动，改 X 即可
            }
            if (s->property("value").isValid() && !scn.contains("ScrollBar")) {
                out << "  ValWidget " << scn << " prop(value)=" << s->property("value").toString()
                    << " -> " << val << "\n";
                s->setProperty("value", val);
                QMetaObject::invokeMethod(s, "valueChanged", Q_ARG(double, val));
                QMetaObject::invokeMethod(s, "editingFinished");
                ++setCount;
                break;
            }
        }
        if (setCount == 0) {
            out << "  [WARN] UiEffectParamZoomWidget 未找到 QLineEdit/value 控件，子控件清单:\n";
            for (QWidget *s : subs) {
                if (!s) continue;
                out << "    - " << s->metaObject()->className() << " name=\"" << s->objectName()
                    << "\" text=\"" << s->property("text").toString()
                    << "\" val=\"" << s->property("value").toString() << "\"\n";
            }
        }
        return;
    }
}

static void runNativeKeyframeTest() {
    QWidget *trCard = findVisibleTransformCard();
    if (!trCard) {
        appendLog("\n===== NATIVE TRANSFORM KF TEST v2 =====\nERR: 未找到可见的「变换」卡片。\n");
        return;
    }
    appendLog(QString("\n===== NATIVE TRANSFORM KF TEST v2 %1 (card=0x%2) =====\n")
                  .arg(QDateTime::currentDateTime().toString(Qt::ISODate))
                  .arg(QString::number(reinterpret_cast<quintptr>(trCard), 16)));

    QPointer<QWidget> safeCard(trCard);
    // Step 1: 仅跳首帧（不再用 SetProperty 覆盖静态值），先点亮关键帧，再向检查器控件写入 1.000
    runPyAsync("jump_start", [safeCard](const QString &res1) {
        QString log1;
        QTextStream out1(&log1);
        out1 << "Step1(jump_start): " << res1 << "\n";
        clickZoomKeyframeBtn(safeCard, out1);
        setZoomWidgetValue(safeCard, 1.0, out1);
        appendLog(log1);

        QTimer::singleShot(300, [safeCard]() {
            // Step 2: 仅跳尾帧，再向检查器控件写入 1.150（已开启关键帧会自动记录尾帧关键帧！）
            runPyAsync("jump_end", [safeCard](const QString &res2) {
                QString log2;
                QTextStream out2(&log2);
                out2 << "Step2(jump_end): " << res2 << "\n";
                setZoomWidgetValue(safeCard, 1.15, out2);
                appendLog(log2);

                QTimer::singleShot(300, []() {
                    runPyAsync("verify", [](const QString &res3) {
                        appendLog(QString("Step3(verify mid): %1\n===== END KF TEST v2 =====\n").arg(res3));
                    });
                });
            });
        });
    });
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
            const char *propKey = "_df_dt_probe_menu";
            if (menu->property(propKey).toBool()) {
                g_menuInstalled = true;
                return;
            }
            menu->setProperty(propKey, true);
            g_menuInstalled = true;

            QMenu *sub = menu->addMenu("动态变换地基探针");
            QAction *a1 = sub->addAction("1. 导出「变换 / 动态缩放」卡片结构");
            QObject::connect(a1, &QAction::triggered, []() { runStructureDump(); });

            QAction *a2 = sub->addAction("2. 测试原生「变换」首尾自动打关键帧 (1.0→1.15)");
            QObject::connect(a2, &QAction::triggered, []() { runNativeKeyframeTest(); });
            return;
        }
    }
}

static void installProbe() {
    if (g_installed) return;
    if (const char *dis = std::getenv("RESOLVE_DYNAMIC_TRANSFORM_PROBE_DISABLE")) {
        if (dis[0] == '1') return;
    }
    g_installed = true;
    appendLog(QString("\n[DynamicTransformProbe v0.1] loaded at %1\n")
                  .arg(QDateTime::currentDateTime().toString(Qt::ISODate)));

    g_timer = new QTimer(QCoreApplication::instance());
    g_timer->setInterval(1200);
    QObject::connect(g_timer, &QTimer::timeout, []() {
        installMenuAction();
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

__attribute__((constructor)) static void dynamic_transform_probe_init() {
    scheduleMacInstall();
}

} // namespace dt_probe
