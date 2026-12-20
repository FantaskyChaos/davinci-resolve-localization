// Exercise CoreText with the host's Qt libraries and no GUI platform loaded.
#include "../src/font_search_picker.cpp"
#include <cstdio>
using namespace font_picker;

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    buildFontLocaleMapsOnce();
    const auto sample = QString::fromUtf8("中文 Aa 123");
    const auto collection = adoptCF(CTFontCollectionCreateFromAvailableFonts(nullptr));
    if (!collection) return 1;
    const auto descriptors = adoptCF(CTFontCollectionCreateMatchingFontDescriptors(collection.get()));
    if (!descriptors) return 1;
    QSet<QString> families;
    QStringList unresolved;
    for (CFIndex i = 0; i < CFArrayGetCount(descriptors.get()); ++i) {
        const auto desc = static_cast<CTFontDescriptorRef>(CFArrayGetValueAtIndex(descriptors.get(), i));
        const auto attr = adoptCF(static_cast<CFStringRef>(CTFontDescriptorCopyAttribute(desc, kCTFontFamilyNameAttribute)));
        const QString family = cfToQString(attr.get()).trimmed();
        if (family.isEmpty() || families.contains(family)) continue;
        families.insert(family);
        const auto specimen = buildNativeSpecimen(sample, family, family, 16);
        if (!specimen.fontFound || !specimen.line || CTLineGetGlyphCount(specimen.line.get()) == 0) unresolved.append(family);
    }
    unresolved.sort();
    for (const auto &family : unresolved) fprintf(stderr, "Unresolved: %s\n", family.toUtf8().constData());
    fprintf(stderr, "%d/%d CoreText families shaped the default sample\n", int(families.size() - unresolved.size()), int(families.size()));
    bool pass = !families.isEmpty() && unresolved.isEmpty();
    struct Case { const char *name; int missing; bool optional; };
    const Case cases[] = {
        {"字小魂萌趣小鱼体(商用需授权)", 0, true}, {"字小魂青青子吟体(商用需授权)", 0, true},
        {"字小魂秀竹手书(商用需授权)", 0, true}, {"Abduction2000", 2, true}, {"Academy Engraved LET", 2, false}, {"Acy", 0, true},
        {"苹方-简", 0, false}, {"AcademyEngravedLetPlain", 2, false}, {"ResolvePickerUninstalledFaceQzx", -1, false}
    };
    for (const auto &item : cases) {
        const QString name = QString::fromUtf8(item.name);
        if (item.optional && !g_localeMaps.byName.contains(fontLookupKey(name))) {
            fprintf(stderr, "SKIP %s is not in the local font catalog\n", item.name);
            continue;
        }
        const auto entry = buildFontEntry(0, name);
        const auto specimen = buildNativeSpecimen(sample, name, entry.renderFamily, 16);
        const int missing = specimen.fontFound ? int(specimen.missing.size()) : -1;
        const bool correct = missing == item.missing;
        fprintf(stderr, "%s %s (missing=%d, expected=%d)\n", correct ? "PASS" : "FAIL", item.name, missing, item.missing);
        pass &= correct;
    }
    const QString cluster = QString::fromUtf8("é");
    const QString emoji = QString::fromUtf8("👩‍💻");
    const auto accentExcerpt = specimenExcerpt(QString(23, QLatin1Char('A')) + cluster + QStringLiteral("tail"));
    const auto emojiExcerpt = specimenExcerpt(QString(23, QLatin1Char('B')) + emoji + QStringLiteral("tail"));
    const auto spaces = specimenExcerpt(QStringLiteral(" ") + QChar(9) + QString::fromUtf8("开始") + QChar(10) + QString::fromUtf8("   下一行 "));
    const bool excerptPass = accentExcerpt == QString(23, QLatin1Char('A')) + cluster &&
        emojiExcerpt == QString(23, QLatin1Char('B')) + emoji && spaces == QString::fromUtf8("开始 下一行");
    if (!excerptPass) fprintf(stderr, "Accent: %s | Emoji: %s | Spaces: %s\n", accentExcerpt.toUtf8().constData(),
        emojiExcerpt.toUtf8().constData(), spaces.toUtf8().constData());
    fprintf(stderr, "%s excerpt preserves combining characters and emoji and normalizes whitespace\n", excerptPass ? "PASS" : "FAIL");
    pass &= excerptPass;
    const auto makeCharset = [](const QString &glyphs) {
        const auto string = cfFromQString(glyphs);
        return adoptCF(CFCharacterSetCreateWithCharactersInString(kCFAllocatorDefault, string.get()));
    };
    const auto check = [&](bool condition, const char *message) {
        fprintf(stderr, "%s %s\n", condition ? "PASS" : "FAIL", message);
        pass &= condition;
    };
    const auto latin = makeCharset(QStringLiteral("AaZz123"));
    const auto shared = makeCharset(QString::fromUtf8("AaZz123中文天地山人大小一二三あア한"));
    const auto simplified = makeCharset(QString::fromUtf8("AaZz123中文字体设计汉语简体这句话怎么说请帮我打开网页书写あア한"));
    const auto traditional = makeCharset(QString::fromUtf8("AaZz123中文字體設計漢語繁體這句話怎麼說請幫我打開網頁書寫あア한"));
    check(!hasChineseGlyphCoverage(latin.get(), true), "a zh label alone is insufficient for a Latin-only character set");
    check(!hasChineseGlyphCoverage(shared.get(), false), "a handful of shared characters alone is insufficient");
    check(hasChineseGlyphCoverage(shared.get(), true), "a Chinese regional face with basic coverage qualifies");
    check(hasChineseGlyphCoverage(simplified.get(), false), "simplified Chinese qualifies alongside Latin, kana and Hangul");
    check(hasChineseGlyphCoverage(traditional.get(), false), "traditional Chinese qualifies alongside Latin, kana and Hangul");

    const auto expectCategory = [&](const QString &name, bool chinese, bool required) {
        if (!required && !g_localeMaps.byName.contains(fontLookupKey(name))) return;
        const auto entry = buildFontEntry(0, name);
        const bool matches = entry.isChinese == chinese && (entry.autoCategory != QLatin1String(kCatEnglish)) == chinese;
        fprintf(stderr, "%s %s -> %s\n", matches ? "PASS" : "FAIL", name.toUtf8().constData(), entry.autoCategory.toUtf8().constData());
        pass &= matches;
    };
    expectCategory(QStringLiteral("Helvetica"), false, true);
    expectCategory(QStringLiteral("Arial Unicode MS"), true, true);
    expectCategory(QStringLiteral("Fusion Pixel 12px Monospaced"), true, false);
    expectCategory(QStringLiteral("Fusion-Pixel-12px-Monospaced-Regular"), true, false);
    int arkChinese = 0;
    for (const auto &family : families) {
        if (!family.startsWith(QLatin1String("Ark Pixel ")) || !hasChineseLanguageToken(family)) continue;
        ++arkChinese;
        expectCategory(family, true, true);
    }
    fprintf(stderr, "Checked %d installed Chinese Ark Pixel families\n", arkChinese);
    const auto unicodeName = QStringLiteral("Arial Unicode MS");
    g_config.categoryOverrides.insert(unicodeName, QLatin1String(kCatEnglish));
    const auto manuallyGrouped = buildFontEntry(0, unicodeName);
    check(manuallyGrouped.isChinese && manuallyGrouped.category == QLatin1String(kCatEnglish), "manual group overrides the automatic Chinese style");
    PickerConfig original;
    const auto v1 = QJsonDocument::fromJson(R"({
        "customGroups":["标题","旁白"],
        "categoryOverrides":{"苹方-简":"custom:标题","Helvetica":"shouxie"}
    })").object();
    mergeGroupConfig(original, v1);
    check(original.groupMemberships.value(QString::fromUtf8("苹方-简")) == QStringList{QString::fromUtf8("标题")} &&
          original.categoryOverrides.size() == 1, "legacy imports move group membership into its own field");
    addGroupMembership(original, QStringLiteral("PingFang SC"), QString::fromUtf8("旁白"));
    const auto v2 = QJsonDocument::fromJson(R"({
        "groupMemberships":{"PingFang SC":["封面","旁白","旁白"]}
    })").object();
    mergeGroupConfig(original, v2);
    QJsonObject output;
    writeGroupConfig(output, original);
    PickerConfig reloaded;
    mergeGroupConfig(reloaded, QJsonDocument::fromJson(QJsonDocument(output).toJson()).object());
    check(reloaded.customGroups == original.customGroups && reloaded.groupMemberships == original.groupMemberships &&
          reloaded.categoryOverrides == original.categoryOverrides && reloaded.groupMemberships.value(QStringLiteral("PingFang SC")).size() == 2,
          "multi-group export and reload preserve memberships and overrides without duplicate groups");
    original.collapsedGroups.append(customCategoryId(QString::fromUtf8("标题")));
    replaceGroupName(original, QString::fromUtf8("标题"), QString::fromUtf8("封面"));
    check(!original.customGroups.contains(QString::fromUtf8("标题")) &&
          original.groupMemberships.value(QString::fromUtf8("苹方-简")).contains(QString::fromUtf8("封面")) &&
          original.collapsedGroups.contains(customCategoryId(QString::fromUtf8("封面"))), "renaming into an existing group merges memberships and preserves the collapsed state");
    replaceGroupName(original, QString::fromUtf8("封面"));
    check(!original.groupMemberships.contains(QString::fromUtf8("苹方-简")) &&
          original.groupMemberships.value(QStringLiteral("PingFang SC")) == QStringList{QString::fromUtf8("旁白")} &&
          original.categoryOverrides.value(QStringLiteral("Helvetica")) == QLatin1String(kCatShouxie),
          "deleting a group leaves other memberships and manual styles untouched");
    return pass ? 0 : 1;
}
