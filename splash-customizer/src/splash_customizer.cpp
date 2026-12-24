#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>
#include <QtCore/QMetaObject>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QRect>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/qbrush.h>
#include <QtGui/qcolor.h>
#include <QtGui/qdesktopservices.h>
#include <QtGui/qfont.h>
#include <QtGui/qimage.h>
#include <QtGui/qimagereader.h>
#include <QtGui/qmovie.h>
#include <QtGui/qpainter.h>
#include <QtGui/qpainterpath.h>
#include <QtGui/qpixmap.h>
#include <QtWidgets/qaction.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qdialog.h>
#include <QtWidgets/qfiledialog.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qmessagebox.h>
#include <QtWidgets/qwidget.h>

#if __has_include(<QtWidgets/qsplashscreen.h>)
#include <QtWidgets/qsplashscreen.h>
#else
class QSplashScreen : public QWidget {
public:
    void setPixmap(const QPixmap &pixmap);
    const QPixmap pixmap() const;
    void repaint();
};
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cwchar>
#include <mutex>
#include <string>
#include <vector>
#else
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <unistd.h>
#endif

namespace {

struct SplashConfig {
    bool enabled = true;
    QString imagePath;
    bool leftGradient = true;
    bool cutoutMode = true; // Auto-preserve transparent pop-out PNG silhouette
    double gradientStrength = 0.85;
};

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

static bool g_installed = false;
static int g_configRevision = 1;
static void writeDiag(const char *msg);

static QHash<QWidget *, QPixmap> &originalPixmaps() {
    static QHash<QWidget *, QPixmap> map;
    return map;
}

static QPixmap &cachedReferenceOriginal() {
    static QPixmap ref;
    return ref;
}

static QSet<QPaintDevice *> &knownSplashDevices() {
    static QSet<QPaintDevice *> set;
    return set;
}

static QHash<QPaintDevice *, QPointer<QWidget>> &knownSplashWidgets() {
    static QHash<QPaintDevice *, QPointer<QWidget>> map;
    return map;
}

struct CachedComposedSplash {
    int revision = -1;
    qint64 origKey = 0;
    QSize origSize;
    QPixmap pixmap;
};

static CachedComposedSplash &splashCache() {
    static CachedComposedSplash c;
    return c;
}

struct DecodedApngFrame {
    QImage image;
    int delayMs = 50;
};

struct SplashAnimState {
    QPointer<QMovie> movie;
    QPointer<QTimer> apngTimer;
    std::vector<DecodedApngFrame> apngFrames;
    int apngIndex = 0;
    bool isApngMode = false;
    bool apngLoading = false;
    QString loadedPath;
    int cacheRev = -1;
    QSize cacheOrigSize;
    QHash<int, QPixmap> frameCache;
};

static SplashAnimState &animState() {
    static SplashAnimState s;
    return s;
}

static QPointer<QDialog> &activePreviewDialog() {
    static QPointer<QDialog> dlg;
    return dlg;
}

static uint32_t readBE32(const uint8_t *p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

static void writeBE32(uint8_t *p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

static uint32_t pngCrc32(const uint8_t *data, size_t len) {
    static uint32_t table[256] = {};
    static bool initialized = false;
    if (!initialized) {
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
            }
            table[n] = c;
        }
        initialized = true;
    }
    uint32_t c = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; ++i) {
        c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFU;
}

static void appendPngChunk(QByteArray &out, const char type[4], const uint8_t *data, uint32_t len) {
    uint8_t header[8];
    writeBE32(header, len);
    std::memcpy(header + 4, type, 4);
    out.append(reinterpret_cast<const char *>(header), 8);
    if (len > 0 && data) {
        out.append(reinterpret_cast<const char *>(data), static_cast<int>(len));
    }
    QByteArray crcBuf;
    crcBuf.reserve(4 + static_cast<int>(len));
    crcBuf.append(type, 4);
    if (len > 0 && data) {
        crcBuf.append(reinterpret_cast<const char *>(data), static_cast<int>(len));
    }
    uint8_t crcBytes[4];
    writeBE32(crcBytes, pngCrc32(reinterpret_cast<const uint8_t *>(crcBuf.constData()),
                                 static_cast<size_t>(crcBuf.size())));
    out.append(reinterpret_cast<const char *>(crcBytes), 4);
}

static bool isApngFile(const QString &path) {
    if (path.isEmpty()) return false;
    if (path.endsWith(QStringLiteral(".apng"), Qt::CaseInsensitive)) return true;
    if (!path.endsWith(QStringLiteral(".png"), Qt::CaseInsensitive)) return false;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QByteArray head = f.read(4096);
    static const char sig[8] = {'\x89', 'P', 'N', 'G', '\r', '\n', '\x1a', '\n'};
    if (head.size() < 32 || std::memcmp(head.constData(), sig, 8) != 0) return false;
    return head.contains("acTL");
}

static std::vector<DecodedApngFrame> decodeApngFile(const QString &path) {
    std::vector<DecodedApngFrame> result;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return result;
    const QByteArray bytes = f.readAll();
    const auto *raw = reinterpret_cast<const uint8_t *>(bytes.constData());
    const size_t total = static_cast<size_t>(bytes.size());
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (total < 33 || std::memcmp(raw, sig, 8) != 0) return result;

    uint8_t ihdrData[13] = {};
    bool hasIhdr = false;
    bool hasActl = false;
    int canvasW = 0, canvasH = 0;

    struct RawChunk { char type[4]; QByteArray data; };
    std::vector<RawChunk> sharedChunks;

    struct RawFrame {
        int w = 0, h = 0, xOff = 0, yOff = 0;
        int delayMs = 50;
        uint8_t disposeOp = 0;
        uint8_t blendOp = 0;
        std::vector<QByteArray> idats;
    };
    std::vector<RawFrame> frames;
    bool inFrame = false;

    size_t pos = 8;
    while (pos + 12 <= total) {
        const uint32_t len = readBE32(raw + pos);
        const char *type = reinterpret_cast<const char *>(raw + pos + 4);
        if (pos + 12 + len > total) break;
        const uint8_t *cdata = raw + pos + 8;

        if (std::memcmp(type, "IHDR", 4) == 0 && len == 13) {
            std::memcpy(ihdrData, cdata, 13);
            canvasW = static_cast<int>(readBE32(ihdrData));
            canvasH = static_cast<int>(readBE32(ihdrData + 4));
            hasIhdr = true;
        } else if (std::memcmp(type, "acTL", 4) == 0 && len >= 8) {
            hasActl = true;
        } else if (std::memcmp(type, "fcTL", 4) == 0 && len == 26) {
            RawFrame rf;
            rf.w = static_cast<int>(readBE32(cdata + 4));
            rf.h = static_cast<int>(readBE32(cdata + 8));
            rf.xOff = static_cast<int>(readBE32(cdata + 12));
            rf.yOff = static_cast<int>(readBE32(cdata + 16));
            const uint16_t dNum = static_cast<uint16_t>((cdata[20] << 8) | cdata[21]);
            uint16_t dDen = static_cast<uint16_t>((cdata[22] << 8) | cdata[23]);
            if (dDen == 0) dDen = 100;
            rf.delayMs = std::max(20, static_cast<int>(std::round(dNum * 1000.0 / dDen)));
            rf.disposeOp = cdata[24];
            rf.blendOp = cdata[25];
            frames.push_back(std::move(rf));
            inFrame = true;
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            if (inFrame && !frames.empty()) {
                frames.back().idats.emplace_back(reinterpret_cast<const char *>(cdata), static_cast<int>(len));
            }
        } else if (std::memcmp(type, "fdAT", 4) == 0 && len > 4) {
            if (inFrame && !frames.empty()) {
                frames.back().idats.emplace_back(reinterpret_cast<const char *>(cdata + 4), static_cast<int>(len - 4));
            }
        } else if (std::memcmp(type, "IEND", 4) == 0) {
            break;
        } else if (!inFrame && (std::memcmp(type, "PLTE", 4) == 0 ||
                                std::memcmp(type, "tRNS", 4) == 0 ||
                                std::memcmp(type, "gAMA", 4) == 0 ||
                                std::memcmp(type, "cHRM", 4) == 0 ||
                                std::memcmp(type, "sRGB", 4) == 0 ||
                                std::memcmp(type, "iCCP", 4) == 0)) {
            RawChunk rc;
            std::memcpy(rc.type, type, 4);
            rc.data = QByteArray(reinterpret_cast<const char *>(cdata), static_cast<int>(len));
            sharedChunks.push_back(std::move(rc));
        }
        pos += 12 + len;
    }

    if (!hasIhdr || !hasActl || frames.empty() || canvasW <= 0 || canvasH <= 0) {
        return result;
    }

    QImage canvas(canvasW, canvasH, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);

    for (const RawFrame &rf : frames) {
        if (rf.idats.empty() || rf.w <= 0 || rf.h <= 0) continue;

        QByteArray singlePng;
        singlePng.append(reinterpret_cast<const char *>(sig), 8);
        uint8_t frameIhdr[13];
        std::memcpy(frameIhdr, ihdrData, 13);
        writeBE32(frameIhdr, static_cast<uint32_t>(rf.w));
        writeBE32(frameIhdr + 4, static_cast<uint32_t>(rf.h));
        appendPngChunk(singlePng, "IHDR", frameIhdr, 13);
        for (const RawChunk &sc : sharedChunks) {
            appendPngChunk(singlePng, sc.type,
                           reinterpret_cast<const uint8_t *>(sc.data.constData()),
                           static_cast<uint32_t>(sc.data.size()));
        }
        for (const QByteArray &idat : rf.idats) {
            appendPngChunk(singlePng, "IDAT",
                           reinterpret_cast<const uint8_t *>(idat.constData()),
                           static_cast<uint32_t>(idat.size()));
        }
        appendPngChunk(singlePng, "IEND", nullptr, 0);

        QImage subImg;
        if (!subImg.loadFromData(singlePng, "PNG")) continue;
        subImg = subImg.convertToFormat(QImage::Format_ARGB32_Premultiplied);

        QImage prevCanvas;
        if (rf.disposeOp == 2) {
            prevCanvas = canvas.copy();
        }

        {
            QPainter p(&canvas);
            p.setCompositionMode(rf.blendOp == 0 ? QPainter::CompositionMode_Source
                                                 : QPainter::CompositionMode_SourceOver);
            p.drawImage(rf.xOff, rf.yOff, subImg);
        }

        result.push_back(DecodedApngFrame{canvas.copy(), rf.delayMs});

        if (rf.disposeOp == 1) {
            QPainter p(&canvas);
            p.setCompositionMode(QPainter::CompositionMode_Clear);
            p.fillRect(rf.xOff, rf.yOff, rf.w, rf.h, Qt::transparent);
        } else if (rf.disposeOp == 2 && !prevCanvas.isNull()) {
            canvas = std::move(prevCanvas);
        }
    }
    return result;
}

static bool isAnimatedFile(const QString &path) {
    if (path.isEmpty()) return false;
    if (isApngFile(path)) return true;
    if (path.endsWith(QStringLiteral(".gif"), Qt::CaseInsensitive)) {
        return true;
    }
    QImageReader reader(path);
    return reader.supportsAnimation() && reader.imageCount() > 1;
}

static void stopAnimIfIdle() {
    if (knownSplashWidgets().isEmpty() && activePreviewDialog().isNull()) {
        SplashAnimState &st = animState();
        if (st.movie && st.movie->state() == QMovie::Running) {
            st.movie->stop();
        }
        if (st.apngTimer && st.apngTimer->isActive()) {
            st.apngTimer->stop();
        }
    }
}

static void triggerAnimatedRepaint() {
    for (auto it = knownSplashWidgets().begin(); it != knownSplashWidgets().end(); ++it) {
        if (QWidget *w = it.value()) {
            w->update();
        }
    }
    if (QDialog *dlg = activePreviewDialog()) {
        dlg->update();
    }
}

static void scheduleNextApngTick() {
    SplashAnimState &st = animState();
    if (!st.isApngMode || st.apngFrames.empty()) return;
    if (knownSplashWidgets().isEmpty() && activePreviewDialog().isNull()) return;
    if (!st.apngTimer) {
        auto *app = QCoreApplication::instance();
        auto *t = new QTimer(app);
        t->setSingleShot(true);
        QObject::connect(t, &QTimer::timeout, app, []() {
            SplashAnimState &s = animState();
            if (!s.isApngMode || s.apngFrames.empty()) return;
            if (knownSplashWidgets().isEmpty() && activePreviewDialog().isNull()) return;
            s.apngIndex = (s.apngIndex + 1) % static_cast<int>(s.apngFrames.size());
            triggerAnimatedRepaint();
            scheduleNextApngTick();
        });
        st.apngTimer = t;
    }
    const int delay = st.apngFrames[static_cast<size_t>(st.apngIndex)].delayMs;
    st.apngTimer->start(std::max(20, delay));
}

static void ensureApngLoadedAsync(const QString &imgPath) {
    SplashAnimState &st = animState();
    if (st.isApngMode && st.loadedPath == imgPath) {
        if (!st.apngFrames.empty() && (!st.apngTimer || !st.apngTimer->isActive())) {
            scheduleNextApngTick();
        }
        return;
    }

    // Reset previous animation state
    if (st.movie) {
        st.movie->stop();
        st.movie->deleteLater();
        st.movie = nullptr;
    }
    if (st.apngTimer) {
        st.apngTimer->stop();
    }
    st.isApngMode = true;
    st.loadedPath = imgPath;
    st.apngFrames.clear();
    st.apngIndex = 0;
    st.frameCache.clear();
    st.cacheRev = -1;
    st.apngLoading = true;

    const int expectedRev = g_configRevision;
    auto *app = QCoreApplication::instance();
    if (!app) return;

    std::thread([imgPath, expectedRev, app]() {
        auto decoded = std::make_shared<std::vector<DecodedApngFrame>>(decodeApngFile(imgPath));
        QMetaObject::invokeMethod(app, [imgPath, expectedRev, decoded]() {
            SplashAnimState &s = animState();
            if (!s.isApngMode || s.loadedPath != imgPath || expectedRev != g_configRevision) {
                return;
            }
            s.apngLoading = false;
            if (!decoded->empty()) {
                s.apngFrames = std::move(*decoded);
                s.apngIndex = 0;
                s.frameCache.clear();
                writeDiag("splash_apng_decoded_async");
                triggerAnimatedRepaint();
                scheduleNextApngTick();
            }
        }, Qt::QueuedConnection);
    }).detach();
}

static QMovie *ensureSplashMovie(const QString &imgPath) {
    SplashAnimState &st = animState();
    if (!st.isApngMode && st.movie && st.loadedPath == imgPath) {
        if (st.movie->state() != QMovie::Running) {
            st.movie->start();
        }
        return st.movie;
    }

    if (st.apngTimer) st.apngTimer->stop();
    st.isApngMode = false;
    st.apngFrames.clear();
    st.apngLoading = false;

    if (st.movie) {
        st.movie->stop();
        st.movie->deleteLater();
        st.movie = nullptr;
    }
    st.loadedPath = imgPath;
    st.frameCache.clear();
    st.cacheRev = -1;

    auto *app = QCoreApplication::instance();
    auto *m = new QMovie(imgPath, QByteArray(), app);
    if (!m->isValid()) {
        m->deleteLater();
        return nullptr;
    }
    m->setCacheMode(QMovie::CacheAll);
    QObject::connect(m, &QMovie::frameChanged, m, [](int) {
        triggerAnimatedRepaint();
    });
    m->start();
    st.movie = m;
    writeDiag("splash_anim_movie_started");
    return m;
}

using DrawPixmapRectFn = void (*)(QPainter *, const QRectF &, const QPixmap &, const QRectF &);
using DrawPixmapPointFn = void (*)(QPainter *, const QPointF &, const QPixmap &);
using DrawImageRectFn = void (*)(QPainter *, const QRectF &, const QImage &, const QRectF &, Qt::ImageConversionFlags);
using DrawImagePointFn = void (*)(QPainter *, const QPointF &, const QImage &);
using PixmapCtorStrFn = void (*)(QPixmap *, const QString &, const char *, Qt::ImageConversionFlags);
using ImageCtorStrFn = void (*)(QImage *, const QString &, const char *);

static DrawPixmapRectFn g_origDrawPixmapRect = nullptr;
static DrawPixmapPointFn g_origDrawPixmapPoint = nullptr;
static DrawImageRectFn g_origDrawImageRect = nullptr;
static DrawImagePointFn g_origDrawImagePoint = nullptr;
static PixmapCtorStrFn g_origPixmapCtorStr = nullptr;
static ImageCtorStrFn g_origImageCtorStr = nullptr;
static bool g_painterHooksInstalled = false;

static QString configDirPath() {
#ifdef _WIN32
    QString appData = qEnvironmentVariable("APPDATA");
    if (appData.isEmpty()) {
        appData = QDir::homePath() + QStringLiteral("/AppData/Roaming");
    }
    return QDir::cleanPath(appData + QStringLiteral("/ResolveSplashCustomizer"));
#else
    return QDir::cleanPath(
        QDir::homePath() + QStringLiteral("/Library/Application Support/ResolveSplashCustomizer"));
#endif
}

static QString configFilePath() {
    return configDirPath() + QStringLiteral("/config.json");
}

static QString defaultImageSearchPath() {
    // 1. User config dir default_splash.png
    const QString userDefault = configDirPath() + QStringLiteral("/default_splash.png");
    if (QFileInfo::exists(userDefault)) {
        return userDefault;
    }

    // 2. Sibling to our dylib/dll
#ifdef _WIN32
    if (g_selfModule) {
        wchar_t buf[32768] = {};
        const DWORD len = GetModuleFileNameW(g_selfModule, buf, 32768);
        if (len > 0 && len < 32768) {
            QFileInfo fi(QString::fromWCharArray(buf, static_cast<int>(len)));
            const QString sibling = fi.absolutePath() + QStringLiteral("/default_splash.png");
            if (QFileInfo::exists(sibling)) {
                return sibling;
            }
        }
    }
#else
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void *>(&defaultImageSearchPath), &info) && info.dli_fname) {
        QFileInfo fi(QString::fromUtf8(info.dli_fname));
        const QString sibling = fi.absolutePath() + QStringLiteral("/default_splash.png");
        if (QFileInfo::exists(sibling)) {
            return sibling;
        }
    }
#endif
    return {};
}

static void writeDiag(const char *msg) {
#ifdef _WIN32
    wchar_t tempPath[32768] = {};
    const DWORD length = GetTempPathW(static_cast<DWORD>(sizeof(tempPath) / sizeof(tempPath[0])), tempPath);
    std::wstring path = length > 0 && length < sizeof(tempPath) / sizeof(tempPath[0])
        ? std::wstring(tempPath, length) : std::wstring(L".\\");
    if (path.back() != L'\\' && path.back() != L'/') path += L'\\';
    path += L"resolve-splash-customizer-status.txt";
    QFile f(QString::fromStdWString(path));
#else
    QFile f(QStringLiteral("/tmp/resolve-splash-customizer-status.txt"));
#endif
    if (f.open(QIODevice::WriteOnly | QIODevice::Append)) {
        f.write(msg);
        f.write("\n");
    }
}

static bool saveConfig(const SplashConfig &cfg) {
    QDir dir(configDirPath());
    if (!dir.exists()) {
        dir.mkpath(QStringLiteral("."));
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("enabled"), cfg.enabled);
    obj.insert(QStringLiteral("imagePath"), cfg.imagePath);
    obj.insert(QStringLiteral("leftGradient"), cfg.leftGradient);
    obj.insert(QStringLiteral("cutoutMode"), cfg.cutoutMode);
    obj.insert(QStringLiteral("gradientStrength"), cfg.gradientStrength);

    QFile f(configFilePath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    f.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    return true;
}

static SplashConfig loadConfig() {
    SplashConfig cfg;
    QFile f(configFilePath());
    if (f.open(QIODevice::ReadOnly)) {
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
        if (err.error == QJsonParseError::NoError && doc.isObject()) {
            const QJsonObject obj = doc.object();
            if (obj.contains(QStringLiteral("enabled")) && obj.value(QStringLiteral("enabled")).isBool()) {
                cfg.enabled = obj.value(QStringLiteral("enabled")).toBool();
            }
            if (obj.contains(QStringLiteral("imagePath")) && obj.value(QStringLiteral("imagePath")).isString()) {
                cfg.imagePath = obj.value(QStringLiteral("imagePath")).toString();
            }
            if (obj.contains(QStringLiteral("leftGradient")) && obj.value(QStringLiteral("leftGradient")).isBool()) {
                cfg.leftGradient = obj.value(QStringLiteral("leftGradient")).toBool();
            }
            if (obj.contains(QStringLiteral("cutoutMode")) && obj.value(QStringLiteral("cutoutMode")).isBool()) {
                cfg.cutoutMode = obj.value(QStringLiteral("cutoutMode")).toBool();
            }
            if (obj.contains(QStringLiteral("gradientStrength")) && obj.value(QStringLiteral("gradientStrength")).isDouble()) {
                cfg.gradientStrength = std::clamp(obj.value(QStringLiteral("gradientStrength")).toDouble(), 0.0, 1.0);
            }
        }
    } else {
        // First run: seed default config if a default splash exists.
        const QString defImg = defaultImageSearchPath();
        if (!defImg.isEmpty()) {
            cfg.enabled = true;
            cfg.imagePath = defImg;
            saveConfig(cfg);
        }
    }
    return cfg;
}

static QString resolveActiveImagePath(const SplashConfig &cfg) {
    if (!cfg.imagePath.isEmpty() && QFileInfo::exists(cfg.imagePath)) {
        return cfg.imagePath;
    }
    return defaultImageSearchPath();
}

static bool isZhUi() {
    static thread_local bool checking = false;
    if (checking) return false;
    checking = true;
    const QString probe = QCoreApplication::translate("UiColorCanvasView", "Save as Shared Node");
    checking = false;
    if (probe == QString::fromUtf8("另存为共享节点")) {
        return true;
    }
    return QLocale::system().name().startsWith(QStringLiteral("zh"), Qt::CaseInsensitive);
}

static QString trUi(const char *zh, const char *en) {
    return isZhUi() ? QString::fromUtf8(zh) : QString::fromUtf8(en);
}

static QRect detectOpaqueCardRect(const QImage &img) {
    const int w = img.width();
    const int h = img.height();
    if (w < 64 || h < 64) {
        return QRect(0, 0, w, h);
    }

    const int midY = h / 2;
    const int midX = w / 2;

    int left = 0;
    while (left < midX && qAlpha(img.pixel(left, midY)) < 245) {
        ++left;
    }
    int right = w - 1;
    while (right > midX && qAlpha(img.pixel(right, midY)) < 245) {
        --right;
    }
    int top = 0;
    while (top < midY && qAlpha(img.pixel(midX, top)) < 245) {
        ++top;
    }
    int bottom = h - 1;
    while (bottom > midY && qAlpha(img.pixel(midX, bottom)) < 245) {
        --bottom;
    }

    if (right - left < w / 2 || bottom - top < h / 2) {
        return QRect(0, 0, w, h);
    }
    return QRect(left, top, right - left + 1, bottom - top + 1);
}

static QImage createSyntheticFrame(int width, int height, int margin) {
    QImage frame(width, height, QImage::Format_ARGB32_Premultiplied);
    frame.fill(Qt::transparent);

    QPainter p(&frame);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF card(margin, margin, width - 2 * margin, height - 2 * margin);
    const qreal radius = std::max(4.0, width * 0.0055);

    // Subtle layered drop shadow
    for (int i = margin; i >= 1; i -= 2) {
        const qreal t = 1.0 - (static_cast<qreal>(i) / static_cast<qreal>(margin + 1));
        const int alpha = static_cast<int>(t * t * 34.0);
        QPainterPath shadowPath;
        shadowPath.addRoundedRect(card.adjusted(-i * 0.5, -i * 0.3, i * 0.5, i * 0.7),
                                  radius + i * 0.35, radius + i * 0.35);
        p.fillPath(shadowPath, QColor(0, 0, 0, alpha));
    }

    QPainterPath cardPath;
    cardPath.addRoundedRect(card, radius, radius);
    p.fillPath(cardPath, QColor(14, 21, 30, 255));
    return frame;
}

static bool imageHasMeaningfulTransparency(const QImage &img) {
    if (!img.hasAlphaChannel()) return false;
    const QImage rgba = img.convertToFormat(QImage::Format_ARGB32);
    const int w = rgba.width();
    const int h = rgba.height();
    if (w < 8 || h < 8) return false;
    // Sample top edge & corners to see if user supplied a transparent cutout / pop-out PNG
    int transparentHits = 0;
    const int samples[][2] = {
        {2, 2}, {w - 3, 2}, {2, h - 3}, {w - 3, h - 3},
        {w / 4, 2}, {w / 2, 2}, {w * 3 / 4, 2}
    };
    for (const auto &pt : samples) {
        if (qAlpha(rgba.pixel(pt[0], pt[1])) < 20) {
            ++transparentHits;
        }
    }
    return transparentHits >= 3;
}

static QPixmap composeCustomSplash(const QPixmap &origPixmap, const QImage &userImage, const SplashConfig &cfg) {
    if (userImage.isNull()) {
        return origPixmap;
    }

    QImage baseImg;
    qreal dpr = 1.0;
    if (!origPixmap.isNull()) {
        baseImg = origPixmap.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        dpr = origPixmap.devicePixelRatio();
        if (dpr <= 0.0) dpr = 1.0;
    } else {
        baseImg = createSyntheticFrame(1110, 490, 20);
        dpr = 1.0;
    }

    // Irregular / Pop-out transparent PNG mode: ONLY apply when the image actually has transparency,
    // so opaque 16:9 / 4:3 images ALWAYS fill the full card width and never leave text outside!
    if (cfg.cutoutMode && imageHasMeaningfulTransparency(userImage)) {
        const QSize targetPx(baseImg.width(), baseImg.height());
        QImage canvas(targetPx, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);

        QImage scaled = userImage.convertToFormat(QImage::Format_ARGB32_Premultiplied)
                            .scaled(targetPx, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        const int ox = (targetPx.width() - scaled.width()) / 2;
        const int oy = (targetPx.height() - scaled.height()) / 2;

        QPainter p(&canvas);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(ox, oy, scaled);
        p.end();

        QPixmap out = QPixmap::fromImage(canvas);
        out.setDevicePixelRatio(dpr);
        return out;
    }

    const QRect cardRect = detectOpaqueCardRect(baseImg);
    const qreal radius = std::max(4.0, 6.0 * dpr);

    // Preserve the exact outer shadow & anti-aliased alpha silhouette of DaVinci Resolve's splash.
    // Force DPR=1.0 during pixel-space composition so QPainter uses physical pixels 1:1!
    QImage canvas = baseImg.copy();
    canvas.setDevicePixelRatio(1.0);

    QImage srcImg = userImage;
    srcImg.setDevicePixelRatio(1.0);

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    // Clip to card area with rounded corners and SourceAtop so outer shadow pixels stay untouched
    QPainterPath clipPath;
    clipPath.addRoundedRect(QRectF(cardRect), radius, radius);
    painter.setClipPath(clipPath);
    painter.setCompositionMode(QPainter::CompositionMode_SourceAtop);

    // Cover-fit srcImg into cardRect (preserve aspect ratio, center crop)
    const QSize targetSize = cardRect.size();
    const QSize scaledSize = srcImg.size().scaled(targetSize, Qt::KeepAspectRatioByExpanding);
    const int offsetX = (scaledSize.width() - targetSize.width()) / 2;
    const int offsetY = (scaledSize.height() - targetSize.height()) / 2;
    const QRect drawRect(cardRect.left() - offsetX, cardRect.top() - offsetY,
                         scaledSize.width(), scaledSize.height());

    painter.drawImage(drawRect, srcImg);

    // Optional left-side dark gradient to match Resolve's native title/progress legibility
    if (cfg.leftGradient) {
        const double s = std::clamp(cfg.gradientStrength, 0.0, 1.0);
        QLinearGradient grad(cardRect.left(), cardRect.top(),
                             cardRect.left() + cardRect.width() * 0.56, cardRect.top());
        grad.setColorAt(0.00, QColor(11, 20, 30, static_cast<int>(242 * s)));
        grad.setColorAt(0.28, QColor(11, 20, 30, static_cast<int>(205 * s)));
        grad.setColorAt(0.58, QColor(11, 20, 30, static_cast<int>(85 * s)));
        grad.setColorAt(1.00, QColor(11, 20, 30, 0));
        painter.fillRect(cardRect, grad);
    }

    painter.end();

    QPixmap out = QPixmap::fromImage(canvas);
    out.setDevicePixelRatio(dpr);
    return out;
}

static void writeDiag(const QString &msg) {
    const QByteArray utf8 = msg.toUtf8();
    writeDiag(utf8.constData());
}

static void logSplashStructure(QWidget *w) {
    if (!w || w->property("_rsc_logged_struct").toBool()) return;
    w->setProperty("_rsc_logged_struct", true);
    const char *cls = w->metaObject() ? w->metaObject()->className() : "?";
    bool isQSplash = w->inherits("QSplashScreen");
    QSize pixSz;
    if (isQSplash) {
        pixSz = static_cast<QSplashScreen *>(w)->pixmap().size();
    }
    QString info = QStringLiteral("saw_splash cls=%1 isQSplash=%2 win=%3x%4 pix=%5x%6 dpr=%7 children=")
        .arg(QString::fromLatin1(cls))
        .arg(isQSplash ? 1 : 0)
        .arg(w->width()).arg(w->height())
        .arg(pixSz.width()).arg(pixSz.height())
        .arg(w->devicePixelRatioF(), 0, 'f', 1);
    const QList<QWidget *> kids = w->findChildren<QWidget *>();
    info += QString::number(kids.size());
    int shown = 0;
    for (QWidget *k : kids) {
        if (!k || shown >= 12) break;
        const char *kcls = k->metaObject() ? k->metaObject()->className() : "?";
        info += QStringLiteral(" [%1:%2 %3x%4@%5,%6]")
            .arg(QString::fromLatin1(kcls))
            .arg(k->objectName())
            .arg(k->width()).arg(k->height())
            .arg(k->x()).arg(k->y());
        ++shown;
    }
    writeDiag(info);
}

static bool isResolveSplashWidget(QWidget *w) {
    if (!w) return false;
    if (w->inherits("QSplashScreen")) return true;
    const char *cls = w->metaObject() ? w->metaObject()->className() : "";
    return std::strstr(cls, "SplashScreen") != nullptr;
}

static void registerSplashDevice(QWidget *w) {
    if (!w) return;
    QPaintDevice *dev = static_cast<QPaintDevice *>(w);
    if (!knownSplashDevices().contains(dev)) {
        knownSplashDevices().insert(dev);
        knownSplashWidgets().insert(dev, w);
        QObject::connect(w, &QObject::destroyed, w, [dev]() {
            knownSplashDevices().remove(dev);
            knownSplashWidgets().remove(dev);
            stopAnimIfIdle();
        });
    }
}

static bool isSplashBackgroundCandidate(int pxW, int pxH, qreal dpr) {
    const qreal logicalW = dpr > 0.0 ? (pxW / dpr) : pxW;
    const qreal logicalH = dpr > 0.0 ? (pxH / dpr) : pxH;
    return logicalW >= 700.0 && logicalH >= 300.0;
}

static QPixmap getCustomSplashForOrigPixmap(const QPixmap &orig) {
    if (cachedReferenceOriginal().isNull() || orig.width() > cachedReferenceOriginal().width()) {
        cachedReferenceOriginal() = orig;
    }

    const SplashConfig cfg = loadConfig();
    if (!cfg.enabled) {
        return {};
    }

    const QString imgPath = resolveActiveImagePath(cfg);
    if (imgPath.isEmpty()) return {};

    // True-color 32-bit APNG path with async background decoding & per-frame cache
    if (isApngFile(imgPath)) {
        ensureApngLoadedAsync(imgPath);
        SplashAnimState &st = animState();
        if (st.cacheRev != g_configRevision || st.cacheOrigSize != orig.size()) {
            st.frameCache.clear();
            st.cacheRev = g_configRevision;
            st.cacheOrigSize = orig.size();
        }
        if (!st.apngFrames.empty()) {
            const int idx = st.apngIndex % static_cast<int>(st.apngFrames.size());
            auto it = st.frameCache.constFind(idx);
            if (it != st.frameCache.constEnd()) {
                return it.value();
            }
            const QImage &frameImg = st.apngFrames[static_cast<size_t>(idx)].image;
            const QPixmap composed = composeCustomSplash(orig, frameImg, cfg);
            if (!composed.isNull()) {
                st.frameCache.insert(idx, composed);
            }
            return composed;
        }
        // While background thread is still decoding frames, immediately render frame 0 as static PNG!
        QImage firstFrame(imgPath);
        if (!firstFrame.isNull()) {
            return composeCustomSplash(orig, firstFrame, cfg);
        }
        return {};
    }

    // Animated GIF path with per-frame composed cache
    if (isAnimatedFile(imgPath)) {
        QMovie *movie = ensureSplashMovie(imgPath);
        if (!movie) {
            writeDiag("splash_anim_load_failed");
            return {};
        }
        int frameIdx = movie->currentFrameNumber();
        if (frameIdx < 0) {
            movie->jumpToFrame(0);
            frameIdx = std::max(0, movie->currentFrameNumber());
        }

        SplashAnimState &st = animState();
        if (st.cacheRev != g_configRevision || st.cacheOrigSize != orig.size()) {
            st.frameCache.clear();
            st.cacheRev = g_configRevision;
            st.cacheOrigSize = orig.size();
        }
        auto it = st.frameCache.constFind(frameIdx);
        if (it != st.frameCache.constEnd()) {
            return it.value();
        }

        const QImage frameImg = movie->currentImage();
        if (frameImg.isNull()) return {};

        const QPixmap composed = composeCustomSplash(orig, frameImg, cfg);
        if (!composed.isNull()) {
            st.frameCache.insert(frameIdx, composed);
        }
        return composed;
    }

    // Static image path
    CachedComposedSplash &cache = splashCache();
    if (cache.revision == g_configRevision && cache.origKey == orig.cacheKey() &&
        cache.origSize == orig.size() && !cache.pixmap.isNull()) {
        return cache.pixmap;
    }

    QImage userImg(imgPath);
    if (userImg.isNull()) {
        writeDiag("splash_image_load_failed");
        return {};
    }

    const QPixmap composed = composeCustomSplash(orig, userImg, cfg);
    if (!composed.isNull()) {
        cache.revision = g_configRevision;
        cache.origKey = orig.cacheKey();
        cache.origSize = orig.size();
        cache.pixmap = composed;
    }
    return composed;
}

static void hookedDrawPixmapRect(QPainter *painter, const QRectF &target, const QPixmap &pixmap, const QRectF &source) {
    if (painter && !knownSplashDevices().isEmpty() && knownSplashDevices().contains(painter->device()) &&
        isSplashBackgroundCandidate(pixmap.width(), pixmap.height(), pixmap.devicePixelRatio())) {
        const QPixmap custom = getCustomSplashForOrigPixmap(pixmap);
        if (!custom.isNull()) {
            static int lastLoggedRev = -1;
            if (lastLoggedRev != g_configRevision) {
                lastLoggedRev = g_configRevision;
                writeDiag("splash_draw_intercepted_pixmap_rect");
            }
            const QRectF fullSrc(0.0, 0.0, custom.width(), custom.height());
            g_origDrawPixmapRect(painter, target, custom, fullSrc);
            return;
        }
    }
    g_origDrawPixmapRect(painter, target, pixmap, source);
}

static void hookedDrawPixmapPoint(QPainter *painter, const QPointF &point, const QPixmap &pixmap) {
    if (painter && !knownSplashDevices().isEmpty() && knownSplashDevices().contains(painter->device()) &&
        isSplashBackgroundCandidate(pixmap.width(), pixmap.height(), pixmap.devicePixelRatio())) {
        const QPixmap custom = getCustomSplashForOrigPixmap(pixmap);
        if (!custom.isNull()) {
            static int lastLoggedRev = -1;
            if (lastLoggedRev != g_configRevision) {
                lastLoggedRev = g_configRevision;
                writeDiag("splash_draw_intercepted_pixmap_point");
            }
            g_origDrawPixmapPoint(painter, point, custom);
            return;
        }
    }
    g_origDrawPixmapPoint(painter, point, pixmap);
}

static void hookedDrawImageRect(QPainter *painter, const QRectF &target, const QImage &image, const QRectF &source,
                                Qt::ImageConversionFlags flags) {
    if (painter && !knownSplashDevices().isEmpty() && knownSplashDevices().contains(painter->device()) &&
        isSplashBackgroundCandidate(image.width(), image.height(), image.devicePixelRatio())) {
        QPixmap origPix = QPixmap::fromImage(image);
        origPix.setDevicePixelRatio(image.devicePixelRatio());
        const QPixmap custom = getCustomSplashForOrigPixmap(origPix);
        if (!custom.isNull()) {
            static int lastLoggedRev = -1;
            if (lastLoggedRev != g_configRevision) {
                lastLoggedRev = g_configRevision;
                writeDiag("splash_draw_intercepted_image_rect");
            }
            const QImage customImg = custom.toImage();
            const QRectF fullSrc(0.0, 0.0, customImg.width(), customImg.height());
            g_origDrawImageRect(painter, target, customImg, fullSrc, flags);
            return;
        }
    }
    g_origDrawImageRect(painter, target, image, source, flags);
}

static void hookedDrawImagePoint(QPainter *painter, const QPointF &point, const QImage &image) {
    if (painter && !knownSplashDevices().isEmpty() && knownSplashDevices().contains(painter->device()) &&
        isSplashBackgroundCandidate(image.width(), image.height(), image.devicePixelRatio())) {
        QPixmap origPix = QPixmap::fromImage(image);
        origPix.setDevicePixelRatio(image.devicePixelRatio());
        const QPixmap custom = getCustomSplashForOrigPixmap(origPix);
        if (!custom.isNull()) {
            static int lastLoggedRev = -1;
            if (lastLoggedRev != g_configRevision) {
                lastLoggedRev = g_configRevision;
                writeDiag("splash_draw_intercepted_image_point");
            }
            g_origDrawImagePoint(painter, point, custom.toImage());
            return;
        }
    }
    g_origDrawImagePoint(painter, point, image);
}

static bool isResolveSplashResourcePath(const QString &path) {
    return path.contains(QStringLiteral("ResolveSplashScreen"), Qt::CaseInsensitive) ||
           path.contains(QStringLiteral("/SplashScreen"), Qt::CaseInsensitive);
}

static void hookedPixmapCtorStr(QPixmap *self, const QString &fileName, const char *format,
                                Qt::ImageConversionFlags flags) {
    g_origPixmapCtorStr(self, fileName, format, flags);
    if (self && !self->isNull() && isResolveSplashResourcePath(fileName)) {
        writeDiag(QStringLiteral("splash_res_pixmap_loaded:%1 %2x%3")
                      .arg(fileName).arg(self->width()).arg(self->height()));
        const QPixmap custom = getCustomSplashForOrigPixmap(*self);
        if (!custom.isNull()) {
            *self = custom;
            writeDiag("splash_res_pixmap_replaced");
        }
    }
}

static void hookedImageCtorStr(QImage *self, const QString &fileName, const char *format) {
    g_origImageCtorStr(self, fileName, format);
    if (self && !self->isNull() && isResolveSplashResourcePath(fileName)) {
        writeDiag(QStringLiteral("splash_res_image_loaded:%1 %2x%3")
                      .arg(fileName).arg(self->width()).arg(self->height()));
        QPixmap origPix = QPixmap::fromImage(*self);
        origPix.setDevicePixelRatio(self->devicePixelRatio());
        const QPixmap custom = getCustomSplashForOrigPixmap(origPix);
        if (!custom.isNull()) {
            *self = custom.toImage();
            self->setDevicePixelRatio(custom.devicePixelRatio());
            writeDiag("splash_res_image_replaced");
        }
    }
}

#ifndef _WIN32
static int patchMachoImageGot(const struct mach_header_64 *hdr, intptr_t slide,
                              const void *targetAddr, const void *replacementAddr) {
    if (!hdr || hdr->magic != MH_MAGIC_64 || !targetAddr || !replacementAddr) return 0;
    const size_t pageSize = static_cast<size_t>(getpagesize());

    int patchedCount = 0;
    const uint8_t *cmdPtr = reinterpret_cast<const uint8_t *>(hdr + 1);
    for (uint32_t i = 0; i < hdr->ncmds; ++i) {
        const auto *lc = reinterpret_cast<const struct load_command *>(cmdPtr);
        if (lc->cmd == LC_SEGMENT_64) {
            const auto *seg = reinterpret_cast<const struct segment_command_64 *>(cmdPtr);
            if (std::strcmp(seg->segname, "__DATA_CONST") == 0 || std::strcmp(seg->segname, "__DATA") == 0) {
                const auto *sects = reinterpret_cast<const struct section_64 *>(seg + 1);
                for (uint32_t s = 0; s < seg->nsects; ++s) {
                    const uint32_t type = sects[s].flags & SECTION_TYPE;
                    if (type == S_NON_LAZY_SYMBOL_POINTERS || type == S_LAZY_SYMBOL_POINTERS ||
                        std::strncmp(sects[s].sectname, "__got", 5) == 0 ||
                        std::strncmp(sects[s].sectname, "__la_symbol_ptr", 15) == 0) {
                        auto **ptrs = reinterpret_cast<void **>(static_cast<uintptr_t>(sects[s].addr + slide));
                        const size_t count = static_cast<size_t>(sects[s].size / sizeof(void *));
                        for (size_t k = 0; k < count; ++k) {
                            if (ptrs[k] == targetAddr) {
                                const uintptr_t addr = reinterpret_cast<uintptr_t>(&ptrs[k]);
                                const uintptr_t pageStart = addr & ~(pageSize - 1);
                                kern_return_t kr = vm_protect(
                                    mach_task_self(), pageStart, pageSize, FALSE,
                                    VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY);
                                if (kr == KERN_SUCCESS) {
                                    ptrs[k] = const_cast<void *>(replacementAddr);
                                    ++patchedCount;
                                }
                            }
                        }
                    }
                }
            }
        }
        cmdPtr += lc->cmdsize;
    }
    return patchedCount;
}

static int patchMachoGotPointers(const void *targetAddr, const void *replacementAddr) {
    if (!targetAddr || !replacementAddr) return 0;
    int total = 0;
    const uint32_t count = _dyld_image_count();
    for (uint32_t idx = 0; idx < count; ++idx) {
        const char *name = _dyld_get_image_name(idx);
        const bool isTarget = (idx == 0) ||
            (name && (std::strstr(name, "libBMDDavUI") != nullptr ||
                      std::strstr(name, "/Contents/MacOS/Resolve") != nullptr));
        if (!isTarget) continue;
        const auto *hdr = reinterpret_cast<const struct mach_header_64 *>(_dyld_get_image_header(idx));
        total += patchMachoImageGot(hdr, _dyld_get_image_vmaddr_slide(idx), targetAddr, replacementAddr);
    }
    return total;
}

static void installPainterHooks() {
    if (g_painterHooksInstalled) return;
    g_painterHooksInstalled = true;

    int totalPatched = 0;
    if (void *sym = dlsym(RTLD_DEFAULT, "_ZN8QPainter10drawPixmapERK6QRectFRK7QPixmapS2_")) {
        g_origDrawPixmapRect = reinterpret_cast<DrawPixmapRectFn>(sym);
        totalPatched += patchMachoGotPointers(sym, reinterpret_cast<const void *>(&hookedDrawPixmapRect));
    }
    if (void *sym = dlsym(RTLD_DEFAULT, "_ZN8QPainter10drawPixmapERK7QPointFRK7QPixmap")) {
        g_origDrawPixmapPoint = reinterpret_cast<DrawPixmapPointFn>(sym);
        totalPatched += patchMachoGotPointers(sym, reinterpret_cast<const void *>(&hookedDrawPixmapPoint));
    }
    if (void *sym = dlsym(RTLD_DEFAULT, "_ZN8QPainter9drawImageERK6QRectFRK6QImageS2_6QFlagsIN2Qt19ImageConversionFlagEE")) {
        g_origDrawImageRect = reinterpret_cast<DrawImageRectFn>(sym);
        totalPatched += patchMachoGotPointers(sym, reinterpret_cast<const void *>(&hookedDrawImageRect));
    }
    if (void *sym = dlsym(RTLD_DEFAULT, "_ZN8QPainter9drawImageERK7QPointFRK6QImage")) {
        g_origDrawImagePoint = reinterpret_cast<DrawImagePointFn>(sym);
        totalPatched += patchMachoGotPointers(sym, reinterpret_cast<const void *>(&hookedDrawImagePoint));
    }
    if (void *sym = dlsym(RTLD_DEFAULT, "_ZN7QPixmapC1ERK7QStringPKc6QFlagsIN2Qt19ImageConversionFlagEE")) {
        g_origPixmapCtorStr = reinterpret_cast<PixmapCtorStrFn>(sym);
        totalPatched += patchMachoGotPointers(sym, reinterpret_cast<const void *>(&hookedPixmapCtorStr));
    }
    if (void *sym = dlsym(RTLD_DEFAULT, "_ZN6QImageC1ERK7QStringPKc")) {
        g_origImageCtorStr = reinterpret_cast<ImageCtorStrFn>(sym);
        totalPatched += patchMachoGotPointers(sym, reinterpret_cast<const void *>(&hookedImageCtorStr));
    }
    writeDiag(QStringLiteral("painter_hooks_patched=%1").arg(totalPatched));
}
#else
static int patchWindowsModuleIat(HMODULE mod, const void *targetAddr, const void *replacementAddr) {
    if (!mod || !targetAddr || !replacementAddr) return 0;
    auto *base = reinterpret_cast<uint8_t *>(mod);
    auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    const auto &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (dir.VirtualAddress == 0 || dir.Size == 0) return 0;

    int patchedCount = 0;
    auto *imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress);
    for (; imp->Name != 0; ++imp) {
        auto *thunk = reinterpret_cast<IMAGE_THUNK_DATA *>(base + imp->FirstThunk);
        for (; thunk->u1.Function != 0; ++thunk) {
            if (reinterpret_cast<const void *>(thunk->u1.Function) == targetAddr) {
                DWORD oldProt = 0;
                if (VirtualProtect(&thunk->u1.Function, sizeof(void *), PAGE_READWRITE, &oldProt)) {
                    thunk->u1.Function = reinterpret_cast<ULONG_PTR>(replacementAddr);
                    VirtualProtect(&thunk->u1.Function, sizeof(void *), oldProt, &oldProt);
                    ++patchedCount;
                }
            }
        }
    }
    return patchedCount;
}

static int patchWindowsIatPointer(const void *targetAddr, const void *replacementAddr) {
    int total = 0;
    total += patchWindowsModuleIat(GetModuleHandleW(nullptr), targetAddr, replacementAddr);
    if (HMODULE davUi = GetModuleHandleW(L"BMDDavUI.dll")) {
        total += patchWindowsModuleIat(davUi, targetAddr, replacementAddr);
    }
    return total;
}

static void installPainterHooks() {
    if (g_painterHooksInstalled) return;
    g_painterHooksInstalled = true;
    HMODULE qtGui = GetModuleHandleW(L"Qt5Gui.dll");
    if (!qtGui) return;
    int totalPatched = 0;
    if (void *sym = reinterpret_cast<void *>(GetProcAddress(qtGui, "?drawPixmap@QPainter@@QEAAXAEBVQRectF@@AEBVQPixmap@@0@Z"))) {
        g_origDrawPixmapRect = reinterpret_cast<DrawPixmapRectFn>(sym);
        totalPatched += patchWindowsIatPointer(sym, reinterpret_cast<const void *>(&hookedDrawPixmapRect));
    }
    if (void *sym = reinterpret_cast<void *>(GetProcAddress(qtGui, "?drawPixmap@QPainter@@QEAAXAEBVQPointF@@AEBVQPixmap@@@Z"))) {
        g_origDrawPixmapPoint = reinterpret_cast<DrawPixmapPointFn>(sym);
        totalPatched += patchWindowsIatPointer(sym, reinterpret_cast<const void *>(&hookedDrawPixmapPoint));
    }
    if (void *sym = reinterpret_cast<void *>(GetProcAddress(qtGui, "?drawImage@QPainter@@QEAAXAEBVQRectF@@AEBVQImage@@0V?$QFlags@W4ImageConversionFlag@Qt@@@@@Z"))) {
        g_origDrawImageRect = reinterpret_cast<DrawImageRectFn>(sym);
        totalPatched += patchWindowsIatPointer(sym, reinterpret_cast<const void *>(&hookedDrawImageRect));
    }
    if (void *sym = reinterpret_cast<void *>(GetProcAddress(qtGui, "?drawImage@QPainter@@QEAAXAEBVQPointF@@AEBVQImage@@@Z"))) {
        g_origDrawImagePoint = reinterpret_cast<DrawImagePointFn>(sym);
        totalPatched += patchWindowsIatPointer(sym, reinterpret_cast<const void *>(&hookedDrawImagePoint));
    }
    writeDiag(QStringLiteral("painter_hooks_patched=%1").arg(totalPatched));
}
#endif

static void applyToSplashWidget(QWidget *w, bool force = false) {
    if (!isResolveSplashWidget(w)) return;

    registerSplashDevice(w);
    logSplashStructure(w);

    if (force) {
        w->setProperty("_rsc_applied_rev", g_configRevision);
        w->update();
    }
}

static void applyToAllExistingSplashes(bool force = false) {
    for (QWidget *w : QApplication::topLevelWidgets()) {
        applyToSplashWidget(w, force);
    }
}

class SplashPreviewDialog : public QDialog {
public:
    explicit SplashPreviewDialog(const QPixmap &baseOrig, const SplashConfig &cfg, QWidget *parent = nullptr)
        : QDialog(parent, Qt::FramelessWindowHint | Qt::Dialog | Qt::WindowStaysOnTopHint),
          m_baseOrig(baseOrig),
          m_cfg(cfg) {
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_DeleteOnClose, true);

        if (m_baseOrig.isNull()) {
            m_baseOrig = QPixmap::fromImage(createSyntheticFrame(1110, 490, 20));
        }

        const qreal dpr = m_baseOrig.devicePixelRatio() > 0.0 ? m_baseOrig.devicePixelRatio() : 1.0;
        const QSize logicalSize(static_cast<int>(std::round(m_baseOrig.width() / dpr)),
                                static_cast<int>(std::round(m_baseOrig.height() / dpr)));
        setFixedSize(logicalSize);

        activePreviewDialog() = this;
        QObject::connect(this, &QObject::destroyed, this, []() {
            activePreviewDialog() = nullptr;
            stopAnimIfIdle();
        });

        // Pre-warm animation if animated
        const QString imgPath = resolveActiveImagePath(m_cfg);
        if (m_cfg.enabled) {
            if (isApngFile(imgPath)) {
                ensureApngLoadedAsync(imgPath);
            } else if (isAnimatedFile(imgPath)) {
                ensureSplashMovie(imgPath);
            }
        }
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPixmap display;
        if (m_cfg.enabled) {
            display = getCustomSplashForOrigPixmap(m_baseOrig);
        }
        if (display.isNull()) {
            display = m_baseOrig;
        }

        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawPixmap(rect(), display);

        const int leftX = static_cast<int>(width() * 0.07);
        QFont titleFont = font();
        titleFont.setPixelSize(38);
        titleFont.setBold(true);
        p.setFont(titleFont);
        p.setPen(QColor(245, 248, 252, 245));
        p.drawText(leftX, static_cast<int>(height() * 0.37), QStringLiteral("DaVinci Resolve"));

        QFont subFont = font();
        subFont.setPixelSize(21);
        subFont.setLetterSpacing(QFont::AbsoluteSpacing, 3.0);
        p.setFont(subFont);
        p.setPen(QColor(215, 224, 235, 220));
        p.drawText(leftX + 2, static_cast<int>(height() * 0.45), QStringLiteral("STUDIO"));

        QFont hintFont = font();
        hintFont.setPixelSize(13);
        p.setFont(hintFont);
        p.setPen(QColor(210, 220, 230, 200));
        const QString statusLine = m_cfg.enabled
            ? trUi("自定义启动图预览（支持动态 GIF — 点击任意位置关闭）",
                   "Custom Splash Preview (Animated GIF supported — Click anywhere to close)")
            : trUi("当前已关闭自定义开关（将显示官方原图）— 点击关闭",
                   "Custom Splash Disabled (Official Default) — Click to close");
        p.drawText(leftX, static_cast<int>(height() * 0.72), statusLine);
    }

    void mousePressEvent(QMouseEvent *) override {
        accept();
    }

private:
    QPixmap m_baseOrig;
    SplashConfig m_cfg;
};

static void showPreviewDialog(QWidget *parent) {
    if (QDialog *old = activePreviewDialog()) {
        old->close();
    }
    const SplashConfig cfg = loadConfig();
    QPixmap base = cachedReferenceOriginal();
    auto *dlg = new SplashPreviewDialog(base, cfg, parent);
    dlg->show();
    dlg->raise();
    dlg->activateWindow();
}

static void populateSplashSubmenu(QMenu *subMenu) {
    if (!subMenu) return;
    subMenu->clear();

    const SplashConfig cfg = loadConfig();
    QWidget *parentWin = QApplication::activeWindow();

    QAction *toggleAct = subMenu->addAction(trUi("启用自定义启动图", "Enable Custom Splash"));
    toggleAct->setCheckable(true);
    toggleAct->setChecked(cfg.enabled);
    QObject::connect(toggleAct, &QAction::triggered, subMenu, [](bool checked) {
        SplashConfig c = loadConfig();
        c.enabled = checked;
        saveConfig(c);
        ++g_configRevision;
        applyToAllExistingSplashes(true);
    });

    QAction *pickAct = subMenu->addAction(trUi("更换启动图片…", "Choose Splash Image..."));
    QObject::connect(pickAct, &QAction::triggered, subMenu, [parentWin]() {
        SplashConfig c = loadConfig();
        QString startDir = QDir::homePath() + QStringLiteral("/Pictures");
        if (!c.imagePath.isEmpty()) {
            const QFileInfo fi(c.imagePath);
            if (fi.absoluteDir().exists()) {
                startDir = fi.absolutePath();
            }
        }
        const QString chosen = QFileDialog::getOpenFileName(
            parentWin,
            trUi("选择 DaVinci Resolve 启动图片或动图 (PNG / APNG / JPG / GIF)",
                 "Choose DaVinci Resolve Splash Image or Animation"),
            startDir,
            trUi("图片与动图 (*.png *.apng *.jpg *.jpeg *.gif *.webp *.bmp);;所有文件 (*.*)",
                 "Images & Animations (*.png *.apng *.jpg *.jpeg *.gif *.webp *.bmp);;All Files (*.*)"));
        if (chosen.isEmpty()) return;

        bool validMedia = false;
        if (isApngFile(chosen)) {
            QImage probe(chosen);
            validMedia = !probe.isNull();
        } else if (isAnimatedFile(chosen)) {
            QMovie probe(chosen);
            validMedia = probe.isValid();
        } else {
            QImage testImg(chosen);
            validMedia = !testImg.isNull();
        }
        if (!validMedia) {
            QMessageBox::warning(
                parentWin,
                trUi("无法读取图片或动图", "Cannot Load Image or GIF"),
                trUi("所选文件不是有效的图片或 GIF 动图，请选择 PNG / JPG / GIF 文件。",
                     "The selected file could not be decoded. Please pick a PNG/JPG/GIF file."));
            return;
        }

        c.imagePath = chosen;
        c.enabled = true;
        saveConfig(c);
        ++g_configRevision;
        applyToAllExistingSplashes(true);
        showPreviewDialog(parentWin);
    });

    QAction *gradAct = subMenu->addAction(trUi("左侧文字保护渐变（保持官方排版可读性）",
                                               "Left Text Protection Gradient"));
    gradAct->setCheckable(true);
    gradAct->setChecked(cfg.leftGradient);
    QObject::connect(gradAct, &QAction::triggered, subMenu, [](bool checked) {
        SplashConfig c = loadConfig();
        c.leftGradient = checked;
        saveConfig(c);
        ++g_configRevision;
        applyToAllExistingSplashes(true);
    });

    QAction *cutoutAct = subMenu->addAction(trUi("自动识别透明破框 PNG（推荐开启）",
                                                 "Auto-Detect Transparent Pop-out PNG"));
    cutoutAct->setCheckable(true);
    cutoutAct->setChecked(cfg.cutoutMode);
    QObject::connect(cutoutAct, &QAction::triggered, subMenu, [](bool checked) {
        SplashConfig c = loadConfig();
        c.cutoutMode = checked;
        saveConfig(c);
        ++g_configRevision;
        applyToAllExistingSplashes(true);
    });

    subMenu->addSeparator();

    QAction *previewAct = subMenu->addAction(trUi("立即预览当前启动图", "Preview Current Splash"));
    QObject::connect(previewAct, &QAction::triggered, subMenu, [parentWin]() {
        showPreviewDialog(parentWin);
    });

    QAction *openDirAct = subMenu->addAction(trUi("打开配置文件夹", "Open Config Folder"));
    QObject::connect(openDirAct, &QAction::triggered, subMenu, []() {
        QDir dir(configDirPath());
        if (!dir.exists()) dir.mkpath(QStringLiteral("."));
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir.absolutePath()));
    });

    QAction *resetAct = subMenu->addAction(trUi("恢复官方默认启动图", "Restore Official Default"));
    QObject::connect(resetAct, &QAction::triggered, subMenu, []() {
        SplashConfig c = loadConfig();
        c.enabled = false;
        c.imagePath.clear();
        saveConfig(c);
        ++g_configRevision;
        applyToAllExistingSplashes(true);
    });
}

static bool menuAlreadyHasOurSubmenu(QMenu *menu) {
    if (!menu) return false;
    for (QAction *a : menu->actions()) {
        if (!a) continue;
        if (a->property("_rsc_splash_submenu").toBool()) return true;
        if (QMenu *child = a->menu()) {
            if (child->objectName() == QLatin1String("FantaSkyChaosRootMenu") ||
                child->property("_fsc_root_menu").toBool()) {
                for (QAction *ca : child->actions()) {
                    if (ca && ca->property("_rsc_splash_submenu").toBool()) return true;
                }
            }
        }
    }
    return false;
}

static void attachSubmenuToMenu(QMenu *targetMenu) {
    if (!targetMenu || menuAlreadyHasOurSubmenu(targetMenu)) return;

    QMenu *rootMenu = nullptr;
    const QString rootTitle = QString::fromUtf8("脏鱼_FantaSkyChaos");
    for (QAction *a : targetMenu->actions()) {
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
        targetMenu->addSeparator();
        rootMenu = targetMenu->addMenu(rootTitle);
        rootMenu->setObjectName(QLatin1String("FantaSkyChaosRootMenu"));
        rootMenu->setProperty("_fsc_root_menu", true);
    }

    auto *sub = new QMenu(trUi("自定义启动图", "Custom Splash Screen"), rootMenu);
    QAction *subAction = rootMenu->addMenu(sub);
    if (subAction) {
        subAction->setProperty("_rsc_splash_submenu", true);
    }
    populateSplashSubmenu(sub);
    QObject::connect(sub, &QMenu::aboutToShow, sub, [sub]() {
        populateSplashSubmenu(sub);
    });
    writeDiag("menu_injected");
}

static bool isHelpMenuTitle(const QString &title) {
    QString clean = title;
    clean.remove('&');
    clean = clean.trimmed();
    return clean.compare(QStringLiteral("Help"), Qt::CaseInsensitive) == 0 ||
           clean == QString::fromUtf8("帮助");
}

static bool isWorkspaceMenuTitle(const QString &title) {
    QString clean = title;
    clean.remove('&');
    clean = clean.trimmed();
    return clean.compare(QStringLiteral("Workspace"), Qt::CaseInsensitive) == 0 ||
           clean == QString::fromUtf8("工作区");
}

static void tryInjectMenuBar() {
    QMenu *bestMenu = nullptr;
    QMenu *fallbackMenu = nullptr;

    for (QWidget *top : QApplication::topLevelWidgets()) {
        if (!top) continue;
        const QList<QWidget *> children = top->findChildren<QWidget *>();
        for (QWidget *child : children) {
            if (!child || !child->inherits("QMenuBar")) continue;
            for (QAction *act : child->actions()) {
                if (!act) continue;
                QMenu *m = act->menu();
                if (!m) continue;
                if (menuAlreadyHasOurSubmenu(m)) {
                    return; // Already injected
                }
                if (isHelpMenuTitle(m->title()) || isHelpMenuTitle(act->text())) {
                    bestMenu = m;
                } else if (!fallbackMenu && (isWorkspaceMenuTitle(m->title()) || isWorkspaceMenuTitle(act->text()))) {
                    fallbackMenu = m;
                }
            }
        }
    }

    if (bestMenu) {
        attachSubmenuToMenu(bestMenu);
    } else if (fallbackMenu) {
        attachSubmenuToMenu(fallbackMenu);
    }
}

class SplashCustomizerFilter : public QObject {
public:
    explicit SplashCustomizerFilter(QObject *parent = nullptr) : QObject(parent) {}

protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
        if (!watched || !event) return false;
        const QEvent::Type t = event->type();

        if (t == QEvent::Polish || t == QEvent::Show || t == QEvent::WindowActivate || t == QEvent::Paint) {
            if (auto *w = qobject_cast<QWidget *>(watched)) {
                if (isResolveSplashWidget(w)) {
                    applyToSplashWidget(w, false);
                } else if (t == QEvent::Show && w->isWindow()) {
                    // Main window appeared; schedule menu bar injection
                    QTimer::singleShot(300, this, []() { tryInjectMenuBar(); });
                }
            }
        } else if (t == QEvent::ShowToParent && watched->inherits("QMenuBar")) {
            QTimer::singleShot(200, this, []() { tryInjectMenuBar(); });
        }
        return false;
    }
};

static void installSplashCustomizer() {
    if (g_installed) return;
    auto *app = QCoreApplication::instance();
    if (!app) return;

    g_installed = true;
    installPainterHooks();
    {
        const SplashConfig bootCfg = loadConfig();
        const QString bootImg = resolveActiveImagePath(bootCfg);
        if (bootCfg.enabled && isApngFile(bootImg)) {
            ensureApngLoadedAsync(bootImg);
        }
    }
    auto *filter = new SplashCustomizerFilter(app);
    app->installEventFilter(filter);
    writeDiag("installed");

    // Catch any splash screen already constructed before our filter attached
    applyToAllExistingSplashes(false);

    // Periodic lightweight menu check during startup until menu bar is ready
    auto *timer = new QTimer(app);
    auto *attempts = new int(0);
    QObject::connect(timer, &QTimer::timeout, app, [timer, attempts]() {
        tryInjectMenuBar();
        ++(*attempts);
        if (*attempts >= 40) {
            timer->stop();
            timer->deleteLater();
            delete attempts;
        }
    });
    timer->start(1000);
}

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
                    installSplashCustomizer();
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
static void scheduleMacFallback() {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                       if (g_installed) return;
                       if (QCoreApplication::instance()) {
                           installSplashCustomizer();
                       } else {
                           scheduleMacFallback();
                       }
                   });
}

__attribute__((constructor)) static void splash_customizer_init() {
    // Hook into QCoreApplication startup so our filter is active BEFORE UiLoadingSplashScreen is created!
    qAddPreRoutine(installSplashCustomizer);
    scheduleMacFallback();
}
#endif

} // namespace

#ifdef _WIN32
extern "C" __declspec(dllexport) const char *SplashCustomizerMarker(void) {
    return "ResolveSplashCustomizer-v1";
}

extern "C" __declspec(dllexport) void SplashCustomizerInit(void) {
    if (g_exiting.load(std::memory_order_acquire) ||
        !g_initNeeded.exchange(false, std::memory_order_acq_rel)) return;
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&g_exiting), &pinned)) return;
    HANDLE worker = CreateThread(nullptr, 0, waitForGuiThreadAndHook, nullptr, 0, nullptr);
    if (worker) CloseHandle(worker);
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID /*reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_selfModule = module;
        DisableThreadLibraryCalls(module);
        g_initNeeded.store(true, std::memory_order_release);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_exiting.store(true, std::memory_order_release);
    }
    return TRUE;
}
#endif
