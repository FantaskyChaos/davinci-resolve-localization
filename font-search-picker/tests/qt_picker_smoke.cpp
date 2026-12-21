#include <QtWidgets/qapplication.h>
#include <QtWidgets/qwidget.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qabstractbutton.h>
#include <QtCore/QLocale>
#include <QtCore/QTimer>
#include <QtCore/QEventLoop>
#include <QtCore/QStringList>
#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QFile>
#include <QtGui/qfontdatabase.h>
#include <QtGui/qevent.h>
#include <QtGui/qpixmap.h>
#include <cstdio>
#include <QtGui/qaccessible.h>
#include <cstdlib>
#include <dlfcn.h>
#include <CoreFoundation/CoreFoundation.h>
extern "C" void comboConstruct(void *, QWidget *) asm("__ZN9QComboBoxC1EP7QWidget");
extern "C" void comboItems(void *, int, const QStringList &) asm("__ZN9QComboBox11insertItemsEiRK11QStringList");
extern "C" int comboCurrent(void *) asm("__ZNK9QComboBox12currentIndexEv");
extern "C" void comboSet(void *, int) asm("__ZN9QComboBox15setCurrentIndexEi");
extern "C" void stackConstruct(void *, QWidget *) asm("__ZN14QStackedWidgetC1EP7QWidget");
extern "C" int stackAdd(void *, QWidget *) asm("__ZN14QStackedWidget9addWidgetEP7QWidget");
extern "C" void stackSet(void *, int) asm("__ZN14QStackedWidget15setCurrentIndexEi");
extern "C" void plainTextConstruct(void *, QWidget *) asm("__ZN14QPlainTextEditC1EP7QWidget");
extern "C" void plainTextSet(void *, const QString &) asm("__ZN14QPlainTextEdit12setPlainTextERK7QString");
extern "C" QPixmap widgetGrab(QWidget *, const QRect &) asm("__ZN7QWidget4grabERK5QRect");
static QString s(const char *a) { return QString::fromUtf8(a); }
static void key(QWidget *w, int k) { QKeyEvent e(QEvent::KeyPress, k, Qt::NoModifier); QApplication::sendEvent(w,&e); }
int main(int argc, char **argv) {
 if (argc != 3 && argc != 4) return 2;
 const bool verifyRestart = argc == 4 && s(argv[3]) == s("verify-remembered-mode");
 QApplication app(argc, argv);
 if (QGuiApplication::platformName() != s("offscreen")) return 5;
 QLocale::setDefault(QLocale(QLocale::Chinese, QLocale::China));
 const QString configDir = QDir::homePath() + s("/Library/Application Support/ResolveFontSearchPicker");
 QDir().mkpath(configDir);
 const QString configPath = configDir + s("/config.json");
 if (!verifyRestart) {
   QFile config(configPath);
   if (!config.open(QIODevice::WriteOnly)) return 6;
   config.write(R"({"customGroups":["标题专用"],"categoryOverrides":{"Arial":"custom:标题专用","Source Han Sans CN":"custom:标题专用"}})");
 }
 if (!dlopen(argv[1], RTLD_NOW | RTLD_LOCAL)) { fprintf(stderr,"%s\n",dlerror()); return 3; }
 // The offscreen Qt dispatcher does not service the macOS main dispatch queue.
 // Let the release dylib's constructor install its event filter on that queue.
 CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.5, false);
 const QString dir = s(argv[2]);
 QWidget window;
 window.setWindowTitle(s("字体快速搜索 · 独立验证"));
 window.setGeometry(100,100,620,520);
 window.setStyleSheet(s("QWidget { background: #18181b; color: #e2e2e4; } QComboBox { padding: 4px 8px; background: #29292d; border: 1px solid #55555f; }"));
 QWidget controls(&window);
 controls.setGeometry(0,0,590,440);
 QLabel label(s("字体"), &controls);
 label.setGeometry(20,20,40,32);
 alignas(64) unsigned char storage[2048];
 comboConstruct(storage, &controls);
 auto *combo = reinterpret_cast<QWidget *>(storage);
 combo->setGeometry(68,20,280,32);
 QWidget editors(&controls);
 editors.setGeometry(54,60,410,155);
 alignas(64) unsigned char textStorage[2048];
 plainTextConstruct(textStorage, &editors);
 auto *content = reinterpret_cast<QWidget *>(textStorage);
 content->setObjectName(s("StyledText"));
 plainTextSet(textStorage, s("重庆重庆 Vlog · 第 03 集"));
 content->setGeometry(14,5,350,82);
 QLineEdit unrelated(&window);
 unrelated.setObjectName(s("StyledText"));
 unrelated.setText(s("别的文本框内容"));
 unrelated.setGeometry(65,460,350,32);
 QStringList fonts = QFontDatabase().families();
 fonts << s("PFanHuTuTi") << s("miaobijiashuti") << s("AcademyEngravedLetPlain")
       << s("苹方-简") << s("ResolvePickerUninstalledFaceQzx");
 if (!fonts.contains(s("Noto Serif JP"))) fonts << s("Noto Serif JP");
 // Keep a Chinese fallback in the fixture on systems without Source Han.
 if (!fonts.contains(s("Source Han Sans CN"))) fonts << s("思源黑体 CN");
 fonts.removeDuplicates();
 const int original = fonts.indexOf(s("Helvetica"));
 comboItems(storage, 0, fonts);
 comboSet(storage, original);
 window.show();
 fprintf(stderr,"fixture fonts=%d original=%d\n", int(fonts.size()),original);
 QWidget *popup = nullptr;
 QLineEdit *edit = nullptr;
 auto shot = [&](const char *file) { if (!popup || !popup->isVisible()) return; QPixmap img = widgetGrab(popup, QRect(QPoint(), popup->size())); fprintf(stderr,"capture %s %d\n",file,img.save(dir + s("/") + s(file),"PNG")); };
 auto open = [&] {
   key(combo,Qt::Key_Space);
   QEventLoop settle;
   QTimer::singleShot(25, &settle, &QEventLoop::quit);
   settle.exec();
   for(auto *w: QApplication::topLevelWidgets()) {
     if(w->objectName()==s("ResolveFontSearchPopup")) popup=w;
   }
   if (popup) edit=popup->findChild<QLineEdit *>(s("ResolveFontSearchEdit"));
 };

 int failures = 0;
 auto check = [&](bool condition, const char *name) {
   fprintf(stderr, "%s %s\n", condition ? "PASS" : "FAIL", name);
   if (!condition) ++failures;
 };
 auto current = [&] { return fonts.value(comboCurrent(storage)); };
 auto originalIsSelected = [&] { return comboCurrent(storage) == original; };
 auto canReadCandidate = [&](const char *name) {
   auto *accessible = QAccessible::queryAccessibleInterface(edit);
   return accessible && accessible->text(QAccessible::Name) == s("搜索字体") &&
          accessible->text(QAccessible::Description).contains(s(name));
 };
 auto rememberedMode = [&] {
   QFile file(configPath);
   if (!file.open(QIODevice::ReadOnly)) return QJsonValue();
   return QJsonDocument::fromJson(file.readAll()).object().value(s("specimenMode"));
 };
 auto shortcut = [](QWidget *widget, bool repeated = false) {
   QKeyEvent event(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier, QString(), repeated);
   QApplication::sendEvent(widget, &event);
 };
 if (verifyRestart) {
   QTimer::singleShot(1200, &window, [&] {
     plainTextSet(textStorage, s("再见 2026"));
     open();
     if (!edit) _Exit(4);
     auto *toggle = popup->findChild<QAbstractButton *>(s("ResolveFontSpecimenToggle"));
     edit->setText(s("Arial"));
     check(toggle && toggle->isChecked() && edit->hasFocus() && canReadCandidate("再、见"),
           "a fresh process restores specimen mode and reads its own current text");
     shot("10-specimen-mode-after-restart.png");
     fflush(stderr);
     _Exit(failures ? 1 : 0);
   });
   return app.exec();
 }
 QTimer::singleShot(3400,Qt::PreciseTimer,&window,[&] {
   open(); if (!edit) { fprintf(stderr,"no popup\n"); _Exit(4); }
   check(edit->hasFocus(), "search receives focus");
   const auto *mark = popup->findChild<QWidget *>(s("ResolveFontPickerDirtyFishMark"));
   const auto *list = popup->findChild<QWidget *>(s("ResolveFontSearchList"));
   check(mark && list && mark->isVisible() && mark->size() == QSize(18, 18) &&
         mark->parentWidget()->geometry().top() > list->geometry().bottom(), "author mark stays inside the existing footer");
   check(mark && mark->focusPolicy() == Qt::NoFocus && mark->testAttribute(Qt::WA_TransparentForMouseEvents),
         "author mark never intercepts mouse or keyboard input");
   shot("01-open.png");
   edit->setText(s("sy"));
 });
 QTimer::singleShot(4800,Qt::PreciseTimer,&window,[&] {
   if (!popup->isVisible()) {
     open();
     edit->setText(s("sy"));
   }
   check(popup->isVisible(), "pinyin results are visible");
   check(originalIsSelected(), "typing sy does not modify current font");
   check(canReadCandidate("思源"), "Chinese pinyin ranks Source Han first and exposes the highlight to accessibility");
   shot("02-pinyin.png");
   key(edit,Qt::Key_Return);
   check(!popup->isVisible() && (current().startsWith(s("思源")) || current().startsWith(s("Source Han"))),
         "Enter confirms Source Han");
   comboSet(storage, original); open(); edit->setText(s("zzqqxx00"));
 });
 QTimer::singleShot(5100,Qt::PreciseTimer,&window,[&] {
   key(edit,Qt::Key_Return);
   check(popup->isVisible() && edit->hasFocus() && originalIsSelected(), "Enter keeps an empty result open for correction");
   check(canReadCandidate("未找到匹配字体"), "no results exposed to accessibility");
   shot("03-empty.png");
   edit->setText(s("tnr"));
 });
 QTimer::singleShot(5450,Qt::PreciseTimer,&window,[&] {
   check(canReadCandidate("Times New Roman"), "English acronym keeps Times New Roman first");
   key(edit,Qt::Key_Down);
 });
 QTimer::singleShot(5750,Qt::PreciseTimer,&window,[&] {
   check(!originalIsSelected(), "arrow key starts a live preview");
   edit->setText(s(""));
   check(originalIsSelected(), "clearing search restores original immediately");
   edit->setText(s("tnr")); key(edit,Qt::Key_Down); edit->setText(s("zzqqxx00"));
 });
 QTimer::singleShot(6050,Qt::PreciseTimer,&window,[&] {
   check(originalIsSelected(), "no matches cancel a pending preview");
   edit->setText(s("tnr")); key(edit,Qt::Key_Down);
 });
 QTimer::singleShot(6350,Qt::PreciseTimer,&window,[&] {
   check(!originalIsSelected(), "preview is active before Escape");
   key(edit,Qt::Key_Escape);
   check(!popup->isVisible() && originalIsSelected(), "Escape restores original font");
   open(); edit->setText(s("tnr")); key(edit,Qt::Key_Down);
 });
 QTimer::singleShot(6650,Qt::PreciseTimer,&window,[&] {
   check(!originalIsSelected(), "preview is active before popup hide");
   popup->hide();
   check(originalIsSelected(), "hiding popup restores original font");
   open(); edit->setText(s("tnr")); key(edit,Qt::Key_Return);
   check(!popup->isVisible() && current() == s("Times New Roman"), "Enter commits the selected candidate");
   comboSet(storage, original); open();
   auto *toggle = popup->findChild<QAbstractButton *>(s("ResolveFontSpecimenToggle"));
   if (!toggle) _Exit(7);
   check(!toggle->isChecked(), "a config without a saved mode defaults to font names");
   check(toggle->toolTip().contains(s("Tab")), "the existing button advertises the Tab shortcut");
   edit->setText(s("siyuan 黑体"));
   check(canReadCandidate("思源") || canReadCandidate("Source Han Sans"), "full pinyin combines with Chinese style");
   edit->setText(s("noto serif jp"));
   check(canReadCandidate("Noto Serif JP"), "all three English terms identify Noto Serif JP");
   edit->setText(s("标题专用 arial"));
   check(canReadCandidate("Arial"), "custom group name combines with font name");
   if (fonts.contains(s("Source Han Sans CN"))) {
     edit->setText(s("标题专用 黑体"));
     check(canReadCandidate("思源") || canReadCandidate("Source Han Sans"), "custom group and automatic style both remain searchable");
   }
   edit->setText(s("标题专用 helvetica"));
   check(canReadCandidate("未找到匹配字体"), "terms from separate rows do not leak across results");
   edit->setText(s("Arial"));
   shortcut(edit);
   check(rememberedMode().isBool() && rememberedMode().toBool(), "the shortcut saves specimen mode in local settings");
   shortcut(edit, true);
   check(toggle->isChecked(), "holding the shortcut does not toggle repeatedly");
   check(toggle->isChecked() && edit->hasFocus() && edit->text() == s("Arial"), "sample switch keeps query and search focus");
   check(originalIsSelected() && content->property("plainText").toString() == s("重庆重庆 Vlog · 第 03 集"), "sample switch changes neither font family nor Styled Text");
   check(canReadCandidate("缺 4 字") && canReadCandidate("重、庆、第、集"), "Arial flags distinct missing graphemes in actual Styled Text");
   shot("04-specimen-missing.png");
   edit->setText(s("PingFang SC"));
   check((canReadCandidate("苹方-简") || canReadCandidate("PingFang")) && !canReadCandidate("缺 ") && !canReadCandidate("无法检查"), "PingFang covers the mixed current text");
   shot("05-specimen-covered.png");
   key(edit,Qt::Key_Escape);
   plainTextSet(textStorage, s("   ")); open(); edit->setText(s("Arial"));
   check(toggle->isChecked(), "reopening remembers specimen mode");
   check(canReadCandidate("当前文本框没有文字") && !canReadCandidate("缺 ") && !canReadCandidate("无法检查"),
         "blank Styled Text leaves the font names visible without a fallback sample or missing glyph badge");
   shot("06-empty-text-box.png");
   key(edit,Qt::Key_Escape);
   content->hide(); open(); edit->setText(s("Arial"));
   check(canReadCandidate("未读取到当前文本框") && !canReadCandidate("缺 "),
         "an unavailable editor does not preview another panel's text");
   key(edit,Qt::Key_Escape);
   content->show();
   content->setObjectName(QString());
   const QString longText = s("春日的一些好消息正在路上") + QString(16, QLatin1Char('A')) + s("雪");
   plainTextSet(textStorage, longText);
   open(); edit->setText(s("Arial"));
   check(canReadCandidate("春、日") && !canReadCandidate("雪") && content->property("plainText").toString() == longText,
         "preview reads the neighboring multiline editor, checks only the excerpt, and leaves the complete text unchanged");
   edit->setText(s("PingFang SC"));
   shot("08-current-text-excerpt.png");
   key(edit,Qt::Key_Escape);
   plainTextSet(textStorage, s("新片 Aa 123"));
   open();
   edit->setText(s("Academy Engraved LET"));
   check(canReadCandidate("Academy Engraved LET") && canReadCandidate("新、片"),
         "Academy Engraved LET previews the new text");
   edit->setText(s("AcademyEngravedLetPlain"));
   check(canReadCandidate("AcademyEngravedLetPlain") && canReadCandidate("新、片"),
         "exact PostScript name resolves the same installed face");
   edit->setText(s("苹方-简"));
   check(canReadCandidate("苹方-简") && !canReadCandidate("缺 ") && !canReadCandidate("无法检查"),
         "localized PingFang alias covers the new text");
   shot("09-current-text-reopened.png");
   edit->setText(s("ResolvePickerUninstalledFaceQzx"));
   check(canReadCandidate("ResolvePickerUninstalledFaceQzx") && canReadCandidate("无法检查"),
         "an uninstalled face cannot borrow another font's coverage");
   edit->setText(s("Arial"));
   shortcut(edit);
   check(!toggle->isChecked() && edit->hasFocus() && edit->text() == s("Arial") && rememberedMode().isBool() && !rememberedMode().toBool(),
         "pressing Tab again restores names mode and preserves the query and focus");
   key(edit,Qt::Key_Escape);
   check(!popup->isVisible() && originalIsSelected(), "Escape closes the picker and restores the original font after changing modes");
   shortcut(&unrelated);
   QCoreApplication::processEvents();
   check(!popup->isVisible() && !rememberedMode().toBool(), "the shortcut is inactive in a host text box");
   open();
   check(popup->isVisible() && !toggle->isChecked() && originalIsSelected(), "reopening remembers names mode");
   QKeyEvent formerShortcut(QEvent::KeyPress, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier, s("P"));
   QApplication::sendEvent(edit, &formerShortcut);
   check(!toggle->isChecked(), "the former multi-key shortcut no longer switches mode");
   toggle->setFocus(Qt::OtherFocusReason);
   shortcut(toggle);
   check(toggle->isChecked() && edit->hasFocus(), "Tab also works when the button has keyboard focus");
   toggle->click();
   check(!toggle->isChecked() && edit->hasFocus() && !rememberedMode().toBool(), "the existing button still switches back to names");
   edit->setText(s("PFanHuTuTi 手写"));
   check(canReadCandidate("胡涂体"), "PFanHuTuTi uses its Chinese name and lands in handwriting");
   shot("07-chinese-font-classification.png");
   edit->setText(s("PFanHuTuTi 英文"));
   check(canReadCandidate("未找到匹配字体"), "PFanHuTuTi is excluded from English group");
   edit->setText(s("miaobijiashuti 英文"));
   check(canReadCandidate("未找到匹配字体"), "another Latin-named Chinese font is excluded from English group");
   edit->setText(s("miaobijiashuti"));
   check(canReadCandidate("妙笔嘉淑体"), "another Latin-named Chinese font uses its system alias");
   edit->setText(s("Helvetica 英文"));
   check(canReadCandidate("Helvetica"), "Helvetica stays in English group");
   if (fonts.contains(s("Arial Unicode MS"))) {
     edit->setText(s("Arial Unicode MS 其他中文"));
     check(canReadCandidate("Arial Unicode MS"), "multilingual Arial Unicode MS matches its Chinese group");
     edit->setText(s("Arial Unicode MS 英文"));
     check(canReadCandidate("未找到匹配字体"), "multilingual Arial Unicode MS is excluded from the English group");
   }
   if (fonts.contains(s("Ark Pixel 10px proportional zh_cn"))) {
     edit->setText(s("Ark Pixel 10px proportional zh_cn 其他中文"));
     check(canReadCandidate("Ark Pixel 10px proportional zh_cn"), "the small Ark Pixel zh_cn face matches its Chinese group");
     edit->setText(s("Ark Pixel 10px proportional zh_cn 英文"));
     check(canReadCandidate("未找到匹配字体"), "the small Ark Pixel zh_cn face is excluded from the English group");
   }
   key(edit,Qt::Key_Escape);
   alignas(64) unsigned char stackStorage[2048];
   stackConstruct(stackStorage, &window);
   auto *stack = reinterpret_cast<QWidget *>(stackStorage);
   stack->setGeometry(0,0,590,440);
   plainTextSet(textStorage, s("字幕试字"));
   stackAdd(stackStorage, &editors);
   stackAdd(stackStorage, &controls);
   stackSet(stackStorage, 1);
   stack->show();
   QCoreApplication::processEvents();
   open();
   edit->setText(s("Arial"));
   toggle->click();
   check(combo->isVisible() && !content->isVisible() && canReadCandidate("字、幕、试") &&
         !canReadCandidate("未读取到当前文本框"), "Track previews the hidden Subtitle page in the same stack");
   check(toggle->isChecked() && rememberedMode().toBool(), "the existing button can enable and persist trial text for the next process");
   fflush(stderr); _Exit(failures ? 1 : 0);
 });
 return app.exec();
}
