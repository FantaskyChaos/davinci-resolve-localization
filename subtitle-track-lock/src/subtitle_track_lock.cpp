// DaVinci Resolve 固定字幕轨高度 & 关键帧托盘按比例联动插件（SubtitleTrackLock v0.9.0）
// 核心逻辑：
//   1. 【三分隔条精确识别 + 防未就位误抓】
//      - 以 VideoTracksView + AudioTracksView 为时间线主干，精准匹配三根互异的分隔条：
//        subSplitter（字幕/视频）、avSplitter（视频/音频）、kfSplitter（音频/关键帧托盘）；
//      - 跳过未展开的初始假布局（viewH < 160 / width < 60）并在 scene 级轻量刷新中持续校验，
//        彻底杜绝初始化时抓错 y=41 分隔条导致锁死 BACKOFF 的问题。
//   2. 【关键帧托盘 <-> 音视频区全程按比例跟随（方案 B）】
//      - 记住每条时间线的音视频比例 avRatio = videoH / (videoH + audioH)；
//      - 仅首次初始化或用户亲自按住音视频分隔条（avSplitter）拖动时更新 avRatio，绝不被托盘挤压污染；
//      - 上推/下拉关键帧托盘（实时 60Hz 随动 + 跳变熔断保护）或一键开关关键帧托盘时，
//        视频轨和音频轨始终按 avRatio 同步伸缩铺满，绝不留底部大空白，同时字幕轨稳锁设定高度。
//   3. 【精准区分用户拖拽意图 + 零延迟 1px 左右对齐 + 防撞墙死循环】
//      - 分别识别字幕/音视频/关键帧托盘三根分隔条的鼠标按下意图，互不误伤；
//      - 右侧 SubtitleTracksView 绘制前零延迟对齐 sceneRect，消除“先歪再齐”闪烁；
//      - 触碰 Resolve 内部最小/最大极限立刻退避，零抽搐、零卡顿。
// 遵循 PLUGIN_ISOLATION_GUIDE.md / resolve-plugin-dev：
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
#include <QtCore/QMetaMethod>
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
static constexpr double kMinAvRatio = 0.10;
static constexpr double kMaxAvRatio = 0.90;

struct TrackedTimeline {
    QPointer<QGraphicsScene> scene;
    QPointer<QGraphicsView> view;

    // 字幕区（可选）
    QPointer<QGraphicsObject> subProxy;
    QPointer<QGraphicsObject> subControlsProxy;
    QPointer<QGraphicsObject> subSplitter;
    QPointer<QWidget> subTracksView;
    QPointer<QWidget> subControlsView;

    // 音视频主干区（必选）
    QPointer<QGraphicsObject> videoProxy;
    QPointer<QWidget> videoTracksView;
    QPointer<QGraphicsObject> audioProxy;
    QPointer<QWidget> audioTracksView;
    QPointer<QGraphicsObject> avSplitter;

    // 关键帧托盘（可选）
    QPointer<QGraphicsObject> kfSplitter;
    QPointer<QGraphicsObject> kfTrayItem;

    // 字幕轨高度锁定状态
    int lastSceneH = -1;
    bool settled = false;
    bool hitLimit = false;
    bool alignUnsupported = false;
    bool liveAvSubFallback = false;

    // 字幕轨垂直滚动位置快照（防止拖动其他分隔条引起字幕区临时撑大/收缩后 ST1 滚偏）
    bool hasSubScrollSnap = false;
    int snapSubRightV = 0;
    bool snapSubRightAtBot = false;
    bool snapSubRightAtTop = false;
    int snapSubLeftV = 0;
    bool snapSubLeftAtBot = false;
    bool snapSubLeftAtTop = false;

    // 关键帧托盘 <-> 音视频按比例联动状态
    double avRatio = -1.0;
    bool avSettled = true;
    bool avHitLimit = false;
    bool lastKfVisible = false;
    qreal lastKfY = -1.0;
    qreal lastTotalVA = -1.0;
    bool liveKfFallback = false;

    // 拖拽意图追踪
    bool draggingSubSplitter = false;
    bool draggingAvSplitter = false;
    bool draggingKfSplitter = false;
    qreal dragStartSubH = -1.0;
    qreal dragStartAvY = -1.0;
    qreal dragStartKfY = -1.0;
    int dragStartSceneH = -1;
};

static bool g_installed = false;
static bool g_enabled = true;
static bool g_linkKeyframeTray = true;
static bool g_hideScrollBar = false;
static bool g_menuInstalled = false;
static bool g_leftButtonDown = false;
static bool g_pluginAdjusting = false;
static bool g_aligning = false;
static bool g_finalizePending = false;
static bool g_kfSyncQueued = false;
static bool g_avSubSyncQueued = false;
static int g_targetHeight = kDefaultTargetHeight;
static int g_rescanTick = 0;

static QElapsedTimer g_dragCooldown;
static QElapsedTimer g_liveKfThrottle;
static QElapsedTimer g_liveAvThrottle;
static QList<TrackedTimeline> g_timelines;
static QTimer *g_syncTimer = nullptr;
static QObject *g_dragWatcher = nullptr;
static QPointer<QAction> g_enableAction;
static QPointer<QAction> g_linkKfAction;
static QPointer<QAction> g_hideBarAction;
static QPointer<QAction> g_currentInfoAction;
static QPointer<QAction> g_preset40Action;
static QPointer<QAction> g_preset52Action;
static QPointer<QAction> g_preset72Action;
static QPointer<QAction> g_preset96Action;

// 前向声明
static void adjustSubtitleHeight(TrackedTimeline &tl, int index, bool force);
static void adjustAudioVideoRatio(TrackedTimeline &tl, int index, bool isLiveDrag, bool force);
static void onKeyframeSplitterSignal(QPointer<QGraphicsScene> scPtr, bool visibilityToggle);
static void onAvSplitterMovedSignal(QPointer<QGraphicsScene> scPtr);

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

static int clampHeight(int h) {
    return std::max(kMinAllowedHeight, std::min(kMaxAllowedHeight, h));
}

static double clampRatio(double r) {
    return std::clamp(r, kMinAvRatio, kMaxAvRatio);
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
    if (obj.contains("linkKeyframeTray") && obj["linkKeyframeTray"].isBool()) {
        g_linkKeyframeTray = obj["linkKeyframeTray"].toBool();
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
    obj["linkKeyframeTray"] = g_linkKeyframeTray;
    obj["hideScrollBar"] = g_hideScrollBar;
    obj["targetHeight"] = g_targetHeight;
    obj["version"] = "0.9.2";
    QSaveFile sf(configFilePath());
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    sf.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    sf.commit();
}

static void dumpSplitterLine(QTextStream &out, const QString &tag, QGraphicsObject *sp) {
    if (!sp) {
        out << "  " << tag << ": <null>\n";
        return;
    }
    const QRectF r = sp->sceneBoundingRect();
    out << "  " << tag << " ptr=0x" << QString::number(reinterpret_cast<quintptr>(sp), 16)
        << " vis=" << (sp->isVisible() ? 1 : 0)
        << " y=" << sp->y()
        << " sceneRect=(" << r.x() << "," << r.y() << " " << r.width() << "x" << r.height() << ")\n";
}

static void dumpViewGeom(QTextStream &out, const QString &tag, QWidget *w, QGraphicsObject *proxy) {
    if (!w) {
        out << "  " << tag << ": <null>\n";
        return;
    }
    const QRect g = w->geometry();
    out << "  " << tag << " cls=" << w->metaObject()->className()
        << " name=\"" << w->objectName() << "\""
        << " vis=" << (w->isVisible() ? 1 : 0)
        << " geom=(" << g.x() << "," << g.y() << " " << g.width() << "x" << g.height() << ")"
        << " minH=" << w->minimumHeight()
        << " hPol=" << w->property("horizontalScrollBarPolicy").toInt()
        << " vPol=" << w->property("verticalScrollBarPolicy").toInt();
    if (proxy) {
        const QRectF pr = proxy->sceneBoundingRect();
        out << " proxyVis=" << (proxy->isVisible() ? 1 : 0)
            << " proxySceneRect=(" << pr.x() << "," << pr.y() << " " << pr.width() << "x" << pr.height() << ")";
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
}

static QString queryKeyframeTrayMethodInfo(QGraphicsScene *sc) {
    if (!sc) return "<null>";
    const QMetaObject *mo = sc->metaObject();
    if (!mo) return "<no-mo>";
    const int idx = mo->indexOfMethod("GetKeyframeTraySplitterHeight()");
    if (idx < 0) return "<no-method>";
    const QMetaMethod m = mo->method(idx);
    const QByteArray retType = m.typeName();
    if (retType == "int") {
        int val = -1;
        QMetaObject::invokeMethod(sc, "GetKeyframeTraySplitterHeight",
                                  Qt::DirectConnection, Q_RETURN_ARG(int, val));
        return QString("int:%1").arg(val);
    }
    if (retType == "double" || retType == "qreal") {
        double val = -1.0;
        QMetaObject::invokeMethod(sc, "GetKeyframeTraySplitterHeight",
                                  Qt::DirectConnection, Q_RETURN_ARG(double, val));
        return QString("double:%1").arg(val);
    }
    if (retType == "float") {
        float val = -1.0f;
        QMetaObject::invokeMethod(sc, "GetKeyframeTraySplitterHeight",
                                  Qt::DirectConnection, Q_RETURN_ARG(float, val));
        return QString("float:%1").arg(val);
    }
    return QString("retType=%1").arg(QString::fromUtf8(retType));
}

static void dumpAllTimelinesGeom(const QString &reason) {
    QFile f(geomDumpPath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    QTextStream out(&f);
    out << "=== GEOM_DUMP [" << reason << "] "
        << QDateTime::currentDateTime().toString("hh:mm:ss.zzz")
        << " enabled=" << g_enabled << " linkKf=" << g_linkKeyframeTray
        << " hideScrollBar=" << g_hideScrollBar
        << " targetHeight=" << g_targetHeight << " ===\n";

    for (int i = 0; i < g_timelines.size(); ++i) {
        const auto &tl = g_timelines[i];
        out << "TL[" << i << "] scene=0x"
            << QString::number(reinterpret_cast<quintptr>(tl.scene.data()), 16)
            << " viewH=" << (tl.view ? tl.view->height() : -1)
            << " avRatio=" << QString::number(tl.avRatio, 'f', 3)
            << " liveKfFallback=" << (tl.liveKfFallback ? 1 : 0)
            << " kfTrayMethod=" << queryKeyframeTrayMethodInfo(tl.scene) << "\n";
        dumpSplitterLine(out, "subSplitter", tl.subSplitter);
        dumpSplitterLine(out, "avSplitter ", tl.avSplitter);
        dumpSplitterLine(out, "kfSplitter ", tl.kfSplitter);
        if (tl.kfTrayItem) {
            const QRectF kr = tl.kfTrayItem->sceneBoundingRect();
            out << "  kfTrayItem cls=" << tl.kfTrayItem->metaObject()->className()
                << " vis=" << (tl.kfTrayItem->isVisible() ? 1 : 0)
                << " sceneRect=(" << kr.x() << "," << kr.y() << " " << kr.width() << "x" << kr.height() << ")\n";
        }
        dumpViewGeom(out, "SUB_RIGHT(SubtitleTracksView)", tl.subTracksView, tl.subProxy);
        dumpViewGeom(out, "SUB_LEFT (SubtitleTrackControlsView)", tl.subControlsView, tl.subControlsProxy);
        dumpViewGeom(out, "VIDEO    (VideoTracksView)", tl.videoTracksView, tl.videoProxy);
        dumpViewGeom(out, "AUDIO    (AudioTracksView)", tl.audioTracksView, tl.audioProxy);

        // 也列出场景内所有 SplitterHandle 方便核验是否有遗漏
        if (tl.scene) {
            int spIdx = 0;
            for (QGraphicsItem *it : tl.scene->items()) {
                if (!it) continue;
                QGraphicsObject *go = it->toGraphicsObject();
                if (!go) continue;
                if (!QByteArray(go->metaObject()->className()).contains("SplitterHandle")) continue;
                const QRectF r = go->sceneBoundingRect();
                out << "    allSplitter[" << spIdx++ << "] ptr=0x"
                    << QString::number(reinterpret_cast<quintptr>(go), 16)
                    << " vis=" << (go->isVisible() ? 1 : 0)
                    << " y=" << go->y()
                    << " rect=(" << r.x() << "," << r.y() << " " << r.width() << "x" << r.height() << ")\n";
            }
        }
    }
    out << "=== END ===\n";
    out.flush();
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
        rightGV->setSceneRect(oldSr);
    }
    g_aligning = false;
}

static void snapshotSubtitleVScroll(TrackedTimeline &tl) {
    if (!tl.subProxy || !tl.subProxy->isVisible()) return;
    const qreal curH = tl.subProxy->sceneBoundingRect().height();
    // 仅当字幕轨处于锁定目标高度附近时才采集快照，防止被达芬奇临时撑大后的居中状态污染快照！
    if (std::abs(curH - static_cast<qreal>(g_targetHeight)) > 6.0) return;

    bool gotAny = false;
    if (auto *rv = qobject_cast<QGraphicsView *>(tl.subTracksView.data())) {
        if (auto *sb = reinterpret_cast<QObject *>(rv->verticalScrollBar())) {
            const int v = sb->property("value").toInt();
            const int mn = sb->property("minimum").toInt();
            const int mx = sb->property("maximum").toInt();
            tl.snapSubRightV = v;
            tl.snapSubRightAtTop = (v <= mn + 1);
            tl.snapSubRightAtBot = (mx > mn && v >= mx - 1);
            gotAny = true;
        }
    }
    if (auto *lv = qobject_cast<QGraphicsView *>(tl.subControlsView.data())) {
        if (auto *sb = reinterpret_cast<QObject *>(lv->verticalScrollBar())) {
            const int v = sb->property("value").toInt();
            const int mn = sb->property("minimum").toInt();
            const int mx = sb->property("maximum").toInt();
            tl.snapSubLeftV = v;
            tl.snapSubLeftAtTop = (v <= mn + 1);
            tl.snapSubLeftAtBot = (mx > mn && v >= mx - 1);
            gotAny = true;
        }
    }
    if (gotAny) tl.hasSubScrollSnap = true;
}

static void applyOneSubVScroll(QWidget *w, int val, bool atTop, bool atBot) {
    auto *gv = qobject_cast<QGraphicsView *>(w);
    if (!gv) return;
    auto *sb = reinterpret_cast<QObject *>(gv->verticalScrollBar());
    if (!sb) return;
    const int mn = sb->property("minimum").toInt();
    const int mx = sb->property("maximum").toInt();
    int target = val;
    if (atBot && mx > mn) target = mx;
    else if (atTop) target = mn;
    else target = std::clamp(val, mn, mx);
    if (sb->property("value").toInt() != target) {
        sb->setProperty("value", target);
    }
}

static void restoreSubtitleVScroll(TrackedTimeline &tl, bool scheduleAsyncConfirm) {
    if (!tl.hasSubScrollSnap) return;
    applyOneSubVScroll(tl.subControlsView, tl.snapSubLeftV, tl.snapSubLeftAtTop, tl.snapSubLeftAtBot);
    applyOneSubVScroll(tl.subTracksView, tl.snapSubRightV, tl.snapSubRightAtTop, tl.snapSubRightAtBot);

    if (scheduleAsyncConfirm && tl.scene) {
        QPointer<QGraphicsScene> scPtr(tl.scene);
        QTimer::singleShot(0, QCoreApplication::instance(), [scPtr]() {
            if (!scPtr) return;
            for (int i = 0; i < g_timelines.size(); ++i) {
                auto &t = g_timelines[i];
                if (t.scene != scPtr) continue;
                if (t.hasSubScrollSnap && !t.draggingSubSplitter) {
                    applyOneSubVScroll(t.subControlsView, t.snapSubLeftV, t.snapSubLeftAtTop, t.snapSubLeftAtBot);
                    applyOneSubVScroll(t.subTracksView, t.snapSubRightV, t.snapSubRightAtTop, t.snapSubRightAtBot);
                    alignRightSubtitleViewToLeft(t, i);
                }
                break;
            }
        });
    }
}

static void hookAvSplitterSignals(QGraphicsScene *sc, QGraphicsObject *avSp) {
    if (!sc || !avSp) return;
    const char *propKey = "_df_subtitle_lock_av_hooked";
    if (avSp->property(propKey).toBool()) return;
    avSp->setProperty(propKey, true);

    QPointer<QGraphicsScene> scPtr(sc);
    QObject::connect(avSp, &QGraphicsObject::yChanged, QCoreApplication::instance(), [scPtr]() {
        onAvSplitterMovedSignal(scPtr);
    });
}

static void hookKeyframeSplitterSignals(QGraphicsScene *sc, QGraphicsObject *kfSp) {
    if (!sc || !kfSp) return;
    const char *propKey = "_df_subtitle_lock_kf_hooked";
    if (kfSp->property(propKey).toBool()) return;
    kfSp->setProperty(propKey, true);

    QPointer<QGraphicsScene> scPtr(sc);
    QObject::connect(kfSp, &QGraphicsObject::yChanged, QCoreApplication::instance(), [scPtr]() {
        onKeyframeSplitterSignal(scPtr, false);
    });
    QObject::connect(kfSp, &QGraphicsObject::visibleChanged, QCoreApplication::instance(), [scPtr]() {
        onKeyframeSplitterSignal(scPtr, true);
    });
}

// O(items) 轻量刷新单条时间线的三根分隔条（绝不遍历全窗口对象树），秒级发现新打开的托盘或字幕轨并防误抓
static void syncSceneSplitters(TrackedTimeline &tl) {
    if (!tl.scene || !tl.videoProxy || !tl.audioProxy) return;

    const QRectF videoRect = tl.videoProxy->sceneBoundingRect();
    const QRectF audioRect = tl.audioProxy->sceneBoundingRect();
    if (videoRect.width() < 60.0 || audioRect.width() < 60.0) return;

    const qreal videoTop = videoRect.top();
    const qreal videoBot = videoRect.bottom();
    const qreal audioTop = audioRect.top();
    const qreal audioBot = audioRect.bottom();

    QList<QGraphicsObject *> visibleSplitters;
    QGraphicsObject *foundKfTray = nullptr;

    const auto items = tl.scene->items();
    for (QGraphicsItem *it : items) {
        if (!it) continue;
        QGraphicsObject *go = it->toGraphicsObject();
        if (!go) continue;
        const QByteArray cls = go->metaObject()->className();
        if (cls.contains("SplitterHandle")) {
            if (!go->isVisible()) continue;
            const QRectF r = go->sceneBoundingRect();
            if (r.width() >= 80.0 && r.height() <= 24.0) {
                visibleSplitters.append(go);
            }
        } else if (cls.contains("KeyframeTray")) {
            foundKfTray = go;
        }
    }
    tl.kfTrayItem = foundKfTray;

    // 1. 先配对 avSplitter（位于 videoBot / audioTop 交界处）
    QGraphicsObject *bestAv = nullptr;
    qreal bestAvDist = 1e9;
    for (QGraphicsObject *sp : visibleSplitters) {
        const qreal cy = sp->sceneBoundingRect().center().y();
        if (cy <= videoTop + 10.0 || cy >= audioBot - 6.0) continue;
        const qreal dist = std::min(std::abs(cy - audioTop), std::abs(cy - videoBot));
        if (dist < bestAvDist && dist <= 45.0) {
            bestAvDist = dist;
            bestAv = sp;
        }
    }
    tl.avSplitter = bestAv;
    if (bestAv) {
        hookAvSplitterSignals(tl.scene, bestAv);
    }
    const qreal avCy = bestAv ? bestAv->sceneBoundingRect().center().y() : audioTop;

    // 2. 配对 subSplitter（仅当字幕区可见时，严格位于 subTop+10 与 avSplitter 之间）
    QGraphicsObject *bestSub = nullptr;
    if (tl.subProxy && tl.subProxy->isVisible()) {
        const QRectF subRect = tl.subProxy->sceneBoundingRect();
        if (subRect.height() >= 10.0) {
            const qreal subTop = subRect.top();
            const qreal subBot = subRect.bottom();
            const bool hasCtrl = (tl.subControlsProxy && tl.subControlsProxy->isVisible());
            const qreal ctrlBot = hasCtrl ? tl.subControlsProxy->sceneBoundingRect().bottom() : subBot;
            qreal bestSubDist = 1e9;
            for (QGraphicsObject *sp : visibleSplitters) {
                if (sp == bestAv) continue;
                const qreal cy = sp->sceneBoundingRect().center().y();
                if (cy <= subTop + 10.0) continue;
                if (bestAv && cy >= avCy - 12.0) continue;
                qreal dist = std::min(std::abs(cy - videoTop), std::abs(cy - subBot));
                if (hasCtrl) {
                    dist = std::min(dist, std::abs(cy - ctrlBot));
                }
                if (dist < bestSubDist && dist <= 45.0) {
                    bestSubDist = dist;
                    bestSub = sp;
                }
            }
        }
    }
    tl.subSplitter = bestSub;

    // 3. 配对 kfSplitter（严格位于 avSplitter 下方，贴近 audioBot 或 kfTrayItem 上沿）
    QGraphicsObject *bestKf = nullptr;
    qreal bestKfDist = 1e9;
    const bool hasKfItem = (foundKfTray && foundKfTray->isVisible());
    const qreal kfTop = hasKfItem ? foundKfTray->sceneBoundingRect().top() : audioBot;
    for (QGraphicsObject *sp : visibleSplitters) {
        if (sp == bestAv || sp == bestSub) continue;
        const qreal cy = sp->sceneBoundingRect().center().y();
        if (cy <= avCy + 12.0) continue;
        qreal dist = std::abs(cy - audioBot);
        if (hasKfItem) {
            dist = std::min(dist, std::abs(cy - kfTop));
        }
        if (dist < bestKfDist && dist <= 60.0) {
            bestKfDist = dist;
            bestKf = sp;
        }
    }
    if (bestKf) {
        tl.kfSplitter = bestKf;
        hookKeyframeSplitterSignals(tl.scene, bestKf);
    } else if (tl.kfSplitter && !tl.kfSplitter->isVisible()) {
        // 保留已 hook 的不可见指针，以便下次重新显示时立即触发 visibleChanged
        hookKeyframeSplitterSignals(tl.scene, tl.kfSplitter);
    } else {
        tl.kfSplitter = nullptr;
    }
}

static bool isRealVideoTracksView(QWidget *w) {
    if (!w || w->objectName() != "VideoTracksView") return false;
    if (auto *gv = qobject_cast<QGraphicsView *>(w)) {
        if (QWidget *vp = gv->viewport()) {
            const QString vpName = vp->objectName();
            // 达芬奇内部存在一个同名的辅助视图（viewport name="Geometry Tracks View"，高度固定 30px），必须排除！
            if (vpName.contains("Geometry", Qt::CaseInsensitive)) return false;
            if (vpName == "Video Tracks View") return true;
        }
    }
    return true;
}

static void findProxyInScene(const QList<QGraphicsItem *> &items,
                             const QList<QWidget *> &widgets,
                             QWidget *&outWidget,
                             QGraphicsObject *&outProxy) {
    outWidget = nullptr;
    outProxy = nullptr;
    for (QWidget *w : widgets) {
        if (!w) continue;
        void *rawProxy = w->graphicsProxyWidget();
        if (!rawProxy) continue;
        for (QGraphicsItem *it : items) {
            if (!it) continue;
            QGraphicsObject *go = it->toGraphicsObject();
            if (go && go == rawProxy) {
                outWidget = w;
                outProxy = go;
                return;
            }
        }
    }
}

static void refreshTimelinesCache() {
    // 平时仅做 O(items) 轻量分隔条更新；仅每 ~2 秒重新全树发现一次新打开的双轨/堆叠时间线
    bool hasValid = false;
    for (auto &tl : g_timelines) {
        if (tl.scene && tl.view && tl.videoProxy && tl.audioProxy) {
            hasValid = true;
            syncSceneSplitters(tl);
        }
    }
    if (g_rescanTick > 0) {
        --g_rescanTick;
        return;
    }
    g_rescanTick = hasValid ? 12 : 6;

    QList<QGraphicsScene *> scenes;
    QList<QGraphicsView *> views;
    QList<QWidget *> subWidgets;
    QList<QWidget *> subControlWidgets;
    QList<QWidget *> videoWidgets;
    QList<QWidget *> audioWidgets;

    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *top : tops) {
        if (!top) continue;
        const QString topName = top->objectName();
        if (topName == "SubtitleTracksView") subWidgets.append(top);
        else if (topName == "SubtitleTrackControlsView") subControlWidgets.append(top);
        else if (isRealVideoTracksView(top)) videoWidgets.append(top);
        else if (topName == "AudioTracksView") audioWidgets.append(top);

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
            } else {
                const QString name = obj->objectName();
                if (name == "SubtitleTracksView") {
                    if (auto *w = qobject_cast<QWidget *>(obj)) subWidgets.append(w);
                } else if (name == "SubtitleTrackControlsView") {
                    if (auto *w = qobject_cast<QWidget *>(obj)) subControlWidgets.append(w);
                } else if (name == "VideoTracksView") {
                    if (auto *w = qobject_cast<QWidget *>(obj)) {
                        if (isRealVideoTracksView(w)) videoWidgets.append(w);
                    }
                } else if (name == "AudioTracksView") {
                    if (auto *w = qobject_cast<QWidget *>(obj)) audioWidgets.append(w);
                }
            }
        }
    }

    QList<TrackedTimeline> nextList;
    for (QGraphicsScene *sc : scenes) {
        QGraphicsView *matchedView = nullptr;
        for (QGraphicsView *gv : views) {
            if (gv && gv->scene() == sc) {
                matchedView = gv;
                break;
            }
        }
        // 关键防误抓守卫：尚未展开或不可见的假初始时间线（例如 viewH=141, 30x30）直接跳过
        if (!matchedView || !matchedView->isVisible() || matchedView->height() < 160) {
            continue;
        }

        const auto items = sc->items();
        QWidget *videoW = nullptr;
        QGraphicsObject *videoP = nullptr;
        QWidget *audioW = nullptr;
        QGraphicsObject *audioP = nullptr;
        findProxyInScene(items, videoWidgets, videoW, videoP);
        findProxyInScene(items, audioWidgets, audioW, audioP);
        if (!videoP || !audioP) continue;
        if (videoP->sceneBoundingRect().width() < 60.0 || audioP->sceneBoundingRect().width() < 60.0) {
            continue;
        }

        QWidget *subW = nullptr;
        QGraphicsObject *subP = nullptr;
        QWidget *ctrlW = nullptr;
        QGraphicsObject *ctrlP = nullptr;
        findProxyInScene(items, subWidgets, subW, subP);
        findProxyInScene(items, subControlWidgets, ctrlW, ctrlP);

        TrackedTimeline tl;
        tl.scene = sc;
        tl.view = matchedView;
        tl.subProxy = subP;
        tl.subControlsProxy = ctrlP;
        tl.subTracksView = subW;
        tl.subControlsView = ctrlW;
        tl.videoProxy = videoP;
        tl.videoTracksView = videoW;
        tl.audioProxy = audioP;
        tl.audioTracksView = audioW;

        // 继承已有状态
        for (const auto &old : g_timelines) {
            if (old.scene == sc) {
                tl.kfSplitter = old.kfSplitter;
                tl.lastSceneH = old.lastSceneH;
                tl.settled = old.settled;
                tl.hitLimit = old.hitLimit;
                tl.alignUnsupported = old.alignUnsupported;
                tl.liveAvSubFallback = old.liveAvSubFallback;
                tl.hasSubScrollSnap = old.hasSubScrollSnap;
                tl.snapSubRightV = old.snapSubRightV;
                tl.snapSubRightAtBot = old.snapSubRightAtBot;
                tl.snapSubRightAtTop = old.snapSubRightAtTop;
                tl.snapSubLeftV = old.snapSubLeftV;
                tl.snapSubLeftAtBot = old.snapSubLeftAtBot;
                tl.snapSubLeftAtTop = old.snapSubLeftAtTop;
                tl.avRatio = old.avRatio;
                tl.avSettled = old.avSettled;
                tl.avHitLimit = old.avHitLimit;
                tl.lastKfVisible = old.lastKfVisible;
                tl.lastKfY = old.lastKfY;
                tl.lastTotalVA = old.lastTotalVA;
                tl.liveKfFallback = old.liveKfFallback;
                tl.draggingSubSplitter = old.draggingSubSplitter;
                tl.draggingAvSplitter = old.draggingAvSplitter;
                tl.draggingKfSplitter = old.draggingKfSplitter;
                tl.dragStartSubH = old.dragStartSubH;
                tl.dragStartAvY = old.dragStartAvY;
                tl.dragStartKfY = old.dragStartKfY;
                tl.dragStartSceneH = old.dragStartSceneH;
                break;
            }
        }

        syncSceneSplitters(tl);
        if (!tl.avSplitter && !tl.subSplitter) continue;

        if (subW) {
            applyScrollBarPolicy(subW, g_hideScrollBar);
        }
        nextList.append(tl);
    }

    const bool countChanged = (nextList.size() != g_timelines.size());
    if (countChanged) {
        appendDebug(QString("TRACKED_TIMELINES count=%1").arg(nextList.size()));
        for (int i = 0; i < nextList.size(); ++i) {
            const auto &tl = nextList[i];
            const qreal y = tl.view ? tl.view->mapToGlobal(QPoint(0, 0)).y() : -1.0;
            const qreal subH = tl.subProxy ? tl.subProxy->sceneBoundingRect().height() : -1.0;
            const qreal vH = tl.videoProxy ? tl.videoProxy->sceneBoundingRect().height() : -1.0;
            const qreal aH = tl.audioProxy ? tl.audioProxy->sceneBoundingRect().height() : -1.0;
            appendDebug(QString("  [%1] scene=0x%2 screenY=%3 viewH=%4 subH=%5 vH=%6 aH=%7 subSp=%8 avSp=%9 kfSp=%10")
                            .arg(i)
                            .arg(QString::number(reinterpret_cast<quintptr>(tl.scene.data()), 16))
                            .arg(y)
                            .arg(tl.view ? tl.view->height() : -1)
                            .arg(subH)
                            .arg(vH)
                            .arg(aH)
                            .arg(tl.subSplitter ? tl.subSplitter->y() : -1.0)
                            .arg(tl.avSplitter ? tl.avSplitter->y() : -1.0)
                            .arg((tl.kfSplitter && tl.kfSplitter->isVisible()) ? tl.kfSplitter->y() : -1.0));
        }
    }
    g_timelines = nextList;
    if (countChanged && !nextList.isEmpty()) {
        dumpAllTimelinesGeom("auto-discover");
    }
}

static bool isCursorOnSplitterObj(const TrackedTimeline &tl, QGraphicsObject *splitter, qreal tolY = 18.0) {
    if (!tl.view || !splitter || !splitter->isVisible()) return false;
    const QPoint viewPos = tl.view->mapFromGlobal(QCursor::pos());
    if (viewPos.x() < -40 || viewPos.x() > tl.view->width() + 40) return false;
    const QPointF scenePt = tl.view->mapToScene(viewPos);
    const QRectF spRect = splitter->sceneBoundingRect();
    return std::abs(scenePt.y() - spRect.center().y()) <= tolY;
}

static void refreshMenuChecks() {
    if (g_enableAction) g_enableAction->setChecked(g_enabled);
    if (g_linkKfAction) g_linkKfAction->setChecked(g_linkKeyframeTray);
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

static void adjustSubtitleHeight(TrackedTimeline &tl, int index, bool force) {
    if (!g_enabled) return;
    if (!tl.scene || !tl.subProxy || !tl.subSplitter) return;
    if (!tl.subProxy->isVisible() || !tl.subSplitter->isVisible()) return;

    const qreal curH = tl.subProxy->sceneBoundingRect().height();
    if (curH < 10.0) return;

    const int curSceneH = tl.view ? tl.view->height() : static_cast<int>(std::llround(tl.scene->sceneRect().height()));
    if (tl.lastSceneH != -1 && std::abs(curSceneH - tl.lastSceneH) >= 2) {
        tl.settled = false;
        tl.hitLimit = false;
    }
    tl.lastSceneH = curSceneH;

    if (!force && tl.hitLimit) {
        return;
    }

    const qreal diff = static_cast<qreal>(g_targetHeight) - curH;
    const qreal absDiff = std::abs(diff);

    // 已经贴合在 1.5px 内，即使 force=true 也绝不原地空跑触发假 BACKOFF
    if (absDiff <= 1.5) {
        tl.settled = true;
        tl.hitLimit = false;
        restoreSubtitleVScroll(tl, false);
        return;
    }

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

    if (afterErr >= absDiff - 0.5) {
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
        restoreSubtitleVScroll(tl, true);
        alignRightSubtitleViewToLeft(tl, index);
        appendDebug(QString("TL[%1] ADJUST target=%2 %3->%4 (sceneH=%5, settled)")
                        .arg(index).arg(g_targetHeight).arg(curH).arg(afterH).arg(curSceneH));
    }
}

static void adjustAudioVideoRatio(TrackedTimeline &tl, int index, bool isLiveDrag, bool force) {
    if (!g_linkKeyframeTray) return;
    if (!tl.scene || !tl.videoProxy || !tl.audioProxy || !tl.avSplitter) return;
    if (!tl.avSplitter->isVisible()) return;
    if (tl.draggingAvSplitter || tl.draggingSubSplitter) return;

    const qreal videoH = tl.videoProxy->sceneBoundingRect().height();
    const qreal audioH = tl.audioProxy->sceneBoundingRect().height();
    const qreal totalVA = videoH + audioH;
    if (videoH < 10.0 || audioH < 10.0 || totalVA < 80.0) return;

    const bool kfVis = (tl.kfSplitter && tl.kfSplitter->isVisible());
    const qreal kfY = kfVis ? tl.kfSplitter->y() : -1.0;

    // 首次初始化：如果字幕锁开启且字幕轨尚未收敛到目标高度，先等字幕轨收敛再采集真实音视频比例
    if (tl.avRatio < 0.0) {
        if (g_enabled && tl.subProxy && tl.subProxy->isVisible() && tl.subSplitter && tl.subSplitter->isVisible()) {
            const qreal subH = tl.subProxy->sceneBoundingRect().height();
            if (std::abs(subH - static_cast<qreal>(g_targetHeight)) > 8.0 && !tl.hitLimit) {
                return;
            }
        }
        tl.avRatio = clampRatio(videoH / totalVA);
        tl.lastTotalVA = totalVA;
        tl.lastKfVisible = kfVis;
        tl.lastKfY = kfY;
        tl.avSettled = true;
        tl.avHitLimit = false;
        appendDebug(QString("TL[%1] AV_RATIO_INIT ratio=%2 (vH=%3 aH=%4 kfVis=%5)")
                        .arg(index).arg(tl.avRatio, 0, 'f', 3).arg(videoH).arg(audioH).arg(kfVis ? 1 : 0));
        return;
    }

    const bool kfVisChanged = (kfVis != tl.lastKfVisible);
    const bool kfYChanged = (kfVis && tl.lastKfY >= 0.0 && std::abs(kfY - tl.lastKfY) >= 2.0);
    const bool totalChanged = (tl.lastTotalVA > 0.0 && std::abs(totalVA - tl.lastTotalVA) >= 3.0);

    if (kfVisChanged || kfYChanged || totalChanged) {
        tl.avSettled = false;
        tl.avHitLimit = false;
    }
    tl.lastKfVisible = kfVis;
    tl.lastKfY = kfY;
    tl.lastTotalVA = totalVA;

    if (!force && !isLiveDrag && tl.avHitLimit) return;

    const qreal desiredVideoH = std::clamp(tl.avRatio * totalVA, 30.0, totalVA - 30.0);
    const qreal diff = desiredVideoH - videoH;
    const qreal absDiff = std::abs(diff);

    if (absDiff <= 1.5) {
        if (!isLiveDrag) {
            tl.avSettled = true;
            tl.avHitLimit = false;
        }
        return;
    }

    if (isLiveDrag) {
        if (absDiff < 2.0) return;
    } else if (!force) {
        if (tl.avSettled && absDiff < 7.0) return;
        if (absDiff <= 4.0) {
            tl.avSettled = true;
            return;
        }
    }

    const qreal oldAvY = tl.avSplitter->y();
    const qreal beforeKfY = (tl.kfSplitter && tl.kfSplitter->isVisible()) ? tl.kfSplitter->y() : -1.0;
    const qreal newAvY = oldAvY + diff;

    g_pluginAdjusting = true;
    tl.avSplitter->setY(newAvY);
    QMetaObject::invokeMethod(tl.scene, "OnSplitterHandleYChanged", Qt::DirectConnection);

    qreal afterVideoH = tl.videoProxy->sceneBoundingRect().height();
    if (std::abs(afterVideoH - videoH) < 0.5 && absDiff >= 4.0) {
        QMetaObject::invokeMethod(tl.scene, "OnSplitterHandleYChanged",
                                  Qt::DirectConnection, Q_ARG(bool, true));
        afterVideoH = tl.videoProxy->sceneBoundingRect().height();
    }

    // 实时拖动期熔断保护：确保调整 avSplitter 绝不干扰正在被鼠标拖动的 kfSplitter
    if (isLiveDrag && tl.kfSplitter && beforeKfY >= 0.0) {
        const qreal afterKfY = tl.kfSplitter->y();
        if (std::abs(afterKfY - beforeKfY) > 3.0) {
            tl.avSplitter->setY(oldAvY);
            QMetaObject::invokeMethod(tl.scene, "OnSplitterHandleYChanged", Qt::DirectConnection);
            tl.kfSplitter->setY(beforeKfY);
            QMetaObject::invokeMethod(tl.scene, "OnKeyframeTraySplitterHandleYChanged", Qt::DirectConnection);
            g_pluginAdjusting = false;
            tl.liveKfFallback = true;
            appendDebug(QString("TL[%1] LIVE_KF_FALLBACK kfY jumped %2->%3, fallback to release-sync")
                            .arg(index).arg(beforeKfY).arg(afterKfY));
            return;
        }
    }

    const qreal afterAudioH = tl.audioProxy->sceneBoundingRect().height();
    const qreal afterTotalVA = afterVideoH + afterAudioH;
    const qreal afterDesired = std::clamp(tl.avRatio * afterTotalVA, 30.0, afterTotalVA - 30.0);
    const qreal afterErr = std::abs(afterDesired - afterVideoH);

    if (afterErr >= absDiff - 0.5) {
        if (afterErr > absDiff + 2.0) {
            tl.avSplitter->setY(oldAvY);
            QMetaObject::invokeMethod(tl.scene, "OnSplitterHandleYChanged", Qt::DirectConnection);
        }
        g_pluginAdjusting = false;
        if (!isLiveDrag) {
            tl.avSettled = true;
            tl.avHitLimit = true;
            appendDebug(QString("TL[%1] AV_BACKOFF ratio=%2 vH=%3->%4 total=%5")
                            .arg(index).arg(tl.avRatio, 0, 'f', 3).arg(videoH).arg(afterVideoH).arg(afterTotalVA));
        }
        return;
    }

    g_pluginAdjusting = false;
    tl.lastTotalVA = afterTotalVA;
    if (!isLiveDrag) {
        tl.avSettled = true;
        tl.avHitLimit = false;
        appendDebug(QString("TL[%1] AV_SYNC ratio=%2 vH=%3->%4 aH=%5 total=%6 (kfVis=%7)")
                        .arg(index).arg(tl.avRatio, 0, 'f', 3).arg(videoH).arg(afterVideoH)
                        .arg(afterAudioH).arg(afterTotalVA).arg(kfVis ? 1 : 0));
    }

    // 无论是否实时拖动，只要调用 OnSplitterHandleYChanged 连带拉偏了字幕轨，立刻钉回锁定高度并还原 ST1 滚动位！
    if (g_enabled && tl.subProxy && tl.subProxy->isVisible() && tl.subSplitter && tl.subSplitter->isVisible()) {
        const qreal subCurH = tl.subProxy->sceneBoundingRect().height();
        if (std::abs(subCurH - g_targetHeight) > (isLiveDrag ? 2.0 : 4.0)) {
            tl.settled = false;
            tl.hitLimit = false;
            adjustSubtitleHeight(tl, index, true);
        }
    }
}

static void onAvSplitterMovedSignal(QPointer<QGraphicsScene> scPtr) {
    if (!g_enabled || g_pluginAdjusting || !scPtr) return;
    if (!g_leftButtonDown) return;
    if (g_avSubSyncQueued) return;
    g_avSubSyncQueued = true;

    int delayMs = 0;
    if (g_liveAvThrottle.isValid()) {
        const qint64 elapsed = g_liveAvThrottle.elapsed();
        if (elapsed < 16) delayMs = static_cast<int>(16 - elapsed);
    }

    QTimer::singleShot(delayMs, QCoreApplication::instance(), [scPtr]() {
        g_avSubSyncQueued = false;
        if (!g_enabled || g_pluginAdjusting || !scPtr || !g_leftButtonDown) return;
        g_liveAvThrottle.restart();

        for (int i = 0; i < g_timelines.size(); ++i) {
            auto &tl = g_timelines[i];
            if (tl.scene != scPtr) continue;
            if (!tl.draggingAvSplitter || tl.liveAvSubFallback) return;
            if (!tl.subProxy || !tl.subProxy->isVisible() || !tl.subSplitter || !tl.subSplitter->isVisible()) return;
            if (!tl.avSplitter) return;

            const qreal subCurH = tl.subProxy->sceneBoundingRect().height();
            if (std::abs(subCurH - static_cast<qreal>(g_targetHeight)) <= 2.0) return;

            const qreal beforeAvY = tl.avSplitter->y();
            tl.settled = false;
            tl.hitLimit = false;
            adjustSubtitleHeight(tl, i, true);

            const qreal afterAvY = tl.avSplitter->y();
            if (std::abs(afterAvY - beforeAvY) > 3.0) {
                tl.liveAvSubFallback = true;
                appendDebug(QString("TL[%1] LIVE_AV_SUB_FALLBACK avY jumped %2->%3, fallback to release-sync")
                                .arg(i).arg(beforeAvY).arg(afterAvY));
            }
            break;
        }
    });
}

static void onKeyframeSplitterSignal(QPointer<QGraphicsScene> scPtr, bool visibilityToggle) {
    if (!g_linkKeyframeTray || g_pluginAdjusting || !scPtr) return;
    if (g_kfSyncQueued) return;
    g_kfSyncQueued = true;

    // 实时拖动期间按 ~60Hz 合并节流，既丝滑又不丢最后一帧；开关键帧托盘则 0ms 立即响应
    int delayMs = 0;
    if (!visibilityToggle && g_leftButtonDown && g_liveKfThrottle.isValid()) {
        const qint64 elapsed = g_liveKfThrottle.elapsed();
        if (elapsed < 16) {
            delayMs = static_cast<int>(16 - elapsed);
        }
    }

    QTimer::singleShot(delayMs, QCoreApplication::instance(), [scPtr, visibilityToggle]() {
        g_kfSyncQueued = false;
        if (!g_linkKeyframeTray || g_pluginAdjusting || !scPtr) return;
        g_liveKfThrottle.restart();

        for (int i = 0; i < g_timelines.size(); ++i) {
            auto &tl = g_timelines[i];
            if (tl.scene != scPtr) continue;
            if (tl.draggingAvSplitter || tl.draggingSubSplitter) return;

            syncSceneSplitters(tl);

            if (visibilityToggle) {
                // 一键开关关键帧托盘：先守住字幕轨，再按比例铺满音视频区
                if (g_enabled) {
                    tl.settled = false;
                    tl.hitLimit = false;
                    adjustSubtitleHeight(tl, i, false);
                }
                tl.avSettled = false;
                tl.avHitLimit = false;
                adjustAudioVideoRatio(tl, i, false, true);
            } else if (g_leftButtonDown && tl.draggingKfSplitter) {
                // 拖动关键帧托盘过程中：实时钉死字幕轨 + 按比例随动音视频分隔条
                if (g_enabled && tl.subProxy && tl.subProxy->isVisible() && tl.subSplitter && tl.subSplitter->isVisible()) {
                    const qreal subCurH = tl.subProxy->sceneBoundingRect().height();
                    if (std::abs(subCurH - static_cast<qreal>(g_targetHeight)) > 2.0) {
                        tl.settled = false;
                        tl.hitLimit = false;
                        adjustSubtitleHeight(tl, i, true);
                    }
                }
                if (!tl.liveKfFallback) {
                    adjustAudioVideoRatio(tl, i, true, true);
                }
            } else if (!g_leftButtonDown) {
                // 非鼠标拖动引起的托盘高度变化（如快捷键/布局切换）
                if (g_enabled) {
                    tl.settled = false;
                    tl.hitLimit = false;
                    adjustSubtitleHeight(tl, i, false);
                }
                tl.avSettled = false;
                tl.avHitLimit = false;
                adjustAudioVideoRatio(tl, i, false, true);
            }
            break;
        }
    });
}

static void recordDragStart() {
    for (auto &tl : g_timelines) {
        syncSceneSplitters(tl);
        // 在任何拖拽开始前，快照当前字幕轨（ST1/ST2）的垂直滚动位置
        snapshotSubtitleVScroll(tl);

        // 按最近距离精确排他判定当前按下的是哪一根分隔条
        bool onSub = isCursorOnSplitterObj(tl, tl.subSplitter, 18.0);
        bool onAv = isCursorOnSplitterObj(tl, tl.avSplitter, 18.0);
        bool onKf = isCursorOnSplitterObj(tl, tl.kfSplitter, 18.0);

        if ((onSub ? 1 : 0) + (onAv ? 1 : 0) + (onKf ? 1 : 0) > 1 && tl.view) {
            const QPointF scenePt = tl.view->mapToScene(tl.view->mapFromGlobal(QCursor::pos()));
            const qreal dSub = (onSub && tl.subSplitter) ? std::abs(scenePt.y() - tl.subSplitter->sceneBoundingRect().center().y()) : 1e9;
            const qreal dAv = (onAv && tl.avSplitter) ? std::abs(scenePt.y() - tl.avSplitter->sceneBoundingRect().center().y()) : 1e9;
            const qreal dKf = (onKf && tl.kfSplitter) ? std::abs(scenePt.y() - tl.kfSplitter->sceneBoundingRect().center().y()) : 1e9;
            onSub = (dSub <= dAv && dSub <= dKf);
            onAv = (!onSub && dAv <= dKf);
            onKf = (!onSub && !onAv);
        }

        tl.draggingSubSplitter = onSub;
        tl.draggingAvSplitter = onAv;
        tl.draggingKfSplitter = onKf;
        tl.dragStartSubH = tl.subProxy ? tl.subProxy->sceneBoundingRect().height() : -1.0;
        tl.dragStartAvY = tl.avSplitter ? tl.avSplitter->y() : -1.0;
        tl.dragStartKfY = (tl.kfSplitter && tl.kfSplitter->isVisible()) ? tl.kfSplitter->y() : -1.0;
        tl.dragStartSceneH = tl.view
            ? tl.view->height()
            : (tl.scene ? static_cast<int>(std::llround(tl.scene->sceneRect().height())) : -1);
    }
}

static void updateAvRatioFromCurrentGeometry(TrackedTimeline &tl, int index, const char *reason) {
    if (!tl.videoProxy || !tl.audioProxy) return;
    const qreal vH = tl.videoProxy->sceneBoundingRect().height();
    const qreal aH = tl.audioProxy->sceneBoundingRect().height();
    const qreal total = vH + aH;
    if (vH >= 10.0 && aH >= 10.0 && total >= 80.0) {
        tl.avRatio = clampRatio(vH / total);
        tl.lastTotalVA = total;
        tl.avSettled = true;
        tl.avHitLimit = false;
        appendDebug(QString("TL[%1] %2 saved avRatio=%3 (vH=%4 aH=%5)")
                        .arg(index).arg(QString::fromLatin1(reason)).arg(tl.avRatio, 0, 'f', 3).arg(vH).arg(aH));
    }
}

static void finalizeUserDrag() {
    g_finalizePending = false;
    if (g_timelines.isEmpty()) return;

    int subChangedIdx = -1;
    int newTarget = g_targetHeight;
    bool anyNonSubHeightChanged = false;

    for (int i = 0; i < g_timelines.size(); ++i) {
        auto &tl = g_timelines[i];
        syncSceneSplitters(tl);

        const bool wasOnSub = tl.draggingSubSplitter;
        const bool wasOnAv = tl.draggingAvSplitter;
        const bool wasOnKf = tl.draggingKfSplitter;
        tl.draggingSubSplitter = false;
        tl.draggingAvSplitter = false;
        tl.draggingKfSplitter = false;

        // 1. 判定字幕分隔条拖动
        if (tl.subProxy && tl.subProxy->isVisible() && tl.dragStartSubH > 0) {
            const qreal newSubH = tl.subProxy->sceneBoundingRect().height();
            const bool subChanged = std::abs(newSubH - tl.dragStartSubH) >= 3.0;
            if (subChanged && wasOnSub && g_enabled) {
                subChangedIdx = i;
                newTarget = clampHeight(static_cast<int>(std::llround(newSubH)));
            } else if (subChanged && !wasOnSub && g_enabled) {
                anyNonSubHeightChanged = true;
            }
        }

        // 2. 判定音视频分隔条拖动：用户亲自拖动 avSplitter，更新该时间线的基准比例
        if (wasOnAv && tl.avSplitter && tl.dragStartAvY >= 0.0) {
            const qreal curAvY = tl.avSplitter->y();
            if (std::abs(curAvY - tl.dragStartAvY) >= 2.0) {
                // 如果拖动音视频分隔条顺带撑大了字幕轨，先还原字幕轨，再记录最终比例
                if (g_enabled && tl.subProxy && tl.subProxy->isVisible() && tl.dragStartSubH > 0) {
                    const qreal newSubH = tl.subProxy->sceneBoundingRect().height();
                    if (std::abs(newSubH - g_targetHeight) > 4.0) {
                        tl.settled = false;
                        tl.hitLimit = false;
                        adjustSubtitleHeight(tl, i, true);
                    }
                }
                updateAvRatioFromCurrentGeometry(tl, i, "USER_DRAG_AV");
            }
        }

        // 3. 判定关键帧托盘分隔条拖动：绝不改 avRatio，松手后精准按原比例收敛！
        if (wasOnKf) {
            if (g_enabled) {
                tl.settled = false;
                tl.hitLimit = false;
                adjustSubtitleHeight(tl, i, false);
            }
            if (g_linkKeyframeTray) {
                tl.avSettled = false;
                tl.avHitLimit = false;
                adjustAudioVideoRatio(tl, i, false, true);
            }
            alignRightSubtitleViewToLeft(tl, i);
        }
    }

    if (subChangedIdx >= 0) {
        g_targetHeight = newTarget;
        saveConfig();
        refreshMenuChecks();
        appendDebug(QString("TL[%1] USER_DRAG_SUB saved targetHeight=%2")
                        .arg(subChangedIdx).arg(g_targetHeight));
        for (int j = 0; j < g_timelines.size(); ++j) {
            g_timelines[j].hitLimit = false;
            if (j == subChangedIdx) {
                g_timelines[j].settled = true;
                // 用户亲自拉大/缩矮字幕区后，顺应刷新音视频比例基准，不去强行挪动音视频分隔条
                updateAvRatioFromCurrentGeometry(g_timelines[j], j, "AFTER_SUB_DRAG");
            } else {
                g_timelines[j].settled = false;
                adjustSubtitleHeight(g_timelines[j], j, true);
            }
            alignRightSubtitleViewToLeft(g_timelines[j], j);
        }
    } else if (anyNonSubHeightChanged) {
        // 拖动外层面板或音视频分隔条导致字幕轨连带变形：还原字幕轨，同时校验比例
        for (int j = 0; j < g_timelines.size(); ++j) {
            g_timelines[j].settled = false;
            g_timelines[j].hitLimit = false;
            adjustSubtitleHeight(g_timelines[j], j, true);
            if (g_linkKeyframeTray) {
                adjustAudioVideoRatio(g_timelines[j], j, false, false);
            }
            alignRightSubtitleViewToLeft(g_timelines[j], j);
        }
    } else {
        for (int j = 0; j < g_timelines.size(); ++j) {
            if (g_linkKeyframeTray) {
                adjustAudioVideoRatio(g_timelines[j], j, false, false);
            }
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

        // 零延迟对齐：在右侧字幕画布绘制或尺寸变化之前同步对齐坐标，消除“闪歪一下”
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
    if ((!g_enabled && !g_linkKeyframeTray) || g_timelines.isEmpty()) return;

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

    // 用户刚松开鼠标的 350ms 内不主动回拉，确保 release 后的高度/比例保存先完成
    if (!force && g_dragCooldown.isValid() && g_dragCooldown.elapsed() < 350) {
        return;
    }

    for (int i = 0; i < g_timelines.size(); ++i) {
        if (force) {
            g_timelines[i].settled = false;
            g_timelines[i].hitLimit = false;
            g_timelines[i].avSettled = false;
            g_timelines[i].avHitLimit = false;
        }
        // 顺序很关键：先锁好字幕轨高度，再采集静止滚动快照，再初始化/按比例对齐音视频区，最后对齐字幕左右视图
        adjustSubtitleHeight(g_timelines[i], i, force);
        snapshotSubtitleVScroll(g_timelines[i]);
        adjustAudioVideoRatio(g_timelines[i], i, false, force);
        alignRightSubtitleViewToLeft(g_timelines[i], i);
    }
}

static void setTargetHeightAndApply(int newHeight) {
    g_targetHeight = clampHeight(newHeight);
    g_enabled = true;
    saveConfig();
    refreshMenuChecks();
    g_rescanTick = 0;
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
            QMenu *sub = menu->addMenu("固定字幕轨高度");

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

            QAction *linkKfAct = sub->addAction("关键帧托盘联动音视频比例");
            linkKfAct->setCheckable(true);
            linkKfAct->setChecked(g_linkKeyframeTray);
            g_linkKfAction = linkKfAct;
            QObject::connect(linkKfAct, &QAction::triggered, [](bool checked) {
                g_linkKeyframeTray = checked;
                saveConfig();
                refreshMenuChecks();
                if (g_linkKeyframeTray) {
                    for (auto &tl : g_timelines) {
                        tl.liveKfFallback = false;
                        tl.avSettled = false;
                        tl.avHitLimit = false;
                    }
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
                g_rescanTick = 0;
                refreshTimelinesCache();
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
