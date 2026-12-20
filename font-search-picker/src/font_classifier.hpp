#pragma once

#include <QtCore/QString>

namespace font_picker {

// Built-in category IDs (stable keys persisted in config.json)
inline constexpr const char *kCatAll      = "all";
inline constexpr const char *kCatFav      = "favorites";
inline constexpr const char *kCatHeiti    = "heiti";
inline constexpr const char *kCatSongti   = "songti";
inline constexpr const char *kCatKaiti    = "kaiti";
inline constexpr const char *kCatShufa    = "shufa";
inline constexpr const char *kCatShouxie  = "shouxie";
inline constexpr const char *kCatYishu    = "yishu";
inline constexpr const char *kCatOtherZh  = "other_zh";
inline constexpr const char *kCatEnglish  = "english";

inline bool containsAny(const QString &haystack, std::initializer_list<const char *> needles) {
    for (const char *n : needles) {
        if (haystack.contains(QString::fromUtf8(n), Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
}

// Offline automatic classifier for Chinese & English fonts.
// Uses curated creator-font rules + naming heuristics (zero network, zero latency).
inline QString autoClassifyFont(const QString &displayName, const QString &rawName, bool isChinese) {
    const QString combined = displayName + QLatin1Char(' ') + rawName;

    // 1. Curated overrides for popular Chinese creator / editing fonts whose names
    //    do not obviously indicate their category.
    if (containsAny(combined, {
            "得意黑", "Smiley Sans", "阿里巴巴普惠体", "Alibaba PuHuiTi",
            "思源黑体", "Source Han Sans", "Noto Sans SC", "Noto Sans TC", "Noto Sans CJK",
            "苹方", "PingFang", "微软雅黑", "Microsoft YaHei", "冬青黑体", "Hiragino Sans GB",
            "兰亭黑", "Lantinghei", "站酷高端黑", "ZCOOL XiaoWei", "优设好身体",
            "小米兰亭", "MiSans", "HarmonyOS Sans", "OPPO Sans", "vivo Sans",
            "阿里妈妈数黑体", "Alimama ShuHeiTi", "钉钉进步体", "DingTalk JinBuTi",
            "源泉圆体", "狮尾圆体", "霞鹜新晰黑", "LXGW Neo XiHei", "更纱黑体", "Sarasa"
        })) {
        // Fine-tune specific exceptions in the curated list
        if (containsAny(combined, {"站酷小薇", "ZCOOL XiaoWei"})) return QLatin1String(kCatSongti);
        if (containsAny(combined, {"钉钉进步体", "DingTalk JinBuTi", "优设好身体"})) return QLatin1String(kCatYishu);
        return QLatin1String(kCatHeiti);
    }

    if (containsAny(combined, {
            "思源宋体", "Source Han Serif", "Noto Serif SC", "Noto Serif TC", "Noto Serif CJK",
            "汇文明朝", "朱雀仿宋", "京华老宋体", "纳米老宋", "NanoOldSong",
            "仓耳今楷", "方正书宋", "方正小标宋", "方正仿宋", "华文宋体", "STSong",
            "宋体-简", "宋体-繁", "Songti SC", "Songti TC", "报隶"
        })) {
        if (containsAny(combined, {"今楷"})) return QLatin1String(kCatKaiti);
        if (containsAny(combined, {"报隶"})) return QLatin1String(kCatShufa);
        return QLatin1String(kCatSongti);
    }

    if (containsAny(combined, {
            "霞鹜文楷", "LXGW WenKai", "霞鹜臻楷", "LXGW ZhenKai", "全字库正楷",
            "华文楷体", "STKaiti", "楷体-简", "楷体-繁", "Kaiti SC", "Kaiti TC"
        })) {
        return QLatin1String(kCatKaiti);
    }

    if (containsAny(combined, {
            "鸿雷板书", "钟齐志莽", "庞门正道粗书", "演示佛系体", "演示悠然小楷",
            "演示夏行楷", "演示春风楷", "演示秋鸿楷", "马善政", "Ma Shan Zheng",
            "刘建毛草", "Liu Jian Mao Cao", "龙藏体", "Long Cang", "钟齐流江毛草",
            "白路飞云", "清松手写", "黄令东齐伋"
        })) {
        if (containsAny(combined, {"白路", "清松"})) return QLatin1String(kCatShouxie);
        return QLatin1String(kCatShufa);
    }

    if (containsAny(combined, {
            "站酷快乐体", "HappyZcool", "站酷庆科黄油体", "ZCOOL QingKe HuangYou",
            "站酷文艺体", "杨任东竹石体", "霞鹜漫黑", "LXGW Marker Gothic",
            "小赖字体", "Xiaolai", "悠哉字体", "Yozai", "频凡胡涂体", "PFanHuTuTi",
            "余繁真素体", "YuFanZhenSu", "香蕉闻雪灵感体", "猫啃", "奶酪", "呆萌"
        })) {
        return QLatin1String(kCatShouxie);
    }

    if (containsAny(combined, {
            "庞门正道标题体", "庞门正道轻松体", "优设标题黑", "斗鱼追光体", "DOUYU",
            "胡晓波", "香萃打字机", "XiangcuiDazijiti", "字体视界法棍体",
            "字魂伏虎金刚黑", "字魂正酷超级速度体", "字灵超级漫画家", "鼎猎",
            "三极", "造字工房", "锐字", "阿里妈妈东方大楷", "阿里妈妈灵动体", "阿里妈妈刀隶体"
        })) {
        if (containsAny(combined, {"东方大楷"})) return QLatin1String(kCatShufa);
        if (containsAny(combined, {"刀隶体"})) return QLatin1String(kCatShufa);
        if (containsAny(combined, {"萌娃", "手写"})) return QLatin1String(kCatShouxie);
        if (containsAny(combined, {"宋刻"})) return QLatin1String(kCatSongti);
        return QLatin1String(kCatYishu);
    }

    // 2. General keyword rules (Chinese & bilingual)
    if (isChinese) {
        // Calligraphy / Brush (check before kaiti/shouxie so "行楷/毛笔" land here)
        if (containsAny(combined, {
                "毛笔", "书法", "行书", "草书", "行楷", "行草", "狂草", "隶书", "隶体",
                "篆书", "篆体", "小篆", "大篆", "魏碑", "碑体", "瘦金", "板书", "榜书",
                "墨韵", "墨趣", "泼墨", "颜体", "颜真卿", "欧体", "柳体", "赵体", "米芾",
                "王羲之", "苏轼", "黄庭坚", "毛草", "笔刷", "Brush", "Calligraphy"
            })) {
            return QLatin1String(kCatShufa);
        }

        // Handwriting / Cute / Cartoon
        if (containsAny(combined, {
                "手写", "手书", "手绘", "钢笔", "硬笔", "圆珠笔", "铅笔", "粉笔", "马克笔",
                "卡通", "可爱", "萌", "童趣", "童真", "娃娃", "少女", "甜", "糯", "奶",
                "胖", "笨", "喵", "兔", "熊", "涂鸦", "漫画", "俏皮", "顽皮", "呆",
                "快乐", "黄油", "胡涂", "悠哉", "小赖", "手账", "日记", "情书", "便签"
            })) {
            return QLatin1String(kCatShouxie);
        }

        // Display / Artistic / Effect / Textured
        if (containsAny(combined, {
                "艺术", "创意", "海报", "综艺", "标题", "广告", "电影", "机甲", "科技",
                "未来", "赛博", "像素", "点阵", "打字机", "复古", "民国", "国潮", "国风",
                "立体", "阴影", "描边", "镂空", "霓虹", "裂纹", "纹理", "材质", "金属",
                "火焰", "冰", "木刻", "雕版", "印章", "剪纸", "积木", "几何", "摩登",
                "潮流", "街头", "嘻哈", "涂装", "速度", "力量", "金刚", "霸气", "锋芒",
                "江湖", "武侠", "古风", "碑刻", "法棍", "拼音", "刺猬", "伙伴", "西大"
            })) {
            return QLatin1String(kCatYishu);
        }

        // Kai (Regular script)
        if (containsAny(combined, {"楷体", "楷书", "正楷", "小楷", "中楷", "大楷", "文楷", "臻楷", "今楷", "Kaiti", "Kai"})) {
            return QLatin1String(kCatKaiti);
        }

        // Song / Ming / FangSong
        if (containsAny(combined, {
                "宋体", "宋刻", "仿宋", "书宋", "标宋", "报宋", "老宋", "明朝", "明体",
                "筑紫", "新宋", "雅宋", "清宋", "典宋", "刊宋", "Songti", "Song", "Mincho", "Serif"
            })) {
            return QLatin1String(kCatSongti);
        }

        // Hei / Sans / Round
        if (containsAny(combined, {
                "黑体", "雅黑", "准黑", "粗黑", "细黑", "特黑", "超黑", "中黑", "兰亭",
                "苹方", "普惠", "圆体", "幼圆", "琥珀", "准圆", "粗圆", "细圆", "等线",
                "无衬线", "旗黑", "悦黑", "锐黑", "简黑", "繁黑", "大黑", "小黑",
                "Heiti", "Hei", "Gothic", "Sans", "Yuan"
            })) {
            return QLatin1String(kCatHeiti);
        }

        return QLatin1String(kCatOtherZh);
    }

    // 3. Non-Chinese fonts
    return QLatin1String(kCatEnglish);
}

} // namespace font_picker
