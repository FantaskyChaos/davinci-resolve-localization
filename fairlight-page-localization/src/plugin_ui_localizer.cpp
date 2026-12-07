// Universal Fairlight plugin internal UI localizer (English-only controls; preserves all official Chinese translations).
// - Safe global Qt labels (sideChainSource, sideChainLabel, m_TitleLabel, Chain FX m_bypassLabel) run on both arm64 & x86_64.
// - Custom-drawn internal controls & static text use verified per-version arm64 anchors (21.2.0 & 21.2.1) with strict prologue checks.
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qwidget.h>
#include <QtCore/QByteArray>
#include <QtCore/QCryptographicHash>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QObject>
#include <QtCore/QVariant>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <dlfcn.h>
#endif
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace fsc_plugin_ui_localizer {

static QJsonObject uiMaps;
static bool applying = false;
static std::unordered_map<std::string, std::string> lastAuditSignatures;

static bool auditEnabled() {
#ifdef _WIN32
    return false;
#else
    const char *flag = std::getenv("FAIRLIGHT_LOCALIZER_AUDIT");
    return flag && flag[0] == '1' && flag[1] == '\0';
#endif
}

static bool rd(uintptr_t address, void *out, size_t size) {
    if (address <= 4096) return false;
#ifdef _WIN32
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address), out, size, &got) != FALSE &&
           got == size;
#else
    mach_vm_size_t got = 0;
    return mach_vm_read_overwrite(mach_task_self(), address, size,
                                  reinterpret_cast<mach_vm_address_t>(out), &got) == KERN_SUCCESS &&
           got == size;
#endif
}

static uintptr_t word(uintptr_t address) {
    uintptr_t value = 0;
    rd(address, &value, sizeof(value));
    return value;
}

static QString hx(uintptr_t value) {
    return "0x" + QString::number(value, 16);
}

#ifdef _WIN32
struct MsvcCol64 {
    uint32_t signature;
    uint32_t offset;
    uint32_t cdOffset;
    int32_t pTypeDescriptor;
    int32_t pClassDescriptor;
    int32_t pSelf;
};

static QString normalizeMsvcRtti(const char *raw) {
    if (!raw || raw[0] != '.' || raw[1] != '?' || raw[2] != 'A') return {};
    if (raw[3] != 'V' && raw[3] != 'U') return {};
    const char *p = raw + 4;
    const char *end = std::strstr(p, "@@");
    if (!end || end == p) return {};
    std::string body(p, static_cast<size_t>(end - p));
    const size_t at = body.find('@');
    if (at == std::string::npos) {
        return QString::number(body.size()) + QString::fromLatin1(body.data(), static_cast<int>(body.size()));
    }
    const std::string name = body.substr(0, at);
    const std::string ns = body.substr(at + 1);
    if (ns.find('@') != std::string::npos || name.empty() || ns.empty()) {
        return QString::fromLatin1(raw);
    }
    return QStringLiteral("N") + QString::number(ns.size()) +
           QString::fromLatin1(ns.data(), static_cast<int>(ns.size())) +
           QString::number(name.size()) +
           QString::fromLatin1(name.data(), static_cast<int>(name.size())) + QStringLiteral("E");
}

static bool msvcRttiInfo(uintptr_t address, QString &typeOut, uint32_t *offsetOut = nullptr) {
    const uintptr_t vt = word(address);
    if (vt <= 0x10000) return false;
    const uintptr_t colPtr = word(vt - 8);
    if (colPtr <= 0x10000) return false;
    MsvcCol64 col{};
    if (!rd(colPtr, &col, sizeof(col))) return false;
    if (col.signature != 1 || col.pSelf <= 0 || col.pTypeDescriptor <= 0) return false;
    const uintptr_t imageBase = colPtr - static_cast<uint32_t>(col.pSelf);
    const uintptr_t td = imageBase + static_cast<uint32_t>(col.pTypeDescriptor);
    char buf[180]{};
    if (!rd(td + 16, buf, sizeof(buf) - 1)) return false;
    const QString norm = normalizeMsvcRtti(buf);
    if (norm.isEmpty()) return false;
    typeOut = norm;
    if (offsetOut) *offsetOut = col.offset;
    return true;
}

static QString rttiType(uintptr_t address) {
    QString out;
    msvcRttiInfo(address, out);
    return out;
}

static const char *winModuleSuffix(const char *macSuffix) {
    if (std::strcmp(macSuffix, "/libFairlightPage.dylib") == 0) return "\\FairlightPage.dll";
    if (std::strcmp(macSuffix, "/libBMDAudioPlugins.dylib") == 0) return "\\BMDAudioPlugins.dll";
    return macSuffix;
}

static bool imageInfo(uintptr_t address, const char *suffix, uintptr_t *baseOut = nullptr) {
    const uintptr_t vt = word(address);
    if (vt <= 0x10000) return false;
    HMODULE mod = nullptr;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCSTR>(vt), &mod) || !mod) {
        return false;
    }
    char path[MAX_PATH]{};
    const DWORD len = GetModuleFileNameA(mod, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;
    if (!QString::fromLocal8Bit(path, static_cast<int>(len))
             .endsWith(QString::fromLatin1(winModuleSuffix(suffix)), Qt::CaseInsensitive)) {
        return false;
    }
    if (baseOut) *baseOut = reinterpret_cast<uintptr_t>(mod);
    return true;
}
#else
static QString rttiType(uintptr_t address) {
    const uintptr_t vt = word(address);
    if (vt <= 4096) return {};
    const uintptr_t ti = word(vt - 8);
    if (ti <= 4096) return {};
    const uintptr_t namePtr = word(ti + 8);
    if (namePtr <= 4096) return {};
    char buf[180]{};
    if (!rd(namePtr, buf, sizeof(buf) - 1)) return {};
    return QString::fromLatin1(buf);
}

static bool imageInfo(uintptr_t address, const char *suffix, uintptr_t *baseOut = nullptr) {
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void *>(word(address)), &info) || !info.dli_fname) return false;
    if (!QString::fromUtf8(info.dli_fname).endsWith(suffix)) return false;
    if (baseOut) *baseOut = reinterpret_cast<uintptr_t>(info.dli_fbase);
    return true;
}
#endif

static bool stringAt(uintptr_t address, QString &out) {
    const uintptr_t data = word(address);
    struct Header {
        int refs;
        int size;
        uint32_t alloc;
        uint32_t pad;
        int64_t offset;
    } header{};
    if (!rd(data, &header, sizeof(header)) || header.size < 0 || header.size > 240 ||
        header.offset < 24 || header.offset > 256) {
        return false;
    }
    if (header.size == 0) {
        out.clear();
        return true;
    }
    ushort chars[241]{};
    if (!rd(data + header.offset, chars, static_cast<size_t>(header.size) * 2)) return false;
    out = QString::fromUtf16(chars, header.size);
    return true;
}

static QByteArray bytesWithoutPtr(uintptr_t address, int size, int ignoreOffset) {
    QByteArray buf(size, 0);
    if (!rd(address, buf.data(), static_cast<size_t>(size))) return {};
    std::memset(buf.data() + ignoreOffset, 0, sizeof(uintptr_t));
    return buf;
}

static QString shaHex(const QByteArray &data) {
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

struct Resource {
    uintptr_t p;
    QString type;
    QString path;
};

static void walkResourceTree(uintptr_t tree, const QString &path, std::set<uintptr_t> &seen,
                             std::vector<Resource> &out, int depth = 0) {
    if (depth > 12 || seen.count(tree) || !imageInfo(tree, "/libBMDAudioPlugins.dylib") ||
        rttiType(tree) != "N3bmd20PluginUIResourceTreeE") {
        return;
    }
    seen.insert(tree);
    const uintptr_t b = word(tree + 0x10);
    const uintptr_t e = word(tree + 0x18);
    const uintptr_t cap = word(tree + 0x20);
    if (b <= 4096 || e < b || cap < e || cap - b > 65536 || (e - b) % 8 != 0) return;
    for (uintptr_t at = b; at < e; at += 8) {
        const uintptr_t p = word(at);
        if (!imageInfo(p, "/libBMDAudioPlugins.dylib")) continue;
        const QString t = rttiType(p);
        const QString childPath = path + "/" + QString::number((at - b) / 8);
        if (t == "N3bmd20PluginUIResourceTreeE") {
            walkResourceTree(p, childPath, seen, out, depth + 1);
            continue;
        }
        out.push_back({p, t, childPath});
    }
}

struct UIButton {
    uintptr_t item;
    uintptr_t binding;
    uintptr_t node;
};

static void walkContainerTree(uintptr_t node, std::set<uintptr_t> &seen, std::vector<UIButton> &out,
                              int depth = 0) {
    if (!node || depth > 18 || seen.count(node) || seen.size() > 800) return;
#ifdef _WIN32
    uint8_t isNil = 1;
    if (!rd(node + 0x19, &isNil, 1) || isNil != 0) return;
    seen.insert(node);
    const uintptr_t p = word(node + 0x20);
    if (p > 0x10000 && imageInfo(p, "/libFairlightPage.dylib")) {
        QString t;
        uint32_t subOff = 0;
        if (msvcRttiInfo(p, t, &subOff) &&
            (t == "19UiGraphicButtonItem" || t == "10UiDialItem") && subOff == 16) {
            out.push_back({p, word(node + 0x48), node});
        }
    }
    walkContainerTree(word(node), seen, out, depth + 1);
    walkContainerTree(word(node + 0x10), seen, out, depth + 1);
#else
    seen.insert(node);
    const uintptr_t p = word(node + 0x38);
    if (p > 4096 && imageInfo(p, "/libFairlightPage.dylib")) {
        const QString t = rttiType(p);
        if ((t == "19UiGraphicButtonItem" || t == "10UiDialItem") &&
            static_cast<intptr_t>(word(word(p) - 16)) == -16) {
            out.push_back({p, word(node + 0x48), node});
        }
    }
    walkContainerTree(word(node), seen, out, depth + 1);
    walkContainerTree(word(node + 8), seen, out, depth + 1);
#endif
}

#if defined(__aarch64__) || (defined(_WIN32) && defined(_M_X64))
struct ArchProfile {
    const char *version;
    uintptr_t containerVt;
    uintptr_t dialVt;
    uintptr_t dialSetLabel;
    uintptr_t buttonVt;
    uintptr_t buttonSetLabel;
};

static constexpr ArchProfile kProfiles[] = {
#if defined(_WIN32) && defined(_M_X64)
    {"21.2.0-win64", 0x12b57f0, 0x12add18, 0x16d520, 0x12ae920, 0x171a20},
#else
    {"21.2.0", 0x1b6fd58, 0x1b696b0, 0x144ae0, 0x1b69908, 0x1480b0},
    {"21.2.1", 0x1b73d58, 0x1b6d6b0, 0x144d50, 0x1b6d908, 0x148320},
#endif
};

static const ArchProfile *matchProfile(uintptr_t fairlightBase, uintptr_t container) {
    if (container <= 4096 || !imageInfo(container, "/libFairlightPage.dylib") ||
        rttiType(container) != "24FLPluginUIPanelContainer") {
        return nullptr;
    }
    const uintptr_t vt = word(container);
    for (const auto &profile : kProfiles) {
        if (vt == fairlightBase + profile.containerVt) {
            return &profile;
        }
    }
    return nullptr;
}

static bool setLabelForProfile(uintptr_t item, const QString &target, const ArchProfile &profile) {
    const QString t = rttiType(item);
    uintptr_t base = 0;
    if (!imageInfo(item, "/libFairlightPage.dylib", &base) || !base) return false;
    if (t == "10UiDialItem") {
        if (word(item) != base + profile.dialVt) return false;
#if defined(_WIN32) && defined(_M_X64)
        uint8_t code[8]{};
        static constexpr uint8_t kExpected[8] = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74};
        if (!rd(base + profile.dialSetLabel, code, sizeof(code)) ||
            std::memcmp(code, kExpected, sizeof(kExpected)) != 0) {
            return false;
        }
#else
        uint32_t code[2]{};
        if (!rd(base + profile.dialSetLabel, code, 8) || code[0] != 0xa9bc5ff8 || code[1] != 0xa90157f6) {
            return false;
        }
#endif
        QString lo, hi, unit;
        if (!stringAt(item + 0x1b8, lo) || !stringAt(item + 0x1c0, hi) || !stringAt(item + 0x1c8, unit)) {
            return false;
        }
        using Fn = void (*)(void *, const QString &, const QString &, const QString &, const QString &, const void *);
        reinterpret_cast<Fn>(base + profile.dialSetLabel)(reinterpret_cast<void *>(item - 16), target, lo, hi, unit,
                                                          reinterpret_cast<const void *>(item + 0x1e0));
        return true;
    }
    if (t == "19UiGraphicButtonItem") {
        if (word(item) != base + profile.buttonVt) return false;
#if defined(_WIN32) && defined(_M_X64)
        uint8_t code[8]{};
        static constexpr uint8_t kExpected[8] = {0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83};
        if (!rd(base + profile.buttonSetLabel, code, sizeof(code)) ||
            std::memcmp(code, kExpected, sizeof(kExpected)) != 0) {
            return false;
        }
        int align = 0;
        if (!rd(item + 0x80, &align, sizeof(align))) return false;
#else
        uint32_t code[2]{};
        if (!rd(base + profile.buttonSetLabel, code, 8) || code[0] != 0xa9be4ff4 || code[1] != 0xa9017bfd) {
            return false;
        }
        int align = 0;
        if (!rd(item + 0x78, &align, sizeof(align))) return false;
#endif
        using Fn = void (*)(void *, const QString &, int);
        reinterpret_cast<Fn>(base + profile.buttonSetLabel)(reinterpret_cast<void *>(item - 16), target, align);
        return true;
    }
    return false;
}
#endif

static void applyStaticText(uintptr_t tree, const QString &path, const QJsonObject &mapping,
                            QJsonArray &rows, std::set<uintptr_t> &seen, bool &staticChanged,
                            int depth = 0) {
    if (depth > 12 || seen.count(tree) || rttiType(tree) != "N3bmd20PluginUIResourceTreeE" ||
        !imageInfo(tree, "/libBMDAudioPlugins.dylib")) {
        return;
    }
    seen.insert(tree);
    const uintptr_t b = word(tree + 0x10);
    const uintptr_t e = word(tree + 0x18);
    if (b <= 4096 || e < b || e - b > 65536 || (e - b) % 8 != 0) return;

    const uintptr_t model = word(tree + 0xa0);
    const uintptr_t tb = model > 4096 ? word(model + 0x30) : 0;
    const uintptr_t te = model > 4096 ? word(model + 0x38) : 0;
    const bool validModel = tb > 4096 && te >= tb && te - tb <= 32000 && (te - tb) % 0x28 == 0;

    for (uintptr_t at = b; at < e; at += 8) {
        const uintptr_t res = word(at);
        const QString childPath = path + "/" + QString::number((at - b) / 8);
        if (rttiType(res) == "N3bmd20PluginUIResourceTreeE") {
            applyStaticText(res, childPath, mapping, rows, seen, staticChanged, depth + 1);
            continue;
        }
        if (!validModel || rttiType(res) != "N3bmd20PluginUITextResourceE") continue;
        QString source;
        if (!stringAt(res + 0x10, source) || source.trimmed().isEmpty()) continue;
        const QJsonObject m = mapping.value(childPath).toObject();
        if (m.isEmpty() || m.value("source").toString() != source) continue;
        const QString target = m.value("target").toString();
        if (target.isEmpty() || target == source) continue;

        uintptr_t matched = 0;
        int count = 0;
        for (uintptr_t t = tb; t < te; t += 0x28) {
            QString label;
            if (stringAt(t, label) && label == source) {
                matched = t;
                ++count;
            }
        }
        if (count != 1 || !matched) continue;
        const QByteArray before = bytesWithoutPtr(matched, 0x28, 0);
        *reinterpret_cast<QString *>(matched) = target;
        const QByteArray after = bytesWithoutPtr(matched, 0x28, 0);
        QString check;
        const bool ok = stringAt(matched, check) && check == target;
        if (ok) staticChanged = true;
        rows.append(QJsonObject{
            {"kind", "fixed_text"},
            {"path", childPath},
            {"source", source},
            {"target", target},
            {"applied", ok},
            {"non_text_bytes_unchanged", before == after},
            {"non_text_sha256", shaHex(before)},
        });
    }
}

#if defined(__aarch64__) || (defined(_WIN32) && defined(_M_X64))
static void invalidateContainer(QWidget *viewWidget, uintptr_t container, bool staticChanged,
                                const ArchProfile &profile) {
    uintptr_t base = 0;
    if (!imageInfo(container, "/libFairlightPage.dylib", &base) ||
        rttiType(container) != "24FLPluginUIPanelContainer" ||
        word(container) != base + profile.containerVt) {
        viewWidget->update();
        return;
    }
#if defined(_WIN32) && defined(_M_X64)
    HMODULE davUi = GetModuleHandleA("BMDDavUI.dll");
    void *updateSym = davUi ? reinterpret_cast<void *>(GetProcAddress(
                                  davUi, "?update@UiGraphicsViewItemBase@BmdDavUI@@UEAAXXZ"))
                            : nullptr;
    constexpr uintptr_t kScaleOff = 0x1c8;
#else
    void *updateSym = dlsym(RTLD_DEFAULT, "_ZN8BmdDavUI22UiGraphicsViewItemBase6updateEv");
    constexpr uintptr_t kScaleOff = 0x1d8;
#endif
    if (updateSym) {
        using UpdateFn = void (*)(void *);
        reinterpret_cast<UpdateFn>(updateSym)(reinterpret_cast<void *>(container + 16));
    }
    if (staticChanged) {
        double scale = 0.0;
        if (rd(container + kScaleOff, &scale, sizeof(scale)) && scale >= 0.5 && scale <= 8.0) {
            double stale = 0.0;
            std::memcpy(reinterpret_cast<void *>(container + kScaleOff), &stale, sizeof(stale));
        }
    }
    viewWidget->update();
}
#endif

static void loadMaps() {
    if (!uiMaps.isEmpty()) return;
    uiMaps = QJsonDocument::fromJson(QByteArray(R"FSC2120UIMAP({"15BMDFoleySampler":{"root/6":{"source":"Mapping","target":"键位映射"},"root/7":{"source":"Sample","target":"采样"},"root/8":{"source":"Level","target":"电平"},"root/9":{"source":"Filter","target":"滤波器"},"root/17":{"source":"Foley Event Recorder","target":"拟音事件录制器"},"root/19":{"source":"Region","target":"区间"},"root/20":{"source":"Set In","target":"设入点"},"root/22":{"source":"Set Out","target":"设出点"},"root/24":{"source":"Play","target":"播放"},"root/25":{"source":"Loop","target":"循环"},"root/26":{"source":"Stop","target":"停止"},"root/28":{"source":"Record Mode","target":"录制模式"},"root/29":{"source":"Rec","target":"录制"},"root/30":{"source":"Dub","target":"叠录"},"root/31":{"source":"Step","target":"步进"},"root/32":{"source":"Safe","target":"保护"},"root/34":{"source":"Step Edit","target":"步进编辑"},"root/37":{"source":"Delete","target":"删除"},"root/38":{"source":"Audition","target":"试听"},"root/44":{"source":"Tracks","target":"轨道"},"root/46":{"source":"Rec","target":"录制"},"root/47":{"source":"Mute","target":"静音"},"root/48":{"source":"Play","target":"播放"},"root/50":{"source":"Rec","target":"录制"},"root/51":{"source":"Mute","target":"静音"},"root/52":{"source":"Play","target":"播放"},"root/54":{"source":"Rec","target":"录制"},"root/55":{"source":"Mute","target":"静音"},"root/56":{"source":"Play","target":"播放"},"root/58":{"source":"Rec","target":"录制"},"root/59":{"source":"Mute","target":"静音"},"root/60":{"source":"Play","target":"播放"},"root/62":{"source":"Master","target":"主控"},"root/63":{"source":"Level","target":"电平"},"root/12/1":{"source":"Low","target":"最低音"},"root/12/2":{"source":"High","target":"最高音"},"root/12/3":{"source":"Centre","target":"中心音"},"root/12/4":{"source":"Manual","target":"手动"},"root/12/5":{"source":"Auto","target":"自动"},"root/12/9":{"source":"Octave","target":"八度"},"root/12/10":{"source":"Semi","target":"半音"},"root/12/11":{"source":"Fine","target":"微调"},"root/13/1":{"source":"Full","target":"完整"},"root/13/2":{"source":"Active","target":"有效区"},"root/13/3":{"source":"Loop","target":"循环"},"root/13/6":{"source":"Start","target":"起点"},"root/13/7":{"source":"End","target":"终点"},"root/13/10":{"source":"Start","target":"起点"},"root/13/11":{"source":"End","target":"终点"},"root/13/12":{"source":"No Loop","target":"不循环"},"root/13/13":{"source":"One Shot","target":"单次"},"root/13/14":{"source":"Loop","target":"循环"},"root/14/3":{"source":"Level","target":"电平"},"root/14/4":{"source":"Pan","target":"声像"},"root/14/5":{"source":"Vel Sens","target":"力度灵敏度"},"root/14/6":{"source":"Env Sens","target":"包络灵敏度"},"root/14/7":{"source":"Attack","target":"起音时间"},"root/14/8":{"source":"Hold","target":"保持时间"},"root/14/9":{"source":"Decay","target":"衰减时间"},"root/14/10":{"source":"Sustain","target":"维持电平"},"root/14/11":{"source":"Release","target":"释音时间"},"root/15/3":{"source":"Freq","target":"频率"},"root/15/5":{"source":"Vel Sens","target":"力度灵敏度"},"root/15/6":{"source":"Env Sens","target":"包络灵敏度"},"root/15/8":{"source":"Attack","target":"起音时间"},"root/15/9":{"source":"Hold","target":"保持时间"},"root/15/10":{"source":"Decay","target":"衰减时间"},"root/15/11":{"source":"Sustain","target":"维持量"},"root/15/12":{"source":"Release","target":"释音时间"},"root/13/5":{"source":"Range","target":"范围"},"root/13/9":{"source":"Loop","target":"循环"},"root/14/2":{"source":"Level","target":"电平"},"root/15/2":{"source":"Filter","target":"滤波器"},"root/12/6":{"source":"Auto+Tune","target":"自动调音"},"root/12/12":{"source":"Track","target":"音高跟踪"},"root/12/15":{"source":"In Low","target":"输入下限"},"root/12/16":{"source":"In High","target":"输入上限"},"root/12/17":{"source":"Out Low","target":"输出下限"},"root/12/18":{"source":"Out High","target":"输出上限"},"root/15/7":{"source":"Tracking","target":"跟踪"}},"5BMDEq":{"root/7":{"source":"Band 1","target":"频段1"},"root/13":{"source":"Band 2","target":"频段2"},"root/19":{"source":"Band 3","target":"频段3"},"root/25":{"source":"Band 4","target":"频段4"},"root/31":{"source":"Band 5","target":"频段5"},"root/37":{"source":"Band 6","target":"频段6"}},"18BMDDialogProcessor":{"root/25":{"source":"Fast","target":"快速"},"root/26":{"source":"Slow","target":"慢速"},"root/33":{"source":"Fast","target":"快速"},"root/34":{"source":"Slow","target":"慢速"},"root/40":{"source":"Female","target":"女声"},"root/41":{"source":"Male","target":"男声"}},"10BMDChainFX":{"root/5":{"source":"Plugin Chain","target":"插件链"},"root/9":{"source":"Output","target":"输出"}},"15BMDVocalChannel":{"root/25":{"source":"Equalizer","target":"均衡器"}},"10BMDLimiter":{"root/10":{"source":"Soft","target":"柔和"}},"14BMDStereoFixer":{"root/3":{"source":"Format","target":"处理模式"}},"16BMDLoudnessMeter":{"root/0":{"source":"Pause","target":"暂停"},"root/1":{"source":"Reset","target":"重置"}}})FSC2120UIMAP")).object();
}

static void scan() {
    if (applying) return;
    applying = true;
    loadMaps();
    QJsonArray auditPlugins;

    for (QWidget *w : QApplication::allWidgets()) {
        if (!w || !w->isVisible() || w->objectName() != "m_PluginControlView" ||
            QString::fromLatin1(w->metaObject()->className()) != "FLPluginUIPanelView") {
            continue;
        }
        const uintptr_t viewAddr = reinterpret_cast<uintptr_t>(w);
        uintptr_t fairlightBase = 0;
        if (!imageInfo(viewAddr, "/libFairlightPage.dylib", &fairlightBase)) continue;

        QJsonArray rows;
        bool dynamicChanged = false;
        bool staticChanged = false;
        bool qtChanged = false;

        // Global panel Qt widgets: sideChainSource, sideChainLabel, m_TitleLabel, Chain FX m_bypassLabel
        if (QWidget *win = w->window()) {
            for (QWidget *child : win->findChildren<QWidget *>()) {
                if (!child || !child->isVisible()) continue;
                const QString obj = child->objectName();
                if (obj == "sideChainSource" && child->property("text").toString() == "Source") {
                    const QString target = QString::fromUtf8("来源");
                    child->setProperty("text", target);
                    child->update();
                    qtChanged = true;
                    rows.append(QJsonObject{
                        {"kind", "qt_widget"},
                        {"object_name", obj},
                        {"source", "Source"},
                        {"target", target},
                        {"applied", child->property("text").toString() == target},
                    });
                } else if (obj == "sideChainLabel" && child->property("text").toString() == "S/C") {
                    const QString target = QString::fromUtf8("侧链");
                    child->setProperty("text", target);
                    child->update();
                    qtChanged = true;
                    rows.append(QJsonObject{
                        {"kind", "qt_widget"},
                        {"object_name", obj},
                        {"source", "S/C"},
                        {"target", target},
                        {"applied", child->property("text").toString() == target},
                    });
                } else if (obj == "m_TitleLabel") {
                    const QString source = child->property("text").toString();
                    QString target = source;
                    if (target.contains(" - Slot ")) {
                        target.replace(" - Slot ", QString::fromUtf8(" - 槽位 "));
                    } else if (target.endsWith(" -  Input")) {
                        target.replace(target.size() - 9, 9, QString::fromUtf8(" - 输入"));
                    } else if (target.endsWith(" - Input")) {
                        target.replace(target.size() - 8, 8, QString::fromUtf8(" - 输入"));
                    }
                    if (target != source) {
                        child->setProperty("text", target);
                        child->update();
                        qtChanged = true;
                        rows.append(QJsonObject{
                            {"kind", "qt_widget"},
                            {"object_name", obj},
                            {"source", source},
                            {"target", target},
                            {"applied", child->property("text").toString() == target},
                        });
                    }
                } else if (obj == "m_bypassLabel" && !child->hasFocus() &&
                           child->property("text").toString() == "Chain FX") {
                    const QString target = QString::fromUtf8("效果链|Chain FX");
                    {
                        QSignalBlocker blocker(child);
                        child->setProperty("text", target);
                    }
                    child->update();
                    qtChanged = true;
                    rows.append(QJsonObject{
                        {"kind", "qt_widget"},
                        {"object_name", obj},
                        {"source", "Chain FX"},
                        {"target", target},
                        {"applied", child->property("text").toString() == target},
                    });
                }
            }
        }

        QString pluginRtti;
#if defined(__aarch64__) || (defined(_WIN32) && defined(_M_X64))
#if defined(_WIN32) && defined(_M_X64)
        const uintptr_t container = word(viewAddr + 0xd0);
        const ArchProfile *profile = matchProfile(fairlightBase, container);
        const uintptr_t plugin = profile ? word(container + 0xe0) : 0;
        const uintptr_t tree = profile ? word(container + 0xe8) : 0;
        const uintptr_t mapHead = profile ? word(container + 0x108) : 0;
        const uintptr_t treeRoot = mapHead > 0x10000 ? word(mapHead + 0x08) : 0;
        constexpr int kSwitchTextOff = 0x70;
#else
        const uintptr_t container = word(viewAddr + 0xe8);
        const uintptr_t plugin = word(viewAddr + 0x108);
        const ArchProfile *profile = matchProfile(fairlightBase, container);
        const uintptr_t tree = plugin + 0x3a8;
        const uintptr_t treeRoot = profile ? word(container + 0x100) : 0;
        constexpr int kSwitchTextOff = 0x68;
#endif
        if (profile && plugin > 4096 && imageInfo(plugin, "/libBMDAudioPlugins.dylib")) {
            pluginRtti = rttiType(plugin);
            const QJsonObject mapping = uiMaps.value(pluginRtti).toObject();

            if (!mapping.isEmpty() && tree > 4096 && imageInfo(tree, "/libBMDAudioPlugins.dylib") &&
                rttiType(tree) == "N3bmd20PluginUIResourceTreeE") {
                std::set<uintptr_t> seen;
                std::vector<Resource> resources;
                walkResourceTree(tree, "root", seen, resources);
                seen.clear();
                std::vector<UIButton> buttons;
                walkContainerTree(treeRoot, seen, buttons);

                for (const auto &r : resources) {
                    const bool knob = (r.type == "N3bmd20PluginUIKnobResourceE");
                    if (!knob && r.type != "N3bmd22PluginUISwitchResourceE") continue;
                    const uintptr_t bind = word(r.p + (knob ? 0x58 : 0x38));
                    const QString bType = rttiType(bind);
                    if (bType != "N3bmd24PluginUIParameterBindingE" &&
                        bType != "N3bmd21PluginUIActionBindingE") {
                        continue;
                    }
                    const QJsonObject m = mapping.value(r.path).toObject();
                    if (m.isEmpty()) continue;

                    for (const auto &b : buttons) {
                        if (b.binding != bind) continue;
                        const int textOff = knob ? 0x1d0 : kSwitchTextOff;
                        QString source, label;
                        if (!stringAt(r.p + 0x18, source) || !stringAt(b.item + textOff, label) ||
                            source != label || m.value("source").toString() != source) {
                            continue;
                        }
                        const QString target = m.value("target").toString();
                        if (target.isEmpty() || target == label) continue;

                        QByteArray before(64, 0), after(64, 0);
                        rd(bind, before.data(), 64);
                        const bool ok = setLabelForProfile(b.item, target, *profile);
                        rd(bind, after.data(), 64);
                        if (ok) dynamicChanged = true;
                        rows.append(QJsonObject{
                            {"kind", knob ? "knob" : "switch"},
                            {"path", r.path},
                            {"source", source},
                            {"target", target},
                            {"applied", ok},
                            {"binding_bytes_unchanged", before == after},
                        });
                    }
                }

                seen.clear();
                applyStaticText(tree, "root", mapping, rows, seen, staticChanged);
                if (dynamicChanged || staticChanged) {
                    invalidateContainer(w, container, staticChanged, *profile);
                }
            }
        }
#endif

        if (auditEnabled() && (dynamicChanged || staticChanged || qtChanged || !rows.isEmpty())) {
            const std::string key = pluginRtti.isEmpty() ? std::string("panel_qt") : pluginRtti.toStdString();
            const std::string sig = std::to_string(rows.size()) + ":" +
                                    std::to_string(dynamicChanged) + ":" +
                                    std::to_string(staticChanged) + ":" +
                                    std::to_string(qtChanged);
            auto it = lastAuditSignatures.find(key);
            if (it == lastAuditSignatures.end() || it->second != sig) {
                lastAuditSignatures[key] = sig;
                auditPlugins.append(QJsonObject{
                    {"plugin_rtti", pluginRtti},
                    {"dynamic_changed", dynamicChanged},
                    {"static_changed", staticChanged},
                    {"qt_changed", qtChanged},
                    {"items", rows},
                });
            }
        }
    }

#ifndef _WIN32
    if (auditEnabled() && !auditPlugins.isEmpty()) {
        QFile outFile("/tmp/fairlight-plugin-ui-audit.json");
        if (outFile.open(QIODevice::WriteOnly)) {
            outFile.write(QJsonDocument(auditPlugins).toJson(QJsonDocument::Indented));
        }
    }
#endif
    applying = false;
}

}  // namespace fsc_plugin_ui_localizer

extern "C" void fsc_plugin_ui_localizer_scan() { fsc_plugin_ui_localizer::scan(); }
