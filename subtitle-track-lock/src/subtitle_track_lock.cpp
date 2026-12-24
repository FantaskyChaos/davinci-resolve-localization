// DaVinci Resolve 固定字幕轨高度插件（SubtitleTrackLock v0.8.4）
// 核心逻辑：
//   1. 【精准区分字幕分隔条 vs 音视频分隔条】
//      - 仅当鼠标按下瞬间光标落在「字幕分隔条水平带（±18px）」内，才认定为用户调整字幕区高度并保存；
//      - 拖动音视频分隔条、双时间线分隔条或监视器分隔条时，即使 Resolve 连带撑大字幕轨，松手后也立刻还原！
//   2. 【零延迟 1 像素级左右对齐（消除调整时闪歪）】
//      - 在右侧 SubtitleTracksView / viewport 收到 Paint/Resize 事件前同步完成 sceneRect 补偿，
//        在画面绘制到屏幕前即把 +5px 漂移归零，彻底消除“先歪一下再弹齐”的闪烁；
//   3. 【防撞墙死循环】新增 hitLimit 标记，触及 Resolve 内部极限时停止重复尝试。
// 遵循 PLUGIN_ISOLATION_GUIDE.md：
//   - 配置目录：~/Library/Application Support/ResolveSubtitleTrackLock/config.json
//   - 禁用环境变量：RESOLVE_SUBTITLE_TRACK_LOCK_DISABLE=1
//   - Qt 属性前缀：_df_subtitle_lock_*

#include <dispatch/dispatch.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QElapsedTimer>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QList>
#include <QtCore/QMetaObject>
#include <QtCore/QObject>
#include <QtCore/QPointF>
#include <QtCore/QPointer>
#include <QtCore/QRectF>
#include <QtCore/QSaveFile>
#include <QtCore/QString>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtCore/QVariant>

#include <QtGui/qcursor.h>

#include <QtWidgets/qaction.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qgraphicsitem.h>
#include <QtWidgets/qgraphicsscene.h>
#include <QtWidgets/qgraphicsview.h>
#include <QtWidgets/qinputdialog.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qwidget.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace subtitle_lock {

static constexpr int kMinAllowedHeight = 40;
static constexpr int kMaxAllowedHeight = 320;
static constexpr int kDefaultTargetHeight = 40;
static constexpr int kScrollBarAlwaysOff = 1;
static constexpr int kScrollBarAsNeeded = 0;

struct TrackedTimeline {
    QPointer<QGraphicsScene> scene;
    QPointer<QGraphicsView> view;
    QPointer<QGraphicsObject> subProxy;
    QPointer<QGraphicsObject> subSplitter;
    QPointer<QWidget> subTracksView;
    QPointer<QWidget> subControlsView;

    int lastSceneH = -1;
    bool settled = false;
    bool hitLimit = false;
    bool alignUnsupported = false;
    bool draggingSplitter = false;
    qreal dragStartH = -1.0;
    int dragStartSceneH = -1;
};

static bool g_installed = false;
static bool g_enabled = true;
static bool g_hideScrollBar = false;
static bool g_menuInstalled = false;
static bool g_leftButtonDown = false;
static bool g_pluginAdjusting = false;
static bool g_aligning = false;
static bool g_finalizePending = false;
static int g_targetHeight = kDefaultTargetHeight;
static int g_rescanTick = 0;

static QElapsedTimer g_dragCooldown;
static QList<TrackedTimeline> g_timelines;
static QTimer *g_syncTimer = nullptr;
static QObject *g_dragWatcher = nullptr;
static QPointer<QAction> g_enableAction;
static QPointer<QAction> g_hideBarAction;
static QPointer<QAction> g_currentInfoAction;
static QPointer<QAction> g_preset40Action;
static QPointer<QAction> g_preset52Action;
static QPointer<QAction> g_preset72Action;
static QPointer<QAction> g_preset96Action;

static QString configDirPath() {
    QString base = QDir::homePath() + "/Library/Application Support/ResolveSubtitleTrackLock";
    QDir().mkpath(base);
    return base;
}

static QString configFilePath() {
    return configDirPath() + "/config.json";
}

static QString debugLogPath() {
    return configDirPath() + "/splitter.log";
}

static QString geomDumpPath() {
    return configDirPath() + "/geom_dump.log";
}

static void dumpViewGeom(QTextStream &out, const QString &tag, QWidget *w, QGraphicsObject *proxy) {
    if (!w) {
        out << "  " << tag << ": <null>\n";
        return;
    }
    const QRect g = w->geometry();
    out << "  " << tag << " cls=" << w->metaObject()->className()
        << " name=\"" << w->objectName() << "\""
        << " geom=(" << g.x() << "," << g.y() << " " << g.width() << "x" << g.height() << ")"
        << " minH=" << w->minimumHeight()
        << " hPol=" << w->property("horizontalScrollBarPolicy").toInt()
        << " vPol=" << w->property("verticalScrollBarPolicy").toInt();
    if (proxy) {
        const QRectF pr = proxy->sceneBoundingRect();
        out << " proxySceneRect=(" << pr.x() << "," << pr.y() << " " << pr.width() << "x" << pr.height() << ")";
    }
    out << "\n";
    if (auto *gv = qobject_cast<QGraphicsView *>(w)) {
        const QRectF sr = gv->sceneRect();
        const QPointF topLeftScene = gv->mapToScene(0, 0);
        const QPointF botLeftScene = gv->mapToScene(0, gv->viewport() ? gv->viewport()->height() : gv->height());
        out << "    QGraphicsView sceneRect=(" << sr.x() << "," << sr.y() << " " << sr.width() << "x" << sr.height() << ")"
            << " mapToScene(topY)=" << topLeftScene.y()
            << " mapToScene(botY)=" << botLeftScene.y() << "\n";
        if (QWidget *vp = gv->viewport()) {
            const QRect vg = vp->geometry();
            out << "    viewport name=\"" << vp->objectName() << "\""
                << " geom=(" << vg.x() << "," << vg.y() << " " << vg.width() << "x" << vg.height() << ")\n";
        }
    }
    const auto kids = w->findChildren<QWidget *>();
    for (QWidget *k : kids) {
        if (!QByteArray(k->metaObject()->className()).contains("ScrollBar")) continue;
        const QRect kg = k->geometry();
        out << "    ScrollBar cls=" << k->metaObject()->className()
            << " geom=(" << kg.x() << "," << kg.y() << " " << kg.width() << "x" << kg.height() << ")"
            << " vis=" << (k->isVisible() ? 1 : 0)
            << " val=" << k->property("value").toInt()
            << " min=" << k->property("minimum").toInt()
            << " max=" << k->property("maximum").toInt()
            << " page=" << k->property("pageStep").toInt() << "\n";
    }
}

static void dumpAllTimelinesGeom(const QString &reason) {
    QFile f(geomDumpPath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    QTextStream out(&f);
    out << "=== GEOM_DUMP [" << reason << "] "
        << QDateTime::currentDateTime().toString("hh:mm:ss.zzz")
        << " enabled=" << g_enabled << " hideScrollBar=" << g_hideScrollBar
        << " targetHeight=" << g_targetHeight << " ===\n";

    // 查找所有 SubtitleTrackControlsView 以便与每个 scene 精确配对
    QList<QWidget *> ctrlWidgets;
    for (QWidget *top : QApplication::topLevelWidgets()) {
        if (!top) continue;
        if (top->objectName() == "SubtitleTrackControlsView") ctrlWidgets.append(top);
        for (QObject *obj : top->findChildren<QObject *>()) {
            if (obj && obj->objectName() == "SubtitleTrackControlsView") {
                if (auto *cw = qobject_cast<QWidget *>(obj)) ctrlWidgets.append(cw);
            }
        }
    }

    for (int i = 0; i < g_timelines.size(); ++i) {
        const auto &tl = g_timelines[i];
        out << "TL[" << i << "] scene=0x"
            << QString::number(reinterpret_cast<quintptr>(tl.scene.data()), 16)
            << " viewH=" << (tl.view ? tl.view->height() : -1) << "\n";
        if (tl.subSplitter) {
            const QRectF sp = tl.subSplitter->sceneBoundingRect();
            out << "  subSplitter y=" << tl.subSplitter->y()
                << " sceneRect=(" << sp.x() << "," << sp.y() << " " << sp.width() << "x" << sp.height() << ")\n";
        }
        dumpViewGeom(out, "RIGHT(SubtitleTracksView)", tl.subTracksView, tl.subProxy);

        QWidget *matchedCtrl = nullptr;
        QGraphicsObject *matchedCtrlProxy = nullptr;
        if (tl.scene) {
            const auto items = tl.scene->items();
            for (QWidget *cw : ctrlWidgets) {
                if (!cw) continue;
                void *rawProxy = cw->graphicsProxyWidget();
                if (!rawProxy) continue;
                for (QGraphicsItem *it : items) {
                    if (!it) continue;
                    QGraphicsObject *go = it->toGraphicsObject();
                    if (go && go == rawProxy) {
                        matchedCtrl = cw;
                        matchedCtrlProxy = go;
                        break;
                    }
                }
                if (matchedCtrl) break;
            }
        }
        dumpViewGeom(out, "LEFT(SubtitleTrackControlsView)", matchedCtrl, matchedCtrlProxy);
    }
    out << "=== END ===\n";
    out.flush();
}

static int clampHeight(int h) {
    return std::max(kMinAllowedHeight, std::min(kMaxAllowedHeight, h));
}

static void appendDebug(const QString &line) {
    QFile f(debugLogPath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    QTextStream out(&f);
    out << QDateTime::currentDateTime().toString("hh:mm:ss.zzz") << " " << line << "\n";
    out.flush();
}

static void loadConfig() {
    QFile f(configFilePath());
    if (!f.open(QIODevice::ReadOnly)) return;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return;
    const QJsonObject obj = doc.object();
    if (obj.contains("enabled") && obj["enabled"].isBool()) {
        g_enabled = obj["enabled"].toBool();
    }
    if (obj.contains("hideScrollBar") && obj["hideScrollBar"].isBool()) {
        g_hideScrollBar = obj["hideScrollBar"].toBool();
    }
    if (obj.contains("targetHeight") && obj["targetHeight"].isDouble()) {
        g_targetHeight = clampHeight(obj["targetHeight"].toInt(kDefaultTargetHeight));
    }
}

static void saveConfig() {
    QJsonObject obj;
    obj["enabled"] = g_enabled;
    obj["hideScrollBar"] = g_hideScrollBar;
    obj["targetHeight"] = g_targetHeight;
    obj["version"] = "0.8.4";
    QSaveFile sf(configFilePath());
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    sf.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    sf.commit();
}

static bool isScrollBarWidget(QWidget *w) {
    if (!w) return false;
    return QByteArray(w->metaObject()->className()).contains("ScrollBar");
}

static void applyScrollBarPolicy(QWidget *outer, bool hide) {
    if (!outer) return;
    const int policy = hide ? kScrollBarAlwaysOff : kScrollBarAsNeeded;
    if (outer->property("horizontalScrollBarPolicy").isValid()) {
        if (outer->property("horizontalScrollBarPolicy").toInt() != policy) {
            outer->setProperty("horizontalScrollBarPolicy", policy);
        }
    }
    const auto kids = outer->findChildren<QWidget *>();
    for (QWidget *k : kids) {
        if (!isScrollBarWidget(k)) continue;
        if (k->width() > k->height() && k->height() <= 24) {
            if (hide) {
                if (k->isVisible()) {
                    k->setProperty("_df_subtitle_lock_hid_bar", true);
                    k->hide();
                }
            } else if (k->property("_df_subtitle_lock_hid_bar").toBool()) {
                k->setProperty("_df_subtitle_lock_hid_bar", false);
                k->show();
            }
        }
    }
}

static void alignRightSubtitleViewToLeft(TrackedTimeline &tl, int index) {
    Q_UNUSED(index);
    if (g_aligning || !tl.subTracksView || !tl.subControlsView) return;
    auto *rightGV = qobject_cast<QGraphicsView *>(tl.subTracksView.data());
    auto *leftGV = qobject_cast<QGraphicsView *>(tl.subControlsView.data());
    if (!rightGV || !leftGV) return;
    QWidget *rightVp = rightGV->viewport();
    QWidget *leftVp = leftGV->viewport();
    if (!rightVp || !leftVp || rightVp->height() < 10 || leftVp->height() < 10) return;

    const qreal rightBotY = rightGV->mapToScene(0, rightVp->height()).y();
    const qreal leftBotY = leftGV->mapToScene(0, leftVp->height()).y();
    const qreal delta = rightBotY - leftBotY;
    // 偏差在 1.5px 以内视为已齐平；超过 24px 可能是用户滚动位置不同，不强行干预
    if (std::abs(delta) < 1.5 || std::abs(delta) > 24.0) return;

    const QRectF oldSr = rightGV->sceneRect();
    const qreal newH = oldSr.height() - delta;
    if (newH < 4.0) return;

    g_aligning = true;
    QRectF newSr = oldSr;
    newSr.setHeight(newH);
    rightGV->setSceneRect(newSr);

    const qreal afterRightBotY = rightGV->mapToScene(0, rightVp->height()).y();
    const qreal afterDelta = afterRightBotY - leftBotY;
    if (std::abs(afterDelta) >= std::abs(delta) - 0.25) {
        // 本次未生效则还原，但不永久关闭对齐能力
        rightGV->setSceneRect(oldSr);
    }
    g_aligning = false;
}

static void refreshTimelinesCache() {
    // 仅每 ~2 秒重新发现一次新打开的双轨/堆叠时间线，平时直接复用缓存（零卡顿）
    bool hasValid = false;
    for (const auto &tl : g_timelines) {
        if (tl.scene && tl.subProxy && tl.subSplitter && tl.subTracksView) {
            hasValid = true;
            break;
        }
    }
    if (hasValid && g_rescanTick > 0) {
        --g_rescanTick;
        return;
    }
    if (!hasValid && g_rescanTick > 0) {
        --g_rescanTick;
        return;
    }
    g_rescanTick = 12;

    QList<QGraphicsScene *> scenes;
    QList<QGraphicsView *> views;
    QList<QWidget *> subWidgets;
    QList<QWidget *> subControlWidgets;

    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *top : tops) {
        if (!top) continue;
        if (top->objectName() == "SubtitleTracksView") {
            subWidgets.append(top);
        } else if (top->objectName() == "SubtitleTrackControlsView") {
            subControlWidgets.append(top);
        }
        const auto objs = top->findChildren<QObject *>();
        for (QObject *obj : objs) {
            if (!obj) continue;
            const QByteArray cls = obj->metaObject()->className();
            if (cls == "UiTiSequenceScene") {
                if (auto *sc = qobject_cast<QGraphicsScene *>(obj)) {
                    if (!sc->items().isEmpty()) scenes.append(sc);
                }
            } else if (cls == "UiTiSequenceView") {
                if (auto *gv = qobject_cast<QGraphicsView *>(obj)) {
                    views.append(gv);
                }
            } else if (obj->objectName() == "SubtitleTracksView") {
                if (auto *sw = qobject_cast<QWidget *>(obj)) {
                    subWidgets.append(sw);
                }
            } else if (obj->objectName() == "SubtitleTrackControlsView") {
                if (auto *cw = qobject_cast<QWidget *>(obj)) {
                    subControlWidgets.append(cw);
                }
            }
        }
    }

    // 保留旧状态（lastSceneH / settled），按 scene 去重合并
    QList<TrackedTimeline> nextList;
    for (QGraphicsScene *sc : scenes) {
        // 先找出属于当前 scene 的 SubtitleTracksView 和 SubtitleTrackControlsView
        QWidget *matchedSubWidget = nullptr;
        QGraphicsObject *matchedSubProxy = nullptr;
        QWidget *matchedCtrlWidget = nullptr;
        const auto items = sc->items();
        for (QWidget *sw : subWidgets) {
            if (!sw) continue;
            void *rawProxy = sw->graphicsProxyWidget();
            if (!rawProxy) continue;
            for (QGraphicsItem *it : items) {
                if (!it) continue;
                QGraphicsObject *go = it->toGraphicsObject();
                if (go && go == rawProxy) {
                    matchedSubWidget = sw;
                    matchedSubProxy = go;
                    break;
                }
            }
            if (matchedSubProxy) break;
        }
        if (!matchedSubProxy || !matchedSubWidget) continue;

        for (QWidget *cw : subControlWidgets) {
            if (!cw) continue;
            void *rawProxy = cw->graphicsProxyWidget();
            if (!rawProxy) continue;
            for (QGraphicsItem *it : items) {
                if (!it) continue;
                QGraphicsObject *go = it->toGraphicsObject();
                if (go && go == rawProxy) {
                    matchedCtrlWidget = cw;
                    break;
                }
            }
            if (matchedCtrlWidget) break;
        }

        // 找属于当前 scene 的 SubtitleSplitterHandle（最接近字幕区下沿的可见分隔条）
        const QRectF subRect = matchedSubProxy->sceneBoundingRect();
        const qreal subBottom = subRect.y() + subRect.height();
        QGraphicsObject *bestSplitter = nullptr;
        qreal bestDist = 1e9;
        for (QGraphicsItem *it : sc->items()) {
            if (!it) continue;
            QGraphicsObject *go = it->toGraphicsObject();
            if (!go) continue;
            if (!QByteArray(go->metaObject()->className()).contains("SplitterHandle")) continue;
            if (!go->isVisible()) continue;
            const qreal centerY = go->sceneBoundingRect().center().y();
            const qreal dist = std::abs(centerY - subBottom);
            if (dist < bestDist && dist < 80.0) {
                bestDist = dist;
                bestSplitter = go;
            }
        }
        if (!bestSplitter) continue;

        // 找对应 QGraphicsView（gv->scene() == sc）
        QGraphicsView *matchedView = nullptr;
        for (QGraphicsView *gv : views) {
            if (gv && gv->scene() == sc) {
                matchedView = gv;
                break;
            }
        }

        TrackedTimeline tl;
        tl.scene = sc;
        tl.view = matchedView;
        tl.subProxy = matchedSubProxy;
        tl.subSplitter = bestSplitter;
        tl.subTracksView = matchedSubWidget;
        tl.subControlsView = matchedCtrlWidget;

        // 继承旧状态
        for (const auto &old : g_timelines) {
            if (old.scene == sc) {
                tl.lastSceneH = old.lastSceneH;
                tl.settled = old.settled;
                tl.hitLimit = old.hitLimit;
                tl.alignUnsupported = old.alignUnsupported;
                tl.draggingSplitter = old.draggingSplitter;
                tl.dragStartH = old.dragStartH;
                tl.dragStartSceneH = old.dragStartSceneH;
                break;
            }
        }

        applyScrollBarPolicy(matchedSubWidget, g_hideScrollBar);
        nextList.append(tl);
    }

    if (nextList.size() != g_timelines.size()) {
        appendDebug(QString("TRACKED_TIMELINES count=%1").arg(nextList.size()));
        for (int i = 0; i < nextList.size(); ++i) {
            const auto &tl = nextList[i];
            const qreal y = tl.view ? tl.view->mapToGlobal(QPoint(0, 0)).y() : -1.0;
            appendDebug(QString("  [%1] scene=0x%2 screenY=%3 subH=%4 splitterY=%5")
                            .arg(i)
                            .arg(QString::number(reinterpret_cast<quintptr>(tl.scene.data()), 16))
                            .arg(y)
                            .arg(tl.subProxy->sceneBoundingRect().height())
                            .arg(tl.subSplitter->y()));
        }
    }
    const bool countChanged = (nextList.size() != g_timelines.size() && !nextList.isEmpty());
    g_timelines = nextList;
    if (countChanged) {
        dumpAllTimelinesGeom("auto-discover");
    }
}

static bool isCursorOnSplitter(const TrackedTimeline &tl) {
    if (!tl.view || !tl.subSplitter || !tl.subSplitter->isVisible()) return false;
    const QPoint viewPos = tl.view->mapFromGlobal(QCursor::pos());
    // 允许光标在视图内任意水平位置（覆盖左侧轨道头和右侧时间线区域），只需在字幕分隔条上下 ±18px 内即可
    if (viewPos.x() < -40 || viewPos.x() > tl.view->width() + 40) return false;
    const QPointF scenePt = tl.view->mapToScene(viewPos);
    const QRectF spRect = tl.subSplitter->sceneBoundingRect();
    return std::abs(scenePt.y() - spRect.center().y()) <= 18.0;
}

static void refreshMenuChecks() {
    if (g_enableAction) g_enableAction->setChecked(g_enabled);
    if (g_hideBarAction) g_hideBarAction->setChecked(g_hideScrollBar);
    if (g_currentInfoAction) {
        g_currentInfoAction->setText(
            QString("当前锁定高度：%1 px（拖分隔条可调）").arg(g_targetHeight));
    }
    if (g_preset40Action) g_preset40Action->setChecked(g_enabled && g_targetHeight == 40);
    if (g_preset52Action) g_preset52Action->setChecked(g_enabled && g_targetHeight == 52);
    if (g_preset72Action) g_preset72Action->setChecked(g_enabled && g_targetHeight == 72);
    if (g_preset96Action) g_preset96Action->setChecked(g_enabled && g_targetHeight == 96);
}

static void adjustOneTimeline(TrackedTimeline &tl, int index, bool force) {
    if (!tl.scene || !tl.subProxy || !tl.subSplitter) return;
    if (!tl.subProxy->isVisible() || !tl.subSplitter->isVisible()) return;

    const qreal curH = tl.subProxy->sceneBoundingRect().height();
    if (curH < 10.0) return;

    const int curSceneH = tl.view ? tl.view->height() : static_cast<int>(std::llround(tl.scene->sceneRect().height()));
    if (tl.lastSceneH != -1 && std::abs(curSceneH - tl.lastSceneH) >= 2) {
        // 时间线整体高度变化了（如用户拉高/缩矮窗口），解除 settled / hitLimit 重新精准锁一次
        tl.settled = false;
        tl.hitLimit = false;
    }
    tl.lastSceneH = curSceneH;

    if (!force && tl.hitLimit) {
        return;
    }

    const qreal diff = static_cast<qreal>(g_targetHeight) - curH;
    const qreal absDiff = std::abs(diff);

    // 关键去抖逻辑：
    //   - 如果已处于 settled 且偏差 < 8px（说明只是 Resolve 内部比例取整的正常误差），绝对不动手！
    //   - 即使没 settled，如果偏差 <= 4px，也视为已对齐并置 settled=true！
    if (!force) {
        if (tl.settled && absDiff < 8.0) return;
        if (absDiff <= 4.0) {
            tl.settled = true;
            return;
        }
    }

    const qreal oldY = tl.subSplitter->y();
    const qreal newY = oldY + diff;
    g_pluginAdjusting = true;
    tl.subSplitter->setY(newY);
    QMetaObject::invokeMethod(tl.scene, "OnSubtitleSplitterHandleYChanged", Qt::DirectConnection);
    const qreal afterH = tl.subProxy->sceneBoundingRect().height();
    const qreal afterErr = std::abs(static_cast<qreal>(g_targetHeight) - afterH);

    // 无论 Resolve 最终取整成 42 还是 45，只要已经靠近目标，立刻置 settled=true 防止任何反复抽搐！
    if (afterErr >= absDiff - 0.5) {
        // 碰到 Resolve 内部最小/最大极限或反弹：立刻复位并标记 settled + hitLimit，绝不死循环！
        tl.subSplitter->setY(oldY);
        QMetaObject::invokeMethod(tl.scene, "OnSubtitleSplitterHandleYChanged", Qt::DirectConnection);
        g_pluginAdjusting = false;
        tl.settled = true;
        tl.hitLimit = true;
        appendDebug(QString("TL[%1] BACKOFF target=%2 curH=%3 afterH=%4 (limit reached, settled)")
                        .arg(index).arg(g_targetHeight).arg(curH).arg(afterH));
    } else {
        g_pluginAdjusting = false;
        tl.settled = true;
        tl.hitLimit = false;
        alignRightSubtitleViewToLeft(tl, index);
        appendDebug(QString("TL[%1] ADJUST target=%2 %3->%4 (sceneH=%5, settled)")
                        .arg(index).arg(g_targetHeight).arg(curH).arg(afterH).arg(curSceneH));
    }
}

static void recordDragStart() {
    for (auto &tl : g_timelines) {
        tl.draggingSplitter = isCursorOnSplitter(tl);
        tl.dragStartH = tl.subProxy ? tl.subProxy->sceneBoundingRect().height() : -1.0;
        tl.dragStartSceneH = tl.view
            ? tl.view->height()
            : (tl.scene ? static_cast<int>(std::llround(tl.scene->sceneRect().height())) : -1);
    }
}

static void finalizeUserDrag() {
    g_finalizePending = false;
    if (!g_enabled || g_timelines.isEmpty()) return;

    int changedIdx = -1;
    int newTarget = g_targetHeight;
    bool anyNonSplitterHeightChanged = false;
    for (int i = 0; i < g_timelines.size(); ++i) {
        auto &tl = g_timelines[i];
        const bool wasOnSplitter = tl.draggingSplitter;
        tl.draggingSplitter = false;
        if (!tl.subProxy || tl.dragStartH <= 0) continue;

        const qreal newH = tl.subProxy->sceneBoundingRect().height();
        const bool heightChanged = std::abs(newH - tl.dragStartH) >= 3.0;

        // 严格限定：只有按下瞬间光标确实落在「字幕分隔条」上，才认领为用户修改字幕区目标高度！
        // 拖动音视频分隔条、双时间线分隔条或监视器分隔条导致的字幕轨连带变形，绝不误认领，立刻还原。
        if (heightChanged && wasOnSplitter) {
            changedIdx = i;
            newTarget = clampHeight(static_cast<int>(std::llround(newH)));
            break;
        } else if (heightChanged && !wasOnSplitter) {
            anyNonSplitterHeightChanged = true;
        }
    }

    if (changedIdx >= 0) {
        g_targetHeight = newTarget;
        saveConfig();
        refreshMenuChecks();
        appendDebug(QString("TL[%1] USER_DRAG saved targetHeight=%2")
                        .arg(changedIdx).arg(g_targetHeight));
        for (int j = 0; j < g_timelines.size(); ++j) {
            g_timelines[j].hitLimit = false;
            if (j == changedIdx) {
                g_timelines[j].settled = true;
            } else {
                g_timelines[j].settled = false;
                adjustOneTimeline(g_timelines[j], j, true);
            }
            alignRightSubtitleViewToLeft(g_timelines[j], j);
        }
    } else if (anyNonSplitterHeightChanged) {
        // 例如拖动视频轨与音频轨之间的分隔条导致字幕轨被连带撑大：立刻还原回锁定高度
        for (int j = 0; j < g_timelines.size(); ++j) {
            g_timelines[j].settled = false;
            g_timelines[j].hitLimit = false;
            adjustOneTimeline(g_timelines[j], j, true);
            alignRightSubtitleViewToLeft(g_timelines[j], j);
        }
    } else {
        // 即使没有改分隔条（如调了单轨轨高），也立刻对齐一次消除闪烁
        for (int j = 0; j < g_timelines.size(); ++j) {
            alignRightSubtitleViewToLeft(g_timelines[j], j);
        }
    }
}

class SplitterDragWatcher : public QObject {
public:
    explicit SplitterDragWatcher(QObject *parent = nullptr) : QObject(parent) {}

protected:
    bool eventFilter(QObject *obj, QEvent *ev) override {
        if (!ev || g_pluginAdjusting) return false;
        const QEvent::Type t = ev->type();

        // 零延迟对齐：在右侧字幕画布绘制或尺寸变化之前的那一微秒，立刻同步对齐坐标，消除“闪歪一下”
        if (!g_aligning && (t == QEvent::Paint || t == QEvent::Resize || t == QEvent::UpdateRequest)) {
            for (int i = 0; i < g_timelines.size(); ++i) {
                auto &tl = g_timelines[i];
                if (!tl.subTracksView) continue;
                auto *gv = qobject_cast<QGraphicsView *>(tl.subTracksView.data());
                QWidget *vp = gv ? gv->viewport() : nullptr;
                if (obj == tl.subTracksView || (vp && obj == vp)) {
                    alignRightSubtitleViewToLeft(tl, i);
                    break;
                }
            }
            return false;
        }

        if (t == QEvent::MouseButtonPress || t == QEvent::GraphicsSceneMousePress) {
            if (!g_leftButtonDown && (QApplication::mouseButtons() & Qt::LeftButton)) {
                g_leftButtonDown = true;
                recordDragStart();
            }
        } else if (t == QEvent::MouseButtonRelease || t == QEvent::GraphicsSceneMouseRelease) {
            if (g_leftButtonDown && !(QApplication::mouseButtons() & Qt::LeftButton)) {
                g_leftButtonDown = false;
                g_dragCooldown.restart();
                if (!g_finalizePending) {
                    g_finalizePending = true;
                    QTimer::singleShot(0, QCoreApplication::instance(), []() {
                        finalizeUserDrag();
                    });
                }
            }
        }
        return false; // 严格只观察，绝不拦截任何事件
    }
};

static void tickSync(bool force) {
    refreshTimelinesCache();
    for (auto &tl : g_timelines) {
        if (tl.subTracksView) {
            applyScrollBarPolicy(tl.subTracksView, g_hideScrollBar);
        }
    }
    if (!g_enabled || g_timelines.isEmpty()) return;

    // 同步兜底检测：防止某些原生事件未经过 Qt eventFilter 导致状态卡死
    const bool mouseDown = (QApplication::mouseButtons() & Qt::LeftButton) != 0;
    if (mouseDown && !g_leftButtonDown) {
        g_leftButtonDown = true;
        recordDragStart();
        return;
    }
    if (mouseDown) {
        return;
    }
    if (!mouseDown && g_leftButtonDown) {
        g_leftButtonDown = false;
        g_dragCooldown.restart();
        finalizeUserDrag();
        return;
    }

    // 用户刚松开鼠标的 350ms 内不主动回拉，确保 release 后的高度保存先完成
    if (!force && g_dragCooldown.isValid() && g_dragCooldown.elapsed() < 350) {
        return;
    }

    for (int i = 0; i < g_timelines.size(); ++i) {
        if (force) {
            g_timelines[i].settled = false;
            g_timelines[i].hitLimit = false;
        }
        adjustOneTimeline(g_timelines[i], i, force);
        alignRightSubtitleViewToLeft(g_timelines[i], i);
    }
}

static void setTargetHeightAndApply(int newHeight) {
    g_targetHeight = clampHeight(newHeight);
    g_enabled = true;
    saveConfig();
    refreshMenuChecks();
    g_rescanTick = 0; // 立刻重新确认双轨列表
    tickSync(true);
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
            const char *propKey = "_df_subtitle_lock_menu";
            if (menu->property(propKey).toBool()) {
                g_menuInstalled = true;
                return;
            }
            menu->setProperty(propKey, true);
            g_menuInstalled = true;

            QMenu *rootMenu = nullptr;
            const QString rootTitle = QString::fromUtf8("脏鱼_FantaSkyChaos");
            for (QAction *a : menu->actions()) {
                if (!a || !a->menu()) continue;
                QMenu *m = a->menu();
                if (m->objectName() == QLatin1String("FantaSkyChaosRootMenu") ||
                    m->property("_fsc_root_menu").toBool() ||
                    m->title() == rootTitle) {
                    rootMenu = m;
                    break;
                }
            }
            if (!rootMenu) {
                menu->addSeparator();
                rootMenu = menu->addMenu(rootTitle);
                rootMenu->setObjectName(QLatin1String("FantaSkyChaosRootMenu"));
                rootMenu->setProperty("_fsc_root_menu", true);
            }
            QMenu *sub = rootMenu->addMenu("固定字幕轨高度");

            QAction *enableAct = sub->addAction("启用高度锁定");
            enableAct->setCheckable(true);
            enableAct->setChecked(g_enabled);
            g_enableAction = enableAct;
            QObject::connect(enableAct, &QAction::triggered, [](bool checked) {
                g_enabled = checked;
                saveConfig();
                refreshMenuChecks();
                if (g_enabled) {
                    g_rescanTick = 0;
                    tickSync(true);
                }
            });

            QAction *hideBarAct = sub->addAction("隐藏字幕轨下方横条");
            hideBarAct->setCheckable(true);
            hideBarAct->setChecked(g_hideScrollBar);
            g_hideBarAction = hideBarAct;
            QObject::connect(hideBarAct, &QAction::triggered, [](bool checked) {
                g_hideScrollBar = checked;
                saveConfig();
                for (const auto &tl : g_timelines) {
                    if (tl.subTracksView) applyScrollBarPolicy(tl.subTracksView, g_hideScrollBar);
                }
            });

            sub->addSeparator();

            QAction *infoAct = sub->addAction(
                QString("当前锁定高度：%1 px（拖分隔条可调）").arg(g_targetHeight));
            infoAct->setEnabled(false);
            g_currentInfoAction = infoAct;

            QAction *customAct = sub->addAction("自定义高度…");
            QObject::connect(customAct, &QAction::triggered, []() {
                bool ok = false;
                QWidget *parent = QApplication::activeWindow();
                const int val = QInputDialog::getInt(
                    parent,
                    "固定字幕轨高度",
                    QString("请输入字幕轨固定高度（%1 ~ %2 像素）：")
                        .arg(kMinAllowedHeight)
                        .arg(kMaxAllowedHeight),
                    g_targetHeight,
                    kMinAllowedHeight,
                    kMaxAllowedHeight,
                    2,
                    &ok);
                if (ok) {
                    setTargetHeightAndApply(val);
                }
            });

            sub->addSeparator();

            auto addPreset = [&](const QString &label, int px, QPointer<QAction> &slot) {
                QAction *act = sub->addAction(label);
                act->setCheckable(true);
                slot = act;
                QObject::connect(act, &QAction::triggered, [px]() {
                    setTargetHeightAndApply(px);
                });
            };
            addPreset("单轨贴合 (40 px)", 40, g_preset40Action);
            addPreset("单轨宽松 (52 px)", 52, g_preset52Action);
            addPreset("双轨贴合 (72 px)", 72, g_preset72Action);
            addPreset("宽松 (96 px)", 96, g_preset96Action);

            sub->addSeparator();
            QAction *dumpAct = sub->addAction("导出对齐坐标日志");
            QObject::connect(dumpAct, &QAction::triggered, []() {
                dumpAllTimelinesGeom("manual-menu");
            });

            refreshMenuChecks();
            return;
        }
    }
}

static void installPlugin() {
    if (g_installed) return;
    if (const char *dis = std::getenv("RESOLVE_SUBTITLE_TRACK_LOCK_DISABLE")) {
        if (dis[0] == '1') return;
    }
    g_installed = true;
    loadConfig();

    if (QCoreApplication *app = QCoreApplication::instance()) {
        g_dragWatcher = new SplitterDragWatcher(app);
        app->installEventFilter(g_dragWatcher);
    }

    g_syncTimer = new QTimer(QCoreApplication::instance());
    g_syncTimer->setInterval(200);
    QObject::connect(g_syncTimer, &QTimer::timeout, []() {
        installMenuAction();
        tickSync(false);
    });
    g_syncTimer->start();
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

__attribute__((constructor)) static void subtitle_track_lock_init() {
    scheduleMacInstall();
}

} // namespace subtitle_lock
