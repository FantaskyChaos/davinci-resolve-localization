#include <QtWidgets/qapplication.h>
#include <QtWidgets/qwidget.h>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <dlfcn.h>
#include <cstdlib>
#include <set>
#include <vector>

namespace fsc_mixer_slot {
static QJsonObject names;
static bool applying = false;
static bool auditEnabled() {
    const char *flag = std::getenv("FAIRLIGHT_LOCALIZER_AUDIT");
    return flag && flag[0] == '1' && flag[1] == '\0';
}

static bool read(uintptr_t address, void *out, size_t size) {
    mach_vm_size_t got = 0;
    return address > 4096 && mach_vm_read_overwrite(mach_task_self(), address, size,
        reinterpret_cast<mach_vm_address_t>(out), &got) == KERN_SUCCESS && got == size;
}

static uintptr_t word(uintptr_t address) {
    uintptr_t result = 0;
    read(address, &result, sizeof(result));
    return result;
}

static QString type(uintptr_t address) {
    const uintptr_t name = word(word(word(address) - 8) + 8);
    char data[120]{};
    if (!read(name, data, sizeof(data) - 1)) return {};
    return QString::fromLatin1(data);
}

static bool fairlightObject(uintptr_t address) {
    Dl_info info{};
    return dladdr(reinterpret_cast<void *>(word(address)), &info) && info.dli_fname &&
        QString::fromUtf8(info.dli_fname).endsWith("/libFairlightPage.dylib");
}

static bool stringAt(uintptr_t address, QString &text) {
    const uintptr_t data = word(address);
    struct Header { int refs, size; uint32_t alloc, pad; int64_t offset; } header{};
    if (!read(data, &header, sizeof(header)) || header.size < 1 || header.size > 100 ||
        header.offset < 24 || header.offset > 256) return false;
    ushort characters[101]{};
    if (!read(data + header.offset, characters, header.size * 2)) return false;
    text = QString::fromUtf16(characters, header.size);
    return true;
}

static bool applyItem(uintptr_t item, std::set<uintptr_t> &seen,
                      QJsonArray &rows, int &candidates) {
    if (!item || !seen.insert(item).second) return false;
    if (type(item) != "23UiMixerEffectButtonItem" || !fairlightObject(item)) return false;
    ++candidates;
    QString source, display;
    const bool sourceValid = stringAt(item + 0x48, source);
    const bool displayValid = stringAt(item + 0xf8, display);
    QJsonObject row{{"source", source}, {"display_before", display},
                    {"source_valid", sourceValid}, {"display_valid", displayValid}};
    bool changed = false;
    if (sourceValid && displayValid) {
        QString target = names.value(source).toString();
        QString field = "f8";
        if (target.isEmpty()) {
            target = names.value(display).toString();
            field = "f8_alias";
        }
        if (!target.isEmpty() && display != target) {
            *reinterpret_cast<QString *>(item + 0xf8) = target;
            changed = true;
            row["field"] = field;
            QString after;
            row["display_after"] = stringAt(item + 0xf8, after) ? after : QString();
        }
    }
    row["changed"] = changed;
    rows.append(row);
    return changed;
}

static void scan() {
    if (applying) return;
    applying = true;
    if (names.isEmpty())
        names = QJsonDocument::fromJson(QByteArray(R"FSCSLOT({"AI":"AI","Ambisonics Meter":"全景电平","Chain FX":"效果链","Chorus":"合唱","Convolution Reverb":"卷积混响","De-Esser":"去齿音","De-Hummer":"嗡声消除","Delay":"延迟","Dialogue Leveler":"对白电平","Dialogue Leveller":"对白电平","Dialogue Processor":"对白处理","Dialogue Separator":"对白分离","Distortion":"失真","Ducker":"闪避器","Echo":"回声","Fairlight EQ":"均衡器","Flanger":"镶边","Foley Sampler":"拟音采样","Frequency Analyzer":"频谱分析","Gain":"增益","LFE Filter":"LFE滤波","Limiter":"限幅器","Loudness Meter":"响度计","Meter":"电平表","Mix Assistant":"混音助手","Modulation":"调制","Multiband Compressor":"多段压缩","Music Remixer":"音乐重混","Noise Reduction":"降噪","Phase Meter":"相位表","Pitch":"音高","Reverb":"混响","Soft Clipper":"软削波器","Stereo Fixer":"立体修正","Stereo Width":"声场宽度","Surround Analyzer":"环绕分析","Vocal Channel":"人声通道","Voice Isolation":"人声隔离","AI Dialogue Leveler":"对白电平","Dial Lev":"对白电平","AI Dialogue Separator":"对白分离","Dial Sep":"对白分离","FL EQ":"均衡器","Noise Redct.":"降噪","AI Voice Isolation":"人声隔离","Voice Iso":"人声隔离"})FSCSLOT")).object();
    QJsonArray rows, views;
    std::set<uintptr_t> seen;
    for (QWidget *widget : QApplication::allWidgets()) {
        if (!widget->isVisible() ||
            QString::fromLatin1(widget->metaObject()->className()) != "UiMixerGraphicsView") continue;
        const uintptr_t address = reinterpret_cast<uintptr_t>(widget);
        if (!fairlightObject(address)) continue;
        QJsonObject summary{{"view_found", true}, {"object_name", widget->objectName()}};
        bool changed = false;
        int candidates = 0, trackMatches = 0;
        for (uintptr_t offset = 0x80; offset < 0x200; offset += 8) {
            const uintptr_t begin = word(address + offset), end = word(address + offset + 8);
            if (begin < 4096 || end <= begin || end - begin > 256 * 8 ||
                (end - begin) % 8) continue;
            const uintptr_t first = word(begin);
            if (type(first) != "16UiMixerTrackItem" || !fairlightObject(first)) continue;
            for (uintptr_t at = begin; at < end; at += 8) {
                const uintptr_t track = word(at);
                if (type(track) != "16UiMixerTrackItem" || !fairlightObject(track)) continue;
                ++trackMatches;
                for (uintptr_t childOffset = 0x20; childOffset < 0x120; childOffset += 8) {
                    const uintptr_t vector = word(track + childOffset);
                    struct ChildHeader { int refs, size; uint32_t flags, reserved; } header{};
                    if (!read(vector, &header, sizeof(header)) || header.refs < 1 ||
                        header.size < 1 || header.size > 256) continue;
                    std::vector<uintptr_t> children(header.size);
                    if (!read(vector + sizeof(header), children.data(),
                              children.size() * sizeof(uintptr_t))) continue;
                    for (uintptr_t child : children) {
                        if (child < 0x10) continue;
                        const uintptr_t item = type(child) == "23UiMixerEffectButtonItem" ? child :
                                               type(child - 0x10) == "23UiMixerEffectButtonItem" ?
                                               child - 0x10 : 0;
                        if (item) changed |= applyItem(item, seen, rows, candidates);
                    }
                }
            }
            break;
        }
        summary["track_matches"] = trackMatches;
        summary["candidate_items"] = candidates;
        views.append(summary);
        if (changed) widget->update();
    }
    if (auditEnabled() && !views.isEmpty()) {
        QFile file("/tmp/fairlight-mixer-slot-audit.json");
        if (file.open(QIODevice::WriteOnly))
            file.write(QJsonDocument(QJsonObject{{"views", views}, {"buttons", rows}}).toJson());
    }
    applying = false;
}

class PaintFilter : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() != QEvent::Paint && event->type() != QEvent::Show) return false;
        auto *widget = qobject_cast<QWidget *>(object);
        if (!widget) return false;
        for (QWidget *parent = widget; parent; parent = parent->parentWidget()) {
            if (QString::fromLatin1(parent->metaObject()->className()) == "UiMixerGraphicsView") {
                scan();
                break;
            }
        }
        return false;
    }
};

static PaintFilter *filter = nullptr;
}

extern "C" void fsc_mixer_slot_scan() { fsc_mixer_slot::scan(); }
extern "C" void fsc_mixer_slot_start() {
    if (fsc_mixer_slot::filter || !qApp) return;
    fsc_mixer_slot::filter = new fsc_mixer_slot::PaintFilter(qApp);
    qApp->installEventFilter(fsc_mixer_slot::filter);
}
