// DaVinci Resolve Font Search Picker (macOS Universal + Windows x64)
// Intercepts font family QComboBox widgets and shows a fast, searchable popup
// with prefix, acronym, substring, and Chinese Pinyin-initial matching,
// favorites, recent fonts, keyboard navigation, and optional live preview.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include <QtCore/QCoreApplication>
#include <QtCore/QByteArray>
#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>
#include <QtCore/QMetaMethod>
#include <QtCore/QMetaObject>
#include <QtCore/QMetaType>
#include <QtCore/QObject>
#include <QtCore/QPoint>
#include <QtCore/QPointer>
#include <QtCore/QRect>
#include <QtCore/QSaveFile>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QStringView>
#include <QtCore/QTextBoundaryFinder>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QVariant>
#include <QtCore/QVector>

#include <QtGui/qbrush.h>
#include <QtGui/qaccessible.h>
#include <QtGui/qcolor.h>
#include <QtGui/qevent.h>
#include <QtGui/qfont.h>
#include <QtGui/qfontinfo.h>
#include <QtGui/qfontmetrics.h>
#include <QtGui/qguiapplication.h>
#include <QtGui/qpainter.h>
#include <QtGui/qpainterpath.h>
#include <QtGui/qimage.h>
#include <QtGui/qrawfont.h>
#include <QtGui/qtextlayout.h>

#ifdef _WIN32
#include <QtGui/qscreen.h>
#else
class QScreen : public QObject {
public:
    QRect availableGeometry() const;
};
#endif

#include <QtWidgets/qaction.h>
#include <QtWidgets/qabstractbutton.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qcolordialog.h>
#include <QtWidgets/qfiledialog.h>
#include <QtWidgets/qframe.h>
#include <QtWidgets/qinputdialog.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qmessagebox.h>
#include <QtWidgets/qwidget.h>

#ifdef _WIN32
#include <QtWidgets/QComboBox>
#else
class QComboBox : public QWidget {
public:
    int count() const;
    int currentIndex() const;
    void setCurrentIndex(int index);
    bool isEditable() const;
    QString itemText(int index) const;
};
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <cwchar>
#include <mutex>
#else
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <dispatch/dispatch.h>
#include <unistd.h>
#endif

#include "specimen_style.hpp"
#ifdef _WIN32
#include "specimen_win.hpp"
#endif

#include "dirty_fish_avatar.hpp"
#include "pinyin_initials.hpp"
#include "pinyin_syllables.hpp"
#include "font_classifier.hpp"

namespace font_picker {

// ---------------------------------------------------------------------------
// Config & Persistence
// ---------------------------------------------------------------------------

struct PickerConfig {
    bool enabled = true;
    bool livePreview = true;
    bool renderFontPreview = true;
    bool specimenMode = false;                  // Last mode explicitly chosen in the picker
    bool localizeFontNames = true;
    bool showCategoryBar = false;              // Clean single-list by default; optional tab bar
    QString sortMode = QLatin1String("style"); // "style" | "language" | "name"
    QString accentColor = QLatin1String("#E05A47"); // Customizable UI accent hex color
    QStringList favorites;
    QStringList recents;
    QStringList customGroups;                  // User-created custom group names
    QStringList collapsedGroups;               // Collapsed section IDs in vertical grouped list
    QHash<QString, QString> categoryOverrides; // Font name -> built-in style ID
    QHash<QString, QStringList> groupMemberships; // Font name -> custom group names
};

static PickerConfig g_config;
static bool g_installed = false;

#ifdef _WIN32
static HMODULE g_selfModule = nullptr;
static std::atomic<bool> g_initNeeded{false};
static std::atomic<bool> g_exiting{false};
static std::atomic<bool> g_doneAtomic{false};
static std::atomic<bool> g_wrongThread{false};
static std::atomic<bool> g_hookSawPing{false};
static std::atomic_flag g_inHook = ATOMIC_FLAG_INIT;
static std::mutex g_hookMutex;
static HHOOK g_msgHook = nullptr;
static_assert(std::atomic<bool>::is_always_lock_free, "DllMain requires lock-free flags");
#endif

static bool isEnvDisabled() {
    return qgetenv("RESOLVE_FONT_SEARCH_DISABLE") == "1";
}

static bool isChineseUi() {
    const QLocale loc;
    if (loc.language() == QLocale::Chinese) return true;
    for (QWidget *w : QApplication::topLevelWidgets()) {
        if (!w || !w->isVisible()) continue;
        for (QWidget *child : w->findChildren<QWidget *>()) {
            if (!child || !child->inherits("QMenuBar")) continue;
            for (QAction *act : child->actions()) {
                if (act && act->text().contains(QString::fromUtf8("帮助"))) {
                    return true;
                }
            }
        }
    }
    return false;
}

static QString trUi(const char *zh, const char *en) {
    return isChineseUi() ? QString::fromUtf8(zh) : QString::fromUtf8(en);
}

static QString configDirPath() {
#ifdef _WIN32
    const QByteArray appdata = qgetenv("APPDATA");
    if (!appdata.isEmpty()) {
        return QString::fromLocal8Bit(appdata) + QLatin1String("\\ResolveFontSearchPicker");
    }
    return QDir::homePath() + QLatin1String("/AppData/Roaming/ResolveFontSearchPicker");
#else
    return QDir::homePath() + QLatin1String("/Library/Application Support/ResolveFontSearchPicker");
#endif
}

static QString configFilePath() {
    return configDirPath() + QLatin1String("/config.json");
}

static QString customCategoryId(const QString &groupName) {
    return QLatin1String("custom:") + groupName;
}

static bool isCustomCategoryId(const QString &catId) {
    return catId.startsWith(QLatin1String("custom:"));
}

static QString customGroupNameFromId(const QString &catId) {
    return catId.mid(7);
}

static bool addUniqueName(QStringList &list, const QString &name) {
    if (name.isEmpty() || list.contains(name)) return false;
    list.append(name);
    return true;
}

static void addGroupMembership(PickerConfig &config, const QString &font, const QString &group) {
    if (font.isEmpty() || group.isEmpty()) return;
    addUniqueName(config.customGroups, group);
    addUniqueName(config.groupMemberships[font], group);
}

static bool isStyleCategory(const QString &id) {
    for (const auto *style : {kCatHeiti, kCatSongti, kCatKaiti, kCatShufa, kCatShouxie, kCatYishu, kCatOtherZh, kCatEnglish}) {
        if (id == QLatin1String(style)) return true;
    }
    return false;
}

static void mergeGroupConfig(PickerConfig &config, const QJsonObject &obj) {
    for (const auto &value : obj.value(QLatin1String("customGroups")).toArray()) {
        addUniqueName(config.customGroups, value.toString().trimmed());
    }
    const auto overrides = obj.value(QLatin1String("categoryOverrides")).toObject();
    for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it) {
        const auto font = it.key().trimmed();
        const auto id = it.value().toString().trimmed();
        if (font.isEmpty()) continue;
        if (isCustomCategoryId(id)) {
            // v1 stored a single user group in the style override slot.
            addGroupMembership(config, font, customGroupNameFromId(id).trimmed());
        } else if (isStyleCategory(id)) {
            config.categoryOverrides.insert(font, id);
        }
    }
    const auto memberships = obj.value(QLatin1String("groupMemberships")).toObject();
    for (auto it = memberships.constBegin(); it != memberships.constEnd(); ++it) {
        const auto font = it.key().trimmed();
        for (const auto &group : it.value().toArray()) {
            addGroupMembership(config, font, group.toString().trimmed());
        }
    }
}

static void writeGroupConfig(QJsonObject &obj, const PickerConfig &config) {
    obj.insert(QLatin1String("customGroups"), QJsonArray::fromStringList(config.customGroups));
    QJsonObject overrides;
    for (auto it = config.categoryOverrides.constBegin(); it != config.categoryOverrides.constEnd(); ++it) {
        overrides.insert(it.key(), it.value());
    }
    obj.insert(QLatin1String("categoryOverrides"), overrides);
    QJsonObject memberships;
    for (auto it = config.groupMemberships.constBegin(); it != config.groupMemberships.constEnd(); ++it) {
        memberships.insert(it.key(), QJsonArray::fromStringList(it.value()));
    }
    obj.insert(QLatin1String("groupMemberships"), memberships);
}

static void replaceGroupName(PickerConfig &config, const QString &oldName, const QString &newName = {}) {
    if (oldName.isEmpty() || oldName == newName) return;
    const int index = config.customGroups.indexOf(oldName);
    if (index < 0) return;
    if (newName.isEmpty() || config.customGroups.contains(newName)) config.customGroups.removeAt(index);
    else config.customGroups[index] = newName;
    for (auto it = config.groupMemberships.begin(); it != config.groupMemberships.end();) {
        auto &groups = it.value();
        if (groups.removeAll(oldName) && !newName.isEmpty()) addUniqueName(groups, newName);
        if (groups.isEmpty()) it = config.groupMemberships.erase(it);
        else ++it;
    }
    if (config.collapsedGroups.removeAll(customCategoryId(oldName)) && !newName.isEmpty()) {
        addUniqueName(config.collapsedGroups, customCategoryId(newName));
    }
}

static void loadConfig() {
    QFile f(configFilePath());
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return;
    const QJsonObject obj = doc.object();
    if (obj.contains(QLatin1String("enabled"))) {
        g_config.enabled = obj.value(QLatin1String("enabled")).toBool(true);
    }
    if (obj.contains(QLatin1String("livePreview"))) {
        g_config.livePreview = obj.value(QLatin1String("livePreview")).toBool(true);
    }
    if (obj.contains(QLatin1String("renderFontPreview"))) {
        g_config.renderFontPreview = obj.value(QLatin1String("renderFontPreview")).toBool(true);
    }
    g_config.specimenMode = obj.value(QLatin1String("specimenMode")).toBool(false);
    if (obj.contains(QLatin1String("localizeFontNames"))) {
        g_config.localizeFontNames = obj.value(QLatin1String("localizeFontNames")).toBool(true);
    }
    if (obj.contains(QLatin1String("showCategoryBar"))) {
        g_config.showCategoryBar = obj.value(QLatin1String("showCategoryBar")).toBool(false);
    }
    if (obj.contains(QLatin1String("sortMode"))) {
        const QString m = obj.value(QLatin1String("sortMode")).toString().trimmed();
        if (m == QLatin1String("style") || m == QLatin1String("language") || m == QLatin1String("name")) {
            g_config.sortMode = m;
        }
    }
    if (obj.contains(QLatin1String("accentColor"))) {
        const QColor parsed(obj.value(QLatin1String("accentColor")).toString().trimmed());
        if (parsed.isValid()) {
            g_config.accentColor = parsed.name(QColor::HexRgb).toUpper();
        }
    }
    g_config.collapsedGroups.clear();
    for (const QJsonValue &v : obj.value(QLatin1String("collapsedGroups")).toArray()) {
        const QString s = v.toString().trimmed();
        if (!s.isEmpty() && !g_config.collapsedGroups.contains(s)) {
            g_config.collapsedGroups.append(s);
        }
    }
    g_config.favorites.clear();
    for (const QJsonValue &v : obj.value(QLatin1String("favorites")).toArray()) {
        const QString s = v.toString().trimmed();
        if (!s.isEmpty() && !g_config.favorites.contains(s)) {
            g_config.favorites.append(s);
        }
    }
    g_config.recents.clear();
    for (const QJsonValue &v : obj.value(QLatin1String("recents")).toArray()) {
        const QString s = v.toString().trimmed();
        if (!s.isEmpty() && !g_config.recents.contains(s)) {
            g_config.recents.append(s);
        }
    }
    g_config.customGroups.clear();
    g_config.categoryOverrides.clear();
    g_config.groupMemberships.clear();
    mergeGroupConfig(g_config, obj);
}

static void saveConfig() {
    const QString dir = configDirPath();
    QDir().mkpath(dir);
    QJsonObject obj;
    obj.insert(QLatin1String("enabled"), g_config.enabled);
    obj.insert(QLatin1String("livePreview"), g_config.livePreview);
    obj.insert(QLatin1String("renderFontPreview"), g_config.renderFontPreview);
    obj.insert(QLatin1String("specimenMode"), g_config.specimenMode);
    obj.insert(QLatin1String("localizeFontNames"), g_config.localizeFontNames);
    obj.insert(QLatin1String("showCategoryBar"), g_config.showCategoryBar);
    obj.insert(QLatin1String("sortMode"), g_config.sortMode);
    obj.insert(QLatin1String("accentColor"), g_config.accentColor);
    QJsonArray collapsed;
    for (const QString &s : g_config.collapsedGroups) collapsed.append(s);
    obj.insert(QLatin1String("collapsedGroups"), collapsed);
    QJsonArray favs;
    for (const QString &s : g_config.favorites) favs.append(s);
    obj.insert(QLatin1String("favorites"), favs);
    QJsonArray recs;
    for (const QString &s : g_config.recents) recs.append(s);
    obj.insert(QLatin1String("recents"), recs);
    writeGroupConfig(obj, g_config);

    QSaveFile f(configFilePath());
    const auto data = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    if (f.open(QIODevice::WriteOnly) && f.write(data) == data.size()) f.commit();
}

static QString builtInCategoryLabel(const QString &catId) {
    if (catId == QLatin1String(kCatAll))     return trUi("全部", "All");
    if (catId == QLatin1String(kCatFav))     return trUi("★收藏", "★ Fav");
    if (catId == QLatin1String(kCatHeiti))   return trUi("黑体", "Sans");
    if (catId == QLatin1String(kCatSongti))  return trUi("宋体", "Serif");
    if (catId == QLatin1String(kCatKaiti))   return trUi("楷体", "Kai");
    if (catId == QLatin1String(kCatShufa))   return trUi("书法", "Brush");
    if (catId == QLatin1String(kCatShouxie)) return trUi("手写", "Hand");
    if (catId == QLatin1String(kCatYishu))   return trUi("艺术", "Display");
    if (catId == QLatin1String(kCatOtherZh)) return trUi("其他中文", "Other ZH");
    if (catId == QLatin1String(kCatEnglish)) return trUi("英文", "English");
    if (isCustomCategoryId(catId)) return customGroupNameFromId(catId);
    return catId;
}

static void exportUserGroupsDialog(QWidget *parent) {
    const QString defaultPath = QDir::homePath() + QLatin1String("/Desktop/ResolveFontGroups.json");
    const QString path = QFileDialog::getSaveFileName(
        parent,
        trUi("导出字体分组与收藏配置", "Export Font Groups & Favorites"),
        defaultPath,
        trUi("JSON 配置文件 (*.json)", "JSON Files (*.json)"));
    if (path.isEmpty()) return;

    QJsonObject obj;
    obj.insert(QLatin1String("format"), QLatin1String("ResolveFontSearchPicker-Groups-v2"));
    obj.insert(QLatin1String("favorites"), QJsonArray::fromStringList(g_config.favorites));
    writeGroupConfig(obj, g_config);

    QSaveFile f(path);
    const auto data = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        QMessageBox::warning(parent, trUi("导出失败", "Export Failed"),
                             trUi("无法写入目标文件，请检查路径权限。", "Could not write target file."));
        return;
    }
    QMessageBox::information(
        parent,
        trUi("导出成功", "Export Succeeded"),
        trUi("已导出 %1 个自定义分组、%2 条手动归类、%3 个收藏字体。",
             "Exported %1 custom groups, %2 overrides, and %3 favorites.")
            .arg(g_config.customGroups.size())
            .arg(g_config.categoryOverrides.size())
            .arg(g_config.favorites.size()));
}

static void importUserGroupsDialog(QWidget *parent) {
    const QString path = QFileDialog::getOpenFileName(
        parent,
        trUi("导入字体分组与收藏配置", "Import Font Groups & Favorites"),
        QDir::homePath(),
        trUi("JSON 配置文件 (*.json)", "JSON Files (*.json)"));
    if (path.isEmpty()) return;

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(parent, trUi("导入失败", "Import Failed"),
                             trUi("无法读取该文件。", "Could not read file."));
        return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) {
        QMessageBox::warning(parent, trUi("导入失败", "Import Failed"),
                             trUi("文件格式无效，不是合法的 JSON 配置。", "Invalid JSON file."));
        return;
    }
    const QJsonObject obj = doc.object();
    const int previousGroups = g_config.customGroups.size();
    const int previousFavorites = g_config.favorites.size();
    mergeGroupConfig(g_config, obj);
    for (const auto &value : obj.value(QLatin1String("favorites")).toArray()) {
        addUniqueName(g_config.favorites, value.toString().trimmed());
    }
    saveConfig();

    QMessageBox::information(
        parent,
        trUi("导入成功", "Import Succeeded"),
        trUi("已合并字体分组与归类，新增 %1 个分组和 %2 个收藏字体。",
             "Merged font groups and styles, adding %1 groups and %2 favorites.")
            .arg(g_config.customGroups.size() - previousGroups)
            .arg(g_config.favorites.size() - previousFavorites));
}

static void recordRecentFont(const QString &fontName) {
    if (fontName.trimmed().isEmpty()) return;
    g_config.recents.removeAll(fontName);
    g_config.recents.prepend(fontName);
    while (g_config.recents.size() > 8) {
        g_config.recents.removeLast();
    }
    saveConfig();
}

static void toggleFavoriteFont(const QString &fontName) {
    if (fontName.trimmed().isEmpty()) return;
    if (g_config.favorites.contains(fontName)) {
        g_config.favorites.removeAll(fontName);
    } else {
        g_config.favorites.prepend(fontName);
    }
    saveConfig();
}

// ---------------------------------------------------------------------------
// Font Combo Detection (Edit Text, Text+, Fusion, Subtitle, Burn-In, etc.)
// ---------------------------------------------------------------------------

static bool isFontStyleToken(const QString &tok, bool &isStrong) {
    static constexpr const char *kStrong[] = {
        "thin", "hairline", "extralight", "ultralight", "demilight", "semilight",
        "regular", "book", "roman", "semibold", "demibold", "bold",
        "extrabold", "ultrabold", "extrablack", "ultrablack", "italic",
        "oblique", "slanted"
    };
    static constexpr const char *kWeak[] = {
        "light", "normal", "medium", "black", "heavy", "plain",
        "condensed", "expanded", "narrow", "extended",
        "semi", "extra", "ultra", "demi", "dark"
    };
    const QString lower = tok.toLower();
    for (const char *s : kStrong) {
        if (lower == QLatin1String(s)) {
            isStrong = true;
            return true;
        }
    }
    for (const char *w : kWeak) {
        if (lower == QLatin1String(w)) return true;
    }
    bool ok = false;
    const int num = lower.toInt(&ok);
    if (ok && num >= 10 && num <= 999) return true;
    if (lower.size() == 2 && lower[0] == QLatin1Char('w') && lower[1].isDigit()) {
        isStrong = true;
        return true;
    }
    return false;
}

static bool isFontStyleCombo(const QComboBox *combo) {
    if (!combo) return false;
    const int n = combo->count();
    if (n <= 0 || n > 64) return false;
    bool hasStrong = false;
    int nonEmpty = 0;
    for (int i = 0; i < n; ++i) {
        const QString trimmed = combo->itemText(i).trimmed();
        if (trimmed.isEmpty()) continue;
        ++nonEmpty;
        int tokenCount = 0;
        int start = -1;
        for (int k = 0; k <= trimmed.size(); ++k) {
            const bool sep = (k == trimmed.size()) ||
                trimmed[k] == QLatin1Char(' ') ||
                trimmed[k] == QLatin1Char('-') ||
                trimmed[k] == QLatin1Char('_');
            if (sep) {
                if (start >= 0) {
                    bool strong = false;
                    if (!isFontStyleToken(trimmed.mid(start, k - start), strong)) return false;
                    if (strong) hasStrong = true;
                    ++tokenCount;
                    start = -1;
                }
            } else if (start < 0) {
                start = k;
            }
        }
        if (tokenCount == 0) return false;
    }
    return nonEmpty > 0 && hasStrong;
}

static bool isFontFamilyCombo(const QComboBox *combo) {
    if (!combo || !combo->isEnabled()) return false;
    const int n = combo->count();
    if (n < 10) return false;
    if (isFontStyleCombo(combo)) return false;

    const char *cls = combo->metaObject()->className();
    if (cls && (std::strstr(cls, "FontComboBox") != nullptr ||
                std::strstr(cls, "FontFamilyCombo") != nullptr ||
                std::strstr(cls, "UiFontCombo") != nullptr)) {
        return true;
    }

    if (n < 18) return false;

    int anchorHits = 0;
    for (int i = 0; i < n; ++i) {
        const QString t = combo->itemText(i);
        if (t == QLatin1String("Arial") ||
            t == QLatin1String("Helvetica") ||
            t == QLatin1String("Times New Roman") ||
            t == QLatin1String("Open Sans") ||
            t == QLatin1String("Courier New") ||
            t == QLatin1String("Georgia") ||
            t == QLatin1String("Verdana") ||
            t == QLatin1String("PingFang SC") ||
            t == QLatin1String("Microsoft YaHei") ||
            t == QLatin1String("Noto Sans SC") ||
            t == QLatin1String("Source Han Sans CN") ||
            t == QString::fromUtf8("思源黑体 CN") ||
            t == QString::fromUtf8("微软雅黑") ||
            t == QString::fromUtf8("宋体") ||
            t == QString::fromUtf8("黑体")) {
            ++anchorHits;
            if (anchorHits >= 2) return true;
        }
    }
    return false;
}

static QComboBox *findOwningFontCombo(QObject *obj) {
    QObject *cur = obj;
    for (int depth = 0; cur && depth < 6; ++depth, cur = cur->parent()) {
        if (cur->inherits("QComboBox")) {
            auto *combo = static_cast<QComboBox *>(cur);
            if (isFontFamilyCombo(combo)) return combo;
            return nullptr;
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Localized Chinese Font Name Mapping (macOS CoreText, safe display-only)
// ---------------------------------------------------------------------------

static bool isHan(uint u) {
    return (u >= 0x3400 && u <= 0x4DBF) || (u >= 0x4E00 && u <= 0x9FFF) ||
           (u >= 0xF900 && u <= 0xFAFF) || (u >= 0x20000 && u <= 0x2FA1F) ||
           (u >= 0x30000 && u <= 0x323AF);
}

static bool containsCjkIdeograph(const QString &s) {
    for (uint u : s.toUcs4()) {
        if (isHan(u)) return true;
    }
    return false;
}

static bool isCleanLocalizedFontName(const QString &s) {
    if (s.isEmpty() || s.size() > 80) return false;
    for (uint u : s.toUcs4()) {
        // Reject Hangul syllables (often garbled GBK-encoded legacy CJK fonts on macOS),
        // replacement chars, and control characters.
        if ((u >= 0xAC00 && u <= 0xD7AF) || (u >= 0x3040 && u <= 0x30FF) || u == 0xFFFD || u < 0x20) {
            return false;
        }
    }
    return containsCjkIdeograph(s);
}

static QString fontLookupKey(const QString &name) {
    return name.normalized(QString::NormalizationForm_KC).simplified().toCaseFolded();
}

struct FontLocaleEntry {
    QString family;
    QString chineseName;
    bool chinese = false;
};

struct FontLocaleMaps {
    using Entry = FontLocaleEntry;
    QHash<QString, FontLocaleEntry> byName;
    QHash<QString, QString> enToZh;
    QHash<QString, QString> zhToEn;
};

static std::atomic<bool> g_localeMapsReady{false};
static std::atomic<bool> g_localeMapsStarted{false};
static FontLocaleMaps g_localeMaps;

#ifndef _WIN32
template <typename T>
static auto adoptCF(T ref) {
    return std::unique_ptr<std::remove_pointer_t<T>, decltype(&CFRelease)>(ref, CFRelease);
}

static QString cfToQString(CFStringRef ref) {
    if (!ref) return {};
    const CFIndex len = CFStringGetLength(ref);
    QString out(static_cast<int>(len), Qt::Uninitialized);
    if (len) CFStringGetCharacters(ref, CFRangeMake(0, len), reinterpret_cast<UniChar *>(out.data()));
    return out;
}

static auto cfFromQString(const QString &text) {
    return adoptCF(CFStringCreateWithCharacters(kCFAllocatorDefault,
        reinterpret_cast<const UniChar *>(text.utf16()), text.size()));
}
// A standalone language code also covers font families such as Ark Pixel
// zh_cn and zh_tw, whose small faces advertise Japanese in CoreText.
static bool hasChineseLanguageToken(QString name) {
    name = fontLookupKey(name);
    name.replace(QLatin1Char('-'), QLatin1Char(' '));
    name.replace(QLatin1Char('_'), QLatin1Char(' '));
    name.replace(QLatin1Char('.'), QLatin1Char(' '));
    return name.split(QLatin1Char(' ')).contains(QLatin1String("zh"));
}

static bool hasChineseGlyphCoverage(CFCharacterSetRef charset, bool chineseNameTag) {
    if (!charset) return false;
    const auto covers = [charset](const QString &text) {
        return std::all_of(text.cbegin(), text.cend(), [charset](QChar ch) {
            return CFCharacterSetIsCharacterMember(charset, ch.unicode());
        });
    };
    static const auto simplified = QString::fromUtf8("中文字体设计汉语简体这句话怎么说请帮我打开网页书写");
    static const auto traditional = QString::fromUtf8("中文字體設計漢語繁體這句話怎麼說請幫我打開網頁書寫");
    static const auto compact = QString::fromUtf8("中文天地山人大小一二三");
    return covers(simplified) || covers(traditional) || (chineseNameTag && covers(compact));
}
#endif

static void buildFontLocaleMapsOnce() {
    if (g_localeMapsStarted.exchange(true, std::memory_order_acq_rel)) return;

    FontLocaleMaps built;
#ifndef _WIN32
    CTFontCollectionRef col = CTFontCollectionCreateFromAvailableFonts(nullptr);
    if (col) {
        CFArrayRef descs = CTFontCollectionCreateMatchingFontDescriptors(col);
        const CFIndex count = descs ? CFArrayGetCount(descs) : 0;
        QHash<QString, FontLocaleEntry> families;
        QHash<QString, QString> nameToFamily;
        nameToFamily.reserve(static_cast<int>(count * 2));
        for (CFIndex i = 0; i < count; ++i) {
            const auto desc = static_cast<CTFontDescriptorRef>(CFArrayGetValueAtIndex(descs, i));
            const auto descriptorName = [&](CFStringRef key) {
                const auto value = adoptCF(static_cast<CFStringRef>(CTFontDescriptorCopyAttribute(desc, key)));
                return cfToQString(value.get()).trimmed();
            };
            const QString fam = descriptorName(kCTFontFamilyNameAttribute);
            if (fam.isEmpty()) continue;
            const auto registerName = [&](const QString &name) {
                const auto key = fontLookupKey(name);
                if (!key.isEmpty() && !nameToFamily.contains(key)) nameToFamily.insert(key, fam);
            };
            const QString ps = descriptorName(kCTFontNameAttribute);
            auto existing = families.find(fam);
            if (existing == families.end()) existing = families.insert(fam, {fam, {}, false});
            auto &entry = existing.value();
            const auto font = adoptCF(CTFontCreateWithFontDescriptor(desc, 12.0, nullptr));
            if (!font) continue;
            if (!entry.chinese || entry.chineseName.isEmpty()) {
                CFStringRef lang = nullptr;
                const auto loc = adoptCF(CTFontCopyLocalizedName(font.get(), kCTFontFamilyNameKey, &lang));
                const QString locale = cfToQString(adoptCF(lang).get()).toLower();
                const QString localized = cfToQString(loc.get()).trimmed();
                const QString familyKey = fontLookupKey(fam);
                const bool otherLocale = locale.startsWith(QLatin1String("ja")) || locale.startsWith(QLatin1String("ko"));
                const bool otherRegionalName = familyKey.endsWith(QLatin1String(" jp")) || familyKey.endsWith(QLatin1String(" kr")) ||
                    familyKey.startsWith(QLatin1String("hiragino")) || familyKey.startsWith(QLatin1String("apple sd gothic"));
                if (entry.chineseName.isEmpty() && !otherLocale && (!otherRegionalName || locale.startsWith(QLatin1String("zh"))) &&
                    isCleanLocalizedFontName(localized)) entry.chineseName = localized;
                if (!entry.chinese) {
                    bool chineseSupport = false;
                    if (const auto languages = adoptCF(CTFontCopySupportedLanguages(font.get()))) {
                        for (CFIndex j = 0; j < CFArrayGetCount(languages.get()); ++j) {
                            const auto tag = cfToQString(static_cast<CFStringRef>(CFArrayGetValueAtIndex(languages.get(), j))).toLower();
                            if (tag == QLatin1String("zh") || tag.startsWith(QLatin1String("zh-"))) {
                                chineseSupport = true;
                                break;
                            }
                        }
                    }
                    // Language support is additive. Japanese and Korean metadata
                    // cannot disqualify a face that declares or covers Chinese.
                    if (!chineseSupport && entry.chineseName.isEmpty()) {
                        const auto charset = adoptCF(CTFontCopyCharacterSet(font.get()));
                        chineseSupport = hasChineseGlyphCoverage(charset.get(),
                            hasChineseLanguageToken(fam) || hasChineseLanguageToken(ps));
                    }
                    entry.chinese = chineseSupport || !entry.chineseName.isEmpty();
                }
            }
            registerName(fam);
            registerName(ps);
            registerName(descriptorName(kCTFontDisplayNameAttribute));
            registerName(cfToQString(adoptCF(CTFontCopyFullName(font.get())).get()));
            registerName(entry.chineseName);
        }
        // Resolve aliases after scanning the faces so each alias inherits its
        // family's final coverage, regardless of enumeration order.
        built.byName.reserve(nameToFamily.size());
        for (auto it = nameToFamily.constBegin(); it != nameToFamily.constEnd(); ++it) {
            built.byName.insert(it.key(), families.value(it.value()));
        }
        if (descs) CFRelease(descs);
        CFRelease(col);
    }
#else
    populateWindowsFontLocaleMaps(built);
#endif

    g_localeMaps = std::move(built);
    g_localeMapsReady.store(true, std::memory_order_release);
}

static void prewarmFontLocaleMapsAsync() {
    if (g_localeMapsStarted.load(std::memory_order_acquire)) return;
#ifdef _WIN32
    buildFontLocaleMapsOnce();
#else
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                       buildFontLocaleMapsOnce();
                   });
#endif
}

static const FontLocaleMaps *tryGetFontLocaleMaps() {
    if (g_localeMapsReady.load(std::memory_order_acquire)) {
        return &g_localeMaps;
    }
    prewarmFontLocaleMapsAsync();
    return nullptr;
}

// ---------------------------------------------------------------------------
// Search Indexing & Matching (Prefix + Acronym + Pinyin Initials + Substring)
// ---------------------------------------------------------------------------

struct SearchKeys {
    QString text;
    QString lower;
    QString acronym;        // Word initials + Chinese Pinyin initials
    QStringList pinyinRuns;  // Consecutive Han characters, independent of Latin suffixes
    QStringList fullPinyinRuns;
    QString compactLower;   // Spaces/hyphens removed
};

static SearchKeys buildSearchKeys(const QString &name) {
    SearchKeys k;
    k.text = name;
    k.lower = name.toLower();

    QString acronym;
    QString compact;
    QString pinyinRun;
    QString fullPinyinRun;
    acronym.reserve(name.size());
    compact.reserve(name.size());

    bool prevWasSep = true;
    bool prevWasLower = false;
    for (QChar ch : name) {
        const ushort u = ch.unicode();
        const char py = lookupPinyinInitial(u);
        if (const char *syllable = lookupPinyinSyllable(u)) {
            fullPinyinRun.append(QLatin1String(syllable));
        } else if (!fullPinyinRun.isEmpty()) {
            k.fullPinyinRuns.append(fullPinyinRun);
            fullPinyinRun.clear();
        }
        if (py != 0) {
            pinyinRun.append(QLatin1Char(py));
        } else if (!pinyinRun.isEmpty()) {
            k.pinyinRuns.append(pinyinRun);
            pinyinRun.clear();
        }
        if (ch.isSpace() || ch == QLatin1Char('-') || ch == QLatin1Char('_') || ch == QLatin1Char('.')) {
            prevWasSep = true;
            prevWasLower = false;
            continue;
        }
        if (u < 128) {
            const QChar lc = ch.toLower();
            compact.append(lc);
            const bool isUpper = (u >= 'A' && u <= 'Z');
            const bool isAlnum = ch.isLetterOrNumber();
            if (isAlnum && (prevWasSep || (isUpper && prevWasLower))) {
                acronym.append(lc);
            }
            prevWasSep = !isAlnum;
            prevWasLower = (u >= 'a' && u <= 'z');
        } else {
            compact.append(ch.toLower());
            if (py != 0) {
                acronym.append(QLatin1Char(py));
            }
            prevWasSep = true;
            prevWasLower = false;
        }
    }

    k.acronym = acronym;
    k.compactLower = compact;
    if (!pinyinRun.isEmpty()) k.pinyinRuns.append(pinyinRun);
    if (!fullPinyinRun.isEmpty()) k.fullPinyinRuns.append(fullPinyinRun);
    return k;
}

struct FontEntry {
    int comboIndex = -1;
    QString rawName;        // Original itemText in Resolve's QComboBox
    QString name;           // Display name (localized Chinese name when available)
    QString renderFamily;   // Family name used for QFont preview rendering
    bool isChinese = false;
    QString autoCategory;   // Auto-detected built-in category ID
    QString category;       // Effective category ID (override or auto)
    SearchKeys primary;
    SearchKeys alias;       // Alternate EN/ZH name for bilingual search
    SearchKeys commonAlias;
    SearchKeys categoryKey;
    SearchKeys alternateCategoryKey;
    QString groupFontKey;   // Canonical family for new memberships
    QStringList groupAliases; // Includes names stored by older releases
    QStringList groups;
    std::vector<SearchKeys> groupKeys;
};

static QString commonFontAlias(const QString &family) {
    struct Alias { const char *family; const char *name; };
    static constexpr Alias aliases[] = {
        {"source han sans", "思源黑体"}, {"source han serif", "思源宋体"},
        {"pingfang", "苹方"}, {"microsoft yahei", "微软雅黑"},
        {"zcool kuaile", "站酷快乐体"}, {"zcool qingke huangyou", "站酷庆科黄油体"},
        {"smiley sans", "得意黑"}, {"alibaba puhuiti", "阿里巴巴普惠体"},
        {"pfanhututi", "PF频凡胡涂体"}
    };
    for (const auto &alias : aliases) {
        if (family.startsWith(QLatin1String(alias.family), Qt::CaseInsensitive)) return QString::fromUtf8(alias.name);
    }
    return {};
}

static void refreshGroupKeys(FontEntry &entry) {
    entry.groups.clear();
    entry.groupKeys.clear();
    for (const auto &key : entry.groupAliases) {
        const auto it = g_config.groupMemberships.constFind(key);
        if (it == g_config.groupMemberships.constEnd()) continue;
        for (const auto &group : it.value()) {
            if (addUniqueName(entry.groups, group)) entry.groupKeys.push_back(buildSearchKeys(group));
        }
    }
}

static void setFontGroupMembership(const FontEntry &entry, const QString &group, bool included) {
    if (included) {
        addGroupMembership(g_config, entry.groupFontKey, group);
        return;
    }
    for (const auto &key : entry.groupAliases) {
        auto it = g_config.groupMemberships.find(key);
        if (it == g_config.groupMemberships.end()) continue;
        it.value().removeAll(group);
        if (it.value().isEmpty()) g_config.groupMemberships.erase(it);
    }
}

static void refreshCategoryKeys(FontEntry &entry) {
    struct Category { const char *id; const char *zh; const char *en; };
    static constexpr Category categories[] = {
        {kCatHeiti, "黑体", "sans"}, {kCatSongti, "宋体", "serif"}, {kCatKaiti, "楷体", "kai"},
        {kCatShufa, "书法", "brush"}, {kCatShouxie, "手写", "handwriting"},
        {kCatYishu, "艺术", "display"}, {kCatOtherZh, "其他中文", "chinese"}, {kCatEnglish, "英文", "english"}
    };
    entry.categoryKey = {};
    entry.alternateCategoryKey = {};
    const QString &style = entry.category;
    for (const auto &cat : categories) {
        if (style == QLatin1String(cat.id)) {
            entry.categoryKey = buildSearchKeys(QString::fromUtf8(cat.zh));
            entry.alternateCategoryKey = buildSearchKeys(QLatin1String(cat.en));
            return;
        }
    }
}

static QString resolveEffectiveCategory(const QString &displayName, const QString &rawName,
                                        const QString &autoCat) {
    auto it = g_config.categoryOverrides.constFind(displayName);
    if (it != g_config.categoryOverrides.constEnd()) return it.value();
    if (rawName != displayName) {
        it = g_config.categoryOverrides.constFind(rawName);
        if (it != g_config.categoryOverrides.constEnd()) return it.value();
    }
    return autoCat;
}

static FontEntry buildFontEntry(int idx, const QString &rawName) {
    FontEntry e;
    e.comboIndex = idx;
    e.rawName = rawName;
    e.name = rawName;
    e.renderFamily = rawName;
    QString localizedFamily;

    if (const FontLocaleMaps *maps = tryGetFontLocaleMaps()) {
        const auto entry = maps->byName.constFind(fontLookupKey(rawName));
        if (entry != maps->byName.constEnd()) {
            e.isChinese = entry->chinese;
            e.renderFamily = entry->family;
            localizedFamily = entry->chineseName;
            if (g_config.localizeFontNames && !entry->chineseName.isEmpty() && !containsCjkIdeograph(rawName)) {
                e.name = entry->chineseName;
            }
            const QString alias = e.name == rawName ? entry->chineseName : rawName;
            if (!alias.isEmpty() && alias != e.name) e.alias = buildSearchKeys(alias);
            else if (entry->family != rawName && entry->family != e.name) e.alias = buildSearchKeys(entry->family);
        }
    }

    const QString commonAlias = commonFontAlias(rawName);
    const QString classifierName = containsCjkIdeograph(e.name) ? e.name :
        !commonAlias.isEmpty() ? commonAlias : !e.alias.text.isEmpty() ? e.alias.text : e.name;
    e.isChinese = e.isChinese || containsCjkIdeograph(classifierName);
    e.autoCategory = autoClassifyFont(classifierName, e.rawName, e.isChinese);
    e.isChinese = e.isChinese || e.autoCategory != QLatin1String(kCatEnglish);
    e.category = resolveEffectiveCategory(e.name, e.rawName, e.autoCategory);
    refreshCategoryKeys(e);
    e.groupFontKey = e.renderFamily.trimmed();
    for (const auto &name : {e.groupFontKey, e.rawName, e.name, localizedFamily}) {
        addUniqueName(e.groupAliases, name.trimmed());
    }
    refreshGroupKeys(e);
    e.primary = buildSearchKeys(e.name);
    e.commonAlias = buildSearchKeys(commonAlias);
    return e;
}

static int matchSearchKeys(const SearchKeys &k, const QString &queryLower, const QString &queryCompact,
                           int &matchStart, int &matchLen) {
    matchStart = -1;
    matchLen = 0;
    if (queryLower.isEmpty() || k.text.isEmpty()) return 0;

    if (k.lower == queryLower) {
        matchStart = 0;
        matchLen = k.text.size();
        return 10000;
    }

    // A deliberate multi-letter pinyin prefix is stronger than a partial
    // Latin-name match. An exact literal font name still wins.
    if (queryCompact.size() >= 2 && !k.pinyinRuns.isEmpty()) {
        for (const QString &run : k.pinyinRuns) {
            if (run == queryCompact) return 9250;
        }
        if (k.pinyinRuns.front().startsWith(queryCompact)) {
            return 8800 - std::min(100, int(k.text.size()));
        }
    }
    if (queryCompact.size() >= 3) {
        for (const QString &run : k.fullPinyinRuns) {
            if (run == queryCompact) return 9200;
            if (run.startsWith(queryCompact)) return 8650;
            if (run.contains(queryCompact)) return 6700;
        }
    }

    if (k.lower.startsWith(queryLower)) {
        matchStart = 0;
        matchLen = queryLower.size();
        return 8000 - k.text.size();
    }

    const int pos = k.lower.indexOf(queryLower);
    if (pos >= 0) {
        matchStart = pos;
        matchLen = queryLower.size();
        const bool atWordBoundary = (pos == 0) || k.lower[pos - 1].isSpace() ||
                                    k.lower[pos - 1] == QLatin1Char('-') ||
                                    k.lower[pos - 1] == QLatin1Char('_');
        return (atWordBoundary ? 6500 : 5000) - pos * 10 - k.text.size();
    }

    if (!queryCompact.isEmpty() && !k.acronym.isEmpty()) {
        if (k.acronym.startsWith(queryCompact)) {
            return 6000 - k.text.size();
        }
        const int apos = k.acronym.indexOf(queryCompact);
        if (apos >= 0) {
            return 4200 - apos * 15 - k.text.size();
        }
    }

    if (!queryCompact.isEmpty() && k.compactLower.contains(queryCompact)) {
        return 3500 - k.text.size();
    }

    if (queryCompact.size() >= 2) {
        int qi = 0;
        for (int i = 0; i < k.acronym.size() && qi < queryCompact.size(); ++i) {
            if (k.acronym[i] == queryCompact[qi]) ++qi;
        }
        if (qi == queryCompact.size()) {
            return 2200 - k.text.size();
        }

        qi = 0;
        for (int i = 0; i < k.compactLower.size() && qi < queryCompact.size(); ++i) {
            if (k.compactLower[i] == queryCompact[qi]) ++qi;
        }
        if (qi == queryCompact.size()) {
            return 1500 - k.text.size();
        }
    }

    return 0;
}

// Returns score (>0 means matched, higher is better), plus highlight span in display name.
static int matchFontEntry(const FontEntry &e, const QString &queryLower, const QString &queryCompact,
                          int &matchStart, int &matchLen) {
    matchStart = -1;
    matchLen = 0;
    if (queryLower.isEmpty()) return 1;

    int primaryStart = -1, primaryLen = 0;
    const int sPrimary = matchSearchKeys(e.primary, queryLower, queryCompact, primaryStart, primaryLen);

    int aliasStart = -1, aliasLen = 0;
    int sAlias = matchSearchKeys(e.alias, queryLower, queryCompact, aliasStart, aliasLen);
    if (sAlias > 0) sAlias -= 50; // Slight tie-breaker favoring direct display-name hits
    const int common = matchSearchKeys(e.commonAlias, queryLower, queryCompact, aliasStart, aliasLen);
    if (common > 0) sAlias = std::max(sAlias, common - 100);

    if (sPrimary >= sAlias && sPrimary > 0) {
        matchStart = primaryStart;
        matchLen = primaryLen;
        return sPrimary;
    }
    if (sAlias > 0) {
        return sAlias;
    }
    return 0;
}

static bool isQuerySeparator(QChar ch) {
    return ch.isSpace() || ch == QLatin1Char('-') || ch == QLatin1Char('_') || ch == QLatin1Char('.');
}

struct SearchQuery {
    QString lower;
    QString compact;
    QStringList terms;
};

static SearchQuery buildQuery(const QString &text) {
    SearchQuery query;
    query.lower = text.trimmed().normalized(QString::NormalizationForm_KC).toLower();
    QString term;
    for (const QChar ch : query.lower) {
        if (isQuerySeparator(ch)) {
            if (!term.isEmpty()) query.terms.append(std::exchange(term, QString()));
        } else {
            term.append(ch);
            query.compact.append(ch);
        }
    }
    if (!term.isEmpty()) query.terms.append(term);
    return query;
}

static int matchGroupKey(const SearchKeys &key, const QString &term) {
    int unusedStart, unusedLength;
    const int full = matchSearchKeys(key, term, term, unusedStart, unusedLength);
    if (full >= 4800) return full;
    // A space-separated group name can match any of its words. Avoid matching
    // arbitrary substrings inside a word when combining font and group terms.
    for (int i = 0; i + term.size() <= key.lower.size(); ++i) {
        if (i > 0 && !isQuerySeparator(key.lower.at(i - 1))) continue;
        if (QStringView(key.lower).mid(i, term.size()) != QStringView(term)) continue;
        const int end = i + term.size();
        if (end == key.lower.size() || isQuerySeparator(key.lower.at(end))) return 9000;
        if (term.size() > 1) return 6200;
    }
    return 0;
}

static int matchQuery(const FontEntry &entry, const SearchQuery &query, int &start, int &length) {
    const int fullScore = matchFontEntry(entry, query.lower, query.compact, start, length);
    int combined = 0;
    int highlight = -1;
    int highlightLength = 0;
    int exactness = 0;
    for (const auto &term : query.terms) {
        int termStart = -1, termLength = 0;
        const int nameScore = matchFontEntry(entry, term, term, termStart, termLength);
        int unusedStart, unusedLength;
        // Require a meaningful category/group match. A fuzzy subsequence in a
        // group name should not pull every font in that group into the results.
        int group = 0;
        for (const auto &key : entry.groupKeys) {
            group = std::max(group, matchGroupKey(key, term));
        }
        const int style = matchSearchKeys(entry.categoryKey, term, term, unusedStart, unusedLength);
        const int styleAlias = matchSearchKeys(entry.alternateCategoryKey, term, term, unusedStart, unusedLength);
        const int grouping = std::max({group, style, styleAlias});
        const int score = std::max(nameScore >= 3200 ? nameScore : 0, grouping >= 4800 ? grouping / 2 : 0);
        if (!score) {
            combined = 0;
            break;
        }
        combined += score;
        if (termLength > 0 && nameScore > exactness) {
            highlight = termStart;
            highlightLength = termLength;
            exactness = nameScore;
        }
    }
    if (combined > 0) combined = combined / int(query.terms.size()) + (query.terms.size() > 1 ? 350 : 0);
    // Multiple tokens must all match. A direct name/alias phrase can satisfy
    // them together, but loose whole-string subsequences cannot.
    const int direct = query.terms.size() <= 1 || fullScore >= 3200 ? fullScore : 0;
    if (combined > direct) {
        start = highlight;
        length = highlightLength;
        return combined;
    }
    return direct;
}

// ---------------------------------------------------------------------------
// Safe Writeback to Resolve's QComboBox
// ---------------------------------------------------------------------------

static void applyComboIndex(QComboBox *combo, int index) {
    if (!combo || index < 0 || index >= combo->count()) return;
    QPointer<QComboBox> liveCombo(combo);
    const QString text = combo->itemText(index);
    if (combo->currentIndex() != index) {
        combo->setCurrentIndex(index);
    }
    if (!liveCombo) return;
    // Some Resolve custom widgets listen to activated(int) / activated(QString)
    // in addition to or instead of currentIndexChanged. Invoke them if present.
    const QMetaObject *mo = combo->metaObject();
    if (mo) {
        const int sigInt = mo->indexOfSignal("activated(int)");
        if (sigInt >= 0) {
            mo->method(sigInt).invoke(combo, Qt::DirectConnection, Q_ARG(int, index));
        }
        const int sigStr = mo->indexOfSignal("activated(QString)");
        if (sigStr >= 0 && liveCombo) {
            mo->method(sigStr).invoke(combo, Qt::DirectConnection, Q_ARG(QString, text));
        }
    }
}

// ---------------------------------------------------------------------------
// Custom Virtual-Scrolling Font List Canvas
// ---------------------------------------------------------------------------

static QString normalizedControlName(QString text) {
    text = text.toLower();
    QString out;
    for (const auto ch : text) if (ch.isLetterOrNumber()) out.append(ch);
    return out;
}

static bool styledTextMarker(const QString &name) {
    const QString key = normalizedControlName(name);
    return key.contains(QLatin1String("styledtext")) || key.contains(QLatin1String("textcontent")) ||
        key == QString::fromUtf8("样式文本") || key == QString::fromUtf8("样式文字") ||
        key == QString::fromUtf8("富文本") || key == QString::fromUtf8("文字内容") ||
        key == QString::fromUtf8("文本内容");
}

static std::optional<QString> readInspectorText(QComboBox *combo) {
    if (!combo) return std::nullopt;
    // Search only the inspector containing this font control.
    const auto read = [](QWidget *editor) -> std::optional<QString> {
        const QVariant plain = editor->property("plainText");
        if (plain.userType() == QMetaType::QString) return plain.toString();
        const QVariant text = editor->property("text");
        if (text.userType() == QMetaType::QString) return text.toString();
        if (auto *accessible = QAccessible::queryAccessibleInterface(editor)) {
            if (auto *textInterface = accessible->textInterface()) {
                return textInterface->text(0, std::min(1025, textInterface->characterCount()));
            }
        }
        const auto surrounding = editor->inputMethodQuery(Qt::ImSurroundingText);
        if (surrounding.userType() == QMetaType::QString) return surrounding.toString();
        return std::nullopt;
    };
    QWidget *nearby = nullptr;
    QWidget *scope = combo->parentWidget();
    for (int depth = 0; scope && !scope->isWindow() && depth < 8; ++depth, scope = scope->parentWidget()) {
        const auto children = scope->findChildren<QWidget *>();
        if (children.size() > 480) break;
        int fontControls = 0;
        for (auto *widget : children) {
            if (widget == combo || (widget->isVisible() && widget->inherits("QComboBox") &&
                isFontFamilyCombo(static_cast<QComboBox *>(widget)))) ++fontControls;
        }
        if (fontControls > 1) break;
        QWidget *choice = nullptr;
        int best = 0;
        bool ambiguous = false;
        for (auto *widget : children) {
            if (!widget->isVisible() || !widget->isEnabled() || widget->window() != combo->window() ||
                widget == combo || widget->property("readOnly").toBool()) continue;
            bool nested = false;
            bool namedContainer = false;
            for (auto *parent = widget->parentWidget(); parent && parent != scope; parent = parent->parentWidget()) {
                namedContainer |= styledTextMarker(parent->objectName()) || styledTextMarker(parent->accessibleName());
                if (parent->inherits("QComboBox") || parent->inherits("QPlainTextEdit") || parent->inherits("QTextEdit")) {
                    nested = true;
                    break;
                }
            }
            if (nested) continue;
            const bool multiline = widget->inherits("QPlainTextEdit") || widget->inherits("QTextEdit");
            const bool line = widget->inherits("QLineEdit");
            const bool named = styledTextMarker(widget->objectName()) || styledTextMarker(widget->accessibleName()) ||
                               styledTextMarker(QLatin1String(widget->metaObject()->className()));
            const bool labeled = (multiline || line) && std::any_of(children.cbegin(), children.cend(), [widget](QWidget *other) {
                const auto *label = qobject_cast<QLabel *>(other);
                if (!label || label->buddy() != widget) return false;
                const auto key = normalizedControlName(label->text());
                return styledTextMarker(label->text()) || key == QLatin1String("text") || key == QString::fromUtf8("文本");
            });
            // Fusion's input can lack a Styled Text name on the Qt editor.
            const bool fusionEditor = widget->inherits("Fusion::FuPlainTextEdit");
            const bool identified = named || labeled || (namedContainer && multiline);
            const int score = identified && (multiline || line || widget->metaObject()->indexOfProperty("plainText") >= 0)
                ? 3 : fusionEditor ? 2 : (multiline && depth <= 2) ? 1 : 0;
            if (!score) continue;
            if (score > best) { best = score; choice = widget; ambiguous = false; }
            else if (score == best) ambiguous = true;
        }
        if (best >= 2) return ambiguous ? std::nullopt : read(choice);
        if (choice && !ambiguous && !nearby) nearby = choice;
    }
    if (nearby) return read(nearby);

    // Subtitle inspector ("字幕" / "轨道"): the Track tab hosts the font combo
    // while the Caption tab (hidden sibling page) hosts the subtitle text box
    // and often another hidden per-caption font combo plus nested stacks.
    auto isSubtitleWidget = [](const QObject *obj) {
        if (!obj) return false;
        const char *cls = obj->metaObject()->className();
        return (cls && (std::strstr(cls, "Subtitle") != nullptr || std::strstr(cls, "Caption") != nullptr)) ||
               obj->objectName().contains(QLatin1String("Subtitle"), Qt::CaseInsensitive) ||
               obj->objectName().contains(QLatin1String("Caption"), Qt::CaseInsensitive);
    };

    bool inSubtitleInspector = isSubtitleWidget(combo);
    QWidget *subtitleRoot = nullptr;
    for (QWidget *cur = combo->parentWidget(); cur && !cur->isWindow(); cur = cur->parentWidget()) {
        if (isSubtitleWidget(cur)) {
            inSubtitleInspector = true;
            subtitleRoot = cur;
        }
    }

    if (inSubtitleInspector) {
        QWidget *searchRoot = subtitleRoot ? subtitleRoot : combo->parentWidget();
        for (int depth = 0; searchRoot && !searchRoot->isWindow() && depth < 12;
             ++depth, searchRoot = searchRoot->parentWidget()) {
            const auto children = searchRoot->findChildren<QWidget *>();
            if (children.size() > 5000) break;
            QWidget *bestEditor = nullptr;
            int bestScore = 0;
            QString bestText;
            for (auto *widget : children) {
                if (!widget || widget == combo || widget->window() != combo->window() ||
                    widget->property("readOnly").toBool()) continue;
                const bool multiline = widget->inherits("QPlainTextEdit") || widget->inherits("QTextEdit");
                if (!multiline) continue;
                bool nested = false;
                for (QWidget *p = widget->parentWidget(); p && p != searchRoot; p = p->parentWidget()) {
                    if (p->inherits("QComboBox") || p->inherits("QPlainTextEdit") || p->inherits("QTextEdit")) {
                        nested = true;
                        break;
                    }
                }
                if (nested) continue;
                auto value = read(widget);
                if (!value || value->trimmed().isEmpty()) continue;
                int score = 1;
                if (isSubtitleWidget(widget) || styledTextMarker(widget->objectName()) ||
                    styledTextMarker(widget->accessibleName())) {
                    score += 3;
                }
                if (widget->height() >= 36) score += 1;
                if (score > bestScore) {
                    bestScore = score;
                    bestEditor = widget;
                    bestText = *value;
                }
            }
            if (bestEditor) return bestText;
        }
        // In Resolve's Subtitle -> Track tab, Resolve may not instantiate or populate
        // the per-caption editor until a specific caption is opened. Provide a clean
        // subtitle preview sample so Tab试字 always works on Subtitle tracks.
        return trUi("字幕效果预览 Subtitle 123", "Subtitle Preview 123");
    }

    // Generic fallback for other stacked/tabbed inspectors (keeps strict single-font-control guard).
    QWidget *currentPage = combo;
    scope = combo->parentWidget();
    for (int depth = 0; scope && !scope->isWindow() && depth < 8;
         ++depth, currentPage = scope, scope = scope->parentWidget()) {
        if (!scope->inherits("QStackedWidget") && !scope->inherits("QTabWidget")) continue;
        const auto children = scope->findChildren<QWidget *>();
        if (children.size() > 480) break;
        QWidget *choice = nullptr;
        for (auto *widget : children) {
            if (widget != combo && widget->inherits("QComboBox") &&
                isFontFamilyCombo(static_cast<QComboBox *>(widget))) return std::nullopt;
            if (!(widget->inherits("QPlainTextEdit") || widget->inherits("QTextEdit")) ||
                widget->window() != combo->window() || !widget->isEnabled() ||
                widget->property("readOnly").toBool()) continue;
            QWidget *page = widget;
            while (page && page->parentWidget() != scope) {
                page = page->parentWidget();
                if (page && (page->inherits("QComboBox") || page->inherits("QPlainTextEdit") ||
                             page->inherits("QTextEdit") || page->inherits("QStackedWidget") ||
                             page->inherits("QTabWidget"))) {
                    page = nullptr;
                }
            }
            if (!page || page == currentPage || !page->isHidden() || !widget->isVisibleTo(page)) continue;
            if (choice) return std::nullopt;
            choice = widget;
        }
        if (choice) {
            auto value = read(choice);
            if (value && !value->trimmed().isEmpty()) return value;
        }
        break;
    }
    return std::nullopt;
}

static int nextSpecimenBoundary(QTextBoundaryFinder &boundaries, const QString &text) {
    int end = boundaries.toNextBoundary();
    // Some host Qt 5 builds split emoji immediately after a zero-width joiner.
    while (end > 0 && end < text.size() && text.at(end - 1).unicode() == 0x200D) {
        end = boundaries.toNextBoundary();
    }
    return end;
}

static QString specimenExcerpt(const QString &text) {
    // Bound work and stop at a grapheme boundary, including combining marks
    // and emoji sequences. The row clips to its available width.
    const QString prefix = text.left(1025);
    QTextBoundaryFinder boundaries(QTextBoundaryFinder::Grapheme, prefix);
    QString excerpt;
    int count = 0;
    bool gap = false;
    for (int from = 0, to = nextSpecimenBoundary(boundaries, prefix); to > from && to <= 1024 && count < 24;
         from = to, to = nextSpecimenBoundary(boundaries, prefix)) {
        const auto cluster = prefix.mid(from, to - from);
        if (cluster.trimmed().isEmpty()) {
            gap = !excerpt.isEmpty();
            continue;
        }
        if (gap) excerpt.append(QLatin1Char(' '));
        excerpt.append(cluster);
        gap = false;
        ++count;
    }
    return excerpt;
}

struct Specimen {
    QStringList missing;
    bool fontFound = false;
#ifdef _WIN32
    QString text;
    QString renderFamily;
    QVector<QTextLayout::FormatRange> placeholders;
#else
    std::shared_ptr<std::remove_pointer_t<CTLineRef>> line;
#endif
};

static bool needsSpecimenGlyph(uint cp) {
    const auto category = QChar::category(cp);
    return !QChar::isSpace(cp) && category != QChar::Other_Format && category != QChar::Other_Control &&
           !(cp >= 0xFE00 && cp <= 0xFE0F) && !(cp >= 0xE0100 && cp <= 0xE01EF);
}

struct SpecimenCluster {
    QString text;
    bool missing = false;
};

template <typename Supports>
static QVector<SpecimenCluster> specimenClusters(const QString &source, Supports supports) {
    QVector<SpecimenCluster> clusters;
    QTextBoundaryFinder boundaries(QTextBoundaryFinder::Grapheme, source);
    for (int from = 0, to = nextSpecimenBoundary(boundaries, source); to > from; from = to, to = nextSpecimenBoundary(boundaries, source)) {
        const QString cluster = source.mid(from, to - from);
        const auto codepoints = cluster.toUcs4();
        const bool missing = std::any_of(codepoints.begin(), codepoints.end(), [&](uint cp) {
            return needsSpecimenGlyph(cp) && !supports(cp);
        });
        clusters.append({cluster, missing});
    }
    return clusters;
}

static QStringList missingSpecimenClusters(const QVector<SpecimenCluster> &clusters) {
    QStringList missing;
    QSet<QString> seen;
    for (const auto &cluster : clusters) {
        if (cluster.missing && !seen.contains(cluster.text)) {
            seen.insert(cluster.text);
            missing.append(cluster.text);
        }
    }
    return missing;
}

#ifdef _WIN32
static Specimen buildSpecimen(const QString &source, const QFont &face, const QString &rawName,
                              const QString &displayName, const QFont &ui) {
    const auto built = buildWindowsSpecimen(source, rawName, face.family(), displayName, ui);
    Specimen specimen;
    specimen.fontFound = built.fontFound;
    specimen.missing = built.missing;
    specimen.text = built.text;
    specimen.placeholders = built.placeholders;
    specimen.renderFamily = built.renderFamily;
    return specimen;
}
#else
#include "specimen_macos.hpp"
#endif

struct DisplayRow {
    bool isHeader = false;
    QString headerTitle;
    QString headerGroupId;  // Non-empty for collapsible/context-menu section headers
    bool isCollapsed = false;
    int entryIndex = -1;    // Index into allEntries_
    int comboIndex = -1;
    QString name;           // Localized display name (also favorite/recent key)
    QString renderFamily;   // Family name used for QFont preview
    QString rawName;        // Original name from the host font control
    int matchStart = -1;
    int matchLen = 0;
    bool isFavorite = false;
    bool isRecent = false;
};

class FontSearchPopup;

class FontListCanvas final : public QWidget {
public:
    static constexpr int kRowHeight = 30;
    static constexpr int kHeaderHeight = 24;
    static constexpr int kStarWidth = 28;
    static constexpr int kScrollbarWidth = 8;

    explicit FontListCanvas(FontSearchPopup *owner)
        : QWidget(reinterpret_cast<QWidget *>(owner)), owner_(owner) {
        setObjectName(QLatin1String("ResolveFontSearchList"));
        setMouseTracking(true);
        setFocusPolicy(Qt::NoFocus);
    }

    void setSpecimen(const QString &text, bool visible) {
        const int current = highlightedItem() ? highlightedItem()->comboIndex : currentComboIndex_;
        if (text != specimenText_ || !visible) specimenCache_.clear();
        if (!visible) setToolTip(QString());
        specimenText_ = text;
        showSpecimen_ = visible;
        recomputeLayout();
        clampScroll();
        highlightComboIndex(current);
        update();
    }

    QString missingDescription(const DisplayRow &row);
#ifndef _WIN32
    void refreshSpecimenFaces() {
        specimenCache_.clear();
        update();
    }
#endif

    void setRows(std::vector<DisplayRow> rows, int currentComboIdx, bool keepScroll = false) {
        rows_ = std::move(rows);
        currentComboIndex_ = currentComboIdx;
        recomputeLayout();
        if (!keepScroll) {
            scrollY_ = 0;
        }
        clampScroll();

        // Pick initial highlighted row
        highlightedRow_ = -1;
        if (!keepScroll) {
            for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
                if (!rows_[i].isHeader) {
                    highlightedRow_ = i;
                    break;
                }
            }
        }
        update();
    }

    void setCurrentComboIndex(int idx) {
        currentComboIndex_ = idx;
        update();
    }

    void highlightComboIndex(int comboIdx) {
        for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
            if (!rows_[i].isHeader && rows_[i].comboIndex == comboIdx) {
                highlightedRow_ = i;
                ensureRowVisible(i);
                update();
                return;
            }
        }
    }

    int highlightedRow() const { return highlightedRow_; }

    const DisplayRow *highlightedItem() const {
        if (highlightedRow_ < 0 || highlightedRow_ >= static_cast<int>(rows_.size())) return nullptr;
        if (rows_[highlightedRow_].isHeader) return nullptr;
        return &rows_[highlightedRow_];
    }

    bool moveHighlight(int delta);
    void ensureRowVisible(int row);

protected:
    void paintEvent(QPaintEvent *) override;
    void wheelEvent(QWheelEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override { setToolTip(QString()); QWidget::leaveEvent(event); }
    void resizeEvent(QResizeEvent *) override { clampScroll(); }

private:
    void recomputeLayout() {
        rowTops_.resize(rows_.size());
        int y = 0;
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            rowTops_[i] = y;
            y += rowHeight(static_cast<int>(i));
        }
        totalHeight_ = y;
    }

    int rowHeight(int i) const {
        return rows_[i].isHeader ? kHeaderHeight : showSpecimen_ ? 53 : kRowHeight;
    }

    const Specimen &specimenFor(const DisplayRow &row);
#ifdef _WIN32
    QFont specimenFont(const DisplayRow &row, const QString &resolvedFamily = {}) const;
#endif
    void paintSpecimen(QPainter &p, const DisplayRow &row, const QRect &area, bool highlighted);

    void clampScroll() {
        const int maxScroll = std::max(0, totalHeight_ - height());
        if (scrollY_ < 0) scrollY_ = 0;
        if (scrollY_ > maxScroll) scrollY_ = maxScroll;
    }

    int rowAtY(int viewY) const {
        const int docY = viewY + scrollY_;
        if (docY < 0 || docY >= totalHeight_ || rows_.empty()) return -1;
        auto it = std::upper_bound(rowTops_.begin(), rowTops_.end(), docY);
        if (it == rowTops_.begin()) return -1;
        return static_cast<int>(std::distance(rowTops_.begin(), it) - 1);
    }

    QRect scrollbarThumbRect() const {
        if (totalHeight_ <= height() || height() <= 8) return QRect();
        const int trackH = height() - 8;
        const int thumbH = std::max(24, static_cast<int>(static_cast<double>(height()) / totalHeight_ * trackH));
        const int maxScroll = std::max(1, totalHeight_ - height());
        const int thumbY = 4 + static_cast<int>(static_cast<double>(scrollY_) / maxScroll * (trackH - thumbH));
        return QRect(width() - kScrollbarWidth - 3, thumbY, kScrollbarWidth, thumbH);
    }

    FontSearchPopup *owner_ = nullptr;
    std::vector<DisplayRow> rows_;
    std::vector<int> rowTops_;
    int totalHeight_ = 0;
    int scrollY_ = 0;
    int highlightedRow_ = -1;
    int hoveredStarRow_ = -1;
    int currentComboIndex_ = -1;
    QString specimenText_;
    bool showSpecimen_ = false;
    QHash<int, Specimen> specimenCache_;
    bool draggingThumb_ = false;
    int dragStartY_ = 0;
    int dragStartScrollY_ = 0;
};

// ---------------------------------------------------------------------------
// Searchable Font Popup Window
// ---------------------------------------------------------------------------

// Footer signature from a close crop of the supplied artwork.
class DirtyFishMark final : public QWidget {
public:
    static constexpr int kSize = 18;

    explicit DirtyFishMark(QWidget *parent) : QWidget(parent) {
        setObjectName(QLatin1String("ResolveFontPickerDirtyFishMark"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
    }

protected:
    void paintEvent(QPaintEvent *) override {
        static const QImage avatar = QImage::fromData(QByteArray::fromBase64(kDirtyFishAvatarPng), "PNG");
        if (avatar.isNull()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const QRectF frame = QRectF(rect()).adjusted(.5, .5, -.5, -.5);
        QPainterPath silhouette;
        silhouette.addRoundedRect(frame, 4.0, 4.0);
        p.save();
        p.setClipPath(silhouette);
        p.setOpacity(.82);
        p.drawImage(frame, avatar, QRectF(avatar.rect()));
        p.restore();
        p.setPen(QPen(QColor(0xA0, 0xC3, 0xC4, 0x66), 1));
        p.setBrush(Qt::NoBrush);
        p.drawPath(silhouette);
    }
};

struct AccentPreset {
    const char *zh;
    const char *en;
    const char *hex;
};

static constexpr AccentPreset kAccentPresets[] = {
    {"达芬奇红（默认）", "Resolve Red (Default)", "#E05A47"},
    {"海盐蓝",           "Ocean Blue",            "#4A90E2"},
    {"翡翠绿",           "Emerald Green",         "#3EB489"},
    {"琥珀金",           "Amber Gold",            "#E5A93B"},
    {"极光紫",           "Aurora Purple",         "#9B72F2"},
    {"极简银白",         "Minimal Silver",        "#D0D4DC"},
};

static QColor currentAccentColor() {
    const QColor c(g_config.accentColor);
    return c.isValid() ? c : QColor(0xE0, 0x5A, 0x47);
}

static QColor accentForegroundColor(const QColor &bg) {
    const double luma = 0.299 * bg.redF() + 0.587 * bg.greenF() + 0.114 * bg.blueF();
    return luma > 0.62 ? QColor(0x16, 0x16, 0x1A) : QColor(0xFF, 0xFF, 0xFF);
}

static QColor accentSubtleSurface(const QColor &accent) {
    const QColor base(0x2B, 0x2B, 0x32);
    return QColor(
        static_cast<int>(base.red()   * 0.78 + accent.red()   * 0.22),
        static_cast<int>(base.green() * 0.78 + accent.green() * 0.22),
        static_cast<int>(base.blue()  * 0.78 + accent.blue()  * 0.22)
    );
}

class SpecimenToggle final : public QAbstractButton {
public:
    explicit SpecimenToggle(QWidget *parent) : QAbstractButton(parent) {
        setObjectName(QLatin1String("ResolveFontSpecimenToggle"));
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor accent = currentAccentColor();
        painter.setPen(hasFocus() ? accent : QColor(0x4C, 0x4C, 0x57));
        painter.setBrush(isChecked() ? accentSubtleSurface(accent) : QColor(0x2B, 0x2B, 0x32));
        painter.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 4, 4);
        painter.setPen(QColor(0xED, 0xED, 0xF2));
        painter.drawText(rect(), Qt::AlignCenter, text());
    }
};

class ClearSearchButton final : public QWidget {
public:
    explicit ClearSearchButton(QWidget *parent, QLineEdit *edit)
        : QWidget(parent), edit_(edit) {
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
        setFocusPolicy(Qt::NoFocus);
        hide();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF r(2.0, 2.0, width() - 4.0, height() - 4.0);
        p.setPen(Qt::NoPen);
        p.setBrush(hovered_ ? QColor(0x5A, 0x5A, 0x68) : QColor(0x3A, 0x3A, 0x45));
        p.drawEllipse(r);

        QPen pen(hovered_ ? QColor(0xFF, 0xFF, 0xFF) : QColor(0xC8, 0xC8, 0xD2), 1.4,
                 Qt::SolidLine, Qt::RoundCap);
        p.setPen(pen);
        const qreal cx = width() * 0.5;
        const qreal cy = height() * 0.5;
        const qreal d = 3.2;
        p.drawLine(QPointF(cx - d, cy - d), QPointF(cx + d, cy + d));
        p.drawLine(QPointF(cx + d, cy - d), QPointF(cx - d, cy + d));
    }

    void enterEvent(QEvent *) override {
        hovered_ = true;
        update();
    }

    void leaveEvent(QEvent *) override {
        hovered_ = false;
        update();
    }

    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton && edit_) {
            edit_->clear();
            edit_->setFocus(Qt::OtherFocusReason);
            event->accept();
        }
    }

private:
    QPointer<QLineEdit> edit_;
    bool hovered_ = false;
};

class CategoryTabBar final : public QWidget {
public:
    struct TabItem {
        QString id;        // built-in id, "custom:<name>", or "__add__"
        QString label;
        bool isAdd = false;
        bool isCustom = false;
        QRect rect;
    };

    explicit CategoryTabBar(FontSearchPopup *owner)
        : QWidget(reinterpret_cast<QWidget *>(owner)), owner_(owner) {
        setMouseTracking(true);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
    }

    void setTabs(std::vector<TabItem> tabs, const QString &activeId) {
        tabs_ = std::move(tabs);
        activeId_ = activeId;
        recomputeLayout();
        ensureActiveVisible();
        update();
    }

    void setActiveId(const QString &activeId) {
        activeId_ = activeId;
        ensureActiveVisible();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override;
    void wheelEvent(QWheelEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *) override {
        if (hoveredIdx_ != -1) {
            hoveredIdx_ = -1;
            update();
        }
    }
    void resizeEvent(QResizeEvent *) override { clampScroll(); }

private:
    void recomputeLayout() {
        QFont f = font();
        f.setPointSize(11);
        const QFontMetrics fm(f);
        int x = 8;
        const int h = 22;
        const int y = 3;
        for (auto &t : tabs_) {
            const int tw = fm.horizontalAdvance(t.label);
            const int w = tw + 16;
            t.rect = QRect(x, y, w, h);
            x += w + 5;
        }
        contentWidth_ = x + 4;
        clampScroll();
    }

    void clampScroll() {
        const int maxScroll = std::max(0, contentWidth_ - width());
        if (scrollX_ < 0) scrollX_ = 0;
        if (scrollX_ > maxScroll) scrollX_ = maxScroll;
    }

    void ensureActiveVisible() {
        for (const auto &t : tabs_) {
            if (t.id == activeId_) {
                if (t.rect.left() - 6 < scrollX_) {
                    scrollX_ = std::max(0, t.rect.left() - 6);
                } else if (t.rect.right() + 6 > scrollX_ + width()) {
                    scrollX_ = t.rect.right() + 6 - width();
                }
                clampScroll();
                break;
            }
        }
    }

    int hitTest(const QPoint &pt) const {
        const int docX = pt.x() + scrollX_;
        for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
            if (tabs_[i].rect.contains(docX, pt.y())) return i;
        }
        return -1;
    }

    FontSearchPopup *owner_ = nullptr;
    std::vector<TabItem> tabs_;
    QString activeId_ = QLatin1String(kCatAll);
    int scrollX_ = 0;
    int contentWidth_ = 0;
    int hoveredIdx_ = -1;
};

// Keep the group checklist open while the user changes several memberships.
class CustomGroupMenu final : public QMenu {
public:
    using QMenu::QMenu;

protected:
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton && toggle(actionAt(event->pos()))) {
            event->accept();
            return;
        }
        QMenu::mouseReleaseEvent(event);
    }

    void keyPressEvent(QKeyEvent *event) override {
        const int key = event->key();
        if ((key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Space) && toggle(activeAction())) {
            event->accept();
            return;
        }
        QMenu::keyPressEvent(event);
    }

private:
    static bool toggle(QAction *action) {
        if (!action || !action->isCheckable() || !action->isEnabled()) return false;
        action->toggle();
        return true;
    }
};

class FontSearchPopup final : public QFrame {
public:
    static Qt::WindowFlags popupWindowFlags() {
#ifdef _WIN32
        // On Windows, Qt::Popup creates a non-activating WS_POPUP window so
        // TSF/IMM32 Chinese IMEs never attach to searchEdit_. Use an activatable
        // frameless tool window and auto-dismiss on ActivationChange instead.
        return Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint;
#else
        return Qt::Popup | Qt::FramelessWindowHint;
#endif
    }

    explicit FontSearchPopup() : QFrame(nullptr, popupWindowFlags()) {
        setObjectName(QLatin1String("ResolveFontSearchPopup"));
        setAttribute(Qt::WA_StyledBackground, true);
        setStyleSheet(QLatin1String(
            "QFrame#ResolveFontSearchPopup {"
            "  background-color: #232328;"
            "  border: 1px solid #44444E;"
            "  border-radius: 6px;"
            "}"
        ));

        searchEdit_ = new QLineEdit(this);
        searchEdit_->setObjectName(QLatin1String("ResolveFontSearchEdit"));
        searchEdit_->setAttribute(Qt::WA_InputMethodEnabled, true);
        searchEdit_->setClearButtonEnabled(false);
        applyThemeStyles();
        searchEdit_->installEventFilter(this);

        clearBtn_ = new ClearSearchButton(this, searchEdit_);
        specimenToggle_ = new SpecimenToggle(this);
        specimenToggle_->installEventFilter(this);

        countLabel_ = new QLabel(this);
        countLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        countLabel_->setStyleSheet(QLatin1String(
            "QLabel { color: #AEAEBB; font-size: 11px; background: transparent; }"
        ));
        countLabel_->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        categoryBar_ = new CategoryTabBar(this);
        canvas_ = new FontListCanvas(this);

        hintLabel_ = new QLabel(this);
        hintLabel_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        hintLabel_->setStyleSheet(QLatin1String(
            "QLabel { color: #AEAEBB; font-size: 11px; background-color: #1D1D22;"
            "  border-top: 1px solid #32323A; border-bottom-left-radius: 5px;"
            "  border-bottom-right-radius: 5px; padding-left: 10px; padding-right: 34px; }"
        ));
        dirtyFishMark_ = new DirtyFishMark(hintLabel_);

        previewTimer_ = new QTimer(this);
        previewTimer_->setSingleShot(true);
        previewTimer_->setInterval(80);
        QObject::connect(previewTimer_, &QTimer::timeout, this, [this]() {
            const int index = std::exchange(pendingPreviewIndex_, -1);
            if (!isVisible() || !targetCombo_ || confirmed_ || !g_config.livePreview ||
                index < 0 || index >= targetCombo_->count()) return;
            const DisplayRow *row = canvas_->highlightedItem();
            if (!row || row->comboIndex != index || targetCombo_->itemText(index) != allEntries_[row->entryIndex].rawName ||
                targetCombo_->currentIndex() == index) return;
            didPreview_ = true;
            applyComboIndex(targetCombo_, index);
            if (targetCombo_ && isVisible()) canvas_->setCurrentComboIndex(targetCombo_->currentIndex());
        });

        QObject::connect(searchEdit_, &QLineEdit::textChanged, this, [this](const QString &text) {
            rebuildFilteredRows(text, false);
        });
        QObject::connect(specimenToggle_, &QAbstractButton::toggled, this, [this](bool on) {
            restoreOriginalFont();
            if (targetCombo_) canvas_->setCurrentComboIndex(targetCombo_->currentIndex());
            if (g_config.specimenMode != on) {
                g_config.specimenMode = on;
                saveConfig();
            }
            readCurrentSpecimen(on);
            updateSpecimenMode();
            updateSearchAccessibility();
            searchEdit_->setFocus(Qt::OtherFocusReason);
        });
    }

    void applyThemeStyles() {
        const QColor accent = currentAccentColor();
        const QString hex = accent.name(QColor::HexRgb);
        const QString selText = accentForegroundColor(accent).name(QColor::HexRgb);
        if (searchEdit_) {
            const int targetH = searchBarHeight();
            searchEdit_->setMinimumHeight(targetH);
            searchEdit_->setMaximumHeight(targetH);
            searchEdit_->setStyleSheet(QStringLiteral(
                "QLineEdit#ResolveFontSearchEdit {"
                "  background-color: #18181C;"
                "  color: #EAEAEF;"
                "  border: 1px solid #3C3C46;"
                "  border-radius: 5px;"
                "  padding: 0px 84px 0px 10px;"
                "  margin: 0px;"
                "  min-height: %3px;"
                "  max-height: %3px;"
                "  font-size: 13px;"
                "  selection-background-color: %1;"
                "  selection-color: %2;"
                "}"
                "QLineEdit#ResolveFontSearchEdit:focus {"
                "  border: 1px solid %1;"
                "}"
            ).arg(hex, selText).arg(targetH - 2));
        }
        if (specimenToggle_) specimenToggle_->update();
        if (categoryBar_) categoryBar_->update();
        if (canvas_) canvas_->update();
        update();
    }

    void onSetAccentColor(const QString &hex) {
        const QColor c(hex);
        if (!c.isValid()) return;
        g_config.accentColor = c.name(QColor::HexRgb).toUpper();
        saveConfig();
        applyThemeStyles();
        if (isVisible() && searchEdit_) searchEdit_->setFocus(Qt::OtherFocusReason);
    }

    void onPickCustomAccentColor() {
        QPointer<QComboBox> savedCombo = targetCombo_;
        const QString savedQuery = searchEdit_ ? searchEdit_->text() : QString();
        restoreOriginalFont();
        confirmed_ = true;
        close();
        QTimer::singleShot(30, [this, savedCombo, savedQuery]() {
            const QColor picked = QColorDialog::getColor(
                currentAccentColor(),
                QApplication::activeWindow(),
                trUi("选择主题强调色", "Choose Accent Color"));
            if (picked.isValid()) {
                g_config.accentColor = picked.name(QColor::HexRgb).toUpper();
                saveConfig();
                applyThemeStyles();
            }
            if (savedCombo) openForCombo(savedCombo, savedQuery);
        });
    }

    void openForCombo(QComboBox *combo, const QString &initialText = QString()) {
        QPointer<QComboBox> nextCombo(combo);
        if (isVisible()) close();
        combo = nextCombo.data();
        if (!combo) return;
        applyThemeStyles();
        targetCombo_ = combo;
        originalIndex_ = combo->currentIndex();
        originalName_ = originalIndex_ >= 0 ? combo->itemText(originalIndex_) : QString();
        const bool blocked = specimenToggle_->blockSignals(true);
        specimenToggle_->setChecked(g_config.specimenMode);
        specimenToggle_->blockSignals(blocked);
        readCurrentSpecimen(g_config.specimenMode);
        confirmed_ = false;
        didPreview_ = false;
        pendingPreviewIndex_ = -1;

        searchEdit_->setAccessibleName(trUi("搜索字体", "Search fonts"));
        searchEdit_->setPlaceholderText(trUi("搜字体名、拼音、分组…", "Search fonts, pinyin, groups…"));
        canvas_->setRows({}, originalIndex_);
        updateSpecimenMode();

        allEntries_.clear();
        const int n = combo->count();
        allEntries_.reserve(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            allEntries_.push_back(buildFontEntry(i, combo->itemText(i)));
        }

        // Reset active category if it no longer exists (e.g. deleted custom group)
        if (isCustomCategoryId(activeCategory_) &&
            !g_config.customGroups.contains(customGroupNameFromId(activeCategory_))) {
            activeCategory_ = QLatin1String(kCatAll);
        }
        rebuildCategoryTabs();

        // Size & position near target combo
        const int popupW = std::max(combo->width() + 72, 360);
        const int popupH = g_config.showCategoryBar ? 424 : 396;
        resize(popupW, popupH);

        QPoint below = combo->mapToGlobal(QPoint(0, combo->height() + 2));
        QPoint above = combo->mapToGlobal(QPoint(0, -popupH - 2));
        QScreen *screen = QGuiApplication::screenAt(below);
        if (!screen) screen = QGuiApplication::primaryScreen();
        QPoint pos = below;
        if (screen) {
            const QRect avail = screen->availableGeometry();
            if (below.y() + popupH > avail.bottom() && above.y() >= avail.top()) {
                pos = above;
            }
            if (pos.x() + popupW > avail.right()) {
                pos.setX(std::max(avail.left(), avail.right() - popupW));
            }
            if (pos.x() < avail.left()) {
                pos.setX(avail.left());
            }
        }
        move(pos);

        searchEdit_->blockSignals(true);
        searchEdit_->setText(initialText);
        searchEdit_->blockSignals(false);
        rebuildFilteredRows(initialText, false);
        if (initialText.isEmpty() && originalIndex_ >= 0) {
            canvas_->highlightComboIndex(originalIndex_);
            updateSearchAccessibility();
        }

        show();
#ifdef _WIN32
        raise();
        activateWindow();
        searchEdit_->setFocus(Qt::OtherFocusReason);
#else
        searchEdit_->setFocus(Qt::PopupFocusReason);
#endif
        searchEdit_->deselect();
        searchEdit_->setCursorPosition(searchEdit_->text().size());
#ifndef _WIN32
        const auto generation = ++openGeneration_;
        if (!g_localeMapsReady.load(std::memory_order_acquire)) refreshWhenFontIndexReady(generation, 12);
#endif
    }

    void onRowHighlighted(int comboIndex) {
        updateSearchAccessibility();
        if (!g_config.livePreview || !targetCombo_ || comboIndex < 0) return;
        pendingPreviewIndex_ = comboIndex;
        previewTimer_->start();
    }

    void onRowSelected(int comboIndex) {
        cancelPendingPreview();
        if (!targetCombo_ || comboIndex < 0 || comboIndex >= targetCombo_->count() ||
            comboIndex >= static_cast<int>(allEntries_.size()) ||
            targetCombo_->itemText(comboIndex) != allEntries_[comboIndex].rawName) return;
        confirmed_ = true;
        const QString chosenKey = allEntries_[comboIndex].name;
        if (targetCombo_->currentIndex() != comboIndex) applyComboIndex(targetCombo_, comboIndex);
        recordRecentFont(chosenKey);
        close();
    }

    void onToggleFavorite(const QString &fontName) {
        toggleFavoriteFont(fontName);
        rebuildCategoryTabs();
        rebuildFilteredRows(searchEdit_->text(), true);
        searchEdit_->setFocus(Qt::OtherFocusReason);
    }

    void onCategorySelected(const QString &catId) {
        if (activeCategory_ == catId) return;
        activeCategory_ = catId;
        categoryBar_->setActiveId(activeCategory_);
        rebuildFilteredRows(searchEdit_->text(), false);
        searchEdit_->setFocus(Qt::OtherFocusReason);
    }

    void onAddCustomGroupRequested(const QString &fontKey = QString()) {
        QPointer<QComboBox> savedCombo = targetCombo_;
        const QString savedQuery = searchEdit_->text();
        close();

        QTimer::singleShot(30, this, [this, savedCombo, savedQuery, fontKey]() {
            if (!savedCombo) return;
            bool ok = false;
            const QString name = QInputDialog::getText(
                savedCombo->window(),
                trUi("新建自定义字体分组", "New Custom Font Group"),
                trUi("输入分组名称，例如封面标题或口播字幕", "Enter a group name, such as Titles or Captions"),
                QLineEdit::Normal,
                QString(),
                &ok).trimmed();
            if (ok && !name.isEmpty()) {
                addUniqueName(g_config.customGroups, name);
                if (fontKey.isEmpty()) activeCategory_ = customCategoryId(name);
                else addGroupMembership(g_config, fontKey, name);
                saveConfig();
            }
            if (savedCombo) {
                openForCombo(savedCombo, savedQuery);
            }
        });
    }

    void onCustomGroupContextMenu(const QString &catId, const QPoint &globalPos) {
        if (!isCustomCategoryId(catId)) return;
        const QString groupName = customGroupNameFromId(catId);
        restoreOriginalFont();
        QMenu menu(this);
        QAction *actRename = menu.addAction(trUi("重命名分组…", "Rename Group..."));
        QAction *actDelete = menu.addAction(trUi("删除分组", "Delete Group"));
        const ScopedMenuGuard menuGuard(activeMenuDepth_);
        QAction *chosen = menu.exec(globalPos);
        if (!chosen) return;

        if (chosen == actDelete) {
            replaceGroupName(g_config, groupName);
            if (activeCategory_ == catId) {
                activeCategory_ = QLatin1String(kCatAll);
            }
            saveConfig();
            refreshEntryCategories();
            rebuildCategoryTabs();
            rebuildFilteredRows(searchEdit_->text(), false);
            searchEdit_->setFocus(Qt::OtherFocusReason);
            return;
        }

        if (chosen == actRename) {
            QPointer<QComboBox> savedCombo = targetCombo_;
            const QString savedQuery = searchEdit_ ? searchEdit_->text() : QString();
            close();
            QTimer::singleShot(30, this, [this, savedCombo, savedQuery, groupName, catId]() {
                if (!savedCombo) return;
                bool ok = false;
                const QString newName = QInputDialog::getText(
                    savedCombo->window(),
                    trUi("重命名分组", "Rename Group"),
                    trUi("新的分组名称：", "New group name:"),
                    QLineEdit::Normal,
                    groupName,
                    &ok).trimmed();
                if (ok && !newName.isEmpty() && newName != groupName) {
                    replaceGroupName(g_config, groupName, newName);
                    if (activeCategory_ == catId) activeCategory_ = customCategoryId(newName);
                    saveConfig();
                }
                if (savedCombo) {
                    openForCombo(savedCombo, savedQuery);
                }
            });
        }
    }

    void onToggleGroupCollapsed(const QString &groupId) {
        if (groupId.isEmpty()) return;
        if (g_config.collapsedGroups.contains(groupId)) {
            g_config.collapsedGroups.removeAll(groupId);
        } else {
            g_config.collapsedGroups.append(groupId);
        }
        saveConfig();
        rebuildFilteredRows(searchEdit_->text(), true);
        searchEdit_->setFocus(Qt::OtherFocusReason);
    }

    void onSetSortMode(const QString &mode) {
        if (g_config.sortMode == mode) return;
        g_config.sortMode = mode;
        saveConfig();
        rebuildFilteredRows(searchEdit_->text(), false);
        searchEdit_->setFocus(Qt::OtherFocusReason);
    }

    void onRowContextMenu(int entryIndex, const QPoint &globalPos) {
        if (entryIndex < 0 || entryIndex >= static_cast<int>(allEntries_.size())) return;
        // Menus run an event loop, so the host font index can refresh while open.
        const FontEntry e = allEntries_[static_cast<std::size_t>(entryIndex)];
        const QString fontKey = e.name;
        restoreOriginalFont();

        bool groupsChanged = false;
        QMenu menu(this);
        const bool isFav = g_config.favorites.contains(fontKey) || g_config.favorites.contains(e.rawName);
        QAction *actFav = menu.addAction(isFav
            ? trUi("取消收藏 ★", "Remove from Favorites")
            : trUi("加入收藏 ★", "Add to Favorites"));
        menu.addSeparator();

        auto *groupMenu = new CustomGroupMenu(trUi("加入自定义组", "Add to Custom Groups"), &menu);
        menu.addMenu(groupMenu);
        QAction *actNewGroup = groupMenu->addAction(trUi("新建分组…", "New Group..."));
        if (!g_config.customGroups.isEmpty()) groupMenu->addSeparator();
        for (const auto &group : g_config.customGroups) {
            QString label = group;
            label.replace(QLatin1String("&"), QLatin1String("&&"));
            QAction *action = groupMenu->addAction(label);
            action->setCheckable(true);
            action->setChecked(e.groups.contains(group));
            QObject::connect(action, &QAction::toggled, groupMenu, [this, &e, group, &groupsChanged](bool included) {
                setFontGroupMembership(e, group, included);
                saveConfig();
                groupsChanged = true;
            });
        }

        QMenu *catMenu = menu.addMenu(trUi("归类到风格分类", "Assign to Style Category"));
        const QStringList builtIns = {
            QLatin1String(kCatHeiti), QLatin1String(kCatSongti), QLatin1String(kCatKaiti),
            QLatin1String(kCatShufa), QLatin1String(kCatShouxie), QLatin1String(kCatYishu),
            QLatin1String(kCatOtherZh), QLatin1String(kCatEnglish)
        };
        for (const QString &cid : builtIns) {
            QAction *a = catMenu->addAction(builtInCategoryLabel(cid));
            a->setCheckable(true);
            a->setChecked(e.category == cid);
            a->setData(cid);
        }

        const bool hasOverride = g_config.categoryOverrides.contains(fontKey) ||
                                 g_config.categoryOverrides.contains(e.rawName);
        QAction *actReset = nullptr;
        if (hasOverride) {
            menu.addSeparator();
            actReset = menu.addAction(
                trUi("恢复自动识别（%1）", "Reset to Auto (%1)").arg(builtInCategoryLabel(e.autoCategory)));
        }

        menu.addSeparator();
        QMenu *sortMenu = menu.addMenu(trUi("列表排列方式", "List Layout Mode"));
        QAction *actSortStyle = sortMenu->addAction(trUi("按风格分组排列（黑体/宋体/楷体/书法…）", "Group by Font Style"));
        actSortStyle->setCheckable(true);
        actSortStyle->setChecked(g_config.sortMode == QLatin1String("style"));
        QAction *actSortLang = sortMenu->addAction(trUi("中英分组排列", "Group by Chinese / English"));
        actSortLang->setCheckable(true);
        actSortLang->setChecked(g_config.sortMode == QLatin1String("language"));
        QAction *actSortName = sortMenu->addAction(trUi("按名称顺序排列（A-Z）", "Alphabetical (A-Z)"));
        actSortName->setCheckable(true);
        actSortName->setChecked(g_config.sortMode == QLatin1String("name"));

        QMenu *themeMenu = menu.addMenu(trUi("主题强调色", "Accent Color"));
        const QString curAccent = currentAccentColor().name(QColor::HexRgb).toUpper();
        for (const auto &preset : kAccentPresets) {
            QAction *a = themeMenu->addAction(trUi(preset.zh, preset.en));
            a->setCheckable(true);
            a->setChecked(curAccent == QLatin1String(preset.hex));
            a->setData(QLatin1String("accent:") + QLatin1String(preset.hex));
        }
        themeMenu->addSeparator();
        QAction *actCustomAccent = themeMenu->addAction(trUi("自定义颜色…", "Custom Color..."));

        const ScopedMenuGuard menuGuard(activeMenuDepth_);
        QAction *chosen = menu.exec(globalPos);
        if (groupsChanged && isVisible()) {
            refreshEntryCategories();
            rebuildCategoryTabs();
            rebuildFilteredRows(searchEdit_->text(), false);
            canvas_->highlightComboIndex(e.comboIndex);
            updateSearchAccessibility();
        }
        if (!chosen) {
            if (isVisible()) searchEdit_->setFocus(Qt::OtherFocusReason);
            return;
        }
        if (chosen == actCustomAccent) { onPickCustomAccentColor(); return; }
        const QString chosenData = chosen->data().toString();
        if (chosenData.startsWith(QLatin1String("accent:"))) {
            onSetAccentColor(chosenData.mid(7));
            return;
        }
        if (chosen == actSortStyle) { onSetSortMode(QLatin1String("style")); return; }
        if (chosen == actSortLang)  { onSetSortMode(QLatin1String("language")); return; }
        if (chosen == actSortName)  { onSetSortMode(QLatin1String("name")); return; }
        if (chosen == actFav) {
            onToggleFavorite(fontKey);
            return;
        }
        if (chosen == actNewGroup) {
            onAddCustomGroupRequested(e.groupFontKey);
            return;
        }
        if (actReset && chosen == actReset) {
            g_config.categoryOverrides.remove(fontKey);
            g_config.categoryOverrides.remove(e.rawName);
            saveConfig();
            refreshEntryCategories();
            rebuildCategoryTabs();
            rebuildFilteredRows(searchEdit_->text(), true);
            searchEdit_->setFocus(Qt::OtherFocusReason);
            return;
        }
        const QString targetCat = chosen->data().toString();
        if (!targetCat.isEmpty()) {
            g_config.categoryOverrides.remove(e.rawName);
            g_config.categoryOverrides.insert(fontKey, targetCat);
            saveConfig();
            refreshEntryCategories();
            rebuildCategoryTabs();
            rebuildFilteredRows(searchEdit_->text(), true);
            searchEdit_->setFocus(Qt::OtherFocusReason);
        }
    }

    QComboBox *currentTargetCombo() const { return targetCombo_.data(); }

protected:
    int searchBarHeight() const {
        const int fontH = searchEdit_ ? searchEdit_->fontMetrics().height() : 16;
        return std::max(36, fontH + 14);
    }

    void resizeEvent(QResizeEvent *) override {
        const int pad = 8;
        const int topH = searchBarHeight();
        const int catH = g_config.showCategoryBar ? 28 : 0;
        const int hintH = 24;
        const int toggleW = specimenToggleWidth();
        searchEdit_->setMinimumHeight(topH);
        searchEdit_->setMaximumHeight(topH);
        searchEdit_->setGeometry(pad, pad, width() - pad * 3 - toggleW, topH);
        specimenToggle_->setGeometry(width() - pad - toggleW, pad, toggleW, topH);
        updateSearchDecorations();
        if (categoryBar_) {
            categoryBar_->setVisible(g_config.showCategoryBar);
            if (g_config.showCategoryBar) {
                categoryBar_->setGeometry(1, pad + topH + 5, width() - 2, catH);
            }
        }
        const int listTop = pad + topH + (g_config.showCategoryBar ? (catH + 6) : 6);
        const int listH = std::max(40, height() - listTop - hintH - 1);
        canvas_->setGeometry(1, listTop, width() - 2, listH);
        hintLabel_->setGeometry(1, height() - hintH - 1, width() - 2, hintH);
        dirtyFishMark_->setGeometry(hintLabel_->width() - DirtyFishMark::kSize - 9,
                                   (hintH - DirtyFishMark::kSize) / 2,
                                   DirtyFishMark::kSize, DirtyFishMark::kSize);
    }

    void closeEvent(QCloseEvent *event) override {
        if (!confirmed_) restoreOriginalFont();
        else cancelPendingPreview();
        QFrame::closeEvent(event);
    }

    void hideEvent(QHideEvent *event) override {
        if (!confirmed_) restoreOriginalFont();
        else cancelPendingPreview();
        QFrame::hideEvent(event);
    }

#ifdef _WIN32
    void changeEvent(QEvent *event) override {
        QFrame::changeEvent(event);
        if (event->type() == QEvent::ActivationChange && !isActiveWindow() && isVisible() &&
            activeMenuDepth_ == 0 && !QApplication::activePopupWidget()) {
            // Defer one tick so transient focus shifts (child widgets / native IME)
            // do not prematurely close the popup.
            QTimer::singleShot(0, this, [this]() {
                if (isVisible() && !isActiveWindow() && activeMenuDepth_ == 0 &&
                    !QApplication::activePopupWidget()) {
                    close();
                }
            });
        }
    }
#endif

    bool eventFilter(QObject *obj, QEvent *event) override {
        if ((obj == searchEdit_ || obj == specimenToggle_) && isVisible() &&
            (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Tab && key->modifiers() == Qt::NoModifier) {
                // Consume Tab here so the search keeps focus while the list switches modes.
                if (event->type() == QEvent::KeyPress && !key->isAutoRepeat()) specimenToggle_->toggle();
                event->accept();
                return true;
            }
        }
        if (obj == searchEdit_ && event->type() == QEvent::KeyPress) {
            auto *ke = static_cast<QKeyEvent *>(event);
            const int key = ke->key();
            if (key == Qt::Key_Down || (key == Qt::Key_N && ke->modifiers() == Qt::ControlModifier)) {
                canvas_->moveHighlight(+1);
                return true;
            }
            if (key == Qt::Key_Up || (key == Qt::Key_P && ke->modifiers() == Qt::ControlModifier)) {
                canvas_->moveHighlight(-1);
                return true;
            }
            if (key == Qt::Key_PageDown) {
                canvas_->moveHighlight(+8);
                return true;
            }
            if (key == Qt::Key_PageUp) {
                canvas_->moveHighlight(-8);
                return true;
            }
            if (key == Qt::Key_Return || key == Qt::Key_Enter) {
                if (const DisplayRow *item = canvas_->highlightedItem()) {
                    onRowSelected(item->comboIndex);
                }
                return true;
            }
            if (key == Qt::Key_Escape) {
                close();
                return true;
            }
        }
        return QFrame::eventFilter(obj, event);
    }

private:
#ifndef _WIN32
    void refreshWhenFontIndexReady(unsigned generation, int tries) {
        QTimer::singleShot(125, this, [this, generation, tries] {
            if (generation != openGeneration_ || !isVisible() || !targetCombo_) return;
            if (!g_localeMapsReady.load(std::memory_order_acquire)) {
                if (tries > 0) refreshWhenFontIndexReady(generation, tries - 1);
                return;
            }
            if (didPreview_ || pendingPreviewIndex_ >= 0) return;
            const bool specimenMode = specimenToggle_->isChecked();
            if (specimenMode) canvas_->refreshSpecimenFaces();
            const auto *item = canvas_->highlightedItem();
            const int index = item ? item->comboIndex : originalIndex_;
            if (targetCombo_->count() != static_cast<int>(allEntries_.size())) return;
            for (auto &entry : allEntries_) entry = buildFontEntry(entry.comboIndex, entry.rawName);
            rebuildCategoryTabs();
            const QString query = searchEdit_->text();
            rebuildFilteredRows(query, false);
            if ((specimenMode || query.trimmed().isEmpty()) && index >= 0) canvas_->highlightComboIndex(index);
            updateSearchAccessibility();
        });
    }
    unsigned openGeneration_ = 0;
#endif

    int specimenToggleWidth() const { return isChineseUi() ? 50 : 68; }

    void readCurrentSpecimen(bool on) {
        const auto text = on ? readInspectorText(targetCombo_.data()) : std::optional<QString>{};
        inspectorTextFound_ = text.has_value();
        inspectorSpecimen_ = text ? specimenExcerpt(*text) : QString();
    }

    void updateSpecimenMode() {
        const bool on = specimenToggle_->isChecked();
        specimenToggle_->setText(on ? trUi("字名", "Names") : trUi("试字", "Sample"));
        specimenToggle_->setAccessibleName(on ? trUi("显示字体名称", "Show font names") :
                                               trUi("用当前文字试字", "Preview current text"));
        specimenToggle_->setToolTip(specimenToggle_->accessibleName() + trUi(" · 按 Tab 切换", " · Tab to switch"));
        canvas_->setSpecimen(inspectorSpecimen_, on && !inspectorSpecimen_.isEmpty());
        hintLabel_->setText(!on ? trUi("↑↓ 浏览 · 回车选用 · Esc 取消 · ★ 收藏", "↑↓ Browse · Enter Select · Esc Cancel · ★ Favorite") :
                            inspectorSpecimen_.isEmpty() ? noSpecimenMessage() :
                            trUi("当前文字节选 · ↑↓ 浏览 · 回车选用 · Esc 取消", "Current text excerpt · ↑↓ Browse · Enter Select · Esc Cancel"));
    }
    QString noSpecimenMessage() const {
        return inspectorTextFound_ ? trUi("当前文本框没有文字", "The current text box is empty") :
                                     trUi("未读取到当前文本框", "Current text box unavailable");
    }

    void cancelPendingPreview() {
        previewTimer_->stop();
        pendingPreviewIndex_ = -1;
    }

    void restoreOriginalFont() {
        cancelPendingPreview();
        if (!std::exchange(didPreview_, false) || !targetCombo_ || originalIndex_ < 0) return;
        int index = originalIndex_;
        if (index >= targetCombo_->count() || targetCombo_->itemText(index) != originalName_) {
            for (index = 0; index < targetCombo_->count(); ++index) {
                if (targetCombo_->itemText(index) == originalName_) break;
            }
        }
        if (index < targetCombo_->count() && targetCombo_->currentIndex() != index) {
            applyComboIndex(targetCombo_, index);
        }
    }

    void updateSearchAccessibility() {
        const auto *item = canvas_->highlightedItem();
        QString text = item
            ? trUi("%1 个匹配，当前候选：%2", "%1 matches, highlighted: %2").arg(resultCount_).arg(item->name)
            : resultCount_ == 0 ? trUi("未找到匹配字体", "No matching fonts")
                                : trUi("%1 个匹配", "%1 matches").arg(resultCount_);
        if (specimenToggle_->isChecked() && inspectorSpecimen_.isEmpty()) {
            text += QString::fromUtf8(" · ") + noSpecimenMessage();
        } else if (item && specimenToggle_->isChecked()) {
            const QString coverage = canvas_->missingDescription(*item);
            if (!coverage.isEmpty()) text += QString::fromUtf8(" · ") + coverage;
        }
        if (searchEdit_->accessibleDescription() != text) {
            searchEdit_->setAccessibleDescription(text);
            QAccessibleEvent change(searchEdit_, QAccessible::DescriptionChanged);
            QAccessible::updateAccessibility(&change);
        }
    }
    void refreshEntryCategories() {
        for (auto &e : allEntries_) {
            e.category = resolveEffectiveCategory(e.name, e.rawName, e.autoCategory);
            refreshCategoryKeys(e);
            refreshGroupKeys(e);
        }
    }

    void rebuildCategoryTabs() {
        if (!categoryBar_) return;
        std::vector<CategoryTabBar::TabItem> tabs;

        auto hasCategory = [&](const QString &cid) {
            for (const auto &e : allEntries_) {
                if (e.category == cid) return true;
            }
            return false;
        };

        tabs.push_back({QLatin1String(kCatAll), builtInCategoryLabel(QLatin1String(kCatAll)), false, false, {}});
        tabs.push_back({QLatin1String(kCatFav), builtInCategoryLabel(QLatin1String(kCatFav)), false, false, {}});

        const QStringList coreCats = {
            QLatin1String(kCatHeiti), QLatin1String(kCatSongti), QLatin1String(kCatKaiti),
            QLatin1String(kCatShufa), QLatin1String(kCatShouxie), QLatin1String(kCatYishu)
        };
        for (const QString &cid : coreCats) {
            tabs.push_back({cid, builtInCategoryLabel(cid), false, false, {}});
        }
        if (hasCategory(QLatin1String(kCatOtherZh))) {
            const QString cid = QLatin1String(kCatOtherZh);
            tabs.push_back({cid, builtInCategoryLabel(cid), false, false, {}});
        }
        tabs.push_back({QLatin1String(kCatEnglish), builtInCategoryLabel(QLatin1String(kCatEnglish)), false, false, {}});

        for (const QString &gname : g_config.customGroups) {
            tabs.push_back({customCategoryId(gname), gname, false, true, {}});
        }
        tabs.push_back({QLatin1String("__add__"), trUi("+ 分组", "+ Group"), true, false, {}});

        categoryBar_->setTabs(std::move(tabs), activeCategory_);
    }

    bool matchesActiveCategory(const FontEntry &e, const QSet<QString> &favSet) const {
        if (!g_config.showCategoryBar || activeCategory_ == QLatin1String(kCatAll)) return true;
        if (activeCategory_ == QLatin1String(kCatFav)) {
            return favSet.contains(e.name) || favSet.contains(e.rawName);
        }
        if (isCustomCategoryId(activeCategory_)) return e.groups.contains(customGroupNameFromId(activeCategory_));
        return e.category == activeCategory_;
    }

    void rebuildFilteredRows(const QString &query, bool keepScroll) {
        restoreOriginalFont();
        const QString trimmed = query.trimmed();
        const SearchQuery parsed = buildQuery(trimmed);

        QSet<QString> favSet;
        for (const QString &s : g_config.favorites) favSet.insert(s);
        QSet<QString> recentSet;
        for (const QString &s : g_config.recents) recentSet.insert(s);

        std::vector<DisplayRow> rows;
        int matchedCount = 0;
        int scopeTotal = 0;
        for (const auto &e : allEntries_) {
            if (matchesActiveCategory(e, favSet)) ++scopeTotal;
        }

        auto makeItemRow = [&](std::size_t idx, int ms, int ml) {
            const auto &e = allEntries_[idx];
            DisplayRow r;
            r.isHeader = false;
            r.entryIndex = static_cast<int>(idx);
            r.comboIndex = e.comboIndex;
            r.name = e.name;
            r.renderFamily = e.renderFamily;
            r.rawName = e.rawName;
            r.matchStart = ms;
            r.matchLen = ml;
            r.isFavorite = favSet.contains(e.name) || favSet.contains(e.rawName);
            r.isRecent = recentSet.contains(e.name) || recentSet.contains(e.rawName);
            return r;
        };

        const bool isAllScope = (!g_config.showCategoryBar || activeCategory_ == QLatin1String(kCatAll));

        if (trimmed.isEmpty()) {
            if (isAllScope) {
                // All fonts: Favorites -> Recents -> Chinese Fonts -> English/Other Fonts
                std::vector<DisplayRow> favRows;
                std::vector<DisplayRow> recRows;
                std::vector<DisplayRow> zhRows;
                std::vector<DisplayRow> enRows;

                for (const QString &favName : g_config.favorites) {
                    for (std::size_t i = 0; i < allEntries_.size(); ++i) {
                        if (allEntries_[i].name == favName || allEntries_[i].rawName == favName) {
                            favRows.push_back(makeItemRow(i, -1, 0));
                            break;
                        }
                    }
                }
                for (const QString &recName : g_config.recents) {
                    if (favSet.contains(recName)) continue;
                    for (std::size_t i = 0; i < allEntries_.size(); ++i) {
                        if (allEntries_[i].name == recName || allEntries_[i].rawName == recName) {
                            if (!favSet.contains(allEntries_[i].name) && !favSet.contains(allEntries_[i].rawName)) {
                                recRows.push_back(makeItemRow(i, -1, 0));
                            }
                            break;
                        }
                    }
                }

                for (std::size_t i = 0; i < allEntries_.size(); ++i) {
                    if (allEntries_[i].isChinese) {
                        zhRows.push_back(makeItemRow(i, -1, 0));
                    } else {
                        enRows.push_back(makeItemRow(i, -1, 0));
                    }
                }

                auto makeHeader = [](const QString &title, const QString &groupId = QString(), bool collapsed = false) {
                    DisplayRow h;
                    h.isHeader = true;
                    h.headerTitle = title;
                    h.headerGroupId = groupId;
                    h.isCollapsed = collapsed;
                    return h;
                };
                auto byPinyinOrAlpha = [](const DisplayRow &a, const DisplayRow &b) {
                    return a.name.localeAwareCompare(b.name) < 0;
                };
                auto byAlphaEn = [](const DisplayRow &a, const DisplayRow &b) {
                    return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
                };

                if (!favRows.empty()) {
                    rows.push_back(makeHeader(trUi("★ 收藏字体", "★ FAVORITES")));
                    rows.insert(rows.end(), favRows.begin(), favRows.end());
                }
                if (!recRows.empty()) {
                    rows.push_back(makeHeader(trUi("最近使用", "RECENT")));
                    rows.insert(rows.end(), recRows.begin(), recRows.end());
                }

                if (g_config.sortMode == QLatin1String("style")) {
                    // Vertical style-grouped list: Custom Groups -> Heiti -> Songti -> Kaiti -> Shufa -> Shouxie -> Yishu -> Other ZH -> English
                    QStringList sectionOrder;
                    for (const QString &gname : g_config.customGroups) {
                        sectionOrder.append(customCategoryId(gname));
                    }
                    sectionOrder << QLatin1String(kCatHeiti)
                                 << QLatin1String(kCatSongti)
                                 << QLatin1String(kCatKaiti)
                                 << QLatin1String(kCatShufa)
                                 << QLatin1String(kCatShouxie)
                                 << QLatin1String(kCatYishu)
                                 << QLatin1String(kCatOtherZh)
                                 << QLatin1String(kCatEnglish);

                    QHash<QString, std::vector<DisplayRow>> buckets;
                    for (std::size_t i = 0; i < allEntries_.size(); ++i) {
                        const auto &entry = allEntries_[i];
                        const auto row = makeItemRow(i, -1, 0);
                        buckets[entry.category].push_back(row);
                        for (const auto &group : entry.groups) buckets[customCategoryId(group)].push_back(row);
                    }

                    for (const QString &secId : sectionOrder) {
                        if (!buckets.contains(secId) && !isCustomCategoryId(secId)) continue;
                        auto &secRows = buckets[secId];
                        if (secId == QLatin1String(kCatEnglish)) {
                            std::stable_sort(secRows.begin(), secRows.end(), byAlphaEn);
                        } else {
                            std::stable_sort(secRows.begin(), secRows.end(), byPinyinOrAlpha);
                        }
                        const bool collapsed = g_config.collapsedGroups.contains(secId);
                        const QString title = builtInCategoryLabel(secId) + QString::fromUtf8(" · ") +
                                              QString::number(static_cast<int>(secRows.size()));
                        rows.push_back(makeHeader(title, secId, collapsed));
                        if (!collapsed) {
                            rows.insert(rows.end(), secRows.begin(), secRows.end());
                        }
                    }
                } else if (g_config.sortMode == QLatin1String("name")) {
                    std::vector<DisplayRow> allSorted;
                    allSorted.reserve(allEntries_.size());
                    for (std::size_t i = 0; i < allEntries_.size(); ++i) {
                        allSorted.push_back(makeItemRow(i, -1, 0));
                    }
                    std::stable_sort(allSorted.begin(), allSorted.end(), byPinyinOrAlpha);
                    if (!favRows.empty() || !recRows.empty()) {
                        rows.push_back(makeHeader(trUi("全部字体", "ALL FONTS")));
                    }
                    rows.insert(rows.end(), allSorted.begin(), allSorted.end());
                } else {
                    // "language": Chinese Fonts -> English & Other Fonts
                    if (g_config.localizeFontNames) {
                        std::stable_sort(zhRows.begin(), zhRows.end(), byPinyinOrAlpha);
                        std::stable_sort(enRows.begin(), enRows.end(), byAlphaEn);
                    }
                    if (!zhRows.empty()) {
                        rows.push_back(makeHeader(trUi("中文字体", "CHINESE FONTS")));
                        rows.insert(rows.end(), zhRows.begin(), zhRows.end());
                        if (!enRows.empty()) {
                            rows.push_back(makeHeader(trUi("英文字体", "ENGLISH & OTHER FONTS")));
                            rows.insert(rows.end(), enRows.begin(), enRows.end());
                        }
                    } else {
                        if (!favRows.empty() || !recRows.empty()) {
                            rows.push_back(makeHeader(trUi("全部字体", "ALL FONTS")));
                        }
                        rows.insert(rows.end(), zhRows.begin(), zhRows.end());
                        rows.insert(rows.end(), enRows.begin(), enRows.end());
                    }
                }
                matchedCount = static_cast<int>(allEntries_.size());
            } else {
                // Specific category tab: show all fonts in this category (favorites first, then alphabetical)
                std::vector<DisplayRow> catRows;
                for (std::size_t i = 0; i < allEntries_.size(); ++i) {
                    if (matchesActiveCategory(allEntries_[i], favSet)) {
                        catRows.push_back(makeItemRow(i, -1, 0));
                    }
                }
                std::stable_sort(catRows.begin(), catRows.end(), [](const DisplayRow &a, const DisplayRow &b) {
                    if (a.isFavorite != b.isFavorite) return a.isFavorite > b.isFavorite;
                    return a.name.localeAwareCompare(b.name) < 0;
                });
                rows = std::move(catRows);
                matchedCount = static_cast<int>(rows.size());
            }
        } else {
            struct Scored {
                int score;
                std::size_t idx;
                int matchStart;
                int matchLen;
            };
            std::vector<Scored> scored;
            scored.reserve(allEntries_.size());
            for (std::size_t i = 0; i < allEntries_.size(); ++i) {
                if (!matchesActiveCategory(allEntries_[i], favSet)) continue;
                int ms = -1, ml = 0;
                int sc = matchQuery(allEntries_[i], parsed, ms, ml);
                if (sc > 0) {
                    if (favSet.contains(allEntries_[i].name) || favSet.contains(allEntries_[i].rawName)) sc += 300;
                    else if (recentSet.contains(allEntries_[i].name) || recentSet.contains(allEntries_[i].rawName)) sc += 120;
                    scored.push_back({sc, i, ms, ml});
                }
            }
            std::stable_sort(scored.begin(), scored.end(), [](const Scored &a, const Scored &b) {
                return a.score > b.score;
            });
            rows.reserve(scored.size());
            for (const auto &s : scored) {
                rows.push_back(makeItemRow(s.idx, s.matchStart, s.matchLen));
            }
            matchedCount = static_cast<int>(scored.size());
        }

        resultCount_ = matchedCount;
        countLabel_->setText(QString::number(matchedCount) + QLatin1Char('/') +
                             QString::number(scopeTotal));
        updateSearchDecorations();

        const int curIdx = targetCombo_ ? targetCombo_->currentIndex() : -1;
        canvas_->setRows(std::move(rows), curIdx, keepScroll);

        updateSearchAccessibility();
    }

    void updateSearchDecorations() {
        const QRect sr = searchEdit_ ? searchEdit_->geometry() : QRect(8, 8, 240, searchBarHeight());
        const int btnSize = 18;
        const int right = sr.right() + 1;
        const bool hasText = searchEdit_ && !searchEdit_->text().isEmpty();
        if (clearBtn_) {
            clearBtn_->setGeometry(right - btnSize - 6, sr.top() + (sr.height() - btnSize) / 2, btnSize, btnSize);
            clearBtn_->setVisible(hasText);
            if (hasText) clearBtn_->raise();
        }
        if (countLabel_) {
            const int rightMargin = hasText ? (btnSize + 12) : 8;
            countLabel_->setGeometry(right - rightMargin - 58, sr.top(), 58, sr.height());
            countLabel_->raise();
        }
    }

    QLineEdit *searchEdit_ = nullptr;
    ClearSearchButton *clearBtn_ = nullptr;
    SpecimenToggle *specimenToggle_ = nullptr;
    QLabel *countLabel_ = nullptr;
    CategoryTabBar *categoryBar_ = nullptr;
    FontListCanvas *canvas_ = nullptr;
    QLabel *hintLabel_ = nullptr;
    DirtyFishMark *dirtyFishMark_ = nullptr;
    QTimer *previewTimer_ = nullptr;

    struct ScopedMenuGuard {
        int &depth;
        explicit ScopedMenuGuard(int &d) : depth(d) { ++depth; }
        ~ScopedMenuGuard() { --depth; }
    };
    int activeMenuDepth_ = 0;

    QPointer<QComboBox> targetCombo_;
    QString activeCategory_ = QLatin1String(kCatAll);
    int originalIndex_ = -1;
    QString originalName_;
    QString inspectorSpecimen_;
    bool inspectorTextFound_ = false;
    int resultCount_ = 0;
    int pendingPreviewIndex_ = -1;
    bool confirmed_ = false;
    bool didPreview_ = false;
    std::vector<FontEntry> allEntries_;
};

// ---------------------------------------------------------------------------
// CategoryTabBar Method Implementations
// ---------------------------------------------------------------------------

void CategoryTabBar::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.fillRect(rect(), QColor(0x1E, 0x1E, 0x23));

    QFont f = font();
    f.setPointSize(11);
    p.setFont(f);

    for (int i = 0; i < static_cast<int>(tabs_.size()); ++i) {
        const auto &t = tabs_[i];
        const QRect r = t.rect.translated(-scrollX_, 0);
        if (r.right() < 0 || r.left() > width()) continue;

        const bool isActive = (!t.isAdd && t.id == activeId_);
        const bool isHover = (i == hoveredIdx_);

        if (isActive) {
            const QColor accent = currentAccentColor();
            p.setPen(Qt::NoPen);
            p.setBrush(accent);
            p.drawRoundedRect(r, 10, 10);
            p.setPen(accentForegroundColor(accent));
        } else if (t.isAdd) {
            p.setPen(QPen(isHover ? QColor(0x9A, 0x9A, 0xAA) : QColor(0x46, 0x46, 0x54), 1.0));
            p.setBrush(isHover ? QColor(0x2F, 0x2F, 0x38) : Qt::NoBrush);
            p.drawRoundedRect(r.adjusted(0, 0, -1, -1), 10, 10);
            p.setPen(isHover ? QColor(0xF0, 0xF0, 0xF6) : QColor(0x9A, 0x9A, 0xAA));
        } else {
            p.setPen(Qt::NoPen);
            p.setBrush(isHover ? QColor(0x34, 0x34, 0x40) : QColor(0x28, 0x28, 0x30));
            p.drawRoundedRect(r, 10, 10);
            p.setPen(isHover ? QColor(0xF2, 0xF2, 0xF8) : QColor(0xB8, 0xB8, 0xC6));
        }
        p.drawText(r, Qt::AlignCenter, t.label);
    }

    // Subtle bottom divider
    p.setPen(QColor(0x30, 0x30, 0x38));
    p.drawLine(0, height() - 1, width(), height() - 1);
}

void CategoryTabBar::wheelEvent(QWheelEvent *event) {
    int delta = 0;
    if (!event->pixelDelta().isNull()) {
        delta = (std::abs(event->pixelDelta().x()) >= std::abs(event->pixelDelta().y()))
            ? event->pixelDelta().x()
            : event->pixelDelta().y();
    } else {
        delta = (std::abs(event->angleDelta().x()) >= std::abs(event->angleDelta().y()))
            ? (event->angleDelta().x() / 3)
            : (event->angleDelta().y() / 3);
    }
    scrollX_ -= delta;
    clampScroll();
    update();
    event->accept();
}

void CategoryTabBar::mouseMoveEvent(QMouseEvent *event) {
    const int idx = hitTest(event->pos());
    if (idx != hoveredIdx_) {
        hoveredIdx_ = idx;
        update();
    }
}

void CategoryTabBar::mousePressEvent(QMouseEvent *event) {
    const int idx = hitTest(event->pos());
    if (idx < 0 || idx >= static_cast<int>(tabs_.size())) return;
    const auto &t = tabs_[idx];

    if (event->button() == Qt::RightButton) {
        if (t.isCustom && owner_) {
            owner_->onCustomGroupContextMenu(t.id, event->globalPos());
            event->accept();
        }
        return;
    }

    if (event->button() == Qt::LeftButton && owner_) {
        if (t.isAdd) {
            owner_->onAddCustomGroupRequested();
        } else {
            owner_->onCategorySelected(t.id);
        }
        event->accept();
    }
}

// ---------------------------------------------------------------------------
// FontListCanvas Method Implementations
// ---------------------------------------------------------------------------

bool FontListCanvas::moveHighlight(int delta) {
    if (rows_.empty()) return false;
    const int n = static_cast<int>(rows_.size());
    int cur = highlightedRow_;
    if (cur < 0 || cur >= n) {
        cur = (delta > 0) ? -1 : n;
    }
    const int step = (delta > 0) ? 1 : -1;
    int remaining = std::abs(delta);
    int lastValid = highlightedRow_;

    while (remaining > 0) {
        int next = cur + step;
        while (next >= 0 && next < n && rows_[next].isHeader) {
            next += step;
        }
        if (next < 0 || next >= n) break;
        cur = next;
        lastValid = cur;
        --remaining;
    }

    if (lastValid >= 0 && lastValid < n && !rows_[lastValid].isHeader && lastValid != highlightedRow_) {
        highlightedRow_ = lastValid;
        ensureRowVisible(highlightedRow_);
        update();
        if (owner_) owner_->onRowHighlighted(rows_[highlightedRow_].comboIndex);
        return true;
    }
    return false;
}

void FontListCanvas::ensureRowVisible(int row) {
    if (row < 0 || row >= static_cast<int>(rows_.size())) return;
    const int top = rowTops_[row];
    const int bottom = top + rowHeight(row);
    if (top < scrollY_) {
        scrollY_ = top;
    } else if (bottom > scrollY_ + height()) {
        scrollY_ = bottom - height();
    }
    clampScroll();
}

#ifdef _WIN32
QFont FontListCanvas::specimenFont(const DisplayRow &row, const QString &resolvedFamily) const {
    QFont face = font();
    face.setFamily(resolvedFamily.isEmpty() ? row.renderFamily : resolvedFamily);
    face.setPointSize(16);
    face.setStyleStrategy(QFont::NoFontMerging);
    return face;
}
#endif

const Specimen &FontListCanvas::specimenFor(const DisplayRow &row) {
    auto it = specimenCache_.constFind(row.comboIndex);
    if (it != specimenCache_.constEnd()) return it.value();
    // Keep coverage and shaping off the normal search path. Only visible or
    // actively inspected rows build a specimen, and reuse it while scrolling.
#ifdef _WIN32
    QFont ui = font();
    ui.setPointSize(15);
    return specimenCache_.insert(row.comboIndex,
        buildSpecimen(specimenText_, specimenFont(row), row.rawName, row.name, ui)).value();
#else
    return specimenCache_.insert(row.comboIndex,
        buildNativeSpecimen(specimenText_, row.rawName, row.renderFamily, 16.0 * logicalDpiY() / 72.0)).value();
#endif
}

QString FontListCanvas::missingDescription(const DisplayRow &row) {
    const auto &sample = specimenFor(row);
    if (!sample.fontFound) return trUi("无法检查此字体的字形", "Glyph coverage unavailable");
    if (sample.missing.isEmpty()) return {};
    QStringList first = sample.missing.mid(0, 12);
    if (sample.missing.size() > first.size()) first.append(QString::fromUtf8("…"));
    return trUi("缺 %1 字：%2", "Missing %1: %2").arg(sample.missing.size()).arg(first.join(QString::fromUtf8("、")));
}

void FontListCanvas::paintSpecimen(QPainter &p, const DisplayRow &row, const QRect &area, bool highlighted) {
    const Specimen &sample = specimenFor(row);
    QFont ui = font();
    ui.setPointSize(10);
    p.setFont(ui);
    const QFontMetrics meta(ui);
    const QString badge = !sample.fontFound ? trUi("未安装", "Missing font") : sample.missing.isEmpty() ? QString() :
                         trUi("缺 %1 字", "Missing %1").arg(sample.missing.size());
    const int badgeW = badge.isEmpty() ? 0 : meta.horizontalAdvance(badge) + 12;
    const QRect caption(area.left(), area.top() + 29, std::max(1, area.width() - badgeW), 19);
    p.setPen(QColor(0xB8, 0xB8, 0xC4));
    p.drawText(caption, Qt::AlignLeft | Qt::AlignVCenter, meta.elidedText(row.name, Qt::ElideRight, caption.width()));
    if (badgeW) {
        p.setPen(QColor(0xF0, 0xBB, 0x78));
        p.drawText(QRect(caption.right() + 1, caption.top(), badgeW, caption.height()), Qt::AlignRight | Qt::AlignVCenter, badge);
    }
    if (!sample.fontFound) {
        p.setPen(QColor(0xB8, 0xB8, 0xC4));
        p.drawText(QRect(area.left(), area.top() + 4, area.width(), 25), Qt::AlignVCenter,
                   trUi("系统未安装此字体，无法试字", "Font not installed; preview unavailable"));
        return;
    }
    const QColor color = highlighted ? QColor(0xFF, 0xFF, 0xFF) : QColor(0xE1, 0xE1, 0xE8);
#ifdef _WIN32
    QTextLayout layout(sample.text, specimenFont(row, sample.renderFamily));
    layout.setFormats(sample.placeholders);
    QTextOption options;
    options.setWrapMode(QTextOption::NoWrap);
    layout.setTextOption(options);
    layout.beginLayout();
    QTextLine line = layout.createLine();
    if (line.isValid()) line.setLineWidth(area.width());
    layout.endLayout();
    if (line.isValid()) {
        p.save();
        p.setClipRect(QRect(area.left(), area.top() + 2, area.width(), 29));
        p.setPen(color);
        layout.draw(&p, QPointF(area.left(), area.top() + std::max<qreal>(2, (30 - line.height()) / 2)));
        p.restore();
    }
#else
    paintNativeSpecimen(p, sample.line.get(), QRect(area.left(), area.top() + 2, area.width(), 29), color);
#endif
}

void FontListCanvas::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.fillRect(rect(), QColor(0x23, 0x23, 0x28));

    if (rows_.empty()) {
        p.setPen(QColor(0x88, 0x88, 0x96));
        QFont f = font();
        f.setPointSize(12);
        p.setFont(f);
        p.drawText(rect(), Qt::AlignCenter, trUi("未找到匹配字体", "No matching fonts"));
        return;
    }

    const int viewTop = scrollY_;
    const int viewBottom = scrollY_ + height();
    const bool hasScroll = totalHeight_ > height();
    const int contentRight = width() - (hasScroll ? (kScrollbarWidth + 8) : 6);

    QFont uiFont = font();
    uiFont.setPointSize(11);

    for (int i = 0; i < static_cast<int>(rows_.size()); ++i) {
        const int rTop = rowTops_[i];
        const int rH = rowHeight(i);
        if (rTop + rH < viewTop) continue;
        if (rTop > viewBottom) break;

        const QRect rowRect(0, rTop - scrollY_, width(), rH);
        const DisplayRow &row = rows_[i];

        if (row.isHeader) {
            p.setPen(QColor(0x8A, 0x8A, 0x98));
            QFont hf = uiFont;
            hf.setPointSize(10);
            hf.setBold(true);
            p.setFont(hf);
            const QString prefix = row.headerGroupId.isEmpty()
                ? QString()
                : (row.isCollapsed ? QString::fromUtf8("▸ ") : QString::fromUtf8("▾ "));
            p.drawText(QRect(12, rowRect.top(), contentRight - 12, rH),
                       Qt::AlignLeft | Qt::AlignVCenter, prefix + row.headerTitle);
            p.setPen(QColor(0x30, 0x30, 0x38));
            p.drawLine(10, rowRect.bottom(), contentRight, rowRect.bottom());
            continue;
        }

        const bool isHi = (i == highlightedRow_);
        const bool isCur = (row.comboIndex == currentComboIndex_);

        if (isHi) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0x38, 0x38, 0x44));
            p.drawRoundedRect(QRect(4, rowRect.top() + 1, contentRight - 4, rH - 2), 4, 4);
        }

        // Favorite star
        const QRect starRect(6, rowRect.top(), kStarWidth, rH);
        p.setFont(uiFont);
        if (row.isFavorite) {
            p.setPen(QColor(0xF5, 0xB0, 0x41));
            p.drawText(starRect, Qt::AlignCenter, QString::fromUtf8("★"));
        } else if (isHi || i == hoveredStarRow_) {
            p.setPen(i == hoveredStarRow_ ? QColor(0xF5, 0xB0, 0x41) : QColor(0x66, 0x66, 0x74));
            p.drawText(starRect, Qt::AlignCenter, QString::fromUtf8("☆"));
        }

        // Font name (rendered in its own font family when enabled)
        const int textLeft = 6 + kStarWidth + 2;
        const int textRight = contentRight - (isCur ? 24 : 8);
        const QRect textRect(textLeft, rowRect.top(), std::max(10, textRight - textLeft), rH);

        if (showSpecimen_) {
            paintSpecimen(p, row, textRect, isHi);
        } else {
        QFont itemFont = uiFont;
        if (g_config.renderFontPreview) {
            itemFont.setFamily(row.renderFamily.isEmpty() ? row.name : row.renderFamily);
        }
        itemFont.setPointSize(13);
        p.setFont(itemFont);

        const QFontMetrics fm(itemFont);
        const QString elided = fm.elidedText(row.name, Qt::ElideRight, textRect.width());

        // Highlight matched substring if available
        if (row.matchStart >= 0 && row.matchLen > 0 && row.matchStart < elided.size()) {
            const int end = std::min(static_cast<int>(elided.size()), row.matchStart + row.matchLen);
            const QString before = elided.left(row.matchStart);
            const QString mid = elided.mid(row.matchStart, end - row.matchStart);
            const int x0 = textRect.left() + fm.horizontalAdvance(before);
            const int mw = fm.horizontalAdvance(mid);
            p.setPen(Qt::NoPen);
            QColor hi = currentAccentColor();
            hi.setAlpha(95);
            p.setBrush(hi);
            p.drawRoundedRect(QRect(x0 - 1, textRect.top() + 5, mw + 2, textRect.height() - 10), 3, 3);
        }

        p.setPen(isHi ? QColor(0xFF, 0xFF, 0xFF) : QColor(0xDC, 0xDC, 0xE2));
        p.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, elided);
        }

        // Current selection checkmark
        if (isCur) {
            p.setFont(uiFont);
            p.setPen(currentAccentColor());
            p.drawText(QRect(contentRight - 22, rowRect.top(), 18, rH),
                       Qt::AlignCenter, QString::fromUtf8("✓"));
        }
    }

    // Minimal macOS-style scrollbar
    if (hasScroll) {
        const QRect thumb = scrollbarThumbRect();
        if (!thumb.isEmpty()) {
            p.setPen(Qt::NoPen);
            p.setBrush(draggingThumb_ ? QColor(0x7A, 0x7A, 0x8A) : QColor(0x52, 0x52, 0x60));
            p.drawRoundedRect(thumb, 4, 4);
        }
    }
}

void FontListCanvas::wheelEvent(QWheelEvent *event) {
    int deltaY = 0;
    if (!event->pixelDelta().isNull()) {
        deltaY = event->pixelDelta().y();
    } else {
        deltaY = event->angleDelta().y() / 3;
    }
    scrollY_ -= deltaY;
    clampScroll();
    update();
    event->accept();
}

void FontListCanvas::mouseMoveEvent(QMouseEvent *event) {
    if (draggingThumb_) {
        const int maxScroll = std::max(1, totalHeight_ - height());
        const QRect thumb = scrollbarThumbRect();
        const int trackSpace = std::max(1, height() - 8 - thumb.height());
        const int dy = event->pos().y() - dragStartY_;
        scrollY_ = dragStartScrollY_ + static_cast<int>(static_cast<double>(dy) / trackSpace * maxScroll);
        clampScroll();
        update();
        return;
    }

    const int row = rowAtY(event->pos().y());
    if (showSpecimen_) {
        const QString tip = row >= 0 && !rows_[row].isHeader ? missingDescription(rows_[row]) : QString();
        if (tip != toolTip()) setToolTip(tip);
    }
    const int oldStar = hoveredStarRow_;
    hoveredStarRow_ = -1;
    if (row >= 0 && row < static_cast<int>(rows_.size()) && !rows_[row].isHeader) {
        if (event->pos().x() >= 6 && event->pos().x() <= 6 + kStarWidth) {
            hoveredStarRow_ = row;
        }
        if (row != highlightedRow_) {
            highlightedRow_ = row;
            if (owner_) owner_->onRowHighlighted(rows_[row].comboIndex);
            update();
            return;
        }
    }
    if (oldStar != hoveredStarRow_) update();
}

void FontListCanvas::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::RightButton) {
        const int row = rowAtY(event->pos().y());
        if (row >= 0 && row < static_cast<int>(rows_.size()) && owner_) {
            if (rows_[row].isHeader) {
                if (isCustomCategoryId(rows_[row].headerGroupId)) {
                    owner_->onCustomGroupContextMenu(rows_[row].headerGroupId, event->globalPos());
                    event->accept();
                }
            } else {
                owner_->onRowContextMenu(rows_[row].entryIndex, event->globalPos());
                event->accept();
            }
        }
        return;
    }
    if (event->button() != Qt::LeftButton) return;

    const QRect thumb = scrollbarThumbRect();
    if (!thumb.isEmpty() && event->pos().x() >= width() - kScrollbarWidth - 6) {
        if (thumb.contains(event->pos())) {
            draggingThumb_ = true;
            dragStartY_ = event->pos().y();
            dragStartScrollY_ = scrollY_;
            update();
            return;
        }
        // Page jump on scrollbar track click
        const double ratio = static_cast<double>(event->pos().y()) / std::max(1, height());
        scrollY_ = static_cast<int>(ratio * std::max(0, totalHeight_ - height()));
        clampScroll();
        update();
        return;
    }

    const int row = rowAtY(event->pos().y());
    if (row < 0 || row >= static_cast<int>(rows_.size())) return;

    if (rows_[row].isHeader) {
        if (!rows_[row].headerGroupId.isEmpty() && owner_) {
            owner_->onToggleGroupCollapsed(rows_[row].headerGroupId);
        }
        return;
    }

    if (event->pos().x() >= 6 && event->pos().x() <= 6 + kStarWidth) {
        if (owner_) owner_->onToggleFavorite(rows_[row].name);
        return;
    }

    if (owner_) owner_->onRowSelected(rows_[row].comboIndex);
}

void FontListCanvas::mouseReleaseEvent(QMouseEvent *) {
    if (draggingThumb_) {
        draggingThumb_ = false;
        update();
    }
}

// ---------------------------------------------------------------------------
// Global Event Filter & Help Menu Integration
// ---------------------------------------------------------------------------

class FontPickerController final : public QObject {
public:
    explicit FontPickerController(QObject *parent = nullptr) : QObject(parent) {
        menuTimer_ = new QTimer(this);
        menuTimer_->setInterval(2500);
        QObject::connect(menuTimer_, &QTimer::timeout, this, [this]() {
            ensureHelpMenuInstalled();
        });
        menuTimer_->start();
    }

    ~FontPickerController() override {
        if (popup_) {
            popup_->close();
            delete popup_;
            popup_ = nullptr;
        }
    }

protected:
    bool eventFilter(QObject *obj, QEvent *event) override {
        if (!g_config.enabled || isEnvDisabled()) return false;

        const QEvent::Type t = event->type();
        if (t != QEvent::MouseButtonPress && t != QEvent::MouseButtonDblClick &&
            t != QEvent::KeyPress && t != QEvent::Show) {
            return false;
        }

        // Ignore events inside our own popup
        if (popup_ && (obj == popup_ || isDescendantOf(obj, popup_))) {
            return false;
        }

        // Catch any native QComboBox dropdown container about to show (for example
        // when clicking the right-hand arrow sub-control) unless Alt/Option was held.
        if (t == QEvent::Show) {
            auto *w = qobject_cast<QWidget *>(obj);
            if (w && (w->windowFlags() & Qt::WindowType_Mask) == Qt::Popup) {
                QComboBox *combo = findOwningFontCombo(w->parent());
                if (combo && combo != nativeCombo_.data() &&
                    !(QApplication::keyboardModifiers() & Qt::AltModifier)) {
                    w->hide();
                    combo->hidePopup();
                    showPopup(combo, QString());
                    return true;
                }
            }
            return false;
        }

        // A native dropdown remains in charge until its popup closes, even
        // after the user releases Option. Its view can be a child of the combo.
        if (hostPopupIsActive() || isNativeDropdownEvent(obj)) return false;

        if (t == QEvent::MouseButtonPress || t == QEvent::MouseButtonDblClick) {
            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() != Qt::LeftButton) return false;
            QComboBox *combo = findOwningFontCombo(obj);
            if (!combo) return false;
            if (me->modifiers() & Qt::AltModifier) {
                nativeCombo_ = combo;
                ++popupRequest_;
                return false;
            }
#ifdef _WIN32
            if (popup_ && popup_->isVisible() && popup_->currentTargetCombo() == combo) {
                popup_->close();
                return true;
            }
#endif

            showPopup(combo, QString());
            return true;
        }

        if (t == QEvent::KeyPress) {
            auto *ke = static_cast<QKeyEvent *>(event);
            if (ke->modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier)) {
                return false;
            }
            QComboBox *combo = findOwningFontCombo(obj);
            if (!combo) return false;

            const int key = ke->key();
            if (key == Qt::Key_Space || key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Down) {
                showPopup(combo, QString());
                return true;
            }
            const QString txt = ke->text();
            if (txt.size() == 1 && txt[0].isPrint() && !txt[0].isSpace()) {
                showPopup(combo, txt);
                return true;
            }
        }

        return false;
    }

private:
    static bool isDescendantOf(const QObject *obj, const QObject *ancestor) {
        for (const QObject *cur = obj; cur; cur = cur->parent()) {
            if (cur == ancestor) return true;
        }
        return false;
    }

    bool hostPopupIsActive() const {
        auto *active = QApplication::activePopupWidget();
        return active && active != popup_.data();
    }

    bool isNativeDropdownEvent(QObject *obj) const {
        // The private container retains its Qt parent when the native popup
        // is losing its grab or focus. Do not treat its contents as the combo.
        for (auto *parent = obj; parent; parent = parent->parent()) {
            if (parent->inherits("QComboBoxPrivateContainer")) return true;
            if (parent->inherits("QComboBox")) break;
        }
        if (!nativeCombo_) return false;
        auto *widget = qobject_cast<QWidget *>(obj);
        if (!widget) return false;
        const auto *window = widget->window();
        return window && (window->windowFlags() & Qt::WindowType_Mask) == Qt::Popup &&
               isDescendantOf(window, nativeCombo_);
    }

    void showPopup(QComboBox *combo, const QString &initialText) {
        if (!popup_) {
            popup_ = new FontSearchPopup();
        }
        QPointer<QComboBox> target(combo);
        const unsigned request = ++popupRequest_;
        // The initiating key or click travels through Qt's own popup handling.
        // Open after it has finished so it cannot immediately dismiss us.
        QTimer::singleShot(0, this, [this, target, initialText, request] {
            if (request == popupRequest_ && target && target->isVisible() && g_config.enabled &&
                !isEnvDisabled() && !hostPopupIsActive()) {
                popup_->openForCombo(target, initialText);
            }
        });
    }

    void ensureHelpMenuInstalled() {
        for (QWidget *w : QApplication::topLevelWidgets()) {
            if (!w || !w->isVisible() || !w->inherits("QMainWindow")) continue;
            for (QWidget *child : w->findChildren<QWidget *>()) {
                if (!child || !child->inherits("QMenuBar")) continue;
                QMenu *helpMenu = nullptr;
                for (QAction *act : child->actions()) {
                    if (!act || !act->menu()) continue;
                    const QString text = act->text().remove(QLatin1Char('&')).trimmed();
                    if (text.compare(QLatin1String("Help"), Qt::CaseInsensitive) == 0 ||
                        text == QString::fromUtf8("帮助")) {
                        helpMenu = act->menu();
                        break;
                    }
                }
                if (!helpMenu || helpMenu->actions().size() < 3) continue;
                if (helpMenu->property("_resolveFontSearchPickerAttached").toBool()) {
                    if (menuTimer_) menuTimer_->stop();
                    return;
                }
                helpMenu->setProperty("_resolveFontSearchPickerAttached", true);

                QMenu *rootMenu = nullptr;
                const QString rootTitle = QString::fromUtf8("脏鱼_FantaSkyChaos");
                for (QAction *a : helpMenu->actions()) {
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
                    helpMenu->addSeparator();
                    rootMenu = helpMenu->addMenu(rootTitle);
                    rootMenu->setObjectName(QLatin1String("FantaSkyChaosRootMenu"));
                    rootMenu->setProperty("_fsc_root_menu", true);
                }
                QMenu *sub = rootMenu->addMenu(trUi("字体快速搜索", "Font Search Picker"));

                QAction *actEnable = sub->addAction(trUi("启用字体快速搜索", "Enable Font Search Picker"));
                actEnable->setCheckable(true);
                actEnable->setChecked(g_config.enabled);
                QObject::connect(actEnable, &QAction::toggled, this, [](bool on) {
                    g_config.enabled = on;
                    saveConfig();
                });

                QAction *actPreview = sub->addAction(trUi("浏览候选时实时预览", "Live Preview While Navigating"));
                actPreview->setCheckable(true);
                actPreview->setChecked(g_config.livePreview);
                QObject::connect(actPreview, &QAction::toggled, this, [](bool on) {
                    g_config.livePreview = on;
                    saveConfig();
                });

                QAction *actFontStyle = sub->addAction(trUi("列表中渲染字体样式预览", "Render Font Style in List"));
                actFontStyle->setCheckable(true);
                actFontStyle->setChecked(g_config.renderFontPreview);
                QObject::connect(actFontStyle, &QAction::toggled, this, [](bool on) {
                    g_config.renderFontPreview = on;
                    saveConfig();
                });

                QAction *actLocalize = sub->addAction(trUi("统一显示中文字体名（中英分组）", "Localized Chinese Font Names"));
                actLocalize->setCheckable(true);
                actLocalize->setChecked(g_config.localizeFontNames);
                QObject::connect(actLocalize, &QAction::toggled, this, [](bool on) {
                    g_config.localizeFontNames = on;
                    saveConfig();
                });

                QMenu *sortSub = sub->addMenu(trUi("列表排列方式", "List Layout Mode"));
                QAction *actModeStyle = sortSub->addAction(trUi("按风格分组排列（黑体/宋体/楷体/书法…）", "Group by Font Style"));
                actModeStyle->setCheckable(true);
                QAction *actModeLang = sortSub->addAction(trUi("中英分组排列", "Group by Chinese / English"));
                actModeLang->setCheckable(true);
                QAction *actModeName = sortSub->addAction(trUi("按名称顺序排列（A-Z）", "Alphabetical (A-Z)"));
                actModeName->setCheckable(true);

                QObject::connect(sortSub, &QMenu::aboutToShow, this, [actModeStyle, actModeLang, actModeName]() {
                    actModeStyle->setChecked(g_config.sortMode == QLatin1String("style"));
                    actModeLang->setChecked(g_config.sortMode == QLatin1String("language"));
                    actModeName->setChecked(g_config.sortMode == QLatin1String("name"));
                });
                QObject::connect(actModeStyle, &QAction::triggered, this, []() {
                    g_config.sortMode = QLatin1String("style");
                    saveConfig();
                });
                QObject::connect(actModeLang, &QAction::triggered, this, []() {
                    g_config.sortMode = QLatin1String("language");
                    saveConfig();
                });
                QObject::connect(actModeName, &QAction::triggered, this, []() {
                    g_config.sortMode = QLatin1String("name");
                    saveConfig();
                });

                QAction *actCatBar = sub->addAction(trUi("显示顶部横排分类标签栏（可选）", "Show Top Category Bar (Optional)"));
                actCatBar->setCheckable(true);
                actCatBar->setChecked(g_config.showCategoryBar);
                QObject::connect(actCatBar, &QAction::toggled, this, [](bool on) {
                    g_config.showCategoryBar = on;
                    saveConfig();
                });

                QMenu *themeSub = sub->addMenu(trUi("主题强调色", "Accent Color"));
                QList<QAction *> presetActions;
                for (const auto &preset : kAccentPresets) {
                    QAction *a = themeSub->addAction(trUi(preset.zh, preset.en));
                    a->setCheckable(true);
                    a->setData(QLatin1String(preset.hex));
                    presetActions.append(a);
                    QObject::connect(a, &QAction::triggered, this, [this, hex = QLatin1String(preset.hex)]() {
                        g_config.accentColor = QString(hex).toUpper();
                        saveConfig();
                        if (popup_) popup_->applyThemeStyles();
                    });
                }
                themeSub->addSeparator();
                QAction *actCustomColor = themeSub->addAction(trUi("自定义颜色…", "Custom Color..."));
                QObject::connect(actCustomColor, &QAction::triggered, this, [this]() {
                    const QColor picked = QColorDialog::getColor(
                        currentAccentColor(),
                        QApplication::activeWindow(),
                        trUi("选择主题强调色", "Choose Accent Color"));
                    if (picked.isValid()) {
                        g_config.accentColor = picked.name(QColor::HexRgb).toUpper();
                        saveConfig();
                        if (popup_) popup_->applyThemeStyles();
                    }
                });
                QObject::connect(themeSub, &QMenu::aboutToShow, this, [presetActions]() {
                    const QString cur = currentAccentColor().name(QColor::HexRgb).toUpper();
                    for (QAction *a : presetActions) {
                        if (a) a->setChecked(cur == a->data().toString());
                    }
                });

                sub->addSeparator();
                QAction *actExport = sub->addAction(trUi("导出分组与收藏配置…", "Export Groups & Favorites..."));
                QObject::connect(actExport, &QAction::triggered, this, []() {
                    exportUserGroupsDialog(QApplication::activeWindow());
                });

                QAction *actImport = sub->addAction(trUi("导入分组与收藏配置…", "Import Groups & Favorites..."));
                QObject::connect(actImport, &QAction::triggered, this, []() {
                    importUserGroupsDialog(QApplication::activeWindow());
                });

                sub->addSeparator();
                QAction *actClearRecent = sub->addAction(trUi("清空最近使用记录", "Clear Recent Fonts"));
                QObject::connect(actClearRecent, &QAction::triggered, this, []() {
                    g_config.recents.clear();
                    saveConfig();
                });

                QAction *actResetOverrides = sub->addAction(trUi("重置所有手动字体归类", "Reset All Manual Font Categories"));
                QObject::connect(actResetOverrides, &QAction::triggered, this, []() {
                    g_config.categoryOverrides.clear();
                    saveConfig();
                });

                if (menuTimer_) menuTimer_->stop();
                return;
            }
        }
    }

    QPointer<FontSearchPopup> popup_;
    QPointer<QComboBox> nativeCombo_;
    unsigned popupRequest_ = 0;
    QTimer *menuTimer_ = nullptr;
};

static void installFontSearchPicker() {
    if (g_installed || isEnvDisabled()) return;
    auto *app = QCoreApplication::instance();
    if (!app || app->thread() != QThread::currentThread()) return;
    if (!qobject_cast<QApplication *>(app)) return;

    g_installed = true;
    loadConfig();
    prewarmFontLocaleMapsAsync();
    auto *controller = new FontPickerController(app);
    app->installEventFilter(controller);
}

// ---------------------------------------------------------------------------
// Platform Entrypoints (macOS constructor + Windows WH_GETMESSAGE hook)
// ---------------------------------------------------------------------------

#ifdef _WIN32
static void detachHook() {
    HHOOK hook = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_hookMutex);
        hook = g_msgHook;
        g_msgHook = nullptr;
    }
    if (hook) {
        UnhookWindowsHookEx(hook);
    }
}

static LRESULT CALLBACK mainThreadGetMsgHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code >= 0) {
        g_hookSawPing.store(true, std::memory_order_release);
        if (g_exiting.load(std::memory_order_acquire) ||
            g_doneAtomic.load(std::memory_order_acquire)) {
            detachHook();
        } else if (!g_inHook.test_and_set(std::memory_order_acquire)) {
            auto *app = QCoreApplication::instance();
            if (app) {
                if (app->thread() == QThread::currentThread()) {
                    detachHook();
                    installFontSearchPicker();
                    g_doneAtomic.store(true, std::memory_order_release);
                } else {
                    g_wrongThread.store(true, std::memory_order_release);
                    detachHook();
                }
            }
            g_inHook.clear(std::memory_order_release);
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

struct EnumWindowCtx {
    DWORD pid;
    DWORD qtThreadId;
    DWORD fallbackThreadId;
    const std::vector<DWORD> *rejected;
};

static BOOL CALLBACK enumProcessWindowsProc(HWND hwnd, LPARAM lParam) {
    auto *ctx = reinterpret_cast<EnumWindowCtx *>(lParam);
    DWORD winPid = 0;
    const DWORD tid = GetWindowThreadProcessId(hwnd, &winPid);
    if (winPid != ctx->pid || tid == 0) return TRUE;
    if (std::find(ctx->rejected->begin(), ctx->rejected->end(), tid) != ctx->rejected->end()) {
        return TRUE;
    }
    wchar_t cls[64] = {};
    if (GetClassNameW(hwnd, cls, 64) > 0 && std::wcsncmp(cls, L"Qt5", 3) == 0) {
        ctx->qtThreadId = tid;
        return FALSE;
    }
    if (ctx->fallbackThreadId == 0 && IsWindowVisible(hwnd)) {
        ctx->fallbackThreadId = tid;
    }
    return TRUE;
}

static DWORD WINAPI waitForGuiThreadAndHook(LPVOID) {
    const DWORD pid = GetCurrentProcessId();
    std::vector<DWORD> rejected;
    const ULONGLONG deadline = GetTickCount64() + 120000ULL;

    while (!g_exiting.load(std::memory_order_acquire) &&
           !g_doneAtomic.load(std::memory_order_acquire) &&
           GetTickCount64() < deadline) {
        EnumWindowCtx ctx{pid, 0, 0, &rejected};
        EnumWindows(enumProcessWindowsProc, reinterpret_cast<LPARAM>(&ctx));
        DWORD targetTid = ctx.qtThreadId ? ctx.qtThreadId : ctx.fallbackThreadId;
        if (targetTid == 0) {
            if (!rejected.empty()) rejected.clear();
            Sleep(25);
            continue;
        }

        g_wrongThread.store(false, std::memory_order_release);
        g_hookSawPing.store(false, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(g_hookMutex);
            if (!g_exiting.load(std::memory_order_acquire) &&
                !g_doneAtomic.load(std::memory_order_acquire) &&
                !g_msgHook) {
                g_msgHook = SetWindowsHookExW(WH_GETMESSAGE, mainThreadGetMsgHook, g_selfModule, targetTid);
            }
        }
        PostThreadMessageW(targetTid, WM_NULL, 0, 0);

        for (int i = 0; i < 20; ++i) {
            if (g_exiting.load(std::memory_order_acquire) ||
                g_doneAtomic.load(std::memory_order_acquire)) {
                detachHook();
                return 0;
            }
            if (g_wrongThread.load(std::memory_order_acquire)) break;
            Sleep(25);
        }

        if (g_wrongThread.load(std::memory_order_acquire) ||
            !g_hookSawPing.load(std::memory_order_acquire)) {
            detachHook();
            rejected.push_back(targetTid);
        }
    }
    detachHook();
    return 0;
}
#else
static void scheduleMacInstall() {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 1200 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                       if (g_installed) return;
                       if (QCoreApplication::instance()) {
                           installFontSearchPicker();
                       } else {
                           scheduleMacInstall();
                       }
                   });
}

__attribute__((constructor)) static void font_search_picker_init() {
    scheduleMacInstall();
}
#endif

} // namespace font_picker

#ifdef _WIN32
extern "C" __declspec(dllexport) const char *FontSearchPickerMarker(void) {
    return "ResolveFontSearchPicker-v1";
}

extern "C" __declspec(dllexport) void FontSearchPickerInit(void) {
    if (font_picker::g_exiting.load(std::memory_order_acquire) ||
        !font_picker::g_initNeeded.exchange(false, std::memory_order_acq_rel)) return;
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&font_picker::g_exiting), &pinned)) return;
    HANDLE worker = CreateThread(nullptr, 0, font_picker::waitForGuiThreadAndHook, nullptr, 0, nullptr);
    if (worker) CloseHandle(worker);
}

extern "C" __declspec(dllexport) void FantaSkyChaosPluginInit(void) {
    FontSearchPickerInit();
}

extern "C" __declspec(dllexport) void DirtyFishPluginInit(void) {
    FontSearchPickerInit();
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        font_picker::g_selfModule = module;
        DisableThreadLibraryCalls(module);
        font_picker::g_initNeeded.store(true, std::memory_order_release);
    } else if (reason == DLL_PROCESS_DETACH) {
        font_picker::g_exiting.store(true, std::memory_order_release);
    }
    return TRUE;
}
#endif
