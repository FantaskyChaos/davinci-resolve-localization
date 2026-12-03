#include <QtWidgets/qapplication.h>
#include <QtWidgets/qgraphicsitem.h>
#include <QtWidgets/qgraphicsscene.h>
#include <QtWidgets/qgraphicsview.h>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <cstdlib>
#include <cstring>
#include <typeinfo>
#include <mach/mach.h>
#include <mach/mach_vm.h>

namespace fsc_effect_names {
static QJsonObject names;
static const char *report = "/tmp/fairlight-effect-name-audit.json";
static bool auditEnabled() {
    const char *flag = std::getenv("FAIRLIGHT_LOCALIZER_AUDIT");
    return flag && flag[0] == '1' && flag[1] == '\0';
}

static QString &field(QObject *object, size_t offset) {
    return *reinterpret_cast<QString *>(reinterpret_cast<char *>(object) + offset);
}

static bool stringAt(uintptr_t address, QString &text) {
    uintptr_t data = 0;
    mach_vm_size_t got = 0;
    if (mach_vm_read_overwrite(mach_task_self(), address, sizeof(data),
                               reinterpret_cast<mach_vm_address_t>(&data), &got) != KERN_SUCCESS ||
        got != sizeof(data) || data < 4096) return false;
    struct Header { int refs, size; uint32_t alloc, pad; int64_t offset; } header{};
    if (mach_vm_read_overwrite(mach_task_self(), data, sizeof(header),
                               reinterpret_cast<mach_vm_address_t>(&header), &got) != KERN_SUCCESS ||
        got != sizeof(header) || header.size < 1 || header.size > 160 ||
        header.offset < 24 || header.offset > 256) return false;
    ushort characters[161]{};
    if (mach_vm_read_overwrite(mach_task_self(), data + header.offset, header.size * 2,
                               reinterpret_cast<mach_vm_address_t>(characters), &got) != KERN_SUCCESS ||
        got != static_cast<mach_vm_size_t>(header.size * 2)) return false;
    text = QString::fromUtf16(characters, header.size);
    return true;
}

static void scan() {
    QJsonArray rows;
    if (names.isEmpty()) {
        names = QJsonDocument::fromJson(QByteArray(R"FSCNAMES({"AUDIO_FX_ID_bmd_AI:1112360033":{"source":"AI","target":"AI|AI"},"AUDIO_FX_ID_bmd_Ambisonics Meter:1112359277":{"source":"Ambisonics Meter","target":"全景声场电平表|Ambisonics Meter"},"AUDIO_FX_ID_bmd_Chain FX:1112359784":{"source":"Chain FX","target":"效果链|Chain FX"},"AUDIO_FX_ID_bmd_Chorus:1112360057":{"source":"Chorus","target":"合唱|Chorus"},"AUDIO_FX_ID_bmd_Convolution Reverb:1112359762":{"source":"Convolution Reverb","target":"卷积混响|Convolution Reverb"},"AUDIO_FX_ID_bmd_De-Esser:1112360051":{"source":"De-Esser","target":"去齿音|De-Esser"},"AUDIO_FX_ID_bmd_De-Hummer:1112360040":{"source":"De-Hummer","target":"嗡声消除|De-Hummer"},"AUDIO_FX_ID_bmd_Delay:1112360057":{"source":"Delay","target":"延迟|Delay"},"AUDIO_FX_ID_bmd_Dialogue Leveler:1112360050":{"source":"Dialogue Leveler","target":"对白电平器|Dialogue Leveler"},"AUDIO_FX_ID_bmd_Dialogue Leveller:1112360044":{"source":"Dialogue Leveller","target":"对白电平器|Dialogue Leveller"},"AUDIO_FX_ID_bmd_Dialogue Processor:1112360036":{"source":"Dialogue Processor","target":"对白处理器|Dialogue Processor"},"AUDIO_FX_ID_bmd_Dialogue Separator:1112360013":{"source":"Dialogue Separator","target":"对白分离器|Dialogue Separator"},"AUDIO_FX_ID_bmd_Distortion:1112360051":{"source":"Distortion","target":"失真|Distortion"},"AUDIO_FX_ID_bmd_Ducker:1112360021":{"source":"Ducker","target":"闪避器|Ducker"},"AUDIO_FX_ID_bmd_Echo:1112360057":{"source":"Echo","target":"回声|Echo"},"AUDIO_FX_ID_bmd_Fairlight EQ:1112360305":{"source":"Fairlight EQ","target":"Fairlight 均衡器|Fairlight EQ"},"AUDIO_FX_ID_bmd_Flanger:1112360057":{"source":"Flanger","target":"镶边|Flanger"},"AUDIO_FX_ID_bmd_Foley Sampler:1112368755":{"source":"Foley Sampler","target":"拟音采样器|Foley Sampler"},"AUDIO_FX_ID_bmd_Frequency Analyzer:1112360562":{"source":"Frequency Analyzer","target":"频谱分析仪|Frequency Analyzer"},"AUDIO_FX_ID_bmd_Gain:1112360814":{"source":"Gain","target":"增益|Gain"},"AUDIO_FX_ID_bmd_LFE Filter:1112362054":{"source":"LFE Filter","target":"LFE 滤波器|LFE Filter"},"AUDIO_FX_ID_bmd_Limiter:1112362098":{"source":"Limiter","target":"限幅器|Limiter"},"AUDIO_FX_ID_bmd_Loudness Meter:1112362061":{"source":"Loudness Meter","target":"响度计|Loudness Meter"},"AUDIO_FX_ID_bmd_Meter:1112362341":{"source":"Meter","target":"电平表|Meter"},"AUDIO_FX_ID_bmd_Mix Assistant:1112360045":{"source":"Mix Assistant","target":"混音助手|Mix Assistant"},"AUDIO_FX_ID_bmd_Modulation:1112362348":{"source":"Modulation","target":"调制|Modulation"},"AUDIO_FX_ID_bmd_Multiband Compressor:1112360043":{"source":"Multiband Compressor","target":"多段压缩器|Multiband Compressor"},"AUDIO_FX_ID_bmd_Music Remixer:1112363856":{"source":"Music Remixer","target":"音乐重混器|Music Remixer"},"AUDIO_FX_ID_bmd_Noise Reduction:1112362610":{"source":"Noise Reduction","target":"降噪|Noise Reduction"},"AUDIO_FX_ID_bmd_Phase Meter:1112363085":{"source":"Phase Meter","target":"相位表|Phase Meter"},"AUDIO_FX_ID_bmd_Pitch:1112360545":{"source":"Pitch","target":"音高|Pitch"},"AUDIO_FX_ID_bmd_Reverb:1112363618":{"source":"Reverb","target":"混响|Reverb"},"AUDIO_FX_ID_bmd_Soft Clipper:1112363875":{"source":"Soft Clipper","target":"软削波器|Soft Clipper"},"AUDIO_FX_ID_bmd_Stereo Fixer:1112363846":{"source":"Stereo Fixer","target":"立体声修正器|Stereo Fixer"},"AUDIO_FX_ID_bmd_Stereo Width:1112360051":{"source":"Stereo Width","target":"立体声宽度|Stereo Width"},"AUDIO_FX_ID_bmd_Surround Analyzer:1112361574":{"source":"Surround Analyzer","target":"环绕声分析仪|Surround Analyzer"},"AUDIO_FX_ID_bmd_Vocal Channel:1112360057":{"source":"Vocal Channel","target":"人声通道|Vocal Channel"},"AUDIO_FX_ID_bmd_Voice Isolation:1112364617":{"source":"Voice Isolation","target":"人声隔离|Voice Isolation"}})FSCNAMES")).object();
    }
    for (QWidget *widget : QApplication::allWidgets()) {
        if (!widget->isVisible() || widget->objectName() != "editToolboxBinWidget") continue;
        auto *view = qobject_cast<QGraphicsView *>(widget);
        if (!view || !view->scene()) continue;
        for (QGraphicsItem *item : view->scene()->items()) {
            if (!item->isVisible() || item->type() != 65640 ||
                std::strcmp(typeid(*item).name(), "N5UiBin24UiBinWidgetThumbnailItemE")) continue;
            void *weak = nullptr;
            QObject *backing = nullptr;
            std::memcpy(&weak, reinterpret_cast<const char *>(item) + 0x10, sizeof(weak));
            std::memcpy(&backing, reinterpret_cast<const char *>(item) + 0x18, sizeof(backing));
            int strong = 0;
            if (weak) std::memcpy(&strong, reinterpret_cast<const char *>(weak) + 4, sizeof(strong));
            if (!weak || !backing || !strong ||
                std::strcmp(backing->metaObject()->className(), "UiConformFxEffectThumbItemDelegate")) continue;
            auto *parent = backing->parent();
            if (!parent || !parent->parent() ||
                std::strcmp(parent->parent()->metaObject()->className(), "UiEditAudioFxLibraryWidget")) continue;

            QString canonical;
            if (!stringAt(reinterpret_cast<uintptr_t>(backing) + 0x70, canonical)) continue;
            const QJsonObject mapping = names.value(canonical).toObject();
            if (mapping.isEmpty()) continue;
            const QString source = mapping.value("source").toString();
            const QString target = mapping.value("target").toString();
            QString displayBefore;
            if (!stringAt(reinterpret_cast<uintptr_t>(backing) + 0x110, displayBefore)) continue;
            QString &display = field(backing, 0x110);
            const bool sourceMatched = displayBefore == source || displayBefore == target;
            bool applied = false;
            if (sourceMatched && !target.isEmpty()) {
                if (display != target) {
                    display = target;
                    item->update();
                    view->viewport()->update();
                }
                applied = display == target;
            }
            rows.append(QJsonObject{{"identity", canonical}, {"source", source},
                                    {"target", target}, {"display", display},
                                    {"source_matched", sourceMatched}, {"applied", applied}});
        }
    }
    if (auditEnabled() && !rows.isEmpty()) {
        QFile output(QString::fromUtf8(report));
        if (output.open(QIODevice::WriteOnly)) output.write(QJsonDocument(rows).toJson());
    }
}
}

extern "C" void fsc_effect_name_scan() { fsc_effect_names::scan(); }
