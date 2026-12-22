#pragma once

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "specimen_style.hpp"
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <QtCore/QHash>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QSet>
#include <QtCore/QTextBoundaryFinder>
#include <QtCore/QVector>
#include <QtGui/QFont>
#include <QtGui/QFontDatabase>
#include <QtGui/QFontInfo>
#include <QtGui/QRawFont>
#include <QtGui/QTextLayout>

namespace font_picker {

struct WindowsSpecimenResult {
    QString text;
    QString renderFamily;
    QStringList missing;
    QVector<QTextLayout::FormatRange> placeholders;
    bool fontFound = false;
};

struct WindowsFontFamilyNames {
    QString family;
    QString englishName;
    QString chineseName;
    QStringList allNames;
    bool chinese = false;
};

namespace specimen_win_detail {

using Microsoft::WRL::ComPtr;

struct FamilyRecord {
    ComPtr<IDWriteFontFamily> family;
    WindowsFontFamilyNames names;
};

struct FontIndex {
    ComPtr<IDWriteFactory> factory;
    ComPtr<IDWriteFontCollection> collection;
    std::vector<FamilyRecord> families;
    QHash<QString, int> exact;
    QHash<QString, int> fuzzy;
};

inline QString lookupKey(const QString &name) {
    return name.normalized(QString::NormalizationForm_KC).simplified().toCaseFolded();
}

inline QString familyBase(QString name) {
    name = name.trimmed();
    if (name.endsWith(QLatin1Char(']'))) {
        const int open = name.lastIndexOf(QLatin1Char('['));
        if (open > 0) name.truncate(open);
    }
    name = name.trimmed();
    if (name.endsWith(QLatin1Char(')'))) {
        const int open = name.lastIndexOf(QLatin1Char('('));
        if (open > 0) name.truncate(open);
    }
    return name.trimmed();
}

inline QString fuzzyKey(QString name) {
    name = lookupKey(familyBase(std::move(name)));
    for (;;) {
        const auto shorter = withoutSpecimenStyle(name);
        if (shorter.isEmpty()) break;
        name = shorter;
    }
    return name;
}

inline QString fromDWriteString(IDWriteLocalizedStrings *strings, UINT32 index, bool locale) {
    if (!strings) return {};
    UINT32 length = 0;
    HRESULT hr = locale ? strings->GetLocaleNameLength(index, &length) : strings->GetStringLength(index, &length);
    if (FAILED(hr)) return {};
    std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1, L'\0');
    hr = locale ? strings->GetLocaleName(index, buffer.data(), length + 1)
                : strings->GetString(index, buffer.data(), length + 1);
    return SUCCEEDED(hr) ? QString::fromWCharArray(buffer.data(), static_cast<int>(length)).trimmed() : QString();
}

inline bool cleanChineseName(const QString &name) {
    if (name.isEmpty() || name.size() > 80) return false;
    bool han = false;
    for (uint cp : name.toUcs4()) {
        if (cp < 0x20 || cp == 0xFFFD || (cp >= 0xAC00 && cp <= 0xD7AF) ||
            (cp >= 0x3040 && cp <= 0x30FF)) return false;
        if ((cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF) ||
            (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0x20000 && cp <= 0x2FA1F)) han = true;
    }
    return han;
}

inline bool startsWithLocale(const QString &locale, const char *prefix) {
    return locale.startsWith(QLatin1String(prefix), Qt::CaseInsensitive);
}

inline FontIndex makeIndex() {
    FontIndex result;
    IUnknown *rawFactory = nullptr;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &rawFactory)) || !rawFactory) {
        return result;
    }
    result.factory.Attach(static_cast<IDWriteFactory *>(rawFactory));
    if (FAILED(result.factory->GetSystemFontCollection(result.collection.GetAddressOf(), FALSE)) || !result.collection) {
        result.factory.Reset();
        return result;
    }

    const UINT32 count = result.collection->GetFontFamilyCount();
    result.families.reserve(count);
    for (UINT32 i = 0; i < count; ++i) {
        FamilyRecord record;
        if (FAILED(result.collection->GetFontFamily(i, record.family.GetAddressOf())) || !record.family) continue;
        ComPtr<IDWriteLocalizedStrings> localized;
        if (FAILED(record.family->GetFamilyNames(localized.GetAddressOf())) || !localized) continue;
        const UINT32 namesCount = localized->GetCount();
        QString firstName;
        QString firstEnglish;
        QString firstChinese;
        for (UINT32 n = 0; n < namesCount; ++n) {
            const QString name = fromDWriteString(localized.Get(), n, false);
            const QString locale = fromDWriteString(localized.Get(), n, true).toLower();
            if (name.isEmpty()) continue;
            if (firstName.isEmpty()) firstName = name;
            if (firstEnglish.isEmpty() && startsWithLocale(locale, "en")) firstEnglish = name;
            if (firstChinese.isEmpty() && startsWithLocale(locale, "zh") && cleanChineseName(name)) firstChinese = name;
            if (!record.names.allNames.contains(name, Qt::CaseInsensitive)) record.names.allNames.append(name);
        }
        if (record.names.allNames.isEmpty()) continue;
        record.names.family = !firstEnglish.isEmpty() ? firstEnglish : firstName;
        record.names.englishName = firstEnglish;
        record.names.chineseName = firstChinese;
        record.names.chinese = !firstChinese.isEmpty();
        const int familyIndex = static_cast<int>(result.families.size());
        auto indexAlias = [&](const QString &alias) {
            if (alias.isEmpty()) return;
            const QString exactKey = lookupKey(alias);
            const QString looseKey = fuzzyKey(alias);
            if (!exactKey.isEmpty() && !result.exact.contains(exactKey)) result.exact.insert(exactKey, familyIndex);
            if (!looseKey.isEmpty() && !result.fuzzy.contains(looseKey)) result.fuzzy.insert(looseKey, familyIndex);
        };
        for (const QString &name : record.names.allNames) {
            indexAlias(name);
        }
        // Also index Win32/GDI family names (e.g. "Open Sans Condensed"), preferred
        // family names, and full font names from every face in the family so GDI-named
        // and non-Regular-only families resolve cleanly.
        const UINT32 fontCount = record.family->GetFontCount();
        for (UINT32 f = 0; f < fontCount; ++f) {
            ComPtr<IDWriteFont> face;
            if (FAILED(record.family->GetFont(f, face.GetAddressOf())) || !face) continue;
            for (const DWRITE_INFORMATIONAL_STRING_ID id : {
                     DWRITE_INFORMATIONAL_STRING_WIN32_FAMILY_NAMES,
                     DWRITE_INFORMATIONAL_STRING_PREFERRED_FAMILY_NAMES,
                     DWRITE_INFORMATIONAL_STRING_FULL_NAME}) {
                ComPtr<IDWriteLocalizedStrings> info;
                BOOL exists = FALSE;
                if (FAILED(face->GetInformationalStrings(id, info.GetAddressOf(), &exists)) || !exists || !info) {
                    continue;
                }
                const UINT32 infoCount = info->GetCount();
                for (UINT32 k = 0; k < infoCount; ++k) {
                    const QString alias = fromDWriteString(info.Get(), k, false);
                    if (alias.isEmpty()) continue;
                    indexAlias(alias);
                    if (id == DWRITE_INFORMATIONAL_STRING_WIN32_FAMILY_NAMES &&
                        !record.names.allNames.contains(alias, Qt::CaseInsensitive)) {
                        record.names.allNames.append(alias);
                    }
                }
            }
        }
        result.families.push_back(std::move(record));
    }
    return result;
}

inline const FontIndex &fontIndex() {
    static const FontIndex index = makeIndex();
    return index;
}

inline const FamilyRecord *findFamily(const FontIndex &index, const QStringList &candidates) {
    for (const QString &candidate : candidates) {
        const QString key = lookupKey(candidate);
        const auto found = index.exact.constFind(key);
        if (found != index.exact.constEnd()) return &index.families[static_cast<size_t>(found.value())];
    }
    for (const QString &candidate : candidates) {
        const QString key = fuzzyKey(candidate);
        const auto found = index.fuzzy.constFind(key);
        if (found != index.fuzzy.constEnd()) return &index.families[static_cast<size_t>(found.value())];
    }
    return nullptr;
}

inline QString qtFamilyFor(const QStringList &aliases) {
    // Query QFontDatabase live so application-private fonts registered by DaVinci
    // Resolve after DLL startup (such as Open Sans Condensed) are always found.
    const QStringList known = QFontDatabase().families();
    for (const QString &alias : aliases) {
        const QString key = lookupKey(familyBase(alias));
        if (key.isEmpty()) continue;
        for (const QString &family : known) {
            if (lookupKey(familyBase(family)) == key) return family;
        }
    }
    for (const QString &alias : aliases) {
        const QString key = fuzzyKey(alias);
        if (key.isEmpty()) continue;
        for (const QString &family : known) {
            if (fuzzyKey(family) == key) return family;
        }
    }
    return {};
}

inline bool needsGlyph(uint cp) {
    const auto category = QChar::category(cp);
    return !QChar::isSpace(cp) && category != QChar::Other_Format && category != QChar::Other_Control &&
           !(cp >= 0xFE00 && cp <= 0xFE0F) && !(cp >= 0xE0100 && cp <= 0xE01EF);
}

inline int nextBoundary(QTextBoundaryFinder &finder, const QString &text) {
    int end = finder.toNextBoundary();
    while (end > 0 && end < text.size() && text.at(end - 1).unicode() == 0x200D) end = finder.toNextBoundary();
    return end;
}

template <typename Supports>
inline WindowsSpecimenResult shape(const QString &source, const QString &family, const QFont &ui, Supports supports) {
    WindowsSpecimenResult result;
    result.fontFound = true;
    result.renderFamily = family;
    QTextBoundaryFinder boundaries(QTextBoundaryFinder::Grapheme, source);
    QSet<QString> missingSeen;
    for (int from = 0, to = nextBoundary(boundaries, source); to > from;
         from = to, to = nextBoundary(boundaries, source)) {
        const QString cluster = source.mid(from, to - from);
        const auto points = cluster.toUcs4();
        const bool missing = std::any_of(points.cbegin(), points.cend(), [&supports](uint cp) {
            return needsGlyph(cp) && !supports(cp);
        });
        if (missing) {
            if (!missingSeen.contains(cluster)) {
                missingSeen.insert(cluster);
                result.missing.append(cluster);
            }
            QTextLayout::FormatRange placeholder;
            placeholder.start = result.text.size();
            placeholder.length = 1;
            placeholder.format.setFont(ui);
            result.placeholders.append(placeholder);
            result.text.append(QChar(0x25A1));
        } else {
            result.text.append(cluster);
        }
    }
    return result;
}

} // namespace specimen_win_detail

template <typename FontLocaleMapsType>
inline void populateWindowsFontLocaleMaps(FontLocaleMapsType &maps) {
    const auto &index = specimen_win_detail::fontIndex();
    for (const auto &record : index.families) {
        const auto &names = record.names;
        using Entry = typename FontLocaleMapsType::Entry;
        const Entry entry{names.family, names.chineseName, names.chinese};
        for (const QString &name : names.allNames) {
            const QString key = specimen_win_detail::lookupKey(name);
            if (!key.isEmpty() && !maps.byName.contains(key)) maps.byName.insert(key, entry);
        }
        const QString enKey = specimen_win_detail::lookupKey(names.englishName);
        const QString zhKey = specimen_win_detail::lookupKey(names.chineseName);
        if (!enKey.isEmpty() && !names.chineseName.isEmpty() && !maps.enToZh.contains(enKey)) {
            maps.enToZh.insert(enKey, names.chineseName);
        }
        if (!zhKey.isEmpty() && !names.englishName.isEmpty() && !maps.zhToEn.contains(zhKey)) {
            maps.zhToEn.insert(zhKey, names.englishName);
        }
    }
}

inline WindowsSpecimenResult buildWindowsSpecimen(const QString &source, const QString &rawName,
                                                   const QString &renderFamily, const QString &displayName,
                                                   const QFont &ui) {
    using namespace specimen_win_detail;
    QStringList candidates{rawName, renderFamily, displayName};
    const auto originals = candidates;
    for (const auto &candidate : originals) {
        auto family = familyBase(candidate);
        while (!family.isEmpty()) {
            if (!candidates.contains(family)) candidates.append(family);
            family = withoutSpecimenStyle(family);
        }
    }
    const auto &index = fontIndex();
    if (const FamilyRecord *record = findFamily(index, candidates)) {
        ComPtr<IDWriteFont> font;
        if (FAILED(record->family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                        DWRITE_FONT_STYLE_NORMAL, font.GetAddressOf())) || !font) {
            if (record->family->GetFontCount() > 0) {
                record->family->GetFont(0, font.GetAddressOf());
            }
        }
        if (font) {
            QString chosen = qtFamilyFor(candidates);
            if (chosen.isEmpty()) chosen = qtFamilyFor(record->names.allNames);
            if (chosen.isEmpty()) chosen = record->names.family;
            return shape(source, chosen, ui, [&font](uint cp) {
                BOOL exists = FALSE;
                return SUCCEEDED(font->HasCharacter(cp, &exists)) && exists != FALSE;
            });
        }
    }

    QString chosen = qtFamilyFor(candidates);
    auto tryRawFont = [&](const QFont &f) -> QRawFont {
        QFont probe = f;
        probe.setStyleStrategy(QFont::NoFontMerging);
        return QRawFont::fromFont(probe);
    };

    QFont face = ui;
    face.setFamily(chosen.isEmpty() ? renderFamily : chosen);
    QRawFont raw = tryRawFont(face);
    if (!raw.isValid() && !chosen.isEmpty()) {
        // Families without a Regular weight (e.g. Open Sans Condensed: Light/Bold only)
        // need an explicit installed style from QFontDatabase to resolve a valid QRawFont.
        const QFontDatabase db;
        const int ptSize = ui.pointSize() > 0 ? ui.pointSize() : 14;
        for (const QString &style : db.styles(chosen)) {
            raw = tryRawFont(db.font(chosen, style, ptSize));
            if (raw.isValid()) break;
        }
    }
    if (chosen.isEmpty()) {
        if (!raw.isValid() || lookupKey(raw.familyName()) == lookupKey(QFontInfo(ui).family())) return {};
        return shape(source, raw.familyName(), ui,
                     [&raw](uint cp) { return raw.supportsCharacter(cp); });
    }
    if (raw.isValid()) {
        return shape(source, chosen, ui, [&raw](uint cp) { return raw.supportsCharacter(cp); });
    }
    // The family is genuinely registered in Qt's QFontDatabase (for example a
    // Resolve-private bundled font whose raw handle is unavailable). Render it
    // directly instead of falsely reporting it as uninstalled.
    WindowsSpecimenResult fallback;
    fallback.fontFound = true;
    fallback.renderFamily = chosen;
    fallback.text = source;
    return fallback;
}

} // namespace font_picker

#endif // _WIN32
