#include "../src/specimen_win.hpp"

#include <QtGui/QGuiApplication>

#include <cstdio>

using font_picker::WindowsSpecimenResult;

static bool checkFont(const QString &name, const QString &sample) {
    const auto ui = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    const WindowsSpecimenResult result = font_picker::buildWindowsSpecimen(sample, name, name, name, ui);
    if (!result.fontFound) {
        std::fprintf(stderr, "Expected installed font to resolve: %s\n", name.toUtf8().constData());
        return false;
    }
    return true;
}

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    const QString chinese = QString::fromUtf8("中文测试");
    if (!checkFont(QStringLiteral("Arial"), QStringLiteral("English")) ||
        !checkFont(QStringLiteral("Microsoft YaHei"), chinese) ||
        !checkFont(QString::fromUtf8("微软雅黑"), chinese) ||
        !checkFont(QString::fromUtf8("宋体"), chinese) ||
        !checkFont(QStringLiteral("SimSun"), chinese)) return 1;

    const auto ui = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    const auto arialChinese = font_picker::buildWindowsSpecimen(chinese, QStringLiteral("Arial"),
        QStringLiteral("Arial"), QStringLiteral("Arial"), ui);
    if (!arialChinese.fontFound || arialChinese.missing.isEmpty()) {
        std::fprintf(stderr, "Arial should resolve and report unsupported Chinese glyphs\n");
        return 1;
    }

    const auto absent = font_picker::buildWindowsSpecimen(QStringLiteral("sample"),
        QStringLiteral("Font Family That Does Not Exist 9F3A"),
        QStringLiteral("Font Family That Does Not Exist 9F3A"),
        QStringLiteral("Font Family That Does Not Exist 9F3A"), ui);
    if (absent.fontFound) {
        std::fprintf(stderr, "An uninstalled font was reported as installed\n");
        return 1;
    }
    std::puts("Windows specimen smoke test passed");
    return 0;
}
