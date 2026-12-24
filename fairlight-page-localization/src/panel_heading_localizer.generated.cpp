#include <QtWidgets/qapplication.h>
#include <QtWidgets/qwidget.h>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <cstdlib>

namespace fsc_panel_heading {
static QJsonObject names;
static bool auditEnabled() {
#ifdef _WIN32
    return false;
#else
    const char *flag = std::getenv("FAIRLIGHT_LOCALIZER_AUDIT");
    return flag && flag[0] == '1' && flag[1] == '\0';
#endif
}

static void load() {
    if (names.isEmpty())
        names = QJsonDocument::fromJson(QByteArray(R"FSCPANEL({"AI":"AI|AI","Ambisonics Meter":"全景声场电平表|Ambisonics Meter","Chain FX":"效果链|Chain FX","Chorus":"合唱|Chorus","Convolution Reverb":"卷积混响|Convolution Reverb","De-Esser":"去齿音|De-Esser","De-Hummer":"嗡声消除|De-Hummer","Delay":"延迟|Delay","Dialogue Leveler":"对白电平器|Dialogue Leveler","Dialogue Leveller":"对白电平器|Dialogue Leveller","Dialogue Processor":"对白处理器|Dialogue Processor","Dialogue Separator":"对白分离器|Dialogue Separator","Distortion":"失真|Distortion","Ducker":"闪避器|Ducker","Echo":"回声|Echo","Fairlight EQ":"Fairlight 均衡器|Fairlight EQ","Flanger":"镶边|Flanger","Foley Sampler":"拟音采样器|Foley Sampler","Frequency Analyzer":"频谱分析仪|Frequency Analyzer","Gain":"增益|Gain","LFE Filter":"LFE 滤波器|LFE Filter","Limiter":"限幅器|Limiter","Loudness Meter":"响度计|Loudness Meter","Meter":"电平表|Meter","Mix Assistant":"混音助手|Mix Assistant","Modulation":"调制|Modulation","Monitor":"监听|Monitor","Multiband Compressor":"多段压缩器|Multiband Compressor","Music Remixer":"音乐重混器|Music Remixer","Noise Reduction":"降噪|Noise Reduction","Phase Meter":"相位表|Phase Meter","Pitch":"音高|Pitch","Reverb":"混响|Reverb","Soft Clipper":"软削波器|Soft Clipper","Stereo Fixer":"立体声修正器|Stereo Fixer","Stereo Width":"立体声宽度|Stereo Width","Surround Analyzer":"环绕声分析仪|Surround Analyzer","Vocal Channel":"人声通道|Vocal Channel","Voice Isolation":"人声隔离|Voice Isolation"})FSCPANEL")).object();
}

static bool isHeading(QWidget *widget) {
    if (widget->objectName() != "m_bypassSwitch" ||
        QString::fromLatin1(widget->metaObject()->className()) != "UiFLCheckBox") return false;
    QWidget *window = widget->window();
    return window && QString::fromLatin1(window->metaObject()->className()) == "FLPluginUIPanel";
}

static void apply(QWidget *widget) {
    if (!isHeading(widget)) return;
    load();
    const QString source = widget->property("text").toString();
    const QString target = names.value(source).toString();
    if (target.isEmpty() || target == source) return;
    widget->setProperty("text", target);
    widget->setToolTip(target);
    widget->update();
#ifndef _WIN32
    if (!auditEnabled()) return;
    QFile file("/tmp/fairlight-panel-heading-audit.json");
    if (file.open(QIODevice::WriteOnly)) {
        const QJsonObject row{{"source", source}, {"target", target},
                              {"display", widget->property("text").toString()},
                              {"applied", widget->property("text").toString() == target}};
        file.write(QJsonDocument(row).toJson());
    }
#endif
}

class HeadingEventFilter : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() != QEvent::Show && event->type() != QEvent::Paint) return false;
        auto *widget = qobject_cast<QWidget *>(object);
        if (widget) apply(widget);
        return false;
    }
};

static HeadingEventFilter *filter = nullptr;
}

extern "C" void fsc_panel_heading_scan() {
    for (QWidget *widget : QApplication::allWidgets())
        if (widget->isVisible()) fsc_panel_heading::apply(widget);
}

extern "C" void fsc_panel_heading_start() {
    if (fsc_panel_heading::filter || !qApp) return;
    fsc_panel_heading::filter = new fsc_panel_heading::HeadingEventFilter(qApp);
    qApp->installEventFilter(fsc_panel_heading::filter);
}
