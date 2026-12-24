#include <QtWidgets/qapplication.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qaction.h>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QEvent>
#include <cstdlib>

namespace fsc_mixer_menu {
static QJsonObject effects;
static QJsonObject categories;
static QJsonObject effectsBySource;
static QJsonObject categoryTargets;
#ifndef _WIN32
static const char *report = "/tmp/fairlight-mixer-menu-audit.json";
#endif
static bool auditEnabled() {
#ifdef _WIN32
    return false;
#else
    const char *flag = std::getenv("FAIRLIGHT_LOCALIZER_AUDIT");
    return flag && flag[0] == '1' && flag[1] == '\0';
#endif
}

static void load() {
    if (!effects.isEmpty()) return;
    effects = QJsonDocument::fromJson(QByteArray(R"FSCEFFECTS({"bmd:AI:1112360033":{"source":"AI","target":"AI|AI"},"bmd:Ambisonics Meter:1112359277":{"source":"Ambisonics Meter","target":"全景声场电平表|Ambisonics Meter"},"bmd:Chain FX:1112359784":{"source":"Chain FX","target":"效果链|Chain FX"},"bmd:Chorus:1112360057":{"source":"Chorus","target":"合唱|Chorus"},"bmd:Convolution Reverb:1112359762":{"source":"Convolution Reverb","target":"卷积混响|Convolution Reverb"},"bmd:De-Esser:1112360051":{"source":"De-Esser","target":"去齿音|De-Esser"},"bmd:De-Hummer:1112360040":{"source":"De-Hummer","target":"嗡声消除|De-Hummer"},"bmd:Delay:1112360057":{"source":"Delay","target":"延迟|Delay"},"bmd:Dialogue Leveler:1112360050":{"source":"Dialogue Leveler","target":"对白电平器|Dialogue Leveler"},"bmd:Dialogue Leveller:1112360044":{"source":"Dialogue Leveller","target":"对白电平器|Dialogue Leveller"},"bmd:Dialogue Processor:1112360036":{"source":"Dialogue Processor","target":"对白处理器|Dialogue Processor"},"bmd:Dialogue Separator:1112360013":{"source":"Dialogue Separator","target":"对白分离器|Dialogue Separator"},"bmd:Distortion:1112360051":{"source":"Distortion","target":"失真|Distortion"},"bmd:Ducker:1112360021":{"source":"Ducker","target":"闪避器|Ducker"},"bmd:Echo:1112360057":{"source":"Echo","target":"回声|Echo"},"bmd:Fairlight EQ:1112360305":{"source":"Fairlight EQ","target":"Fairlight 均衡器|Fairlight EQ"},"bmd:Flanger:1112360057":{"source":"Flanger","target":"镶边|Flanger"},"bmd:Foley Sampler:1112368755":{"source":"Foley Sampler","target":"拟音采样器|Foley Sampler"},"bmd:Frequency Analyzer:1112360562":{"source":"Frequency Analyzer","target":"频谱分析仪|Frequency Analyzer"},"bmd:Gain:1112360814":{"source":"Gain","target":"增益|Gain"},"bmd:LFE Filter:1112362054":{"source":"LFE Filter","target":"LFE 滤波器|LFE Filter"},"bmd:Limiter:1112362098":{"source":"Limiter","target":"限幅器|Limiter"},"bmd:Loudness Meter:1112362061":{"source":"Loudness Meter","target":"响度计|Loudness Meter"},"bmd:Meter:1112362341":{"source":"Meter","target":"电平表|Meter"},"bmd:Mix Assistant:1112360045":{"source":"Mix Assistant","target":"混音助手|Mix Assistant"},"bmd:Modulation:1112362348":{"source":"Modulation","target":"调制|Modulation"},"bmd:Monitor:1112362351":{"source":"Monitor","target":"监听|Monitor"},"bmd:Multiband Compressor:1112360043":{"source":"Multiband Compressor","target":"多段压缩器|Multiband Compressor"},"bmd:Music Remixer:1112363856":{"source":"Music Remixer","target":"音乐重混器|Music Remixer"},"bmd:Noise Reduction:1112362610":{"source":"Noise Reduction","target":"降噪|Noise Reduction"},"bmd:Phase Meter:1112363085":{"source":"Phase Meter","target":"相位表|Phase Meter"},"bmd:Pitch:1112360545":{"source":"Pitch","target":"音高|Pitch"},"bmd:Reverb:1112363618":{"source":"Reverb","target":"混响|Reverb"},"bmd:Soft Clipper:1112363875":{"source":"Soft Clipper","target":"软削波器|Soft Clipper"},"bmd:Stereo Fixer:1112363846":{"source":"Stereo Fixer","target":"立体声修正器|Stereo Fixer"},"bmd:Stereo Width:1112360051":{"source":"Stereo Width","target":"立体声宽度|Stereo Width"},"bmd:Surround Analyzer:1112361574":{"source":"Surround Analyzer","target":"环绕声分析仪|Surround Analyzer"},"bmd:Vocal Channel:1112360057":{"source":"Vocal Channel","target":"人声通道|Vocal Channel"},"bmd:Voice Isolation:1112364617":{"source":"Voice Isolation","target":"人声隔离|Voice Isolation"}})FSCEFFECTS")).object();
    categories = QJsonDocument::fromJson(QByteArray(R"FSCCATEGORIES({"Ambisonics":{"source":"Ambisonics","target":"全景声场"},"Analysis":{"source":"Analysis","target":"分析"},"Bass":{"source":"Bass","target":"贝斯"},"Chain FX":{"source":"Chain FX","target":"效果链"},"Channel":{"source":"Channel","target":"通道处理"},"Decoder":{"source":"Decoder","target":"解码器"},"Delay":{"source":"Delay","target":"延迟"},"Distortion":{"source":"Distortion","target":"失真"},"Drums":{"source":"Drums","target":"鼓"},"Dynamics":{"source":"Dynamics","target":"动态处理"},"EQ":{"source":"EQ","target":"均衡器"},"Guitar":{"source":"Guitar","target":"吉他"},"Harmonic":{"source":"Harmonic","target":"谐波"},"Instrument":{"source":"Instrument","target":"乐器"},"Mastering":{"source":"Mastering","target":"母带处理"},"Metering":{"source":"Metering","target":"电平计量"},"Modulation":{"source":"Modulation","target":"调制"},"Monitor":{"source":"Monitor","target":"监听"},"Multi Effect":{"source":"Multi Effect","target":"综合效果"},"Other":{"source":"Other","target":"其他"},"Pitch":{"source":"Pitch","target":"音高"},"Restoration":{"source":"Restoration","target":"音频修复"},"Reverb":{"source":"Reverb","target":"混响"},"Spatial":{"source":"Spatial","target":"空间处理"},"Surround":{"source":"Surround","target":"环绕声"},"Tools":{"source":"Tools","target":"工具"},"Uncategorized":{"source":"Uncategorized","target":"未分类"},"Vocals":{"source":"Vocals","target":"人声"}})FSCCATEGORIES")).object();
    for (auto it = effects.begin(); it != effects.end(); ++it) {
        const QJsonObject obj = it.value().toObject();
        effectsBySource.insert(obj.value("source").toString(), obj);
    }
    for (auto it = categories.begin(); it != categories.end(); ++it) {
        const QJsonObject obj = it.value().toObject();
        categoryTargets.insert(obj.value("target").toString(), obj);
    }
}

static bool hasAudioMenuContent(QMenu *menu, int depth = 0) {
    if (!menu || depth > 2) return false;
    int catHits = 0;
    for (QAction *action : menu->actions()) {
        if (action->data().toString().startsWith("bmd:")) return true;
        if (action->menu()) {
            const QString txt = action->text();
            if (categories.contains(txt) || categoryTargets.contains(txt)) {
                if (++catHits >= 3) return true;
            }
            if (hasAudioMenuContent(action->menu(), depth + 1)) return true;
        }
    }
    return false;
}

static bool isMixerMenu(QMenu *menu) {
    if (menu->property("fsc_audio_fx_menu").toBool()) return true;
    for (QObject *parent = menu->parent(); parent; parent = parent->parent()) {
        const QString cls = QString::fromLatin1(parent->metaObject()->className());
        if (cls == "UiMixerGraphicsView" || cls == "FLPluginUIPanelView" ||
            cls == "FLPluginUIPanel" || cls == "UiMixerEffectButtonView") {
            menu->setProperty("fsc_audio_fx_menu", true);
            return true;
        }
        if (auto *pm = qobject_cast<QMenu *>(parent)) {
            if (pm->property("fsc_audio_fx_menu").toBool()) {
                menu->setProperty("fsc_audio_fx_menu", true);
                return true;
            }
        }
    }
    if (hasAudioMenuContent(menu)) {
        menu->setProperty("fsc_audio_fx_menu", true);
        return true;
    }
    return false;
}

static QJsonArray apply(QMenu *menu) {
    QJsonArray rows;
    if (!isMixerMenu(menu)) return rows;
    const bool root = !qobject_cast<QMenu *>(menu->parent());
    const bool fairlightSubmenu = menu->title() == "Fairlight FX";
    for (QAction *action : menu->actions()) {
            const QString identity = action->data().toString();
            QJsonObject mapping = identity.startsWith("bmd:") ? effects.value(identity).toObject() : QJsonObject();
            if (mapping.isEmpty() && identity.startsWith("bmd:")) {
                QString name = identity.mid(4);
                const int colon = name.lastIndexOf(QLatin1Char(':'));
                if (colon > 0) name = name.left(colon);
                mapping = effectsBySource.value(name).toObject();
            }
            if (mapping.isEmpty() && fairlightSubmenu && !action->menu()) {
                mapping = effectsBySource.value(action->text()).toObject();
            }
            QString source = mapping.value("source").toString();
            QString target = mapping.value("target").toString();
            QString kind = "effect";
            if (root && identity.isEmpty() && action->menu()) {
                const QJsonObject category = categories.value(action->text()).toObject();
                if (!category.isEmpty()) {
                    source = category.value("source").toString();
                    target = category.value("target").toString();
                    kind = "category";
                }
            }
            if (target.isEmpty()) continue;
            const bool matched = action->text() == source || action->text() == target;
            if (matched && action->text() != target) action->setText(target);
            rows.append(QJsonObject{{"kind", kind}, {"source", source}, {"target", target},
                                    {"display", action->text()}, {"identity", identity},
                                    {"identity_unchanged", action->data().toString() == identity},
                                    {"applied", action->text() == target}});
    }
    return rows;
}

static void writeAudit(const QJsonArray &rows) {
#ifdef _WIN32
    (void)rows;
#else
    if (!auditEnabled() || rows.isEmpty()) return;
    QFile file(QString::fromUtf8(report));
    if (file.open(QIODevice::WriteOnly)) file.write(QJsonDocument(rows).toJson());
#endif
}

static void scan() {
    load();
    QJsonArray rows;
    for (QWidget *widget : QApplication::allWidgets()) {
        auto *menu = qobject_cast<QMenu *>(widget);
        if (menu && menu->isVisible()) {
            for (const QJsonValue &row : apply(menu)) rows.append(row);
        }
    }
    writeAudit(rows);
}

class MenuEventFilter : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() != QEvent::Show && event->type() != QEvent::ActionAdded &&
            event->type() != QEvent::ActionChanged) return false;
        auto *menu = qobject_cast<QMenu *>(object);
        if (!menu) return false;
        static bool applying = false;
        if (applying) return false;
        applying = true;
        load();
        writeAudit(apply(menu));
        applying = false;
        return false;
    }
};

static MenuEventFilter *filter = nullptr;
}

extern "C" void fsc_mixer_menu_scan() { fsc_mixer_menu::scan(); }
extern "C" void fsc_mixer_menu_start() {
    if (fsc_mixer_menu::filter || !qApp) return;
    fsc_mixer_menu::filter = new fsc_mixer_menu::MenuEventFilter(qApp);
    qApp->installEventFilter(fsc_mixer_menu::filter);
}
