#include <QtCore/QDir>
#include <QtCore/QEventLoop>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>
#include <QtCore/QTimer>
#include <QtGui/qevent.h>
#include <QtGui/qpixmap.h>
#include <QtWidgets/qaction.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qwidget.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>

extern "C" void comboConstruct(void *, QWidget *) asm("__ZN9QComboBoxC1EP7QWidget");
extern "C" void comboItems(void *, int, const QStringList &) asm("__ZN9QComboBox11insertItemsEiRK11QStringList");
extern "C" int comboCurrent(void *) asm("__ZNK9QComboBox12currentIndexEv");
extern "C" QPixmap widgetGrab(QWidget *, const QRect &) asm("__ZN7QWidget4grabERK5QRect");
static QString s(const char *text) { return QString::fromUtf8(text); }
static void key(QWidget *w, int k) { QKeyEvent e(QEvent::KeyPress, k, Qt::NoModifier); QApplication::sendEvent(w, &e); }
static void settle(int ms) { QEventLoop loop; QTimer::singleShot(ms, &loop, &QEventLoop::quit); loop.exec(); }
static QAction *find(QMenu *menu, const char *name) {
    if (!menu) return nullptr;
    for (auto *item : menu->actions()) if (item->text().contains(s(name))) return item;
    return nullptr;
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (argc != 3 || QGuiApplication::platformName() != s("offscreen")) return 2;
    QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));
    const QString dir = QDir::homePath() + s("/Library/Application Support/ResolveFontSearchPicker");
    QDir().mkpath(dir);
    const QString configPath = dir + s("/config.json");
    QFile initialConfig(configPath);
    if (!initialConfig.open(QIODevice::WriteOnly)) return 6;
    initialConfig.write(R"({"customGroups":["封面标题","口播字幕","Social Clip"],"categoryOverrides":{"苹方-简":"custom:封面标题","Arial":"custom:口播字幕","Helvetica":"shouxie"}})");
    initialConfig.close();
    QTimer::singleShot(12000, [] { fprintf(stderr, "group UI test timed out\n"); _Exit(7); });
    if (!dlopen(argv[1], RTLD_NOW | RTLD_LOCAL)) return 3;
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.5, false);
    QWidget window;
    window.setGeometry(100,100,620,520);
    QWidget controls(&window);
    controls.setGeometry(0,0,590,440);
    alignas(64) unsigned char storage[2048];
    comboConstruct(storage, &controls);
    auto *combo = reinterpret_cast<QWidget *>(storage);
    combo->setGeometry(60,20,280,30);
    comboItems(storage,0,{s("Arial"),s("Helvetica"),s("Times New Roman"),s("Georgia"),s("Courier New"),s("Verdana"),s("PingFang SC"),s("Hiragino Sans GB"),s("Avenir"),s("Futura"),s("Menlo"),s("Monaco"),s("Tahoma"),s("Rockwell"),s("Baskerville"),s("Charter"),s("Optima"),s("Cochin"),s("Acy"),s("Phosphate")});
    window.show();
    settle(1800);
    key(combo, Qt::Key_Space);
    settle(40);
    QWidget *popup = nullptr;
    for (auto *w : QApplication::topLevelWidgets()) if (w->objectName() == s("ResolveFontSearchPopup")) popup = w;
    if (!popup) return 4;
    auto *edit = popup->findChild<QLineEdit *>(s("ResolveFontSearchEdit"));
    auto *list = popup->findChild<QWidget *>(s("ResolveFontSearchList"));
    if (!edit || !list) return 5;
    bool pass = true;
    const auto check = [&](bool ok, const char *message) {
        fprintf(stderr,"%s %s\n",ok ? "PASS" : "FAIL",message);
        pass &= ok;
    };
    const auto save = [&](QWidget *w, const char *name) {
        QPixmap image = widgetGrab(w, QRect(QPoint(), w->size()));
        check(image.save(s(argv[2]) + s("/") + s(name),"PNG"), name);
    };
    const auto rightClickFirst = [&] {
        const QPoint pos(95,15);
        QMouseEvent click(QEvent::MouseButtonPress, QPointF(pos), QPointF(list->mapToGlobal(pos)), Qt::RightButton, Qt::RightButton, Qt::NoModifier);
        QApplication::sendEvent(list, &click);
    };
    const auto menu = [] { return qobject_cast<QMenu *>(QApplication::activePopupWidget()); };
    const auto select = [](QMenu *m, QAction *a) {
        if (!m || !a) return;
        m->setActiveAction(a);
        key(m,Qt::Key_Return);
    };
    const int original = comboCurrent(storage);
    const auto snapshot = [&] {
        QFile config(configPath);
        if (!config.open(QIODevice::ReadOnly)) return QJsonObject{};
        return QJsonDocument::fromJson(config.readAll()).object();
    };
    const auto groupsOf = [&](const char *font) {
        return snapshot().value(s("groupMemberships")).toObject().value(s(font)).toArray();
    };
    const auto matches = [&](const char *query, const char *expected) {
        edit->setText(s(query));
        return edit->accessibleDescription().contains(s(expected));
    };
    const auto withGroupMenu = [&](auto operation) {
        QTimer::singleShot(30, [&] {
            auto *root = menu();
            auto *entry = find(root, "加入自定义组");
            auto *sub = entry ? entry->menu() : nullptr;
            auto *styles = find(root, "归类到风格分类");
            check(sub && styles && !find(styles->menu(), "口播字幕"), "custom groups have a separate right-click entry");
            if (!sub) { if (root) root->close(); return; }
            root->setActiveAction(entry);
            key(root, Qt::Key_Right);
            QTimer::singleShot(65, [&, root, sub] {
                check(sub->isVisible(), "the group checklist opens");
                if (sub->isVisible()) operation(root, sub);
                else root->close();
            });
        });
        rightClickFirst();
    };
    check(matches("封面标题 黑体", "苹方"), "a localized legacy membership preserves automatic style search");
    check(matches("封面标题 口播字幕", "未找到匹配字体"), "groups on different fonts do not match together");
    check(matches("PingFang SC", "苹方"), "font lookup still works before editing groups");
    withGroupMenu([&](QMenu *root, QMenu *sub) {
        auto *first = find(sub, "封面标题");
        auto *second = find(sub, "口播字幕");
        auto *third = find(sub, "Social Clip");
        check(first && first->isChecked() && second && !second->isChecked() && third && !third->isChecked(), "checkmarks reflect imported and unset memberships");
        if (first && second && third) {
            select(sub, second);
            const QPoint pt = sub->actionGeometry(third).center();
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(pt), QPointF(sub->mapToGlobal(pt)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, QPointF(pt), QPointF(sub->mapToGlobal(pt)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(sub, &press);
            QApplication::sendEvent(sub, &release);
            check(root->isVisible() && sub->isVisible() && first->isChecked() && second->isChecked() && third->isChecked(), "two existing groups can be checked without closing the menu");
            save(sub,"02-custom-groups-checked.png");
        }
        root->close();
    });
    check(groupsOf("PingFang SC").contains(s("口播字幕")) && groupsOf("PingFang SC").contains(s("Social Clip")), "both new memberships are persisted by font family");
    check(!snapshot().value(s("categoryOverrides")).toObject().contains(s("苹方-简")), "migration clears custom assignments from style overrides");
    check(matches("封面标题 口播字幕 黑体", "1 个匹配") && edit->accessibleDescription().contains(s("苹方")), "two groups and style return one row for the same font");
    save(popup, "03-combined-group-search.png");
    check(matches("Clip 黑体 PingFang", "苹方"), "search combines a word inside a group name, style and family");
    edit->setText(s("PingFang SC"));
    withGroupMenu([&](QMenu *root, QMenu *sub) {
        auto *legacy = find(sub,"封面标题");
        if (legacy) select(sub, legacy);
        check(legacy && !legacy->isChecked() && sub->isVisible(), "unchecking removes only the selected membership");
        root->close();
    });
    check(!groupsOf("苹方-简").contains(s("封面标题")) && groupsOf("PingFang SC").contains(s("口播字幕")), "unchecking also removes the old localized key without disturbing other groups");
    check(matches("封面标题 黑体", "未找到匹配字体"), "search reflects removal of the migrated membership");
    edit->setText(s("PingFang SC"));
    withGroupMenu([&](QMenu *root, QMenu *sub) {
        auto *create = find(sub,"新建分组");
        check(create != nullptr,"new group is available in the same submenu");
        save(root,"01-font-context-menu.png");
        if (create) select(sub, create);
        else root->close();
    });
    QTimer::singleShot(100, [&] {
        auto *dialog = QApplication::activeModalWidget();
        auto *input = dialog ? dialog->findChild<QLineEdit *>() : nullptr;
        check(input != nullptr, "the create-group dialog opens");
        if (input) input->setText(s("旁白花字"));
        if (dialog) QMetaObject::invokeMethod(dialog, "accept");
    });
    settle(230);
    check(groupsOf("PingFang SC").contains(s("旁白花字")), "new group immediately includes the current font");
    check(popup->isVisible() && edit->hasFocus() && edit->text() == s("PingFang SC"), "creating a group restores the search and its query");
    check(matches("旁白花字 口播字幕 黑体", "苹方"), "the new and previously selected groups can be searched together");
    check(matches("Helvetica 手写", "Helvetica"), "existing manual style overrides are kept");
    check(comboCurrent(storage) == original, "group editing never commits a different project font");
    edit->clear();
    settle(35);
    save(popup,"04-grouped-list.png");
    fflush(stderr);
    _Exit(pass ? 0 : 1);
}
