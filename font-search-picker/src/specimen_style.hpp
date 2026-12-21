#pragma once

#include <QtCore/QStringList>

namespace font_picker {

// Remove one style at a time so a real family such as Arial Black can
// still be tried before falling back to Arial.
inline QString withoutSpecimenStyle(const QString &name) {
    static const QStringList suffixes = {
        QStringLiteral("semi bold"), QStringLiteral("semibold"), QStringLiteral("extra bold"),
        QStringLiteral("extrabold"), QStringLiteral("ultra bold"), QStringLiteral("ultrabold"),
        QStringLiteral("demi bold"), QStringLiteral("demibold"), QStringLiteral("bold"),
        QStringLiteral("regular"), QStringLiteral("normal"), QStringLiteral("medium"),
        QStringLiteral("extra light"), QStringLiteral("extralight"), QStringLiteral("light"), QStringLiteral("thin"),
        QStringLiteral("black"), QStringLiteral("heavy"), QStringLiteral("book"),
        QStringLiteral("italic"), QStringLiteral("oblique"), QStringLiteral("condensed")
    };
    for (const auto &suffix : suffixes) {
        const int start = name.size() - suffix.size();
        if (start <= 1 || !name.endsWith(suffix, Qt::CaseInsensitive)) continue;
        const auto separator = name.at(start - 1);
        if (separator.isSpace() || separator == QLatin1Char('-') || separator == QLatin1Char('_'))
            return name.left(start - 1).trimmed();
    }
    return {};
}

} // namespace font_picker
