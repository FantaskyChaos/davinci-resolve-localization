// 脏鱼项目路径锁（ProjectPathLock v1.0.0）
// 遵循 PLUGIN_ISOLATION_GUIDE.md / resolve-plugin-dev 规范：
//   - 动态库：@rpath/ProjectPathLock.dylib（增量挂载到 libBMDDavUI.dylib）
//   - 配置目录：~/Library/Application Support/ResolveProjectPathLock/
//   - 禁用环境变量：RESOLVE_PROJECT_PATH_LOCK_DISABLE=1
//   - Qt 属性前缀：_df_ppl_*

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 110000
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#endif
#import <objc/runtime.h>
#include <dispatch/dispatch.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QString>
#include <QtCore/QTextStream>
#include <QtCore/QTimer>
#include <QtCore/QVariant>

#include <QtWidgets/qabstractbutton.h>
#include <QtWidgets/qaction.h>
#include <QtWidgets/qapplication.h>
#include <QtWidgets/qfiledialog.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qmenu.h>
#include <QtWidgets/qmessagebox.h>
#include <QtWidgets/qwidget.h>

#include <cstdlib>
#include <dlfcn.h>
#include <functional>
#include "dirty_fish_avatar_data.h"

static NSImage *pplSymbolImage(NSString *name, CGFloat ptSize, NSColor *tint) {
    if (!name.length) return nil;
    NSImage *img = nil;
    if (@available(macOS 11.0, *)) {
        img = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
        if (img) {
            NSImageSymbolConfiguration *cfg = [NSImageSymbolConfiguration configurationWithPointSize:ptSize weight:NSFontWeightRegular];
            img = [img imageWithSymbolConfiguration:cfg] ?: img;
        }
    }
    if (!img) return nil;
    [img setTemplate:YES];
    (void)tint;
    return img;
}

@interface PPLBackdropView : NSView
@property(nonatomic, assign) BOOL opaqueFallback;
@end
@implementation PPLBackdropView
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = self.bounds;
    // 半透明深海青蓝玻璃染色层（配合底层 NSVisualEffectView 呈现真实毛玻璃透光）
    const CGFloat baseA = self.opaqueFallback ? 0.96 : 0.72;
    NSGradient *bg = [[NSGradient alloc] initWithColorsAndLocations:
        [NSColor colorWithRed:15/255.0 green:38/255.0 blue:52/255.0 alpha:baseA], 0.0,
        [NSColor colorWithRed:9/255.0  green:23/255.0 blue:33/255.0 alpha:baseA + 0.06], 0.50,
        [NSColor colorWithRed:7/255.0  green:18/255.0 blue:27/255.0 alpha:baseA + 0.08], 1.0,
        nil];
    [bg drawInRect:b angle:-90.0];

    // 柔和深海青绿环境光晕（更通透）
    auto drawGlow = [&](NSPoint center, CGFloat radius, NSColor *col) {
        NSGradient *g = [[NSGradient alloc] initWithColorsAndLocations:
            col, 0.0,
            [col colorWithAlphaComponent:col.alphaComponent * 0.32], 0.48,
            [col colorWithAlphaComponent:0.0], 1.0,
            nil];
        NSRect r = NSMakeRect(center.x - radius, center.y - radius, radius * 2, radius * 2);
        [g drawInBezierPath:[NSBezierPath bezierPathWithOvalInRect:r] relativeCenterPosition:NSZeroPoint];
    };
    drawGlow(NSMakePoint(b.size.width * 0.84, b.size.height * 0.92), 300, [NSColor colorWithRed:65/255.0 green:235/255.0 blue:215/255.0 alpha:0.22]);
    drawGlow(NSMakePoint(b.size.width * 0.12, b.size.height * 0.94), 260, [NSColor colorWithRed:140/255.0 green:230/255.0 blue:245/255.0 alpha:0.18]);
    drawGlow(NSMakePoint(b.size.width * 0.78, b.size.height * 0.08), 250, [NSColor colorWithRed:45/255.0 green:225/255.0 blue:200/255.0 alpha:0.18]);
    drawGlow(NSMakePoint(b.size.width * 0.16, b.size.height * 0.05), 220, [NSColor colorWithRed:38/255.0 green:185/255.0 blue:185/255.0 alpha:0.12]);
}
@end

@interface PPLGlassCardView : NSView
@property(nonatomic, assign) BOOL isBanner;
@end
@implementation PPLGlassCardView
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = NSInsetRect(self.bounds, 0.75, 0.75);
    NSBezierPath *clip = [NSBezierPath bezierPathWithRoundedRect:b xRadius:14 yRadius:14];
    [NSGraphicsContext saveGraphicsState];
    [clip addClip];

    if (self.isBanner) {
        // 半透明深海玻璃基底
        NSGradient *grad = [[NSGradient alloc] initWithColorsAndLocations:
            [NSColor colorWithRed:32/255.0 green:68/255.0 blue:86/255.0 alpha:0.64], 0.0,
            [NSColor colorWithRed:18/255.0 green:44/255.0 blue:58/255.0 alpha:0.58], 0.55,
            [NSColor colorWithRed:24/255.0 green:78/255.0 blue:88/255.0 alpha:0.66], 1.0,
            nil];
        [grad drawInRect:b angle:0.0];

        // 左上角冰白玻璃镜面反光
        NSGradient *tlSheen = [[NSGradient alloc] initWithColorsAndLocations:
            [NSColor colorWithRed:220/255.0 green:248/255.0 blue:255/255.0 alpha:0.26], 0.0,
            [NSColor colorWithRed:165/255.0 green:232/255.0 blue:245/255.0 alpha:0.08], 0.45,
            [NSColor colorWithRed:165/255.0 green:232/255.0 blue:245/255.0 alpha:0.0], 1.0,
            nil];
        [tlSheen drawInBezierPath:[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(-80, b.size.height - 95, 320, 175)] relativeCenterPosition:NSZeroPoint];

        // 右侧斜向青绿极光玻璃扫光
        NSGradient *aurora = [[NSGradient alloc] initWithColorsAndLocations:
            [NSColor colorWithRed:82/255.0 green:248/255.0 blue:225/255.0 alpha:0.30], 0.0,
            [NSColor colorWithRed:48/255.0 green:220/255.0 blue:202/255.0 alpha:0.10], 0.50,
            [NSColor colorWithRed:52/255.0 green:232/255.0 blue:206/255.0 alpha:0.0], 1.0,
            nil];
        [aurora drawInBezierPath:[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(b.size.width - 250, -90, 420, 290)] relativeCenterPosition:NSZeroPoint];

        NSBezierPath *ribbon = [NSBezierPath bezierPath];
        [ribbon moveToPoint:NSMakePoint(b.size.width - 165, -6)];
        [ribbon curveToPoint:NSMakePoint(b.size.width + 10, b.size.height - 12)
               controlPoint1:NSMakePoint(b.size.width - 98, b.size.height * 0.44)
               controlPoint2:NSMakePoint(b.size.width - 42, b.size.height * 0.70)];
        ribbon.lineWidth = 2.6;
        [[NSColor colorWithRed:135/255.0 green:252/255.0 blue:235/255.0 alpha:0.52] setStroke];
        [ribbon stroke];

        NSBezierPath *ribbon2 = [NSBezierPath bezierPath];
        [ribbon2 moveToPoint:NSMakePoint(b.size.width - 128, -10)];
        [ribbon2 curveToPoint:NSMakePoint(b.size.width + 18, b.size.height * 0.56)
                controlPoint1:NSMakePoint(b.size.width - 68, b.size.height * 0.25)
                controlPoint2:NSMakePoint(b.size.width - 24, b.size.height * 0.48)];
        ribbon2.lineWidth = 1.4;
        [[NSColor colorWithRed:155/255.0 green:248/255.0 blue:240/255.0 alpha:0.34] setStroke];
        [ribbon2 stroke];
    } else {
        // 半透明通透玻璃卡片基底
        NSGradient *grad = [[NSGradient alloc] initWithColorsAndLocations:
            [NSColor colorWithRed:26/255.0 green:54/255.0 blue:70/255.0 alpha:0.54], 0.0,
            [NSColor colorWithRed:14/255.0 green:30/255.0 blue:42/255.0 alpha:0.62], 0.48,
            [NSColor colorWithRed:20/255.0 green:48/255.0 blue:62/255.0 alpha:0.60], 1.0,
            nil];
        [grad drawInRect:b angle:-90.0];

        // 卡片上半部镜面斜向玻璃反光
        NSGradient *glassSheen = [[NSGradient alloc] initWithColorsAndLocations:
            [NSColor colorWithRed:215/255.0 green:248/255.0 blue:255/255.0 alpha:0.14], 0.0,
            [NSColor colorWithRed:180/255.0 green:238/255.0 blue:250/255.0 alpha:0.03], 0.42,
            [NSColor colorWithRed:180/255.0 green:238/255.0 blue:250/255.0 alpha:0.0], 1.0,
            nil];
        [glassSheen drawInRect:NSMakeRect(b.origin.x, b.origin.y + b.size.height * 0.46, b.size.width, b.size.height * 0.54) angle:-78.0];

        // 卡片底缘青绿玻璃折射内光晕
        NSGradient *bottomGlow = [[NSGradient alloc] initWithColorsAndLocations:
            [NSColor colorWithRed:68/255.0 green:236/255.0 blue:214/255.0 alpha:0.24], 0.0,
            [NSColor colorWithRed:48/255.0 green:212/255.0 blue:196/255.0 alpha:0.08], 0.50,
            [NSColor colorWithRed:42/255.0 green:212/255.0 blue:192/255.0 alpha:0.0], 1.0,
            nil];
        NSRect bgRect = NSMakeRect(b.size.width * 0.04, -42, b.size.width * 0.92, 86);
        [bottomGlow drawInBezierPath:[NSBezierPath bezierPathWithOvalInRect:bgRect] relativeCenterPosition:NSZeroPoint];
    }

    // 顶部晶莹冰白玻璃折射高光边（中间亮、两端渐隐）
    NSGradient *topSpec = [[NSGradient alloc] initWithColorsAndLocations:
        [NSColor colorWithRed:205/255.0 green:250/255.0 blue:255/255.0 alpha:0.08], 0.0,
        [NSColor colorWithRed:225/255.0 green:253/255.0 blue:255/255.0 alpha:self.isBanner ? 0.72 : 0.58], 0.28,
        [NSColor colorWithRed:205/255.0 green:250/255.0 blue:255/255.0 alpha:self.isBanner ? 0.52 : 0.36], 0.72,
        [NSColor colorWithRed:205/255.0 green:250/255.0 blue:255/255.0 alpha:0.08], 1.0,
        nil];
    [topSpec drawInRect:NSMakeRect(b.origin.x + 12, b.origin.y + b.size.height - 1.5, b.size.width - 24, 1.5) angle:0.0];

    // 底部青绿玻璃折射反光边
    NSGradient *botSpec = [[NSGradient alloc] initWithColorsAndLocations:
        [NSColor colorWithRed:78/255.0 green:242/255.0 blue:222/255.0 alpha:0.04], 0.0,
        [NSColor colorWithRed:98/255.0 green:248/255.0 blue:228/255.0 alpha:0.42], 0.50,
        [NSColor colorWithRed:78/255.0 green:242/255.0 blue:222/255.0 alpha:0.04], 1.0,
        nil];
    [botSpec drawInRect:NSMakeRect(b.origin.x + 24, b.origin.y + 0.5, b.size.width - 48, 1.2) angle:0.0];

    [NSGraphicsContext restoreGraphicsState];

    clip.lineWidth = 1.1;
    [[NSColor colorWithRed:145/255.0 green:235/255.0 blue:242/255.0 alpha:self.isBanner ? 0.42 : 0.34] setStroke];
    [clip stroke];
}
@end

@interface PPLTealCheckbox : NSButton
@property(nonatomic, assign) BOOL isOrangeAccent;
@end
@implementation PPLTealCheckbox
- (instancetype)initWithFrame:(NSRect)frameRect {
    if ((self = [super initWithFrame:frameRect])) {
        self.bordered = NO;
        self.title = @"";
        [self setButtonType:NSButtonTypeToggle];
    }
    return self;
}
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect box = NSInsetRect(self.bounds, 1.0, 1.0);
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:box xRadius:5.0 yRadius:5.0];
    if (self.state == NSControlStateValueOn) {
        NSGradient *g = self.isOrangeAccent
            ? [[NSGradient alloc] initWithStartingColor:[NSColor colorWithRed:255/255.0 green:168/255.0 blue:62/255.0 alpha:1.0]
                                            endingColor:[NSColor colorWithRed:224/255.0 green:108/255.0 blue:22/255.0 alpha:1.0]]
            : [[NSGradient alloc] initWithStartingColor:[NSColor colorWithRed:42/255.0 green:218/255.0 blue:186/255.0 alpha:1.0]
                                            endingColor:[NSColor colorWithRed:20/255.0 green:160/255.0 blue:136/255.0 alpha:1.0]];
        [g drawInBezierPath:path angle:-90.0];
        path.lineWidth = 0.8;
        if (self.isOrangeAccent) {
            [[NSColor colorWithRed:255/255.0 green:222/255.0 blue:168/255.0 alpha:0.65] setStroke];
        } else {
            [[NSColor colorWithRed:170/255.0 green:255/255.0 blue:240/255.0 alpha:0.55] setStroke];
        }
        [path stroke];

        NSBezierPath *check = [NSBezierPath bezierPath];
        check.lineWidth = 2.1;
        check.lineCapStyle = NSLineCapStyleRound;
        check.lineJoinStyle = NSLineJoinStyleRound;
        [check moveToPoint:NSMakePoint(box.origin.x + box.size.width * 0.24, box.origin.y + box.size.height * 0.52)];
        [check lineToPoint:NSMakePoint(box.origin.x + box.size.width * 0.43, box.origin.y + box.size.height * 0.72)];
        [check lineToPoint:NSMakePoint(box.origin.x + box.size.width * 0.77, box.origin.y + box.size.height * 0.31)];
        [[NSColor whiteColor] setStroke];
        [check stroke];
    } else {
        [[NSColor colorWithRed:11/255.0 green:24/255.0 blue:33/255.0 alpha:0.92] setFill];
        [path fill];
        path.lineWidth = 1.1;
        if (self.isOrangeAccent) {
            [[NSColor colorWithRed:255/255.0 green:166/255.0 blue:72/255.0 alpha:0.55] setStroke];
        } else {
            [[NSColor colorWithRed:118/255.0 green:204/255.0 blue:214/255.0 alpha:0.42] setStroke];
        }
        [path stroke];
    }
}
@end

@interface PPLInputPillView : NSView
@property(nonatomic, assign) BOOL isOrangeAccent;
@end
@implementation PPLInputPillView
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = NSInsetRect(self.bounds, 0.5, 0.5);
    NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:b xRadius:8.0 yRadius:8.0];
    [NSGraphicsContext saveGraphicsState];
    [p addClip];
    NSGradient *g = self.isOrangeAccent
        ? [[NSGradient alloc] initWithColorsAndLocations:
            [NSColor colorWithRed:74/255.0 green:42/255.0 blue:18/255.0 alpha:0.68], 0.0,
            [NSColor colorWithRed:42/255.0 green:24/255.0 blue:11/255.0 alpha:0.78], 1.0,
            nil]
        : [[NSGradient alloc] initWithColorsAndLocations:
            [NSColor colorWithRed:20/255.0 green:42/255.0 blue:56/255.0 alpha:0.62], 0.0,
            [NSColor colorWithRed:10/255.0 green:24/255.0 blue:34/255.0 alpha:0.72], 1.0,
            nil];
    [g drawInRect:b angle:-90.0];
    // 顶部玻璃微反光
    if (self.isOrangeAccent) {
        [[NSColor colorWithRed:255/255.0 green:212/255.0 blue:158/255.0 alpha:0.20] setFill];
    } else {
        [[NSColor colorWithRed:200/255.0 green:246/255.0 blue:255/255.0 alpha:0.14] setFill];
    }
    NSRectFillUsingOperation(NSMakeRect(b.origin.x + 8, b.origin.y + b.size.height - 1.2, b.size.width - 16, 1.0), NSCompositingOperationSourceOver);
    [NSGraphicsContext restoreGraphicsState];
    p.lineWidth = self.isOrangeAccent ? 1.15 : 1.0;
    if (self.isOrangeAccent) {
        [[NSColor colorWithRed:255/255.0 green:168/255.0 blue:76/255.0 alpha:0.62] setStroke];
    } else {
        [[NSColor colorWithRed:135/255.0 green:222/255.0 blue:234/255.0 alpha:0.34] setStroke];
    }
    [p stroke];
}
@end

@interface PPLBehaviorRowView : NSView
@property(nonatomic, assign) PPLTealCheckbox *checkbox;
@end
@implementation PPLBehaviorRowView
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = NSInsetRect(self.bounds, 0.5, 0.5);
    NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:b xRadius:8.0 yRadius:8.0];
    NSGradient *g = [[NSGradient alloc] initWithStartingColor:[NSColor colorWithRed:255/255.0 green:255/255.0 blue:255/255.0 alpha:0.075]
                                                  endingColor:[NSColor colorWithRed:255/255.0 green:255/255.0 blue:255/255.0 alpha:0.028]];
    [g drawInBezierPath:p angle:-90.0];
    p.lineWidth = 1.0;
    [[NSColor colorWithRed:150/255.0 green:232/255.0 blue:242/255.0 alpha:0.20] setStroke];
    [p stroke];
}
- (void)mouseUp:(NSEvent *)event {
    (void)event;
    if (self.checkbox) {
        [self.checkbox performClick:self];
    }
}
@end

@interface PPLGlassButton : NSButton
@property(nonatomic, assign) BOOL isPrimary;
@property(nonatomic, copy) NSString *labelText;
@property(nonatomic, copy) NSString *symbolName;
@end
@implementation PPLGlassButton
- (instancetype)initWithFrame:(NSRect)frameRect {
    if ((self = [super initWithFrame:frameRect])) {
        self.bordered = NO;
        self.title = @"";
    }
    return self;
}
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = NSInsetRect(self.bounds, 0.5, 0.5);
    NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:b xRadius:9.0 yRadius:9.0];
    const BOOL pressed = self.isHighlighted;

    if (self.isPrimary) {
        [NSGraphicsContext saveGraphicsState];
        [p addClip];
        NSGradient *g = [[NSGradient alloc] initWithStartingColor:
            pressed ? [NSColor colorWithRed:24/255.0 green:168/255.0 blue:144/255.0 alpha:1.0]
                    : [NSColor colorWithRed:52/255.0 green:224/255.0 blue:196/255.0 alpha:0.96]
            endingColor:
            pressed ? [NSColor colorWithRed:16/255.0 green:124/255.0 blue:108/255.0 alpha:1.0]
                    : [NSColor colorWithRed:18/255.0 green:142/255.0 blue:124/255.0 alpha:0.96]];
        [g drawInRect:b angle:-90.0];
        // 上半部晶莹玻璃反光
        NSGradient *sheen = [[NSGradient alloc] initWithStartingColor:[NSColor colorWithRed:255/255.0 green:255/255.0 blue:255/255.0 alpha:0.28]
                                                          endingColor:[NSColor colorWithRed:255/255.0 green:255/255.0 blue:255/255.0 alpha:0.0]];
        [sheen drawInRect:NSMakeRect(b.origin.x, b.origin.y + b.size.height * 0.48, b.size.width, b.size.height * 0.52) angle:-90.0];
        [NSGraphicsContext restoreGraphicsState];
        p.lineWidth = 1.1;
        [[NSColor colorWithRed:195/255.0 green:255/255.0 blue:246/255.0 alpha:0.72] setStroke];
        [p stroke];
    } else {
        [NSGraphicsContext saveGraphicsState];
        [p addClip];
        NSGradient *g = [[NSGradient alloc] initWithStartingColor:
            pressed ? [NSColor colorWithRed:26/255.0 green:38/255.0 blue:46/255.0 alpha:0.90]
                    : [NSColor colorWithRed:42/255.0 green:64/255.0 blue:78/255.0 alpha:0.68]
            endingColor:
            pressed ? [NSColor colorWithRed:18/255.0 green:28/255.0 blue:35/255.0 alpha:0.90]
                    : [NSColor colorWithRed:22/255.0 green:36/255.0 blue:48/255.0 alpha:0.76]];
        [g drawInRect:b angle:-90.0];
        NSGradient *sheen = [[NSGradient alloc] initWithStartingColor:[NSColor colorWithRed:230/255.0 green:248/255.0 blue:255/255.0 alpha:0.14]
                                                          endingColor:[NSColor colorWithRed:230/255.0 green:248/255.0 blue:255/255.0 alpha:0.0]];
        [sheen drawInRect:NSMakeRect(b.origin.x, b.origin.y + b.size.height * 0.50, b.size.width, b.size.height * 0.50) angle:-90.0];
        [NSGraphicsContext restoreGraphicsState];
        p.lineWidth = 1.0;
        [[NSColor colorWithRed:165/255.0 green:226/255.0 blue:236/255.0 alpha:0.36] setStroke];
        [p stroke];
    }

    NSFont *font = self.isPrimary ? [NSFont boldSystemFontOfSize:13.0]
                                  : [NSFont systemFontOfSize:13.0 weight:NSFontWeightSemibold];
    NSColor *fg = self.isPrimary ? [NSColor whiteColor]
                                 : [NSColor colorWithRed:220/255.0 green:232/255.0 blue:240/255.0 alpha:1.0];
    NSDictionary *attrs = @{ NSFontAttributeName: font, NSForegroundColorAttributeName: fg };
    NSString *txt = self.labelText ?: @"";
    NSSize ts = [txt sizeWithAttributes:attrs];
    NSImage *icon = self.symbolName.length ? pplSymbolImage(self.symbolName, 13.0, fg) : nil;
    CGFloat iconW = icon ? 15.0 : 0.0;
    CGFloat gap = icon ? 6.0 : 0.0;
    CGFloat totalW = iconW + gap + ts.width;
    CGFloat startX = (b.size.width - totalW) * 0.5;
    if (icon) {
        NSRect ir = NSMakeRect(startX, (b.size.height - iconW) * 0.5, iconW, iconW);
        [NSGraphicsContext saveGraphicsState];
        NSImage *tinted = [icon copy];
        [tinted lockFocus];
        [fg set];
        NSRectFillUsingOperation(NSMakeRect(0, 0, tinted.size.width, tinted.size.height), NSCompositingOperationSourceAtop);
        [tinted unlockFocus];
        [tinted drawInRect:ir];
        [NSGraphicsContext restoreGraphicsState];
    }
    [txt drawAtPoint:NSMakePoint(startX + iconW + gap, (b.size.height - ts.height) * 0.5) withAttributes:attrs];
}
@end

@interface PPLLinkPillButton : NSButton
@property(nonatomic, copy) NSString *pillTitle;
@property(nonatomic, copy) NSString *urlString;
@property(nonatomic, assign) BOOL hovered;
@end
@implementation PPLLinkPillButton
- (instancetype)initWithFrame:(NSRect)frameRect {
    if ((self = [super initWithFrame:frameRect])) {
        self.bordered = NO;
        self.title = @"";
        self.target = self;
        self.action = @selector(openLink:);
        NSTrackingArea *ta = [[NSTrackingArea alloc] initWithRect:NSZeroRect
            options:(NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect)
            owner:self userInfo:nil];
        [self addTrackingArea:ta];
    }
    return self;
}
- (void)resetCursorRects {
    [self addCursorRect:self.bounds cursor:[NSCursor pointingHandCursor]];
}
- (void)mouseEntered:(NSEvent *)event { (void)event; self.hovered = YES; [self setNeedsDisplay:YES]; }
- (void)mouseExited:(NSEvent *)event { (void)event; self.hovered = NO; [self setNeedsDisplay:YES]; }
- (void)openLink:(id)sender {
    (void)sender;
    if (self.urlString.length) {
        NSURL *u = [NSURL URLWithString:self.urlString];
        if (u) [[NSWorkspace sharedWorkspace] openURL:u];
    }
}
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = NSInsetRect(self.bounds, 0.5, 0.5);
    CGFloat radius = b.size.height * 0.5;
    NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:b xRadius:radius yRadius:radius];
    const BOOL pressed = self.isHighlighted;
    const BOOL hi = self.hovered || pressed;

    [NSGraphicsContext saveGraphicsState];
    [p addClip];
    NSGradient *g = [[NSGradient alloc] initWithStartingColor:
        pressed ? [NSColor colorWithRed:26/255.0 green:98/255.0 blue:100/255.0 alpha:0.92]
                : (hi ? [NSColor colorWithRed:32/255.0 green:112/255.0 blue:114/255.0 alpha:0.86]
                      : [NSColor colorWithRed:24/255.0 green:82/255.0 blue:86/255.0 alpha:0.78])
        endingColor:
        pressed ? [NSColor colorWithRed:18/255.0 green:72/255.0 blue:76/255.0 alpha:0.92]
                : (hi ? [NSColor colorWithRed:20/255.0 green:84/255.0 blue:88/255.0 alpha:0.86]
                      : [NSColor colorWithRed:16/255.0 green:62/255.0 blue:68/255.0 alpha:0.82])];
    [g drawInRect:b angle:-90.0];
    // 上半部微弱玻璃反光
    [[NSColor colorWithRed:210/255.0 green:252/255.0 blue:255/255.0 alpha:hi ? 0.18 : 0.11] setFill];
    NSRectFillUsingOperation(NSMakeRect(b.origin.x, b.origin.y + b.size.height * 0.5, b.size.width, b.size.height * 0.5), NSCompositingOperationSourceOver);
    [NSGraphicsContext restoreGraphicsState];

    p.lineWidth = 1.0;
    [[NSColor colorWithRed:125/255.0 green:240/255.0 blue:228/255.0 alpha:hi ? 0.68 : 0.42] setStroke];
    [p stroke];

    NSFont *font = [NSFont systemFontOfSize:11.0 weight:NSFontWeightSemibold];
    NSColor *fg = hi ? [NSColor colorWithRed:228/255.0 green:255/255.0 blue:250/255.0 alpha:1.0]
                     : [NSColor colorWithRed:186/255.0 green:246/255.0 blue:238/255.0 alpha:1.0];
    NSDictionary *attrs = @{ NSFontAttributeName: font, NSForegroundColorAttributeName: fg };
    NSString *txt = self.pillTitle ?: @"";
    NSSize ts = [txt sizeWithAttributes:attrs];
    NSImage *icon = pplSymbolImage(@"arrow.up.right", 9.5, fg);
    CGFloat iconW = icon ? 10.0 : 0.0;
    CGFloat gap = icon ? 4.0 : 0.0;
    CGFloat totalW = ts.width + gap + iconW;
    CGFloat startX = b.origin.x + (b.size.width - totalW) * 0.5;
    // 在 NSButton（isFlipped=YES）坐标系里精确光学居中
    CGFloat textY = b.origin.y + (b.size.height - ts.height) * 0.5 - 0.5;
    [txt drawAtPoint:NSMakePoint(startX, textY) withAttributes:attrs];
    if (icon) {
        NSRect ir = NSMakeRect(startX + ts.width + gap, b.origin.y + (b.size.height - iconW) * 0.5, iconW, iconW);
        NSImage *tinted = [icon copy];
        [tinted lockFocus];
        [fg set];
        NSRectFillUsingOperation(NSMakeRect(0, 0, tinted.size.width, tinted.size.height), NSCompositingOperationSourceAtop);
        [tinted unlockFocus];
        [tinted drawInRect:ir];
    }
}
@end

@interface PPLResolveMiniLogoView : NSView
@end
@implementation PPLResolveMiniLogoView
- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = NSInsetRect(self.bounds, 0.5, 0.5);
    NSBezierPath *bg = [NSBezierPath bezierPathWithRoundedRect:b xRadius:5.0 yRadius:5.0];
    [[NSColor colorWithRed:18/255.0 green:28/255.0 blue:36/255.0 alpha:1.0] setFill];
    [bg fill];
    bg.lineWidth = 0.8;
    [[NSColor colorWithRed:125/255.0 green:205/255.0 blue:218/255.0 alpha:0.35] setStroke];
    [bg stroke];

    auto dot = [](CGFloat cx, CGFloat cy, CGFloat r, NSColor *c) {
        [c setFill];
        [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(cx - r, cy - r, r * 2, r * 2)] fill];
    };
    CGFloat cx = b.origin.x + b.size.width * 0.5;
    CGFloat cy = b.origin.y + b.size.height * 0.5;
    dot(cx, cy + 3.4, 2.7, [NSColor colorWithRed:68/255.0 green:168/255.0 blue:255/255.0 alpha:1.0]);
    dot(cx - 3.1, cy - 2.2, 2.7, [NSColor colorWithRed:64/255.0 green:218/255.0 blue:132/255.0 alpha:1.0]);
    dot(cx + 3.1, cy - 2.2, 2.7, [NSColor colorWithRed:255/255.0 green:108/255.0 blue:92/255.0 alpha:1.0]);
}
@end

@interface PPLCheckboxLink : NSObject
@property(nonatomic, assign) NSTextField *field;
@property(nonatomic, assign) NSView *pill;
- (void)toggleField:(NSButton *)sender;
@end
@implementation PPLCheckboxLink
- (void)toggleField:(NSButton *)sender {
    const BOOL enabled = (sender.state == NSControlStateValueOn);
    self.field.enabled = enabled;
    if (self.pill) {
        self.pill.alphaValue = enabled ? 1.0 : 0.36;
    } else {
        self.field.alphaValue = enabled ? 1.0 : 0.42;
    }
}
@end

@interface PPLSettingsActions : NSObject <NSWindowDelegate>
@property(nonatomic, assign) BOOL saved;
- (void)save:(id)sender;
- (void)cancel:(id)sender;
@end
@implementation PPLSettingsActions
- (void)save:(id)sender { (void)sender; self.saved = YES; [NSApp stopModal]; }
- (void)cancel:(id)sender { (void)sender; self.saved = NO; [NSApp stopModal]; }
- (BOOL)windowShouldClose:(NSWindow *)sender { (void)sender; self.saved = NO; [NSApp stopModal]; return NO; }
@end

namespace project_path_lock {

struct PluginState {
    bool enabled = true;
    bool autoInferEnabled = true;
    bool offlineProtectEnabled = true;
    bool lockWorkingFolders = true;
    bool lockDeliverOutput = true;
    bool redirectFileDialogs = true;
    bool syncProxyLocation = true;

    QString subdirCacheClip = "10_Cache/CacheClip";
    QString subdirProxy = "10_Cache/Proxy";
    QString subdirGallery = "10_Cache/Gallery";
    QString subdirOutput = "09_Output";
    QString subdirSubtitles = "08_Subtitles";
    QString subdirFootages = "02_Footages";
    QString subdirRenderInPlace = "07_RInP";
    QString subdirStillExport = "06_AI/IN";
    bool subdirCacheClipEnabled = true;
    bool subdirProxyEnabled = true;
    bool subdirGalleryEnabled = true;
    bool subdirOutputEnabled = true;
    bool subdirSubtitlesEnabled = true;
    bool subdirFootagesEnabled = true;
    bool subdirRenderInPlaceEnabled = true;
    bool subdirStillExportEnabled = true;

    // 运行时同步状态
    QString status = "idle"; // idle | disabled | no_project | template_skipped | unbound | online | offline_protected
    QString projectId;
    QString projectName;
    QString currentPage;
    QString projectRoot;
    QString volumeRoot;
    QString resolvedOutput;
    QString resolvedSubtitles;
    QString resolvedFootages;
    QString resolvedRenderInPlace;
    QString resolvedStillExport;

    bool suppressDialogRedirect = false;
};

static bool g_installed = false;
static bool g_menuInstalled = false;
static bool g_bridgeBusy = false;
static bool g_pendingForceSync = false;
static bool g_swizzled = false;

static PluginState g_state;
static QProcess *g_bridgeProc = nullptr;
static QByteArray g_stdoutBuf;
static QTimer *g_syncTimer = nullptr;
static QTimer *g_deliverBtnTimer = nullptr;
static id g_mountObserver = nil;
static id g_unmountObserver = nil;
static QPointer<QLabel> g_toastLabel;
static QTimer *g_toastTimer = nullptr;
static QPointer<QLabel> g_deliverResetBtn;

// 菜单项句柄
static QPointer<QAction> g_enableAct;
static QPointer<QAction> g_statusInfoAct;
static QPointer<QAction> g_rootInfoAct;
static QPointer<QAction> g_resetDeliverAct;
static QPointer<QAction> g_bindManualAct;
static QPointer<QAction> g_syncNowAct;
static QPointer<QAction> g_unbindAct;
static QPointer<QAction> g_openFootagesAct, g_openOutputAct, g_openRenderAct, g_openStillAct, g_openSubtitlesAct;

static QString configDirPath() {
    QString base = QDir::homePath() + "/Library/Application Support/ResolveProjectPathLock";
    QDir().mkpath(base);
    return base;
}

static QString configFilePath() {
    return configDirPath() + "/config.json";
}

static QString logFilePath() {
    return configDirPath() + "/plugin.log";
}

static void appendLog(const QString &line) {
    QFile f(logFilePath());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    QTextStream out(&f);
    out << QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss.zzz") << " " << line << "\n";
    out.flush();
}

static QString locateBridgeScript() {
    const QString userCopy = configDirPath() + "/resolve_path_bridge.py";
    if (QFileInfo::exists(userCopy)) return userCopy;

    Dl_info info{};
    if (dladdr((void *)&locateBridgeScript, &info) && info.dli_fname) {
        QFileInfo fi(QString::fromUtf8(info.dli_fname));
        const QString sibling = fi.absolutePath() + "/resolve_path_bridge.py";
        if (QFileInfo::exists(sibling)) return sibling;
    }
    return userCopy;
}

static void loadLocalConfig() {
    QFile f(configFilePath());
    if (!f.open(QIODevice::ReadOnly)) return;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return;
    const QJsonObject obj = doc.object();

    if (obj.contains("enabled")) g_state.enabled = obj.value("enabled").toBool(true);
    if (obj.contains("autoInferEnabled")) g_state.autoInferEnabled = obj.value("autoInferEnabled").toBool(true);
    if (obj.contains("offlineProtectEnabled")) g_state.offlineProtectEnabled = obj.value("offlineProtectEnabled").toBool(true);
    if (obj.contains("lockWorkingFolders")) g_state.lockWorkingFolders = obj.value("lockWorkingFolders").toBool(true);
    if (obj.contains("lockDeliverOutput")) g_state.lockDeliverOutput = obj.value("lockDeliverOutput").toBool(true);
    if (obj.contains("redirectFileDialogs")) g_state.redirectFileDialogs = obj.value("redirectFileDialogs").toBool(true);
    if (obj.contains("syncProxyLocation")) g_state.syncProxyLocation = obj.value("syncProxyLocation").toBool(true);

    const QJsonObject enabled = obj.value("subdirEnabled").toObject();
    g_state.subdirCacheClipEnabled = enabled.value("cacheClip").toBool(true);
    g_state.subdirProxyEnabled = enabled.value("proxy").toBool(true);
    g_state.subdirGalleryEnabled = enabled.value("gallery").toBool(true);
    g_state.subdirOutputEnabled = enabled.value("output").toBool(true);
    g_state.subdirSubtitlesEnabled = enabled.value("subtitles").toBool(true);
    g_state.subdirFootagesEnabled = enabled.value("footages").toBool(true);
    g_state.subdirRenderInPlaceEnabled = enabled.value("renderInPlace").toBool(true);
    g_state.subdirStillExportEnabled = enabled.value("stillExport").toBool(true);

    const QJsonObject sub = obj.value("subdirs").toObject();
    if (!sub.isEmpty()) {
        g_state.subdirCacheClip = sub.value("cacheClip").toString("10_Cache/CacheClip");
        g_state.subdirProxy = sub.value("proxy").toString("10_Cache/Proxy");
        g_state.subdirGallery = sub.value("gallery").toString("10_Cache/Gallery");
        g_state.subdirOutput = sub.value("output").toString("09_Output");
        g_state.subdirSubtitles = sub.value("subtitles").toString("08_Subtitles");
        g_state.subdirFootages = sub.value("footages").toString("02_Footages");
        g_state.subdirRenderInPlace = sub.value("renderInPlace").toString("07_RInP");
        g_state.subdirStillExport = sub.value("stillExport").toString("06_AI/IN");
    }
}

static void saveLocalConfig() {
    QJsonObject obj;
    QFile rf(configFilePath());
    if (rf.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(rf.readAll());
        if (doc.isObject()) obj = doc.object();
        rf.close();
    }

    obj["enabled"] = g_state.enabled;
    obj["autoInferEnabled"] = g_state.autoInferEnabled;
    obj["offlineProtectEnabled"] = g_state.offlineProtectEnabled;
    obj["lockWorkingFolders"] = g_state.lockWorkingFolders;
    obj["lockDeliverOutput"] = g_state.lockDeliverOutput;
    obj["redirectFileDialogs"] = g_state.redirectFileDialogs;
    obj["syncProxyLocation"] = g_state.syncProxyLocation;
    QJsonObject enabled;
    enabled["cacheClip"] = g_state.subdirCacheClipEnabled;
    enabled["proxy"] = g_state.subdirProxyEnabled;
    enabled["gallery"] = g_state.subdirGalleryEnabled;
    enabled["output"] = g_state.subdirOutputEnabled;
    enabled["subtitles"] = g_state.subdirSubtitlesEnabled;
    enabled["footages"] = g_state.subdirFootagesEnabled;
    enabled["renderInPlace"] = g_state.subdirRenderInPlaceEnabled;
    enabled["stillExport"] = g_state.subdirStillExportEnabled;
    obj["subdirEnabled"] = enabled;

    QJsonObject sub = obj.value("subdirs").toObject();
    sub["cacheClip"] = g_state.subdirCacheClip;
    sub["proxy"] = g_state.subdirProxy;
    sub["gallery"] = g_state.subdirGallery;
    sub["output"] = g_state.subdirOutput;
    sub["subtitles"] = g_state.subdirSubtitles;
    sub["footages"] = g_state.subdirFootages;
    sub["renderInPlace"] = g_state.subdirRenderInPlace;
    sub["stillExport"] = g_state.subdirStillExport;
    obj["subdirs"] = sub;

    QSaveFile wf(configFilePath());
    if (!wf.open(QIODevice::WriteOnly)) return;
    wf.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
    wf.commit();
}

static void showToast(const QString &msg, int durationMs = 3800) {
    if (msg.trimmed().isEmpty()) return;
    QWidget *parent = QApplication::activeWindow();
    if (!parent) {
        const auto tops = QApplication::topLevelWidgets();
        for (QWidget *w : tops) {
            if (w && w->isVisible() && w->width() > 600 && w->height() > 400) {
                parent = w;
                break;
            }
        }
    }
    if (!parent) return;

    if (!g_toastLabel) {
        QLabel *lbl = new QLabel(parent);
        lbl->setProperty("_df_ppl_toast", true);
        lbl->setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        lbl->setAttribute(Qt::WA_ShowWithoutActivating, true);
        lbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        lbl->setStyleSheet(
            "QLabel {"
            "  background-color: rgba(24, 26, 31, 232);"
            "  color: #F3F5F8;"
            "  border: 1px solid rgba(90, 175, 255, 160);"
            "  border-radius: 8px;"
            "  padding: 10px 16px;"
            "  font-size: 13px;"
            "  font-weight: 500;"
            "}");
        g_toastLabel = lbl;
    }

    g_toastLabel->setText("🔒 脏鱼路径锁：" + msg);
    g_toastLabel->adjustSize();

    const QPoint topRight = parent->mapToGlobal(QPoint(parent->width(), 0));
    const int x = topRight.x() - g_toastLabel->width() - 28;
    const int y = topRight.y() + 56;
    g_toastLabel->move(x, y);
    g_toastLabel->show();
    g_toastLabel->raise();

    if (!g_toastTimer) {
        g_toastTimer = new QTimer(QCoreApplication::instance());
        g_toastTimer->setSingleShot(true);
        QObject::connect(g_toastTimer, &QTimer::timeout, []() {
            if (g_toastLabel) g_toastLabel->hide();
        });
    }
    g_toastTimer->start(durationMs);
}

static QString statusLabelZh(const QString &st) {
    if (st == "online") return "已锁定（在线）";
    if (st == "offline_protected") return "离线保护中（已暂关缓存）";
    if (st == "unbound") return "待绑定（拖入主素材锚点目录中的素材自动识别）";
    if (st == "template_skipped") return "模板项目（已自动跳过）";
    if (st == "disabled") return "已暂停";
    return "未检测到打开的项目";
}

static void refreshMenuInfo() {
    if (g_enableAct) g_enableAct->setChecked(g_state.enabled);
    if (g_statusInfoAct) {
        const QString pName = g_state.projectName.isEmpty() ? "—" : g_state.projectName;
        g_statusInfoAct->setText(QString("当前项目：%1  [%2]").arg(pName, statusLabelZh(g_state.status)));
    }
    if (g_rootInfoAct) {
        if (g_state.projectRoot.isEmpty()) {
            g_rootInfoAct->setText("绑定目录：未绑定");
        } else {
            QString shortRoot = g_state.projectRoot;
            if (shortRoot.length() > 54) {
                shortRoot = "…" + shortRoot.right(52);
            }
            g_rootInfoAct->setText(QString("绑定目录：%1").arg(shortRoot));
        }
    }
    if (g_resetDeliverAct) {
        const bool canResetDeliver = g_state.enabled && g_state.status == "online" &&
            g_state.subdirOutputEnabled && !g_state.resolvedOutput.isEmpty();
        g_resetDeliverAct->setEnabled(canResetDeliver);
    }
    if (g_unbindAct) {
        g_unbindAct->setEnabled(!g_state.projectId.isEmpty() && !g_state.projectRoot.isEmpty());
    }
    if (g_openFootagesAct) g_openFootagesAct->setEnabled(g_state.subdirFootagesEnabled);
    if (g_openOutputAct) g_openOutputAct->setEnabled(g_state.subdirOutputEnabled);
    if (g_openRenderAct) g_openRenderAct->setEnabled(g_state.subdirRenderInPlaceEnabled);
    if (g_openStillAct) g_openStillAct->setEnabled(g_state.subdirStillExportEnabled);
    if (g_openSubtitlesAct) g_openSubtitlesAct->setEnabled(g_state.subdirSubtitlesEnabled);
}

static void sendBridgeCommand(const QJsonObject &cmdObj);
static void updateDeliverResetOverlay();

static void requestResetDeliverTarget() {
    if (g_state.status != "online" || g_state.projectRoot.isEmpty()) {
        showToast("当前项目尚未绑定在线目录，无法指回导出目录");
        return;
    }
    if (!g_state.subdirOutputEnabled || g_state.resolvedOutput.isEmpty()) {
        showToast("交付导出目录未启用");
        return;
    }
    QJsonObject req;
    req["cmd"] = "apply_deliver_target";
    req["targetDir"] = g_state.resolvedOutput;
    sendBridgeCommand(req);
}

static QWidget *findResolveMainWindow() {
    QWidget *best = nullptr;
    qint64 bestArea = 0;
    for (QWidget *w : QApplication::topLevelWidgets()) {
        if (!w || !w->isVisible() || w->width() < 800 || w->height() < 500) continue;
        const Qt::WindowType wt = w->windowType();
        if (wt == Qt::Dialog || wt == Qt::Sheet || wt == Qt::Popup ||
            wt == Qt::Tool || wt == Qt::ToolTip || wt == Qt::SplashScreen) {
            continue;
        }
        const qint64 area = static_cast<qint64>(w->width()) * static_cast<qint64>(w->height());
        if (area > bestArea) {
            bestArea = area;
            best = w;
        }
    }
    return best;
}

static QWidget *findDeliverHostContainer(QAbstractButton *browseBtn, QWidget *win) {
    if (!browseBtn || !win) return nullptr;
    QWidget *cur = browseBtn->parentWidget();
    QWidget *best = nullptr;
    // 向上找第一个属于左侧渲染设置面板、且顶部空间足够放按钮（>= 34px）的局部容器（绝不取顶层 win）
    for (int depth = 0; cur && cur != win && depth < 8; ++depth, cur = cur->parentWidget()) {
        if (!cur->isVisible()) return nullptr;
        const QPoint rel = browseBtn->mapTo(cur, QPoint(0, 0));
        if (rel.y() >= 34 && cur->width() >= browseBtn->width() + 40 &&
            cur->width() <= static_cast<int>(win->width() * 0.65)) {
            best = cur;
            break;
        }
    }
    return best;
}

static QAbstractButton *findDeliverBrowseButton(QWidget *win, QWidget **outHost) {
    if (outHost) *outHost = nullptr;
    if (!win) return nullptr;
    const int maxX = static_cast<int>(win->width() * 0.48);
    const int maxY = static_cast<int>(win->height() * 0.48);
    QAbstractButton *bestBtn = nullptr;
    QWidget *bestHost = nullptr;
    int bestScore = -1;

    const QList<QAbstractButton *> buttons = win->findChildren<QAbstractButton *>();
    for (QAbstractButton *btn : buttons) {
        if (!btn || !btn->isVisible()) continue;
        if (btn->property("_df_ppl_deliver_reset_btn").toBool()) continue;
        const int bw = btn->width();
        const int bh = btn->height();
        if (bw < 28 || bw > 180 || bh < 14 || bh > 46) continue;

        QString text = btn->text().trimmed();
        text.remove('&');
        text.remove("...");
        text.remove(QStringLiteral("…"));
        text = text.trimmed().toLower();
        if (text != "browse" && text != QStringLiteral("浏览") && text != QStringLiteral("瀏覽")) {
            continue;
        }

        const QPoint topLeft = btn->mapTo(win, QPoint(0, 0));
        if (topLeft.x() < 0 || topLeft.y() < 0 || topLeft.x() > maxX || topLeft.y() > maxY) {
            continue;
        }

        QWidget *host = findDeliverHostContainer(btn, win);
        if (!host) continue;

        int score = 1000 - topLeft.y();
        const QList<QLineEdit *> edits = host->findChildren<QLineEdit *>();
        for (QLineEdit *ed : edits) {
            if (!ed || !ed->isVisible()) continue;
            const QPoint edPos = ed->mapTo(win, QPoint(0, 0));
            if (qAbs(edPos.y() - topLeft.y()) <= 16 && edPos.x() < topLeft.x()) {
                score += 500;
                break;
            }
        }
        if (score > bestScore) {
            bestScore = score;
            bestBtn = btn;
            bestHost = host;
        }
    }
    if (outHost) *outHost = bestHost;
    return bestBtn;
}

class DeliverResetClickFilter : public QObject {
public:
    explicit DeliverResetClickFilter(QObject *parent = nullptr) : QObject(parent) {}
protected:
    bool eventFilter(QObject *obj, QEvent *event) override {
        if (event && event->type() == QEvent::MouseButtonRelease) {
            requestResetDeliverTarget();
            return true;
        }
        return QObject::eventFilter(obj, event);
    }
};

static void updateDeliverResetOverlay() {
    const bool shouldShow = g_state.enabled &&
        g_state.status == "online" &&
        g_state.subdirOutputEnabled &&
        !g_state.resolvedOutput.isEmpty() &&
        g_state.currentPage.compare("deliver", Qt::CaseInsensitive) == 0;

    if (!shouldShow) {
        if (g_deliverResetBtn) g_deliverResetBtn->hide();
        if (g_deliverBtnTimer && g_deliverBtnTimer->isActive()) g_deliverBtnTimer->stop();
        return;
    }

    QWidget *win = findResolveMainWindow();
    QWidget *host = nullptr;
    QAbstractButton *browseBtn = win ? findDeliverBrowseButton(win, &host) : nullptr;
    if (!win || !browseBtn || !host || QApplication::activeModalWidget() != nullptr) {
        if (g_deliverResetBtn) g_deliverResetBtn->hide();
        if (!g_deliverBtnTimer) {
            g_deliverBtnTimer = new QTimer(QCoreApplication::instance());
            g_deliverBtnTimer->setInterval(500);
            QObject::connect(g_deliverBtnTimer, &QTimer::timeout, []() {
                updateDeliverResetOverlay();
            });
        }
        if (!g_deliverBtnTimer->isActive()) g_deliverBtnTimer->start();
        return;
    }

    // 直接挂载到交付页「渲染设置」局部容器 host 内：
    // 切离交付页或折叠面板时，Qt 会 0ms 同步隐藏，绝不会在剪辑页或弹窗上残留。
    if (!g_deliverResetBtn || g_deliverResetBtn->parentWidget() != host) {
        if (g_deliverResetBtn) g_deliverResetBtn->deleteLater();
        QLabel *btn = new QLabel(QStringLiteral("↩ 导出目录"), host);
        btn->setObjectName(QLatin1String("DFPPLDeliverResetBtn"));
        btn->setProperty("_df_ppl_deliver_reset_btn", true);
        btn->setAlignment(Qt::AlignCenter);
        btn->setFocusPolicy(Qt::NoFocus);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setAttribute(Qt::WA_Hover, true);
        btn->setStyleSheet(
            "QLabel {"
            "  background-color: rgba(24, 34, 40, 238);"
            "  color: #D9F2EE;"
            "  border: 1px solid rgba(56, 206, 184, 195);"
            "  border-radius: 12px;"
            "  font-size: 11px;"
            "  font-weight: 600;"
            "  padding: 0px 4px;"
            "}"
            "QLabel:hover {"
            "  background-color: rgba(31, 118, 108, 248);"
            "  color: #FFFFFF;"
            "  border: 1px solid #4EEAD4;"
            "}"
        );
        btn->installEventFilter(new DeliverResetClickFilter(btn));
        g_deliverResetBtn = btn;
    }

    g_deliverResetBtn->setToolTip(
        QString("一键将交付输出位置指回项目导出目录：\n%1").arg(g_state.resolvedOutput));

    const QPoint brTopLeft = browseBtn->mapTo(host, QPoint(0, 0));
    const int btnW = qBound(76, browseBtn->width(), 96);
    const int btnH = qBound(22, browseBtn->height(), 28);
    // 严格定位在「浏览」按钮正上方（“文件名称”行右侧空白区），右边缘与「浏览」按钮对齐
    const int x = brTopLeft.x() + browseBtn->width() - btnW;
    int y = brTopLeft.y() - btnH - 10;

    // 若上方存在「文件名称」输入框，直接与该行垂直居中对齐
    int bestDy = 1000;
    int alignedY = y;
    const QList<QWidget *> siblings = host->findChildren<QWidget *>();
    for (QWidget *sib : siblings) {
        if (!sib || !sib->isVisible() || sib == browseBtn || sib == g_deliverResetBtn) continue;
        if (sib->width() < 80 || sib->height() < 16 || sib->height() > 36) continue;
        const QPoint sPos = sib->mapTo(host, QPoint(0, 0));
        const int dy = brTopLeft.y() - sPos.y();
        if (dy >= 20 && dy <= 52 && sPos.x() < brTopLeft.x() &&
            sPos.x() + sib->width() <= x + 4 && dy < bestDy) {
            bestDy = dy;
            alignedY = sPos.y() + (sib->height() - btnH) / 2;
        }
    }
    y = alignedY;
    if (y < 4 || x < 4) {
        g_deliverResetBtn->hide();
        return;
    }

    g_deliverResetBtn->setGeometry(x, y, btnW, btnH);
    g_deliverResetBtn->show();
    g_deliverResetBtn->raise();

    if (!g_deliverBtnTimer) {
        g_deliverBtnTimer = new QTimer(QCoreApplication::instance());
        g_deliverBtnTimer->setInterval(500);
        QObject::connect(g_deliverBtnTimer, &QTimer::timeout, []() {
            updateDeliverResetOverlay();
        });
    }
    if (!g_deliverBtnTimer->isActive()) {
        g_deliverBtnTimer->start();
    }
}

static void requestSync(bool force) {
    if (!g_state.enabled && !force) {
        g_state.status = "disabled";
        refreshMenuInfo();
        updateDeliverResetOverlay();
        return;
    }
    if (g_bridgeBusy) {
        if (force) g_pendingForceSync = true;
        return;
    }
    QJsonObject req;
    req["cmd"] = "sync";
    req["force"] = force;
    sendBridgeCommand(req);
}

static QString formatSizeBytes(qint64 bytes) {
    if (bytes >= 1024LL * 1024 * 1024) {
        return QString::number(bytes / (1024.0 * 1024.0 * 1024.0), 'f', 2) + " GB";
    }
    if (bytes >= 1024LL * 1024) {
        return QString::number(bytes / (1024.0 * 1024.0), 'f', 1) + " MB";
    }
    if (bytes >= 1024LL) {
        return QString::number(bytes / 1024.0, 'f', 1) + " KB";
    }
    return QString::number(bytes) + " B";
}

static QString g_lastCommandName;

static void handleBridgeResponse(const QJsonObject &resp) {
    g_bridgeBusy = false;
    const QString cmd = g_lastCommandName;
    g_lastCommandName.clear();

    if (cmd == "scan_orphans") {
        const QJsonArray items = resp.value("items").toArray();
        QWidget *parent = QApplication::activeWindow();
        if (items.isEmpty()) {
            QMessageBox::information(parent, "清理本机残留缓存",
                "未在本机 ~/Movies/CacheClip 中发现属于已绑定外置硬盘项目的残留缓存。");
            return;
        }
        qint64 totalBytes = 0;
        QStringList lines;
        QJsonArray ids;
        for (const QJsonValue &v : items) {
            const QJsonObject it = v.toObject();
            const qint64 sz = static_cast<qint64>(it.value("sizeBytes").toDouble(0));
            totalBytes += sz;
            ids.append(it.value("projectId").toString());
            lines << QString("• %1（%2）").arg(it.value("projectName").toString(), formatSizeBytes(sz));
        }
        const QString msg = QString("检测到 %1 个外置硬盘项目在本机残留的缓存（合计 %2）：\n\n%3\n\n确认删除这些本机残留缓存吗？（不会影响外置硬盘上的缓存）")
            .arg(items.size()).arg(formatSizeBytes(totalBytes), lines.join("\n"));
        if (QMessageBox::question(parent, "清理本机残留缓存", msg, QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes) {
            QJsonObject cleanReq;
            cleanReq["cmd"] = "clean_orphans";
            cleanReq["projectIds"] = ids;
            sendBridgeCommand(cleanReq);
        }
        return;
    }

    if (cmd == "clean_orphans") {
        const int cnt = resp.value("removedCount").toInt(0);
        const qint64 freed = static_cast<qint64>(resp.value("freedBytes").toDouble(0));
        showToast(QString("已清理 %1 个本机残留缓存，释放 %2").arg(cnt).arg(formatSizeBytes(freed)));
        appendLog(QString("CLEAN_ORPHANS count=%1 freed=%2").arg(cnt).arg(freed));
        return;
    }

    if (cmd == "scan_external_media") {
        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = @"检查项目外散落素材";
        if (!resp.value("ok").toBool()) {
            alert.informativeText = @"当前项目尚未绑定有效目录，暂时无法检查素材路径。";
            [alert addButtonWithTitle:@"好"];
            [alert runModal];
            return;
        }
        const QJsonArray items = resp.value("items").toArray();
        if (items.isEmpty()) {
            alert.informativeText = @"所有素材均已规范存放在当前项目目录内";
            [alert addButtonWithTitle:@"好"];
            [alert runModal];
            return;
        }
        QStringList paths;
        for (const QJsonValue &value : items) paths << value.toString();
        const bool truncated = resp.value("truncated").toBool();
        QString message = QString("发现 %1 个项目外散落素材，可直接一键挪入项目并自动重链接，避免脱机：\n\n%2")
            .arg(resp.value("count").toInt(items.size()))
            .arg(paths.join("\n"));
        if (truncated) message += "\n\n列表已截断。";
        alert.alertStyle = NSAlertStyleWarning;
        alert.informativeText = message.toNSString();

        const QString footageLabel = g_state.subdirFootages.isEmpty() ? QString("主素材目录") : g_state.subdirFootages;
        const bool canUseFootageDir = g_state.subdirFootagesEnabled && !g_state.resolvedFootages.isEmpty();
        if (canUseFootageDir) {
            [alert addButtonWithTitle:QString("一键挪到 %1").arg(footageLabel).toNSString()];
        }
        [alert addButtonWithTitle:@"挪到其他文件夹…"];
        [alert addButtonWithTitle:@"暂不处理"];

        const NSModalResponse choice = [alert runModal];
        QString targetDir;
        if (canUseFootageDir) {
            if (choice == NSAlertFirstButtonReturn) {
                targetDir = g_state.resolvedFootages;
            } else if (choice == NSAlertSecondButtonReturn) {
                NSOpenPanel *panel = [NSOpenPanel openPanel];
                panel.canChooseFiles = NO;
                panel.canChooseDirectories = YES;
                panel.canCreateDirectories = YES;
                panel.allowsMultipleSelection = NO;
                panel.title = @"选择外部散落素材的归位目录";
                if (!g_state.projectRoot.isEmpty() && QDir(g_state.projectRoot).exists()) {
                    panel.directoryURL = [NSURL fileURLWithPath:g_state.projectRoot.toNSString() isDirectory:YES];
                }
                g_state.suppressDialogRedirect = true;
                const NSModalResponse pickRes = [panel runModal];
                g_state.suppressDialogRedirect = false;
                if (pickRes == NSModalResponseOK && panel.URL.isFileURL) {
                    targetDir = QString::fromNSString(panel.URL.path ?: @"");
                }
            }
        } else if (choice == NSAlertFirstButtonReturn) {
            NSOpenPanel *panel = [NSOpenPanel openPanel];
            panel.canChooseFiles = NO;
            panel.canChooseDirectories = YES;
            panel.canCreateDirectories = YES;
            panel.allowsMultipleSelection = NO;
            panel.title = @"选择外部散落素材的归位目录";
            if (!g_state.projectRoot.isEmpty() && QDir(g_state.projectRoot).exists()) {
                panel.directoryURL = [NSURL fileURLWithPath:g_state.projectRoot.toNSString() isDirectory:YES];
            }
            g_state.suppressDialogRedirect = true;
            const NSModalResponse pickRes = [panel runModal];
            g_state.suppressDialogRedirect = false;
            if (pickRes == NSModalResponseOK && panel.URL.isFileURL) {
                targetDir = QString::fromNSString(panel.URL.path ?: @"");
            }
        }

        if (!targetDir.isEmpty()) {
            QJsonObject relocReq;
            relocReq["cmd"] = "relocate_external_media";
            relocReq["projectId"] = g_state.projectId;
            relocReq["targetDir"] = targetDir;
            relocReq["files"] = items;
            sendBridgeCommand(relocReq);
        }
        return;
    }

    if (cmd == "relocate_external_media") {
        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = @"外部散落素材归位结果";
        if (!resp.value("ok").toBool()) {
            alert.alertStyle = NSAlertStyleCritical;
            alert.informativeText = QString("归位失败：%1").arg(resp.value("error").toString()).toNSString();
        } else {
            const int moved = resp.value("movedCount").toInt();
            const int relinked = resp.value("relinkedCount").toInt();
            const QString targetDir = resp.value("targetDir").toString();
            const int failedCount = resp.value("failed").toArray().size();
            QString msg = QString("已将 %1 个散落素材移动到：\n%2\n\n已自动重链接媒体池片段数：%3")
                .arg(moved).arg(targetDir).arg(relinked);
            if (failedCount > 0) {
                msg += QString("\n（另有 %1 个文件移动失败，请检查权限）").arg(failedCount);
            }
            alert.informativeText = msg.toNSString();
        }
        [alert addButtonWithTitle:@"好"];
        [alert runModal];
        return;
    }

    if (cmd == "apply_deliver_target") {
        if (resp.value("ok").toBool()) {
            const QString targetDir = resp.value("targetDir").toString();
            const QString folderName = QFileInfo(targetDir).fileName();
            showToast(QString("已将交付输出目录指回：%1").arg(folderName.isEmpty() ? targetDir : folderName));
            appendLog("DELIVER_TARGET_RESET -> " + targetDir);
        } else {
            const QString err = resp.value("error").toString();
            if (err == "not_on_deliver_page") {
                showToast("请先切换到交付页，再点击指回项目导出目录");
            } else {
                showToast("指回项目导出目录失败，请确认当前项目已绑定");
            }
            appendLog("DELIVER_TARGET_RESET_FAILED err=" + err);
        }
        return;
    }

    if (cmd == "unbind_current") {
        g_state.projectRoot.clear();
        g_state.volumeRoot.clear();
        g_state.status = "unbound";
        refreshMenuInfo();
        updateDeliverResetOverlay();
        showToast("已解除当前项目路径绑定");
        return;
    }

    if (cmd == "sync" || cmd == "bind_manual") {
        const QString prevProjId = g_state.projectId;
        const QString prevStatus = g_state.status;

        g_state.status = resp.value("status").toString("idle");
        g_state.projectId = resp.value("projectId").toString();
        g_state.projectName = resp.value("projectName").toString();
        g_state.currentPage = resp.value("currentPage").toString();
        g_state.projectRoot = resp.value("projectRoot").toString();
        g_state.volumeRoot = resp.value("volumeRoot").toString();

        const QJsonObject subdirs = resp.value("subdirs").toObject();
        g_state.resolvedOutput = subdirs.value("output").toString();
        g_state.resolvedSubtitles = subdirs.value("subtitles").toString();
        g_state.resolvedFootages = subdirs.value("footages").toString();
        g_state.resolvedRenderInPlace = subdirs.value("renderInPlace").toString();
        g_state.resolvedStillExport = subdirs.value("stillExport").toString();

        const QJsonArray changed = resp.value("changedSettings").toArray();
        if (!changed.isEmpty() || prevStatus != g_state.status || prevProjId != g_state.projectId) {
            QStringList chList;
            for (const QJsonValue &v : changed) chList << v.toString();
            appendLog(QString("SYNC status=%1 proj=%2 root=%3 changed=[%4]")
                .arg(g_state.status, g_state.projectName, g_state.projectRoot, chList.join(", ")));
        }

        const QString toast = resp.value("toast").toString();
        if (!toast.isEmpty()) {
            showToast(toast);
        }

        // 动态调整轮询间隔：待绑定 2 秒，已稳定 3 秒
        if (g_syncTimer) {
            const int desiredMs = (g_state.status == "unbound") ? 2000 : 3000;
            if (g_syncTimer->interval() != desiredMs) {
                g_syncTimer->setInterval(desiredMs);
            }
        }

        refreshMenuInfo();
        updateDeliverResetOverlay();
    }

    if (g_pendingForceSync) {
        g_pendingForceSync = false;
        requestSync(true);
    }
}

static bool ensureBridgeRunning() {
    if (g_bridgeProc && g_bridgeProc->state() == QProcess::Running) {
        return true;
    }
    const QString scriptPath = locateBridgeScript();
    if (!QFileInfo::exists(scriptPath)) {
        appendLog("BRIDGE_MISSING " + scriptPath);
        return false;
    }

    if (!g_bridgeProc) {
        g_bridgeProc = new QProcess(QCoreApplication::instance());
        QObject::connect(g_bridgeProc, &QProcess::readyReadStandardOutput, []() {
            if (!g_bridgeProc) return;
            g_stdoutBuf.append(g_bridgeProc->readAllStandardOutput());
            while (true) {
                const int nl = g_stdoutBuf.indexOf('\n');
                if (nl < 0) break;
                const QByteArray line = g_stdoutBuf.left(nl).trimmed();
                g_stdoutBuf.remove(0, nl + 1);
                if (line.isEmpty()) continue;
                QJsonParseError err{};
                const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
                if (err.error == QJsonParseError::NoError && doc.isObject()) {
                    handleBridgeResponse(doc.object());
                } else {
                    g_bridgeBusy = false;
                }
            }
        });
        QObject::connect(g_bridgeProc,
                         QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                         [](int code, QProcess::ExitStatus) {
                             g_bridgeBusy = false;
                             appendLog(QString("BRIDGE_EXIT code=%1").arg(code));
                         });
    }

    QString pythonBin = "/usr/bin/python3";
    if (!QFileInfo::exists(pythonBin)) {
        pythonBin = "/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/Resources/ResolvePython/ResolvePython";
    }
    g_bridgeProc->start(pythonBin, QStringList() << "-u" << scriptPath);
    if (!g_bridgeProc->waitForStarted(2500)) {
        appendLog("BRIDGE_START_FAILED");
        return false;
    }
    appendLog("BRIDGE_STARTED " + scriptPath);
    return true;
}

static void sendBridgeCommand(const QJsonObject &cmdObj) {
    if (!ensureBridgeRunning()) return;
    g_bridgeBusy = true;
    g_lastCommandName = cmdObj.value("cmd").toString();
    QByteArray line = QJsonDocument(cmdObj).toJson(QJsonDocument::Compact);
    line.append('\n');
    g_bridgeProc->write(line);
}

// ============================================================
// macOS NSSavePanel / NSOpenPanel 智能默认目录重定向
// ============================================================

static bool pathIsInsideRoot(const QString &candidate, const QString &root) {
    if (candidate.isEmpty() || root.isEmpty()) return false;
    const QString c = QDir::cleanPath(candidate);
    const QString r = QDir::cleanPath(root);
    return c == r || c.startsWith(r + "/");
}

static void openProjectFolder(const QString &label, const QString &path) {
    if (g_state.status != "online" || path.isEmpty() || !QDir(path).exists()) {
        QMessageBox::information(QApplication::activeWindow(), "在访达中打开项目目录",
            g_state.projectRoot.isEmpty() ? "当前项目尚未绑定目录。" : QString("%1当前不可用，请确认项目目录在线。\n%2").arg(label, path));
        return;
    }
    NSURL *url = [NSURL fileURLWithPath:path.toNSString() isDirectory:YES];
    if (!url || ![[NSWorkspace sharedWorkspace] openURL:url]) {
        QMessageBox::information(QApplication::activeWindow(), "在访达中打开项目目录",
            QString("无法打开%1。\n%2").arg(label, path));
    }
}

static QStringList panelAllowedTypes(NSSavePanel *panel) {
    QStringList types;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 110000
    if (@available(macOS 11.0, *)) {
        for (UTType *type in panel.allowedContentTypes) {
            types.append(QString::fromNSString(type.identifier));
            NSString *ext = type.preferredFilenameExtension;
            if (ext.length) types.append(QString::fromNSString(ext));
        }
        if (!types.isEmpty()) return types;
    }
#endif
    // Older SDKs and panels that expose only legacy extension strings.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    for (NSString *type in panel.allowedFileTypes) {
        types.append(QString::fromNSString(type));
    }
#pragma clang diagnostic pop
    return types;
}

static bool isStillExport(const QString &combined, const QString &name, const QStringList &types) {
    static const QRegularExpression excluded(
        R"(subtitle|caption|字幕|\b(srt|vtt|ass|edl|xml|fcpxml|aaf|drp|drt|otio|mp4|mov|mxf|avi|mkv)\b)");
    if (excluded.match(combined).hasMatch()) return false;

    static const QRegularExpression imageType(
        R"((^|\.)(png|jpg|jpeg|tif|tiff|dpx|exr|bmp|tga|j2c|cin|drx)$)");
    bool image = imageType.match(QFileInfo(name).suffix().toLower()).hasMatch();
    for (const QString &type : types) {
        const QString lower = type.toLower();
        if (excluded.match(lower).hasMatch() || lower == "public.movie" ||
            lower == "public.mpeg-4" || lower == "com.apple.quicktime-movie") return false;
        image = image || imageType.match(lower).hasMatch();
    }
    return image || combined.contains("still") || combined.contains("静帧") ||
        combined.contains("current frame") || combined.contains("当前帧");
}

static QString pickDialogTargetDirectory(NSSavePanel *panel, const QStringList &allowedTypes) {
    if (!g_state.enabled || !g_state.redirectFileDialogs || g_state.suppressDialogRedirect) {
        return QString();
    }
    if (g_state.status != "online" || g_state.projectRoot.isEmpty()) {
        return QString();
    }

    const BOOL isOpenPanel = [panel isKindOfClass:[NSOpenPanel class]];
    NSString *nsTitle = panel.title ?: @"";
    NSString *nsMessage = panel.message ?: @"";
    NSString *nsPrompt = panel.prompt ?: @"";
    NSString *nsNameField = panel.nameFieldStringValue ?: @"";
    const QString combined = (QString::fromNSString(nsTitle) + " " +
                              QString::fromNSString(nsMessage) + " " +
                              QString::fromNSString(nsPrompt) + " " +
                              QString::fromNSString(nsNameField)).toLower();

    const QString currentDirectory = panel.directoryURL && panel.directoryURL.isFileURL
        ? QString::fromNSString(panel.directoryURL.path ?: @"") : QString();

    // Relink 弹窗明确定位到当前项目根目录。
    if (isOpenPanel && (combined.contains("relink") || combined.contains("重新链接") ||
                        combined.contains("重新连接") || combined.contains("重新定位"))) {
        return g_state.projectRoot;
    }

    // 交付页上的「浏览 / 文件目标」弹窗（无论是 NSSavePanel 还是 NSOpenPanel）
    // 均尊重用户当前已选位置，不再强行拉回项目导出目录（首次进入交付页已自动设过一次 TargetDir）。
    if (g_state.currentPage.compare("deliver", Qt::CaseInsensitive) == 0) {
        if (!combined.contains("subtitle") && !combined.contains("字幕") &&
            !combined.contains(".srt") && !combined.contains(".ass") && !combined.contains("caption")) {
            const bool stillDlg = !isOpenPanel &&
                isStillExport(combined, QString::fromNSString(nsNameField), allowedTypes);
            if (!stillDlg) {
                return QString();
            }
        }
    }

    // Render in Place uses a directory-only open panel. Match its purpose text
    // before the generic project-root guard so remembered sibling folders reroute.
    if (isOpenPanel && g_state.currentPage != "deliver") {
        NSOpenPanel *op = (NSOpenPanel *)panel;
        const QString windowTitle = QApplication::activeWindow()
            ? QApplication::activeWindow()->windowTitle().toLower() : QString();
        const bool directoryOnly = op.canChooseDirectories && !op.canChooseFiles;
        const bool excluded = combined.contains("subtitle") || combined.contains("字幕") ||
            combined.contains("import") || combined.contains("relink") || combined.contains("media") ||
            combined.contains("storage") || combined.contains("导入") || combined.contains("重新链接") ||
            combined.contains("媒体") || combined.contains("存储") || combined.contains("素材");
        const bool explicitRenderInPlace = combined.contains("render in place") ||
            combined.contains("renderinplace") || combined.contains("原位渲染");
        const bool targetFolderPrompt = combined.contains("target directory") ||
            combined.contains("select folder") || combined.contains("目标文件夹") ||
            combined.contains("选择文件夹") || combined.contains("文件目标");
        if (g_state.subdirRenderInPlaceEnabled && directoryOnly && !excluded && (explicitRenderInPlace || targetFolderPrompt)) {
            if (panel.directoryURL && panel.directoryURL.isFileURL) {
                const QString curDir = QString::fromNSString(panel.directoryURL.path ?: @"");
                if (!g_state.resolvedRenderInPlace.isEmpty() && pathIsInsideRoot(curDir, g_state.resolvedRenderInPlace)) {
                    return QString();
                }
            }
            if (!g_state.resolvedRenderInPlace.isEmpty()) {
                QDir().mkpath(g_state.resolvedRenderInPlace);
                return g_state.resolvedRenderInPlace;
            }
        }
    }

    // Resolve may remember a sibling folder even for a new still export.
    const bool stillExportDialog = !isOpenPanel &&
        isStillExport(combined, QString::fromNSString(nsNameField), allowedTypes);
    if (stillExportDialog && !g_state.subdirStillExportEnabled) return QString();
    if (stillExportDialog && !g_state.resolvedStillExport.isEmpty()) {
        if (panel.directoryURL.isFileURL &&
            pathIsInsideRoot(QString::fromNSString(panel.directoryURL.path ?: @""), g_state.resolvedStillExport)) {
            return QString();
        }
        QDir().mkpath(g_state.resolvedStillExport);
        return g_state.resolvedStillExport;
    }

    // 工程/时间线备份始终放在项目根目录，避免被交付或静帧目录规则接管。
    // 注意：只检查标题/提示语与备份类扩展名，绝不能因为默认时间线文件名包含 "Timeline/时间线" 误伤正常视频与静帧导出。
    if (!isOpenPanel) {
        const QString name = QString::fromNSString(nsNameField).toLower();
        const QString dialogHeader = (QString::fromNSString(nsTitle) + " " +
                                      QString::fromNSString(nsMessage) + " " +
                                      QString::fromNSString(nsPrompt)).toLower();
        const QStringList backupExts = {".drp", ".drt", ".xml", ".fcpxml", ".edl", ".otio", ".aaf"};
        bool backup = false;
        for (const QString &ext : backupExts) {
            if (dialogHeader.contains(ext) || name.endsWith(ext)) { backup = true; break; }
        }
        if (!backup) {
            const QStringList backupHeaders = {
                "export project", "save project", "export timeline",
                "导出项目", "导出工程", "保存项目", "保存工程", "导出时间线", "项目备份"
            };
            for (const QString &kw : backupHeaders) {
                if (dialogHeader.contains(kw)) { backup = true; break; }
            }
        }
        if (backup) return g_state.projectRoot;
    }

    // 检查弹窗当前目录：如果已经在当前项目根目录下，尊重用户位置不强改
    if (panel.directoryURL && panel.directoryURL.isFileURL) {
        if (pathIsInsideRoot(currentDirectory, g_state.projectRoot)) {
            return QString();
        }
    }

    // 1. 字幕类导入/导出 -> 用户配置的字幕目录
    if (combined.contains("subtitle") || combined.contains("字幕") ||
        combined.contains(".srt") || combined.contains(".ass") || combined.contains("caption")) {
        if (!g_state.subdirSubtitlesEnabled) return QString();
        if (!g_state.resolvedSubtitles.isEmpty() && QDir(g_state.resolvedSubtitles).exists()) {
            return g_state.resolvedSubtitles;
        }
        return g_state.projectRoot;
    }

    // 允许选文件的导入弹窗默认进入主素材锚点目录，尊重项目内已有位置。
    if (isOpenPanel && g_state.subdirFootagesEnabled && g_state.currentPage != "deliver" && ((NSOpenPanel *)panel).canChooseFiles &&
        !combined.contains("subtitle") && !combined.contains("caption") && !combined.contains("字幕")) {
        if (!g_state.resolvedFootages.isEmpty() && QDir(g_state.resolvedFootages).exists()) {
            return g_state.resolvedFootages;
        }
        return g_state.projectRoot;
    }

    // 2. 保存/导出类面板（非 OpenPanel）-> 用户配置的交付目录
    if (!isOpenPanel) {
        if (!g_state.subdirOutputEnabled) return QString();
        if (!g_state.resolvedOutput.isEmpty()) {
            QDir().mkpath(g_state.resolvedOutput);
            return g_state.resolvedOutput;
        }
        return g_state.projectRoot;
    }

    // 3. 打开/导入素材类面板 -> 用户配置的主素材目录（存在时）
    if (g_state.subdirFootagesEnabled && (combined.contains("import") || combined.contains("media") ||
        combined.contains("导入") || combined.contains("媒体") || combined.contains("素材"))) {
        if (!g_state.resolvedFootages.isEmpty() && QDir(g_state.resolvedFootages).exists()) {
            return g_state.resolvedFootages;
        }
        return g_state.projectRoot;
    }

    return QString();
}

static void applyPanelRedirectIfNeeded(NSSavePanel *panel) {
    if (!panel) return;
    const QStringList allowedTypes = panelAllowedTypes(panel);
    const QString target = pickDialogTargetDirectory(panel, allowedTypes);
    const BOOL isOpenPanel = [panel isKindOfClass:[NSOpenPanel class]];
    const BOOL canChooseFiles = isOpenPanel ? ((NSOpenPanel *)panel).canChooseFiles : NO;
    const BOOL canChooseDirectories = isOpenPanel ? ((NSOpenPanel *)panel).canChooseDirectories : NO;
    const QString title = QString::fromNSString(panel.title ?: @"");
    const QString message = QString::fromNSString(panel.message ?: @"");
    const QString prompt = QString::fromNSString(panel.prompt ?: @"");
    const QString nameField = QString::fromNSString(panel.nameFieldStringValue ?: @"");
    appendLog(QString("DIALOG page=%1 open=%2 files=%3 dirs=%4 title='%5' message='%6' prompt='%7' nameField='%8' allowedTypes='%9' route=%10")
        .arg(g_state.currentPage)
        .arg(isOpenPanel ? "true" : "false")
        .arg(canChooseFiles ? "true" : "false")
        .arg(canChooseDirectories ? "true" : "false")
        .arg(title.left(100), message.left(140), prompt.left(80), nameField,
             allowedTypes.join(","), target.isEmpty() ? QString("keep") : target));
    if (target.isEmpty()) return;
    NSURL *url = [NSURL fileURLWithPath:target.toNSString() isDirectory:YES];
    if (url) {
        panel.directoryURL = url;
        appendLog("DIALOG_REDIRECT -> " + target);
    }
}

static IMP g_origRunModal = nullptr;
static IMP g_origBeginSheet = nullptr;
static IMP g_origBeginHandler = nullptr;

static NSModalResponse swizzled_runModal(id self, SEL _cmd) {
    applyPanelRedirectIfNeeded((NSSavePanel *)self);
    return ((NSModalResponse (*)(id, SEL))g_origRunModal)(self, _cmd);
}

static void swizzled_beginSheet(id self, SEL _cmd, NSWindow *win, void (^handler)(NSModalResponse)) {
    applyPanelRedirectIfNeeded((NSSavePanel *)self);
    ((void (*)(id, SEL, NSWindow *, void (^)(NSModalResponse)))g_origBeginSheet)(self, _cmd, win, handler);
}

static void swizzled_beginHandler(id self, SEL _cmd, void (^handler)(NSModalResponse)) {
    applyPanelRedirectIfNeeded((NSSavePanel *)self);
    ((void (*)(id, SEL, void (^)(NSModalResponse)))g_origBeginHandler)(self, _cmd, handler);
}

static void installCocoaDialogHooks() {
    if (g_swizzled) return;
    g_swizzled = true;
    Class cls = [NSSavePanel class];
    if (Method m = class_getInstanceMethod(cls, @selector(runModal))) {
        g_origRunModal = method_setImplementation(m, (IMP)swizzled_runModal);
    }
    if (Method m = class_getInstanceMethod(cls, @selector(beginSheetModalForWindow:completionHandler:))) {
        g_origBeginSheet = method_setImplementation(m, (IMP)swizzled_beginSheet);
    }
    if (Method m = class_getInstanceMethod(cls, @selector(beginWithCompletionHandler:))) {
        g_origBeginHandler = method_setImplementation(m, (IMP)swizzled_beginHandler);
    }
}

// ============================================================
// 配置管理弹窗与顶部菜单
// ============================================================

static void openSettingsDialog() {
    @autoreleasepool {
        const CGFloat W = 640, H = 758;
        NSPanel *panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, W, H)
            styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
            backing:NSBackingStoreBuffered defer:NO];
        panel.title = @"脏鱼项目路径锁";
        panel.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
        panel.opaque = NO;
        panel.backgroundColor = [NSColor clearColor];
        panel.movableByWindowBackground = YES;
        [panel center];

        // 原生 macOS 毛玻璃底层 + 深海玻璃流光前景层
        NSVisualEffectView *frost = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, 0, W, H)];
        frost.material = NSVisualEffectMaterialHUDWindow;
        frost.blendingMode = NSVisualEffectBlendingModeBehindWindow;
        frost.state = NSVisualEffectStateActive;
        frost.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
        panel.contentView = frost;

        PPLBackdropView *container = [[PPLBackdropView alloc] initWithFrame:NSMakeRect(0, 0, W, H)];
        container.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
        [frost addSubview:container];

        NSMutableArray *checkboxLinks = [NSMutableArray array];
        auto color = [](int r, int g, int b, CGFloat a) { return [NSColor colorWithRed:r/255.0 green:g/255.0 blue:b/255.0 alpha:a]; };
        NSColor *muted = color(158, 184, 198, 1);
        NSColor *iconTint = color(172, 206, 218, 0.92);
        NSColor *white = color(244, 249, 252, 1);
        NSColor *teal = color(38, 216, 186, 1);
        NSColor *orange = color(245, 148, 48, 1);

        auto addLabel = [&](NSView *parent, NSString *text, NSRect frame, CGFloat size, NSColor *fg, BOOL bold) -> NSTextField * {
            NSTextField *l = [NSTextField labelWithString:text];
            l.frame = frame;
            l.font = bold ? [NSFont boldSystemFontOfSize:size] : [NSFont systemFontOfSize:size];
            l.textColor = fg;
            l.lineBreakMode = NSLineBreakByClipping;
            [parent addSubview:l];
            return l;
        };
        auto addSymbol = [&](NSView *parent, NSString *sym, NSRect frame, CGFloat pt, NSColor *tint) {
            NSImage *img = pplSymbolImage(sym, pt, tint);
            if (!img) return;
            NSImageView *iv = [[NSImageView alloc] initWithFrame:frame];
            iv.image = img;
            iv.contentTintColor = tint;
            iv.imageScaling = NSImageScaleProportionallyDown;
            [parent addSubview:iv];
        };

        // 1. 顶部脏鱼 IP 玻璃流光横幅
        PPLGlassCardView *banner = [[PPLGlassCardView alloc] initWithFrame:NSMakeRect(18, 646, 604, 94)];
        banner.isBanner = YES;
        [container addSubview:banner];

        NSImage *avatar = [[NSImage alloc] initWithData:[NSData dataWithBytes:kDirtyFishAvatarPng length:kDirtyFishAvatarPngLen]];
        NSView *avatarHalo = [[NSView alloc] initWithFrame:NSMakeRect(17, 15, 64, 64)];
        avatarHalo.wantsLayer = YES;
        avatarHalo.layer.cornerRadius = 15;
        avatarHalo.layer.shadowColor = color(45, 224, 196, 1).CGColor;
        avatarHalo.layer.shadowOpacity = 0.45;
        avatarHalo.layer.shadowRadius = 8;
        avatarHalo.layer.shadowOffset = CGSizeZero;
        [banner addSubview:avatarHalo];

        NSImageView *avatarView = [[NSImageView alloc] initWithFrame:NSMakeRect(0, 0, 64, 64)];
        avatarView.image = avatar;
        avatarView.imageScaling = NSImageScaleProportionallyUpOrDown;
        avatarView.wantsLayer = YES;
        avatarView.layer.cornerRadius = 14;
        avatarView.layer.masksToBounds = YES;
        avatarView.layer.borderWidth = 1.4;
        avatarView.layer.borderColor = color(95, 238, 218, 0.62).CGColor;
        [avatarHalo addSubview:avatarView];

        addLabel(banner, @"脏鱼项目路径锁", NSMakeRect(96, 50, 146, 26), 18, white, YES);
        PPLLinkPillButton *badge = [[PPLLinkPillButton alloc] initWithFrame:NSMakeRect(246, 51, 214, 24)];
        badge.pillTitle = @"Made By 脏鱼_FantaSkyChaos";
        badge.urlString = @"https://space.bilibili.com/2139948";
        badge.toolTip = @"访问 脏鱼_FantaSkyChaos 的 B 站主页";
        [banner addSubview:badge];
        addLabel(banner, @"一次设置，通用于你的所有项目；所有子目录均相对于当前项目根目录。", NSMakeRect(96, 20, 490, 20), 12.0, muted, NO);

        // 2. 上卡片：目录模板
        PPLGlassCardView *dirs = [[PPLGlassCardView alloc] initWithFrame:NSMakeRect(18, 304, 604, 326)];
        [container addSubview:dirs];

        // 3. 下卡片：智能行为开关
        PPLGlassCardView *behavior = [[PPLGlassCardView alloc] initWithFrame:NSMakeRect(18, 74, 604, 214)];
        [container addSubview:behavior];

        auto addHeading = [&](NSView *parent, NSString *title, NSString *hint, NSColor *accent, NSString *hintSym, BOOL symOnLeft) {
            NSView *bar = [[NSView alloc] initWithFrame:NSMakeRect(16, parent.frame.size.height - 32, 3.5, 18)];
            bar.wantsLayer = YES;
            bar.layer.backgroundColor = accent.CGColor;
            bar.layer.cornerRadius = 1.75;
            bar.layer.shadowColor = accent.CGColor;
            bar.layer.shadowOpacity = 0.7;
            bar.layer.shadowRadius = 4;
            bar.layer.shadowOffset = CGSizeZero;
            [parent addSubview:bar];
            addLabel(parent, title, NSMakeRect(29, parent.frame.size.height - 35, 190, 24), 14.5, white, YES);
            if (symOnLeft) {
                addSymbol(parent, hintSym, NSMakeRect(444, parent.frame.size.height - 31, 15, 15), 12.5, muted);
                NSTextField *h = addLabel(parent, hint, NSMakeRect(462, parent.frame.size.height - 33, 126, 20), 11.5, muted, NO);
                h.alignment = NSTextAlignmentRight;
            } else {
                NSTextField *h = addLabel(parent, hint, NSMakeRect(360, parent.frame.size.height - 33, 202, 20), 11.5, muted, NO);
                h.alignment = NSTextAlignmentRight;
                addSymbol(parent, hintSym, NSMakeRect(568, parent.frame.size.height - 31, 16, 16), 13.0, muted);
            }
        };
        addHeading(dirs, @"目录模板", @"勾选启用 · 相对项目根目录", teal, @"folder", NO);
        addHeading(behavior, @"智能行为开关", @"自动化保护与弹窗路由", orange, @"bolt", YES);

        NSColor *orangeIcon = color(255, 174, 82, 0.98);
        NSColor *orangeLabel = color(255, 218, 172, 1.0);
        NSColor *orangeMuted = color(236, 170, 102, 0.90);

        auto makeDirRow = [&](CGFloat y, NSString *sym, NSString *title, const QString &val, bool checked, bool isAnchor = false) -> std::pair<NSTextField *, PPLTealCheckbox *> {
            PPLTealCheckbox *cb = [[PPLTealCheckbox alloc] initWithFrame:NSMakeRect(16, y + 4, 20, 20)];
            cb.isOrangeAccent = isAnchor;
            cb.state = checked ? NSControlStateValueOn : NSControlStateValueOff;
            [dirs addSubview:cb];

            addSymbol(dirs, sym, NSMakeRect(46, y + 6, 16, 16), 13.0, isAnchor ? orangeIcon : iconTint);
            addLabel(dirs, title, NSMakeRect(70, y + 5, 184, 20), 12.5, isAnchor ? orangeLabel : white, isAnchor);

            PPLInputPillView *pill = [[PPLInputPillView alloc] initWithFrame:NSMakeRect(260, y, 326, 28)];
            pill.isOrangeAccent = isAnchor;
            pill.alphaValue = checked ? 1.0 : 0.36;
            [dirs addSubview:pill];

            addSymbol(pill, @"folder", NSMakeRect(10, 6, 15, 15), 12.0, isAnchor ? orangeIcon : iconTint);
            NSTextField *ed = [[NSTextField alloc] initWithFrame:NSMakeRect(32, 4, 268, 20)];
            ed.stringValue = val.toNSString();
            ed.font = isAnchor ? [NSFont boldSystemFontOfSize:12.5] : [NSFont systemFontOfSize:12.5];
            ed.textColor = isAnchor ? orangeLabel : white;
            ed.bordered = NO;
            ed.drawsBackground = NO;
            ed.focusRingType = NSFocusRingTypeNone;
            ed.enabled = checked;
            [pill addSubview:ed];
            addSymbol(pill, @"chevron.right", NSMakeRect(306, 8, 10, 12), 10.5, isAnchor ? orangeMuted : muted);

            PPLCheckboxLink *link = [[PPLCheckboxLink alloc] init];
            link.field = ed;
            link.pill = pill;
            cb.target = link;
            cb.action = @selector(toggleField:);
            [checkboxLinks addObject:link];
            objc_setAssociatedObject(cb, @selector(toggleField:), link, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            return {ed, cb};
        };

        // 按项目目录编号升序排列，主素材锚点（02_Footages）置顶并用暖橙色高亮标识
        auto [edFootages, cbFootages] = makeDirRow(247, @"film", @"主素材锚点 (Footages)", g_state.subdirFootages, g_state.subdirFootagesEnabled, true);
        auto [edStillExport, cbStill] = makeDirRow(214, @"play.rectangle", @"静帧导出 (Still Export)", g_state.subdirStillExport, g_state.subdirStillExportEnabled);
        auto [edRenderInPlace, cbRender] = makeDirRow(181, @"sparkles", @"原位渲染 (Render in Place)", g_state.subdirRenderInPlace, g_state.subdirRenderInPlaceEnabled);
        auto [edSubtitles, cbSubtitlesDir] = makeDirRow(148, @"textformat", @"字幕弹窗 (Subtitles)", g_state.subdirSubtitles, g_state.subdirSubtitlesEnabled);
        auto [edOutput, cbOutputDir] = makeDirRow(115, @"square.and.arrow.up", @"交付导出 (Deliver)", g_state.subdirOutput, g_state.subdirOutputEnabled);
        auto [edCache, cbCache] = makeDirRow(82, @"square.stack.3d.up", @"缓存目录 (CacheClip)", g_state.subdirCacheClip, g_state.subdirCacheClipEnabled);
        auto [edProxy, cbProxy] = makeDirRow(49, @"network", @"代理媒体 (Proxy)", g_state.subdirProxy, g_state.subdirProxyEnabled);
        auto [edGallery, cbGallery] = makeDirRow(16, @"photo", @"画廊静帧 (Gallery)", g_state.subdirGallery, g_state.subdirGalleryEnabled);

        auto makeBehaviorRow = [&](CGFloat y, NSString *sym, NSString *title, bool checked) -> PPLTealCheckbox * {
            PPLBehaviorRowView *row = [[PPLBehaviorRowView alloc] initWithFrame:NSMakeRect(16, y, 572, 34)];
            [behavior addSubview:row];
            PPLTealCheckbox *cb = [[PPLTealCheckbox alloc] initWithFrame:NSMakeRect(10, 7, 20, 20)];
            cb.state = checked ? NSControlStateValueOn : NSControlStateValueOff;
            [row addSubview:cb];
            row.checkbox = cb;
            addSymbol(row, sym, NSMakeRect(40, 9, 16, 16), 13.0, iconTint);
            addLabel(row, title, NSMakeRect(64, 7, 498, 20), 12.2, white, NO);
            return cb;
        };

        PPLTealCheckbox *cbAutoInfer = makeBehaviorRow(133, @"arrow.triangle.2.circlepath", @"自动从主素材锚点目录反推项目根目录（跳过模板与全局音效/图片库）", g_state.autoInferEnabled);
        PPLTealCheckbox *cbOffline = makeBehaviorRow(94, @"externaldrive", @"外置硬盘未连接时自动暂关渲染缓存（插盘后自动归位并恢复）", g_state.offlineProtectEnabled);
        PPLTealCheckbox *cbDeliver = makeBehaviorRow(55, @"lock", @"首次进入交付页自动指向项目导出目录（之后尊重手动修改）", g_state.lockDeliverOutput);
        PPLTealCheckbox *cbDialog = makeBehaviorRow(16, @"gearshape", @"系统保存/打开弹窗默认定位到当前项目对应目录", g_state.redirectFileDialogs);

        // 4. 底部操作栏
        PPLResolveMiniLogoView *miniLogo = [[PPLResolveMiniLogoView alloc] initWithFrame:NSMakeRect(22, 26, 20, 20)];
        [container addSubview:miniLogo];
        addLabel(container, @"脏鱼 · DaVinci Resolve 工作流工具", NSMakeRect(50, 27, 280, 18), 11.5, muted, NO);

        PPLGlassButton *cancel = [[PPLGlassButton alloc] initWithFrame:NSMakeRect(362, 18, 92, 36)];
        cancel.isPrimary = NO;
        cancel.labelText = @"取消";
        cancel.keyEquivalent = @"\e";

        PPLGlassButton *save = [[PPLGlassButton alloc] initWithFrame:NSMakeRect(464, 18, 158, 36)];
        save.isPrimary = YES;
        save.labelText = @"保存并立即同步";
        save.symbolName = @"arrow.triangle.2.circlepath";
        save.keyEquivalent = @"\r";
        save.wantsLayer = YES;
        save.layer.shadowColor = color(32, 214, 182, 1).CGColor;
        save.layer.shadowOpacity = 0.42;
        save.layer.shadowRadius = 10;
        save.layer.shadowOffset = CGSizeMake(0, -1);

        PPLSettingsActions *actions = [[PPLSettingsActions alloc] init];
        actions.saved = NO;
        cancel.target = actions;
        cancel.action = @selector(cancel:);
        save.target = actions;
        save.action = @selector(save:);
        [container addSubview:cancel];
        [container addSubview:save];
        panel.delegate = actions;
        panel.initialFirstResponder = save;
        [panel center];
        [panel makeKeyAndOrderFront:nil];
        [NSApp runModalForWindow:panel];
        [panel orderOut:nil];
        if (actions.saved) {
            g_state.subdirCacheClip = QString::fromNSString(edCache.stringValue).trimmed();
            g_state.subdirProxy = QString::fromNSString(edProxy.stringValue).trimmed();
            g_state.subdirGallery = QString::fromNSString(edGallery.stringValue).trimmed();
            g_state.subdirOutput = QString::fromNSString(edOutput.stringValue).trimmed();
            g_state.subdirSubtitles = QString::fromNSString(edSubtitles.stringValue).trimmed();
            g_state.subdirFootages = QString::fromNSString(edFootages.stringValue).trimmed();
            g_state.subdirRenderInPlace = QString::fromNSString(edRenderInPlace.stringValue).trimmed();
            g_state.subdirStillExport = QString::fromNSString(edStillExport.stringValue).trimmed();
            g_state.subdirCacheClipEnabled = (cbCache.state == NSControlStateValueOn);
            g_state.subdirProxyEnabled = (cbProxy.state == NSControlStateValueOn);
            g_state.subdirGalleryEnabled = (cbGallery.state == NSControlStateValueOn);
            g_state.subdirOutputEnabled = (cbOutputDir.state == NSControlStateValueOn);
            g_state.subdirSubtitlesEnabled = (cbSubtitlesDir.state == NSControlStateValueOn);
            g_state.subdirFootagesEnabled = (cbFootages.state == NSControlStateValueOn);
            g_state.subdirRenderInPlaceEnabled = (cbRender.state == NSControlStateValueOn);
            g_state.subdirStillExportEnabled = (cbStill.state == NSControlStateValueOn);
            g_state.autoInferEnabled = (cbAutoInfer.state == NSControlStateValueOn);
            g_state.offlineProtectEnabled = (cbOffline.state == NSControlStateValueOn);
            g_state.lockDeliverOutput = (cbDeliver.state == NSControlStateValueOn);
            g_state.redirectFileDialogs = (cbDialog.state == NSControlStateValueOn);
            saveLocalConfig();
            requestSync(true);
            showToast("设置已保存并立即同步");
        }
        panel.delegate = nil;
    }
}

static void bindCurrentProjectManually() {
    QWidget *parent = QApplication::activeWindow();
    const QString startDir = g_state.projectRoot.isEmpty() ? "/Volumes" : g_state.projectRoot;
    g_state.suppressDialogRedirect = true;
    const QString chosen = QFileDialog::getExistingDirectory(
        parent,
        "选择当前项目的根目录（包含已配置目录模板的文件夹）",
        startDir);
    g_state.suppressDialogRedirect = false;

    if (chosen.isEmpty()) return;
    QJsonObject req;
    req["cmd"] = "bind_manual";
    req["projectId"] = g_state.projectId;
    req["projectName"] = g_state.projectName;
    req["projectRoot"] = chosen;
    sendBridgeCommand(req);
    showToast("已手动绑定项目目录：" + QFileInfo(chosen).fileName());
}

static void installMenuAction() {
    if (g_menuInstalled) return;
    const auto tops = QApplication::topLevelWidgets();
    for (QWidget *w : tops) {
        if (!w) continue;
        const auto menus = w->findChildren<QMenu *>();
        for (QMenu *menu : menus) {
            const QString t = menu->title();
            if (!t.contains("Help", Qt::CaseInsensitive) && !t.contains("帮助")) {
                continue;
            }
            const char *propKey = "_df_ppl_menu_installed";
            if (menu->property(propKey).toBool()) {
                g_menuInstalled = true;
                return;
            }
            menu->setProperty(propKey, true);
            g_menuInstalled = true;

            const QString headerTitle = QString::fromUtf8("脏鱼_FantaSkyChaos 插件");
            bool hasSection = false;
            for (QAction *a : menu->actions()) {
                if (!a) continue;
                if (a->objectName() == QLatin1String("FantaSkyChaosPluginSectionHeader") ||
                    a->property("_fsc_plugin_section_header").toBool() ||
                    a->text() == headerTitle) {
                    hasSection = true;
                    break;
                }
            }
            if (!hasSection) {
                if (QAction *sep = menu->addSeparator()) {
                    sep->setObjectName(QLatin1String("FantaSkyChaosPluginSectionSep"));
                    sep->setProperty("_fsc_plugin_section_sep", true);
                }
                if (QAction *header = menu->addAction(headerTitle)) {
                    header->setObjectName(QLatin1String("FantaSkyChaosPluginSectionHeader"));
                    header->setProperty("_fsc_plugin_section_header", true);
                    header->setEnabled(false);
                }
            }

            QMenu *sub = menu->addMenu("脏鱼项目路径锁");

            QAction *enableAct = sub->addAction("启用项目路径锁");
            enableAct->setCheckable(true);
            enableAct->setChecked(g_state.enabled);
            g_enableAct = enableAct;
            QObject::connect(enableAct, &QAction::triggered, [](bool checked) {
                g_state.enabled = checked;
                saveLocalConfig();
                if (g_state.enabled) {
                    requestSync(true);
                    showToast("已开启项目路径锁");
                } else {
                    g_state.status = "disabled";
                    refreshMenuInfo();
                    updateDeliverResetOverlay();
                    showToast("已暂停项目路径锁（恢复达芬奇原样）");
                }
            });

            sub->addSeparator();

            QAction *statusInfo = sub->addAction("当前项目：检测中…");
            statusInfo->setEnabled(false);
            g_statusInfoAct = statusInfo;

            QAction *rootInfo = sub->addAction("绑定目录：未绑定");
            rootInfo->setEnabled(false);
            g_rootInfoAct = rootInfo;

            sub->addSeparator();

            QAction *resetDeliverAct = sub->addAction("一键将交付目录指回项目导出目录");
            g_resetDeliverAct = resetDeliverAct;
            QObject::connect(resetDeliverAct, &QAction::triggered, []() {
                requestResetDeliverTarget();
            });

            QAction *bindAct = sub->addAction("手动指定当前项目根目录…");
            g_bindManualAct = bindAct;
            QObject::connect(bindAct, &QAction::triggered, []() {
                bindCurrentProjectManually();
            });

            QAction *syncNowAct = sub->addAction("立即同步所有目录");
            g_syncNowAct = syncNowAct;
            QObject::connect(syncNowAct, &QAction::triggered, []() {
                requestSync(true);
                showToast("正在同步当前项目全部目录…", 2000);
            });

            QAction *unbindAct = sub->addAction("解除当前项目绑定");
            g_unbindAct = unbindAct;
            QObject::connect(unbindAct, &QAction::triggered, []() {
                if (g_state.projectId.isEmpty()) return;
                QJsonObject req;
                req["cmd"] = "unbind_current";
                req["projectId"] = g_state.projectId;
                sendBridgeCommand(req);
            });

            sub->addSeparator();

            QAction *settingsAct = sub->addAction("自定义目录模板与选项…");
            QObject::connect(settingsAct, &QAction::triggered, []() {
                openSettingsDialog();
            });

            QAction *cleanAct = sub->addAction("清理本机残留孤儿缓存…");
            QObject::connect(cleanAct, &QAction::triggered, []() {
                QJsonObject req;
                req["cmd"] = "scan_orphans";
                sendBridgeCommand(req);
            });

            QMenu *openMenu = sub->addMenu("在访达中打开当前项目目录");
            const auto addFolderAction = [openMenu](const QString &title, const QString &label,
                                                    const std::function<QString()> &pathFn) {
                QAction *action = openMenu->addAction(title);
                QObject::connect(action, &QAction::triggered, [label, pathFn]() {
                    openProjectFolder(label, pathFn());
                });
            };
            addFolderAction("项目根目录", "项目根目录", [] { return g_state.projectRoot; });
            addFolderAction("主素材目录", "主素材目录", [] { return g_state.resolvedFootages; });
            g_openFootagesAct = openMenu->actions().last();
            addFolderAction("交付导出目录", "交付导出目录", [] { return g_state.resolvedOutput; });
            g_openOutputAct = openMenu->actions().last();
            addFolderAction("原位渲染目录", "原位渲染目录", [] { return g_state.resolvedRenderInPlace; });
            g_openRenderAct = openMenu->actions().last();
            addFolderAction("静帧导出目录", "静帧导出目录", [] { return g_state.resolvedStillExport; });
            g_openStillAct = openMenu->actions().last();
            addFolderAction("字幕目录", "字幕目录", [] { return g_state.resolvedSubtitles; });
            g_openSubtitlesAct = openMenu->actions().last();

            QAction *scanExternalAct = sub->addAction("检查项目外散落素材…");
            QObject::connect(scanExternalAct, &QAction::triggered, []() {
                QJsonObject req;
                req["cmd"] = "scan_external_media";
                req["projectId"] = g_state.projectId;
                sendBridgeCommand(req);
            });

            refreshMenuInfo();
            return;
        }
    }
}

static void installPlugin() {
    if (g_installed) return;
    if (const char *dis = std::getenv("RESOLVE_PROJECT_PATH_LOCK_DISABLE")) {
        if (dis[0] == '1') return;
    }
    g_installed = true;
    loadLocalConfig();
    installCocoaDialogHooks();

    // 监听 macOS 原生磁盘挂载/卸载通知，插拔外置硬盘 800ms 后立刻同步归位或触发离线保护
    NSNotificationCenter *wsCenter = [[NSWorkspace sharedWorkspace] notificationCenter];
    g_mountObserver = [wsCenter addObserverForName:NSWorkspaceDidMountNotification
                                            object:nil
                                             queue:[NSOperationQueue mainQueue]
                                        usingBlock:^(NSNotification *note) {
                                            NSString *vol = note.userInfo[NSWorkspaceVolumeLocalizedNameKey] ?: @"";
                                            appendLog("VOLUME_MOUNTED " + QString::fromNSString(vol));
                                            QTimer::singleShot(800, QCoreApplication::instance(), []() {
                                                requestSync(false);
                                            });
                                        }];
    g_unmountObserver = [wsCenter addObserverForName:NSWorkspaceDidUnmountNotification
                                              object:nil
                                               queue:[NSOperationQueue mainQueue]
                                          usingBlock:^(NSNotification *note) {
                                              NSString *vol = note.userInfo[NSWorkspaceVolumeLocalizedNameKey] ?: @"";
                                              appendLog("VOLUME_UNMOUNTED " + QString::fromNSString(vol));
                                              QTimer::singleShot(500, QCoreApplication::instance(), []() {
                                                  requestSync(false);
                                              });
                                          }];

    // 退出时优雅关闭常驻 Python 桥
    QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, []() {
        if (g_bridgeProc && g_bridgeProc->state() == QProcess::Running) {
            g_bridgeProc->write("{\"cmd\":\"quit\"}\n");
            g_bridgeProc->waitForFinished(800);
            if (g_bridgeProc->state() == QProcess::Running) {
                g_bridgeProc->terminate();
            }
        }
    });

    g_syncTimer = new QTimer(QCoreApplication::instance());
    g_syncTimer->setInterval(2500);
    QObject::connect(g_syncTimer, &QTimer::timeout, []() {
        installMenuAction();
        requestSync(false);
    });
    g_syncTimer->start();

    QTimer::singleShot(1200, QCoreApplication::instance(), []() {
        installMenuAction();
        requestSync(true);
    });
}

static void scheduleMacInstall() {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 1500 * NSEC_PER_MSEC),
                   dispatch_get_main_queue(), ^{
                       if (g_installed) return;
                       if (QCoreApplication::instance()) {
                           installPlugin();
                       } else {
                           scheduleMacInstall();
                       }
                   });
}

__attribute__((constructor)) static void project_path_lock_init() {
    scheduleMacInstall();
}

} // namespace project_path_lock
