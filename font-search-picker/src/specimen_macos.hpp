#pragma once

// Included inside the picker namespace after the shared specimen types.
static bool nativeFontMatches(CTFontRef face, const QString &key) {
    const auto matches = [&](CFStringRef name) {
        return fontLookupKey(cfToQString(adoptCF(name).get())) == key;
    };
    return !key.isEmpty() && (matches(CTFontCopyPostScriptName(face)) || matches(CTFontCopyFamilyName(face)) ||
        matches(CTFontCopyFullName(face)) || matches(CTFontCopyDisplayName(face)) ||
        matches(CTFontCopyLocalizedName(face, kCTFontFamilyNameKey, nullptr)) ||
        matches(CTFontCopyLocalizedName(face, kCTFontFullNameKey, nullptr)));
}

static auto resolveSpecimenFace(const QString &rawName, const QString &renderFamily, qreal size) {
    // CTFontCreateWithName can return a system substitute for an unknown name.
    const auto verified = [size](const QString &name) {
        const QString trimmed = name.trimmed();
        const auto query = cfFromQString(trimmed);
        auto face = adoptCF(query && !trimmed.isEmpty() ? CTFontCreateWithName(query.get(), size, nullptr) : nullptr);
        if (face && !nativeFontMatches(face.get(), fontLookupKey(trimmed))) face.reset();
        return face;
    };
    if (auto face = verified(rawName)) return face;
    if (renderFamily != rawName) {
        if (auto face = verified(renderFamily)) return face;
    }
    const QString base = rawName.section(QLatin1String(" ["), 0, 0).trimmed();
    if (base != rawName) {
        if (auto face = verified(base)) return face;
    }
    // The font catalog can become ready after the popup has opened.
    const auto *maps = tryGetFontLocaleMaps();
    for (QString name = base; !name.isEmpty(); name = withoutSpecimenStyle(name)) {
        if (name != base) {
            if (auto face = verified(name)) return face;
        }
        const auto key = fontLookupKey(name);
        if (maps) {
            const auto it = maps->byName.constFind(key);
            if (it != maps->byName.constEnd()) {
                if (auto face = verified(it->family)) return face;
            }
        }
        const auto query = cfFromQString(name);
        if (!query) continue;
        for (auto attribute : {kCTFontFamilyNameAttribute, kCTFontDisplayNameAttribute}) {
            const void *keys[] = {attribute};
            const void *values[] = {query.get()};
            const auto attrs = adoptCF(CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1,
                &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
            if (!attrs) continue;
            const auto descriptor = adoptCF(CTFontDescriptorCreateWithAttributes(attrs.get()));
            if (!descriptor) continue;
            const auto match = adoptCF(CTFontDescriptorCreateMatchingFontDescriptor(descriptor.get(), nullptr));
            if (!match) continue;
            auto face = adoptCF(CTFontCreateWithFontDescriptor(match.get(), size, nullptr));
            if (face && nativeFontMatches(face.get(), key)) return face;
        }
    }
    return adoptCF(CTFontRef(nullptr));
}

static Specimen buildNativeSpecimen(const QString &source, const QString &rawName, const QString &renderFamily, qreal size) {
    Specimen specimen;
    const auto face = resolveSpecimenFace(rawName, renderFamily, size);
    if (!face) return specimen;
    const auto charset = adoptCF(CTFontCopyCharacterSet(face.get()));
    if (!charset) return specimen;
    auto clusters = specimenClusters(source, [&](uint cp) {
        return CFCharacterSetIsLongCharacterMember(charset.get(), cp);
    });
    const auto faceName = adoptCF(CTFontCopyPostScriptName(face.get()));
    const auto squareFace = adoptCF(CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, size, nullptr));
    if (!faceName || !squareFace || clusters.isEmpty()) return specimen;

    // Shaping can still substitute a font after a code-point coverage check.
    // Replace affected clusters and verify the line before drawing it.
    for (int pass = 0; pass < 3; ++pass) {
        QString text;
        QVector<CFRange> ranges;
        ranges.reserve(clusters.size());
        for (const auto &cluster : clusters) {
            ranges.append(CFRangeMake(text.size(), cluster.missing ? 1 : cluster.text.size()));
            if (cluster.missing) text.append(QChar(0x25A1));
            else text.append(cluster.text);
        }
        const auto string = cfFromQString(text);
        const auto attributed = adoptCF(CFAttributedStringCreateMutable(kCFAllocatorDefault, 0));
        if (!string || !attributed) return specimen;
        CFAttributedStringReplaceString(attributed.get(), CFRangeMake(0, 0), string.get());
        const auto span = CFRangeMake(0, text.size());
        CFAttributedStringSetAttribute(attributed.get(), span, kCTFontAttributeName, face.get());
        CFAttributedStringSetAttribute(attributed.get(), span, kCTForegroundColorFromContextAttributeName, kCFBooleanTrue);
        for (int i = 0; i < clusters.size(); ++i) {
            if (clusters[i].missing) CFAttributedStringSetAttribute(attributed.get(), ranges[i], kCTFontAttributeName, squareFace.get());
        }
        auto line = adoptCF(CTLineCreateWithAttributedString(attributed.get()));
        if (!line) return specimen;
        const auto runs = CTLineGetGlyphRuns(line.get());
        bool substituted = false;
        for (CFIndex i = 0; i < CFArrayGetCount(runs); ++i) {
            const auto run = static_cast<CTRunRef>(CFArrayGetValueAtIndex(runs, i));
            if (!CTRunGetGlyphCount(run)) continue;
            const auto attrs = CTRunGetAttributes(run);
            const auto runFace = static_cast<CTFontRef>(CFDictionaryGetValue(attrs, kCTFontAttributeName));
            const auto runName = adoptCF(runFace ? CTFontCopyPostScriptName(runFace) : nullptr);
            if (runName && CFEqual(faceName.get(), runName.get())) continue;
            const auto runRange = CTRunGetStringRange(run);
            const auto runEnd = runRange.location + runRange.length;
            auto it = std::lower_bound(ranges.cbegin(), ranges.cend(), runRange.location,
                [](const CFRange &range, CFIndex start) { return range.location + range.length <= start; });
            for (; it != ranges.cend() && it->location < runEnd; ++it) {
                auto &cluster = clusters[int(it - ranges.cbegin())];
                if (cluster.missing) continue;
                const auto codepoints = cluster.text.toUcs4();
                if (!std::any_of(codepoints.begin(), codepoints.end(), needsSpecimenGlyph)) continue;
                cluster.missing = true;
                substituted = true;
            }
        }
        if (!substituted) {
            specimen.line = decltype(specimen.line)(std::move(line));
            specimen.missing = missingSpecimenClusters(clusters);
            specimen.fontFound = true;
            return specimen;
        }
    }
    return specimen;
}

static void paintNativeSpecimen(QPainter &p, CTLineRef line, const QRect &rect, const QColor &color) {
    const qreal scale = p.device()->devicePixelRatioF();
    QImage image(int(std::ceil(rect.width() * scale)), int(std::ceil(rect.height() * scale)), QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) return;
    image.fill(Qt::transparent);
    const auto colorSpace = adoptCF(CGColorSpaceCreateDeviceRGB());
    const auto context = adoptCF(CGBitmapContextCreate(image.bits(), image.width(), image.height(), 8, image.bytesPerLine(),
        colorSpace.get(), kCGBitmapByteOrder32Host | kCGImageAlphaPremultipliedFirst));
    if (!context) return;
    CGContextScaleCTM(context.get(), scale, scale);
    CGContextSetShouldSmoothFonts(context.get(), false);
    CGContextSetRGBFillColor(context.get(), color.redF(), color.greenF(), color.blueF(), 1.0);
    CGContextSetTextMatrix(context.get(), CGAffineTransformIdentity);
    CGFloat ascent = 0, descent = 0;
    CTLineGetTypographicBounds(line, &ascent, &descent, nullptr);
    CGContextSetTextPosition(context.get(), 0, (rect.height() - ascent + descent) / 2);
    CTLineDraw(line, context.get());
    CGContextFlush(context.get());
    image.setDevicePixelRatio(scale);
    p.drawImage(rect.topLeft(), image);
}
