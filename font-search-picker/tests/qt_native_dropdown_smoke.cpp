#include <QtCore/QEventLoop>
#include <QtCore/QTimer>
#include <QtGui/qevent.h>
#include <QtWidgets/qabstractitemview.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qwidget.h>
#include <CoreFoundation/CoreFoundation.h>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>

extern "C" void comboConstruct(void *, QWidget *) asm("__ZN9QComboBoxC1EP7QWidget");
extern "C" void comboItems(void *, int, const QStringList &) asm("__ZN9QComboBox11insertItemsEiRK11QStringList");
extern "C" int comboCurrent(void *) asm("__ZNK9QComboBox12currentIndexEv");
extern "C" void comboSet(void *, int) asm("__ZN9QComboBox15setCurrentIndexEi");
extern "C" QAbstractItemView *comboView(void *) asm("__ZNK9QComboBox4viewEv");
extern "C" void comboShowNative(void *) asm("__ZN9QComboBox9showPopupEv");

static void settle(int ms = 30) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

static void click(QWidget *widget, QPoint point, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    const QPointF screen(widget->mapToGlobal(point));
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), screen, Qt::LeftButton, Qt::LeftButton, modifiers);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), screen, Qt::LeftButton, Qt::NoButton, modifiers);
    QApplication::sendEvent(widget, &press);
    QApplication::sendEvent(widget, &release);
}

static void key(QWidget *widget, int code) {
    QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier);
    QApplication::sendEvent(widget, &event);
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (argc != 3 || QGuiApplication::platformName() != QLatin1String("offscreen")) return 2;
    if (!dlopen(argv[1], RTLD_NOW | RTLD_LOCAL)) return 3;
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.5, false);
    QWidget window;
    window.setGeometry(100, 100, 530, 480);
    alignas(64) unsigned char storage[2048];
    comboConstruct(storage, &window);
    auto *combo = reinterpret_cast<QWidget *>(storage);
    combo->setGeometry(40, 20, 230, 30);
    comboItems(storage, 0, {"Arial", "Helvetica", "Times New Roman", "Georgia", "Courier New", "Verdana", "PingFang SC",
                            "Avenir", "Futura", "Menlo", "Monaco", "Tahoma", "Rockwell", "Baskerville", "Charter", "Optima", "Cochin", "Acy", "Phosphate"});
    comboSet(storage, 0);
    auto *view = comboView(storage);
    window.show();
    settle(100);
    bool pass = true;
    const auto check = [&](bool ok, const char *message) {
        fprintf(stderr, "%s %s\n", ok ? "PASS" : "FAIL", message);
        pass &= ok;
    };
    const auto picker = []() -> QWidget * {
        for (auto *w : QApplication::topLevelWidgets()) {
            if (w->isVisible() && w->objectName() == QLatin1String("ResolveFontSearchPopup")) return w;
        }
        return nullptr;
    };
    const QPoint arrow(combo->width() - 10, combo->height() / 2);
    const auto optionClick = [&] { click(combo, arrow, Qt::AltModifier); settle(); };

    optionClick();
    check(view->isVisible() && !picker(), "Option-click opens only the native font dropdown");
    // Let Qt clear its opening-click release guard before choosing a row.
    settle(QApplication::doubleClickInterval() + 100);
    const QModelIndex row = view->model()->index(2, 0, view->rootIndex());
    const QPoint rowCenter = view->visualRect(row).center();
    check(view->viewport()->rect().contains(rowCenter), "the requested native font row is visible");
    click(view->viewport(), rowCenter);
    settle();
    check(comboCurrent(storage) == 2, "a native mouse selection survives releasing Option before the click");
    check(!view->isVisible() && !picker(), "the plugin stays closed after a native mouse selection");
    if (auto *p = picker()) p->close();

    optionClick();
    check(view->isVisible() && !picker(), "the native dropdown can reopen after selection");
    key(view, Qt::Key_Down);
    key(view, Qt::Key_Return);
    settle();
    check(comboCurrent(storage) == 3 && !view->isVisible() && !picker(), "Down and Return commit the native list selection");
    if (auto *p = picker()) p->close();

    optionClick();
    key(view, Qt::Key_Escape);
    settle();
    check(comboCurrent(storage) == 3 && !view->isVisible() && !picker(), "Escape cancels the native list without opening the picker");
    click(combo, arrow);
    settle();
    check(picker() && comboCurrent(storage) == 3, "the next normal click opens the plugin with the committed native font");
    if (auto *p = picker()) p->close();

    key(combo, Qt::Key_Space);    // Queue the plug-in popup, then let the host open one first.
    comboShowNative(storage);
    settle();
    check(view->isVisible() && !picker(), "a queued picker request yields to a native popup that opens first");
    fflush(stderr);
    _Exit(pass ? 0 : 1);
}
