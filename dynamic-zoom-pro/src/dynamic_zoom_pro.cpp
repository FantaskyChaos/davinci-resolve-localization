// DaVinci Resolve 动态缩放增强插件（DynamicZoomPro v0.3.0）
// 嵌入剪辑页检查器「动态缩放」卡片底部（3 行紧凑，98px 高，无黑空隙）：
//   第 1 行：运镜模式 [缩放 | ←左 | →右 | ↑上 | ↓下] + 速度 (%/秒)
//   第 2 行：可视化「轴心」3×3 九宫格 + 缓动（线性/缓入/缓出/缓入缓出）
//   第 3 行：[应用到选中片段] [清除] + 状态提示
// 遵循 PLUGIN_ISOLATION_GUIDE.md & RESOLVE_UI_PLUGIN_PLAYBOOK.md

#include <dispatch/dispatch.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSaveFile>
#include <QtCore/QString>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtCore/QVariant>

#include <QtGui/qevent.h>

#include <QtWidgets/qaction.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qframe.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qwidget.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>

class DzButton : public QLabel {
public:
    std::function<void()> onClicked;

    explicit DzButton(const QString &text, QWidget *parent = nullptr) : QLabel(text, parent) {
        setAlignment(Qt::AlignCenter);
        setCursor(Qt::PointingHandCursor);
    }

protected:
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (event && event->button() == Qt::LeftButton && rect().contains(event->pos())) {
            if (onClicked) onClicked();
            event->accept();
            return;
        }
        QLabel::mouseReleaseEvent(event);
    }
};

namespace dz_pro {

static constexpr const char *kMotionKeys[5] = {"zoom", "pan_left", "pan_right", "pan_up", "pan_down"};
static constexpr const char *kMotionLabels[5] = {"缩放", "←左", "→右", "↑上", "↓下"};
static constexpr int kBarHeight = 98;

struct BarRefs {
    QPointer<QWidget> card;
    QPointer<QFrame> bar;
    QPointer<QLineEdit> speedEdit;
    QPointer<DzButton> motionBtns[5];
    QPointer<DzButton> gridBtns[9];
    QPointer<DzButton> easeBtn;
    QPointer<QLabel> hintLbl;
    QPointer<QLabel> statusLbl;
};

static bool g_installed = false;
static bool g_menuInstalled = false;
static bool g_enabled = true;
static bool g_busy = false;

static QString g_motion = "zoom";
static double g_speedPct = 3.0;
static double g_anchorX = 0.5;
static double g_anchorY = 0.5;
static QString g_ease = "linear";
static QString g_lastStatus = "就绪";

static QList<BarRefs> g_bars;
static QTimer *g_timer = nullptr;
static QPointer<QAction> g_toggleAction;

static QString configDirPath() {
    QString base = QDir::homePath() + "/Library/Application Support/ResolveDynamicZoomPro";
    QDir().mkpath(base);
    return base;
}

static QString configFilePath() {
    return configDirPath() + "/config.json";
}

static QString engineScriptPath() {
    const QString installed = configDirPath() + "/dz_apply.py";
    if (QFile::exists(installed)) return installed;
    return "/Users/hentaisparkguy/ClaudeCodeRoom/Fusion-Templete/dynamic-zoom-pro/src/dz_apply.py";
}

static void loadConfig() {
    QFile f(configFilePath());
    if (!f.open(QIODevice::ReadOnly)) return;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return;
    const QJsonObject obj = doc.object();
    if (obj.contains("enabled") && obj["enabled"].isBool()) g_enabled = obj["enabled"].toBool();
    if (obj.contains("motion") && obj["motion"].isString()) g_motion = obj["motion"].toString();
    if (obj.contains("speedPct") && obj["speedPct"].isDouble()) g_speedPct = obj["speedPct"].toDouble();
    if (obj.contains("anchorX") && obj["anchorX"].isDouble()) g_anchorX = obj["anchorX"].toDouble();
    if (obj.contains("anchorY") && obj["anchorY"].isDouble()) g_anchorY = obj["anchorY"].toDouble();
    if (obj.contains("ease") && obj["ease"].isString()) g_ease = obj["ease"].toString();
}

static void saveConfig() {
    QJsonObject obj;
    obj["version"] = "0.3.0";
    obj["enabled"] = g_enabled;
    obj["motion"] = g_motion;
    obj["speedPct"] = g_speedPct;
    obj["anchorX"] = g_anchorX;
    obj["anchorY"] = g_anchorY;
    obj["ease"] = g_ease;
    QSaveFile sf(configFilePath());
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    sf.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    sf.commit();
}

static QString easeLabel() {
    if (g_ease == "in") return "缓入 ▾";
    if (g_ease == "out") return "缓出 ▾";
    if (g_ease == "in_out") return "缓入缓出 ▾";
    return "线性 ▾";
}

static QString motionHint() {
    if (g_motion == "zoom") return QString("轴心 (%1, %2)").arg(g_anchorX, 0, 'f', 1).arg(g_anchorY, 0, 'f', 1);
    return "平移自动防黑边";
}

static void styleBtn(DzButton *b, bool active, bool primary = false) {
    if (!b) return;
    if (primary) {
        b->setStyleSheet(
            "QLabel { background:#2f6fe4; color:#ffffff; border:1px solid #4d88f0;"
            " border-radius:4px; font-size:11px; font-weight:600; padding:0 6px; }"
            "QLabel:hover { background:#3d7ef5; }");
    } else if (active) {
        b->setStyleSheet(
            "QLabel { background:#385078; color:#eef4ff; border:1px solid #5c8ce0;"
            " border-radius:4px; font-size:11px; padding:0 2px; }");
    } else {
        b->setStyleSheet(
            "QLabel { background:#2d3036; color:#cfd4dc; border:1px solid #42464e;"
            " border-radius:4px; font-size:11px; padding:0 2px; }"
            "QLabel:hover { background:#393e47; }");
    }
}

static void syncAllBars() {
    for (const auto &b : g_bars) {
        if (!b.bar) continue;
        if (b.speedEdit && !b.speedEdit->hasFocus()) {
            b.speedEdit->setText(QString::number(g_speedPct, 'f', 1));
        }
        for (int i = 0; i < 5; ++i) {
            styleBtn(b.motionBtns[i], g_motion == QString::fromLatin1(kMotionKeys[i]));
        }
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) {
                const int idx = row * 3 + col;
                const double gx = col * 0.5;
                const double gy = (2 - row) * 0.5;
                const bool near = (std::abs(g_anchorX - gx) < 0.08 && std::abs(g_anchorY - gy) < 0.08);
                if (b.gridBtns[idx]) {
                    b.gridBtns[idx]->setStyleSheet(
                        near
                            ? "QLabel { background:#4c86f0; border:1px solid #8ab4ff; border-radius:2px; }"
                            : "QLabel { background:#2a2d33; border:1px solid #484d57; border-radius:2px; }"
                              "QLabel:hover { background:#3d434f; }");
                }
            }
        }
        if (b.easeBtn) b.easeBtn->setText(easeLabel());
        if (b.hintLbl) b.hintLbl->setText(motionHint());
        if (b.statusLbl) b.statusLbl->setText(g_lastStatus);
    }
}

static void setStatusAll(const QString &msg) {
    g_lastStatus = msg;
    for (const auto &b : g_bars) {
        if (b.statusLbl) b.statusLbl->setText(msg);
    }
}

static void runEngineAsync(const QString &action, const QString &jsonParams,
                           std::function<void(const QJsonObject &)> onDone) {
    if (g_busy) {
        setStatusAll("处理中…");
        return;
    }
    g_busy = true;
    const QString script = engineScriptPath();
    const std::string cmd =
        (action == "apply")
            ? QString("/usr/bin/python3 \"%1\" apply --params '%2' 2>&1")
                  .arg(script, QString(jsonParams).replace("'", "'\\''"))
                  .toStdString()
            : QString("/usr/bin/python3 \"%1\" %2 2>&1")
                  .arg(script, action)
                  .toStdString();

    dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        std::string output;
        if (FILE *pipe = popen(cmd.c_str(), "r")) {
            char buf[512];
            while (fgets(buf, sizeof(buf), pipe)) output += buf;
            pclose(pipe);
        }
        const QByteArray raw = QByteArray::fromStdString(output).trimmed();
        dispatch_async(dispatch_get_main_queue(), ^{
            g_busy = false;
            QJsonParseError err{};
            const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
            QJsonObject obj;
            if (err.error == QJsonParseError::NoError && doc.isObject()) {
                obj = doc.object();
            } else {
                obj["ok"] = false;
                obj["error"] = raw.isEmpty() ? QString("执行失败") : QString::fromUtf8(raw.left(60));
            }
            onDone(obj);
        });
    });
}

static void applyMotion(QLineEdit *srcEdit) {
    if (srcEdit) {
        bool ok = false;
        const double v = srcEdit->text().trimmed().toDouble(&ok);
        if (ok) g_speedPct = std::max(-100.0, std::min(100.0, v));
    }
    saveConfig();
    syncAllBars();

    QJsonObject p;
    p["motion"] = g_motion;
    p["speedPctPerSec"] = g_speedPct;
    p["anchorX"] = g_anchorX;
    p["anchorY"] = g_anchorY;
    p["ease"] = g_ease;

    setStatusAll("正在应用…");
    runEngineAsync("apply", QString::fromUtf8(QJsonDocument(p).toJson(QJsonDocument::Compact)),
                   [](const QJsonObject &res) {
                       if (res["ok"].toBool()) {
                           QString mLabel = "缩放";
                           for (int i = 0; i < 5; ++i) {
                               if (g_motion == QString::fromLatin1(kMotionKeys[i])) {
                                   mLabel = QString::fromUtf8(kMotionLabels[i]);
                                   break;
                               }
                           }
                           setStatusAll(QString("已应用 %1 片段 (%2 %3%/s)")
                                            .arg(res["applied"].toInt(1))
                                            .arg(mLabel)
                                            .arg(g_speedPct, 0, 'f', 1));
                       } else {
                           setStatusAll(res["error"].toString("应用失败"));
                       }
                   });
}

static void clearSelected() {
    setStatusAll("正在清除…");
    runEngineAsync("clear", "{}", [](const QJsonObject &res) {
        if (res["ok"].toBool()) {
            setStatusAll(QString("已清除 %1 个").arg(res["removed"].toInt(0)));
        } else {
            setStatusAll(res["error"].toString("清除失败"));
        }
    });
}

static void relayoutCard(QWidget *card, QFrame *bar, bool expanded) {
    if (!card) return;
    int origH = card->property("_df_dz_pro_orig_h").toInt();
    if (origH < 30 || origH > 120) {
        origH = 58;
        card->setProperty("_df_dz_pro_orig_h", origH);
    }

    // 锁住原生装「缓动 / 交换」的内层 QFrame，避免拉出黑空隙
    for (QObject *child : card->children()) {
        if (!child || child == bar) continue;
        if (auto *cw = qobject_cast<QWidget *>(child)) {
            if (cw->objectName() == "_df_dz_pro_bar") continue;
            if (expanded) {
                if (!cw->property("_df_dz_pro_saved_maxh").isValid()) {
                    cw->setProperty("_df_dz_pro_saved_maxh", cw->maximumHeight());
                }
                cw->setMaximumHeight(std::max(48, origH - 4));
            } else if (cw->property("_df_dz_pro_saved_maxh").isValid()) {
                cw->setMaximumHeight(cw->property("_df_dz_pro_saved_maxh").toInt());
            }
        }
    }

    const int wantH = expanded ? (origH + kBarHeight + 6) : origH;
    if (card->minimumHeight() != wantH || (expanded && card->maximumHeight() != wantH)) {
        card->setMinimumHeight(wantH);
        card->setMaximumHeight(expanded ? wantH : 16777215);
        card->resize(card->width(), wantH);
    }
    if (bar && expanded) {
        const int pw = std::max(350, card->width() - 8);
        bar->setGeometry(4, origH, pw, kBarHeight);
        bar->show();
        bar->raise();
    } else if (bar) {
        bar->hide();
    }

    QObject *p = card->parent();
    for (int i = 0; i < 6 && p; ++i) {
        const QByteArray cn = p->metaObject()->className();
        if (i == 0 && cn == "UiDrawerWidgetItemContainer") {
            if (auto *pw = qobject_cast<QWidget *>(p)) {
                if (pw->minimumHeight() != wantH + 2) pw->setMinimumHeight(wantH + 2);
                pw->updateGeometry();
            }
        }
        if (cn == "UiEffectFilterWidget") QMetaObject::invokeMethod(p, "SignalForceUpdateLayout");
        else if (cn == "UiDrawerWidget") QMetaObject::invokeMethod(p, "OnUpdateLayout");
        if (auto *pw = qobject_cast<QWidget *>(p)) pw->updateGeometry();
        p = p->parent();
    }
}

static BarRefs createCompactBar(QWidget *card) {
    BarRefs refs;
    refs.card = card;

    auto *bar = new QFrame(card);
    bar->setObjectName("_df_dz_pro_bar");
    bar->setStyleSheet(
        "QFrame#_df_dz_pro_bar { background:#23262b; border:1px solid #353941; border-radius:5px; }"
        "QLabel { color:#b9bec7; font-size:11px; background:transparent; border:none; }");
    refs.bar = bar;

    // 第 1 行：运镜按钮 [缩放 | ←左 | →右 | ↑上 | ↓下] + 速度
    for (int i = 0; i < 5; ++i) {
        auto *mb = new DzButton(QString::fromUtf8(kMotionLabels[i]), bar);
        mb->setGeometry(8 + i * 44, 6, 40, 22);
        refs.motionBtns[i] = mb;
        const QString key = QString::fromLatin1(kMotionKeys[i]);
        mb->onClicked = [key]() {
            g_motion = key;
            saveConfig();
            syncAllBars();
        };
    }

    auto *lblSpd = new QLabel("速度", bar);
    lblSpd->setGeometry(236, 6, 26, 22);

    auto *edit = new QLineEdit(bar);
    edit->setGeometry(264, 6, 44, 22);
    edit->setText(QString::number(g_speedPct, 'f', 1));
    edit->setStyleSheet(
        "QLineEdit { background:#181a1e; color:#e6e9ef; border:1px solid #3c4048;"
        " border-radius:3px; padding:0 4px; font-size:11px; }"
        "QLineEdit:focus { border:1px solid #5c8ce0; }");
    refs.speedEdit = edit;
    QObject::connect(edit, &QLineEdit::editingFinished, [edit]() {
        bool ok = false;
        const double v = edit->text().trimmed().toDouble(&ok);
        if (ok) {
            g_speedPct = std::max(-100.0, std::min(100.0, v));
            saveConfig();
            syncAllBars();
        }
    });

    auto *lblUnit = new QLabel("%/s", bar);
    lblUnit->setGeometry(312, 6, 26, 22);

    // 第 2 行：轴心 3×3 九宫格 + 坐标提示 + 缓动
    auto *lblPivot = new QLabel("轴心", bar);
    lblPivot->setGeometry(8, 38, 28, 20);

    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            const int idx = row * 3 + col;
            auto *gb = new DzButton("", bar);
            gb->setGeometry(40 + col * 16, 33 + row * 11, 13, 9);
            refs.gridBtns[idx] = gb;
            const double gx = col * 0.5;
            const double gy = (2 - row) * 0.5;
            gb->onClicked = [gx, gy]() {
                g_anchorX = gx;
                g_anchorY = gy;
                saveConfig();
                syncAllBars();
            };
        }
    }

    auto *hint = new QLabel(motionHint(), bar);
    hint->setGeometry(96, 38, 128, 20);
    hint->setStyleSheet("color:#8b93a1; font-size:10px;");
    refs.hintLbl = hint;

    auto *lblEase = new QLabel("缓动", bar);
    lblEase->setGeometry(236, 37, 26, 22);

    auto *easeBtn = new DzButton(easeLabel(), bar);
    easeBtn->setGeometry(264, 37, 74, 22);
    styleBtn(easeBtn, false);
    refs.easeBtn = easeBtn;
    easeBtn->onClicked = [easeBtn]() {
        QMenu menu(easeBtn);
        struct EOpt { const char *label; const char *key; };
        const EOpt opts[] = {
            {"线性", "linear"},
            {"缓入", "in"},
            {"缓出", "out"},
            {"缓入缓出", "in_out"},
        };
        for (const auto &o : opts) {
            QAction *a = menu.addAction(QString::fromUtf8(o.label));
            QObject::connect(a, &QAction::triggered, [key = QString::fromLatin1(o.key)]() {
                g_ease = key;
                saveConfig();
                syncAllBars();
            });
        }
        menu.exec(easeBtn->mapToGlobal(QPoint(0, easeBtn->height())));
    };

    // 第 3 行：应用 + 清除 + 状态
    auto *applyBtn = new DzButton("应用到选中片段", bar);
    applyBtn->setGeometry(8, 69, 108, 22);
    styleBtn(applyBtn, false, true);
    applyBtn->onClicked = [edit]() { applyMotion(edit); };

    auto *clearBtn = new DzButton("清除", bar);
    clearBtn->setGeometry(122, 69, 44, 22);
    styleBtn(clearBtn, false);
    clearBtn->onClicked = []() { clearSelected(); };

    auto *status = new QLabel(g_lastStatus, bar);
    status->setGeometry(174, 69, 210, 22);
    status->setStyleSheet("color:#8b93a1; font-size:10px;");
    refs.statusLbl = status;

    return refs;
}

static void scanAndEmbedVisibleCards() {
    for (int i = g_bars.size() - 1; i >= 0; --i) {
        if (!g_bars[i].card || !g_bars[i].bar) {
            g_bars.removeAt(i);
        } else if (!g_enabled) {
            relayoutCard(g_bars[i].card, g_bars[i].bar, false);
        } else if (g_bars[i].card->isVisible() && g_bars[i].card->height() < kBarHeight + 40) {
            relayoutCard(g_bars[i].card, g_bars[i].bar, true);
        }
    }
    if (!g_enabled) return;

    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *top : tops) {
        if (!top) continue;
        const auto widgets = top->findChildren<QWidget *>();
        for (QWidget *w : widgets) {
            if (!w || !w->isVisible() || w->width() < 100) continue;
            if (QByteArray(w->metaObject()->className()) != "UiDynamicZoomEaseWidget") continue;

            QWidget *card = w->parentWidget();
            for (int i = 0; i < 4 && card; ++i) {
                if (QByteArray(card->metaObject()->className()) == "UiEffectFilterWidget") break;
                card = card->parentWidget();
            }
            if (!card || card->width() < 200) continue;
            if (card->property("_df_dz_pro_has_bar").toBool()) continue;

            card->setProperty("_df_dz_pro_has_bar", true);
            BarRefs refs = createCompactBar(card);
            g_bars.append(refs);
            relayoutCard(card, refs.bar, true);
            syncAllBars();
        }
    }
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
            const char *propKey = "_df_dz_pro_menu_v3";
            if (menu->property(propKey).toBool()) {
                g_menuInstalled = true;
                return;
            }
            menu->setProperty(propKey, true);
            g_menuInstalled = true;

            QAction *act = menu->addAction("动态缩放增强（轴心与平移）");
            act->setCheckable(true);
            act->setChecked(g_enabled);
            g_toggleAction = act;
            QObject::connect(act, &QAction::triggered, [](bool checked) {
                g_enabled = checked;
                saveConfig();
                for (const auto &b : g_bars) {
                    relayoutCard(b.card, b.bar, g_enabled);
                }
            });
            return;
        }
    }
}

static void installPlugin() {
    if (g_installed) return;
    if (const char *dis = std::getenv("RESOLVE_DYNAMIC_ZOOM_PRO_DISABLE")) {
        if (dis[0] == '1') return;
    }
    g_installed = true;
    loadConfig();

    g_timer = new QTimer(QCoreApplication::instance());
    g_timer->setInterval(1200);
    QObject::connect(g_timer, &QTimer::timeout, []() {
        installMenuAction();
        scanAndEmbedVisibleCards();
    });
    g_timer->start();
}

static void scheduleMacInstall() {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 1200 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                       if (g_installed) return;
                       if (QCoreApplication::instance()) {
                           installPlugin();
                       } else {
                           scheduleMacInstall();
                       }
                   });
}

__attribute__((constructor)) static void dynamic_zoom_pro_init() {
    scheduleMacInstall();
}

} // namespace dz_pro
