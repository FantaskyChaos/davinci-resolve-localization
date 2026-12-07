#include <QtWidgets/qapplication.h>
#include <QtWidgets/qabstractitemview.h>
#include <QtWidgets/qwidget.h>
#include <QtCore/QAbstractItemModel>
#include <QtCore/QEvent>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QModelIndex>
#include <cstring>

namespace fsc_preset_localizer {
static QJsonObject names;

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
        "Mono": "单声道"
    })FSCPRESET")).object();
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

    load();
    bool changed = false;
    for (int r = 0; r < rows; ++r) {
        const QModelIndex idx = model->index(r, 0);
        if (!idx.isValid()) continue;
        const QString src = model->data(idx, Qt::DisplayRole).toString();
        const QString dst = names.value(src).toString();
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
        }
        return;
    }
    if (isPresetCombo(widget)) {
        for (QAbstractItemView *view : widget->findChildren<QAbstractItemView *>()) {
            applyViewModel(view, widget);
        }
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
