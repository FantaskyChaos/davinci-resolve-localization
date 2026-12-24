#include <QtWidgets/qapplication.h>
#include <QtWidgets/qabstractitemview.h>
#include <QtWidgets/qwidget.h>
#include <QtCore/QAbstractItemModel>
#include <QtCore/QEvent>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QModelIndex>
#include <QtCore/QSignalBlocker>
#include <cstdint>
#include <cstring>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif

namespace fsc_preset_localizer {
static QJsonObject names;

static bool safeRead(uintptr_t address, void *out, size_t size) {
    if (address <= 4096 || !out || size == 0) return false;
#ifdef _WIN32
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address),
                             out, size, &got) != 0 && got == size;
#else
    mach_vm_size_t got = 0;
    return mach_vm_read_overwrite(mach_task_self(), address, size,
                                  reinterpret_cast<mach_vm_address_t>(out), &got) == KERN_SUCCESS &&
           got == size;
#endif
}

static bool stringAt(uintptr_t address, QString &text) {
    uintptr_t data = 0;
    if (!safeRead(address, &data, sizeof(data)) || data < 4096) return false;
    struct Header { int refs, size; uint32_t alloc, pad; int64_t offset; } header{};
    if (!safeRead(data, &header, sizeof(header)) || header.size < 1 || header.size > 160 ||
        header.offset < 24 || header.offset > 256) return false;
    ushort characters[161]{};
    if (!safeRead(data + header.offset, characters, static_cast<size_t>(header.size) * 2)) return false;
    text = QString::fromUtf16(characters, header.size);
    return true;
}

static void load() {
    if (!names.isEmpty()) return;
    names = QJsonDocument::fromJson(QByteArray(R"FSCPRESET({
        "Baseline": "基准",
        "Dramatic": "戏剧化",
        "Large": "宽广",
        "Wide Dialogue": "宽广对白",
        "Mellow": "柔和",
        "Male SH": "男声 SH 齿音",
        "Female ESS": "女声 S 齿音",
        "Aggressive": "强力去齿音",
        "Female SH": "女声 SH 齿音",
        "Male ESS": "男声 S 齿音",
        "Male VO": "男声旁白",
        "Female VO": "女声旁白",
        "Boost Mids": "增强中频",
        "Boost Presence": "增强临场感",
        "Crunchy": "脆感过载",
        "Fuzz Face": "法兹失真",
        "HF Buzz": "高频嗡鸣",
        "LoFi Radio": "低保真收音机",
        "Megaphone": "扩音器",
        "Robo Voice": "机器人人声",
        "Light Space": "轻盈空间",
        "Large and Low": "宽广低沉",
        "Big Ambient": "宏大氛围",
        "60Hz Hum Removal": "60Hz 交流声消除",
        "50Hz Hum Removal": "50Hz 交流声消除",
        "Vocal Limit": "人声限幅",
        "Transparent Master": "透明母带",
        "Maximize": "响度最大化",
        "Brick Wall": "砖墙限幅",
        "Auto-Pan": "自动声像",
        "Exterminate": "机械颤音",
        "Vibrato": "颤音",
        "Doppler": "多普勒",
        "Rotary Speaker": "旋转音箱",
        "Tremelo": "震音",
        "Tremolo": "震音",
        "Wow Flutter": "磁带抖晃",
        "Wah Wah": "哇音",
        "Impact and Balance": "冲击力与平衡",
        "De-Rumble and Hiss": "消除低频隆隆声与嘶声",
        "De-Rumble": "消除低频隆隆声",
        "De-Hiss": "消除嘶声",
        "Reset Noise Profile": "重置噪声样本",
        "Vocal Width": "人声宽度",
        "Concert Hall": "音乐厅",
        "Cathedral": "大教堂",
        "Plate": "板式混响",
        "Small Theatre": "小剧场",
        "Studio1": "录音棚 1",
        "Studio2": "录音棚 2",
        "Bathroom": "浴室",
        "Pre-Limit": "预限幅",
        "Hard Clip": "硬削波",
        "Soft Drive": "柔和激励",
        "Slow Crossover": "慢速交叉",
        "Swirling Close": "近场旋绕",
        "Fast Ping Pong": "快速乒乓",
        "Large Hall": "大厅回声",
        "Max Separation": "最大分离度",
        "Enhance Separation": "增强分离度",
        "Mono": "单声道",
        "Macro:Dialogue Matcher": "宏:对白匹配",
        "Macro:AutoMix1": "宏:自动混音 1",
        "Macro:De-Esser": "宏:去齿音",
        "Macro:Limit": "宏:限幅",
        "Macro:Limiter": "宏:限幅器",
        "Macro:Impact": "宏:冲击力",
        "Macro:Maximise": "宏:响度最大化",
        "Macro:Maximize": "宏:响度最大化",
        "Macro:Multiband Compressor": "宏:多段压缩器",
        "Macro:Reverb": "宏:混响",
        "Macro:Stereo Width": "宏:立体声宽度"
    })FSCPRESET")).object();
}

static QString translatePresetName(const QString &src) {
    load();
    QString dst = names.value(src).toString();
    if (!dst.isEmpty()) return dst;
    if (src.endsWith(QLatin1Char('*'))) {
        const QString base = src.left(src.size() - 1);
        dst = names.value(base).toString();
        if (!dst.isEmpty()) return dst + QLatin1Char('*');
        const QString trimmed = base.trimmed();
        dst = names.value(trimmed).toString();
        if (!dst.isEmpty()) return dst + QLatin1Char('*');
    }
    return QString();
}

static bool isPresetCombo(QWidget *widget) {
    if (!widget || !widget->metaObject()) return false;
    const char *cls = widget->metaObject()->className();
    const bool nameMatch = (widget->objectName() == QStringLiteral("cboAudioPluginPresets"));
    const bool classMatch = (std::strcmp(cls, "UiFLPluginPresetComboBox") == 0);
    if (!nameMatch && !classMatch) return false;
    QWidget *win = widget->window();
    if (!win || !win->metaObject()) return true;
    const char *winCls = win->metaObject()->className();
    return std::strcmp(winCls, "FLPluginUIPanel") == 0 || classMatch;
}

static bool isPresetView(QWidget *widget) {
    if (!widget || !widget->metaObject()) return false;
    if (std::strcmp(widget->metaObject()->className(), "PluginPresetListView") == 0) return true;
    for (QWidget *cur = widget->parentWidget(); cur; cur = cur->parentWidget()) {
        if (isPresetCombo(cur)) return true;
    }
    return false;
}

static bool applyViewModel(QAbstractItemView *view, QWidget *ownerCombo) {
    if (!view) return false;
    QAbstractItemModel *model = view->model();
    if (!model) return false;
    const int rows = model->rowCount();
    if (rows <= 0) return false;

    bool changed = false;
    for (int r = 0; r < rows; ++r) {
        const QModelIndex idx = model->index(r, 0);
        if (!idx.isValid()) continue;
        const QString src = model->data(idx, Qt::DisplayRole).toString();
        const QString dst = translatePresetName(src);
        if (!dst.isEmpty() && dst != src) {
            if (model->setData(idx, dst, Qt::DisplayRole)) {
                changed = true;
            }
        }
    }
    if (changed) {
        if (view->viewport()) view->viewport()->update();
        view->update();
        if (ownerCombo) ownerCombo->update();
    }
    return changed;
}

static void applyComboDisplay(QWidget *combo) {
    if (!combo) return;
    bool changed = false;

    static const char *const kProps[] = {"currentText", "text", "placeholderText"};
    for (const char *prop : kProps) {
        const QVariant v = combo->property(prop);
        if (!v.isValid() || v.type() != QVariant::String) continue;
        const QString cur = v.toString();
        const QString dst = translatePresetName(cur);
        if (!dst.isEmpty() && dst != cur) {
            QSignalBlocker blocker(combo);
            combo->setProperty(prop, dst);
            changed = true;
        }
    }

    for (QWidget *child : combo->findChildren<QWidget *>()) {
        if (!child) continue;
        if (!child->inherits("QLineEdit") && !child->inherits("QLabel")) continue;
        const QString txt = child->property("text").toString();
        const QString td = translatePresetName(txt);
        if (!td.isEmpty() && td != txt) {
            QSignalBlocker blocker(child);
            child->setProperty("text", td);
            child->update();
            changed = true;
        }
    }

    // Fallback for custom QString display member stored directly on UiFLPluginPresetComboBox.
    const uintptr_t base = reinterpret_cast<uintptr_t>(combo);
    for (size_t off = 0x28; off < 0x180; off += sizeof(void *)) {
        QString cand;
        if (!stringAt(base + off, cand)) continue;
        const QString dst = translatePresetName(cand);
        if (!dst.isEmpty() && dst != cand) {
            *reinterpret_cast<QString *>(base + off) = dst;
            changed = true;
        }
    }

    if (changed) combo->update();
}

static void applyWidget(QWidget *widget) {
    if (!widget) return;
    if (auto *view = qobject_cast<QAbstractItemView *>(widget)) {
        if (isPresetView(view)) {
            QWidget *owner = nullptr;
            for (QWidget *cur = view->parentWidget(); cur; cur = cur->parentWidget()) {
                if (isPresetCombo(cur)) {
                    owner = cur;
                    break;
                }
            }
            applyViewModel(view, owner);
            if (owner) applyComboDisplay(owner);
        }
        return;
    }
    if (isPresetCombo(widget)) {
        for (QAbstractItemView *view : widget->findChildren<QAbstractItemView *>()) {
            applyViewModel(view, widget);
        }
        applyComboDisplay(widget);
    }
}

class PresetEventFilter : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject *object, QEvent *event) override {
        const QEvent::Type t = event->type();
        if (t != QEvent::Show && t != QEvent::Paint) return false;
        auto *widget = qobject_cast<QWidget *>(object);
        if (widget) applyWidget(widget);
        return false;
    }
};

static PresetEventFilter *filter = nullptr;
} // namespace fsc_preset_localizer

extern "C" void fsc_preset_localizer_scan() {
    for (QWidget *widget : QApplication::allWidgets()) {
        if (!widget->isVisible()) continue;
        fsc_preset_localizer::applyWidget(widget);
    }
}

extern "C" void fsc_preset_localizer_start() {
    if (fsc_preset_localizer::filter || !qApp) return;
    fsc_preset_localizer::filter = new fsc_preset_localizer::PresetEventFilter(qApp);
    qApp->installEventFilter(fsc_preset_localizer::filter);
}
