// Native macOS dark-mode GUI installer for 脏鱼达芬奇字体选择器 (Universal arm64 + x86_64)
// Matches the DaVinci Resolve dark workbench aesthetic without any Terminal window.

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>

#ifndef FONT_PICKER_VERSION
#define FONT_PICKER_VERSION "1.1.19"
#endif

static NSColor *rgbHex(uint32_t hex, CGFloat alpha = 1.0) {
    return [NSColor colorWithSRGBRed:((hex >> 16) & 0xFF) / 255.0
                               green:((hex >> 8) & 0xFF) / 255.0
                                blue:(hex & 0xFF) / 255.0
                               alpha:alpha];
}

// ---------------------------------------------------------------------------
// Custom Rounded Button with Hover / Press Feedback
// ---------------------------------------------------------------------------

@interface DarkActionButton : NSButton
@property (nonatomic, strong) NSColor *normalBg;
@property (nonatomic, strong) NSColor *hoverBg;
@property (nonatomic, strong) NSColor *pressBg;
@property (nonatomic, strong) NSColor *borderColor;
@property (nonatomic, strong) NSColor *textColor;
@property (nonatomic, assign) CGFloat cornerRadius;
@property (nonatomic, assign) BOOL hovered;
@property (nonatomic, assign) BOOL pressed;
@property (nonatomic, strong) NSTrackingArea *tracking;
@end

@implementation DarkActionButton

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        self.bordered = NO;
        self.cornerRadius = 7.0;
        self.normalBg = rgbHex(0x26262E);
        self.hoverBg = rgbHex(0x30303A);
        self.pressBg = rgbHex(0x1E1E24);
        self.borderColor = rgbHex(0x3C3C48);
        self.textColor = rgbHex(0xD4D4E0);
    }
    return self;
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (self.tracking) [self removeTrackingArea:self.tracking];
    self.tracking = [[NSTrackingArea alloc]
        initWithRect:self.bounds
             options:(NSTrackingMouseEnteredAndExited | NSTrackingActiveInActiveApp | NSTrackingInVisibleRect)
               owner:self
            userInfo:nil];
    [self addTrackingArea:self.tracking];
}

- (void)resetCursorRects {
    [super resetCursorRects];
    if (self.enabled) {
        [self addCursorRect:self.bounds cursor:[NSCursor pointingHandCursor]];
    }
}

- (void)mouseEntered:(NSEvent *)event {
    (void)event;
    self.hovered = YES;
    [self setNeedsDisplay:YES];
}

- (void)mouseExited:(NSEvent *)event {
    (void)event;
    self.hovered = NO;
    self.pressed = NO;
    [self setNeedsDisplay:YES];
}

- (void)mouseDown:(NSEvent *)event {
    if (!self.enabled) return;
    self.pressed = YES;
    [self setNeedsDisplay:YES];
    [super mouseDown:event];
    self.pressed = NO;
    [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect r = NSInsetRect(self.bounds, 0.5, 0.5);
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:r xRadius:self.cornerRadius yRadius:self.cornerRadius];
    NSColor *bg = self.normalBg;
    if (!self.enabled) {
        bg = [self.normalBg colorWithAlphaComponent:0.45];
    } else if (self.pressed) {
        bg = self.pressBg;
    } else if (self.hovered) {
        bg = self.hoverBg;
    }
    [bg setFill];
    [path fill];

    if (self.borderColor) {
        [self.borderColor setStroke];
        path.lineWidth = 1.0;
        [path stroke];
    }

    NSMutableParagraphStyle *para = [[NSMutableParagraphStyle alloc] init];
    para.alignment = NSTextAlignmentCenter;
    NSColor *fg = self.enabled ? self.textColor : [self.textColor colorWithAlphaComponent:0.5];
    NSDictionary *attrs = @{
        NSFontAttributeName: self.font ?: [NSFont systemFontOfSize:13.5 weight:NSFontWeightSemibold],
        NSForegroundColorAttributeName: fg,
        NSParagraphStyleAttributeName: para,
    };
    NSSize textSize = [self.title sizeWithAttributes:attrs];
    NSRect textRect = NSMakeRect(0, (self.bounds.size.height - textSize.height) / 2.0 - 0.5,
                                 self.bounds.size.width, textSize.height);
    [self.title drawInRect:textRect withAttributes:attrs];
}

@end

// ---------------------------------------------------------------------------
// Rounded Panel Card View
// ---------------------------------------------------------------------------

@interface DarkCardView : NSView
@property (nonatomic, strong) NSColor *fillColor;
@property (nonatomic, strong) NSColor *strokeColor;
@property (nonatomic, assign) CGFloat cornerRadius;
@end

@implementation DarkCardView

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect r = NSInsetRect(self.bounds, 0.5, 0.5);
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:r xRadius:self.cornerRadius yRadius:self.cornerRadius];
    if (self.fillColor) {
        [self.fillColor setFill];
        [path fill];
    }
    if (self.strokeColor) {
        [self.strokeColor setStroke];
        path.lineWidth = 1.0;
        [path stroke];
    }
}

@end

// ---------------------------------------------------------------------------
// Status Dot View
// ---------------------------------------------------------------------------

@interface StatusDotView : NSView
@property (nonatomic, strong) NSColor *dotColor;
@end

@implementation StatusDotView

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (!self.dotColor) return;
    NSRect glow = NSInsetRect(self.bounds, 1.0, 1.0);
    [[self.dotColor colorWithAlphaComponent:0.28] setFill];
    [[NSBezierPath bezierPathWithOvalInRect:glow] fill];

    NSRect core = NSInsetRect(self.bounds, 3.0, 3.0);
    [self.dotColor setFill];
    [[NSBezierPath bezierPathWithOvalInRect:core] fill];
}

@end

// ---------------------------------------------------------------------------
// App Controller
// ---------------------------------------------------------------------------

@interface InstallerAppDelegate : NSObject <NSApplicationDelegate, NSTextFieldDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) DarkCardView *statusCard;
@property (nonatomic, strong) StatusDotView *statusDot;
@property (nonatomic, strong) NSTextField *statusLabel;
@property (nonatomic, strong) NSTextField *pathField;
@property (nonatomic, strong) DarkActionButton *browseButton;
@property (nonatomic, strong) DarkActionButton *installButton;
@property (nonatomic, strong) DarkActionButton *uninstallButton;
@property (nonatomic, strong) NSTimer *pollTimer;
@property (nonatomic, assign) BOOL busy;
@end

@implementation InstallerAppDelegate

- (NSString *)installerScriptPath {
    NSString *res = [[NSBundle mainBundle] resourcePath];
    return [res stringByAppendingPathComponent:@"scripts/install_font_picker_macos.py"];
}

- (NSString *)shellQuote:(NSString *)s {
    NSString *escaped = [s stringByReplacingOccurrencesOfString:@"'" withString:@"'\\''"];
    return [NSString stringWithFormat:@"'%@'", escaped];
}

- (NSString *)appleScriptEscape:(NSString *)s {
    NSString *out = [s stringByReplacingOccurrencesOfString:@"\\" withString:@"\\\\"];
    out = [out stringByReplacingOccurrencesOfString:@"\"" withString:@"\\\""];
    return out;
}

- (BOOL)isResolveRunning {
    for (NSRunningApplication *app in [[NSWorkspace sharedWorkspace] runningApplications]) {
        if ([app.bundleIdentifier isEqualToString:@"com.blackmagic-design.DaVinciResolve"] ||
            [app.bundleIdentifier isEqualToString:@"com.blackmagic-design.DaVinciResolveLite"] ||
            [app.localizedName isEqualToString:@"DaVinci Resolve"]) {
            return YES;
        }
    }
    return NO;
}

- (NSString *)runReadOnlyStatusForApp:(NSString *)appPath exitCode:(int *)exitCodeOut {
    NSTask *task = [[NSTask alloc] init];
    task.launchPath = @"/usr/bin/python3";
    task.arguments = @[@"-B", [self installerScriptPath], @"--app", appPath, @"status"];
    NSPipe *outPipe = [NSPipe pipe];
    task.standardOutput = outPipe;
    task.standardError = outPipe;
    @try {
        [task launch];
        [task waitUntilExit];
    } @catch (NSException *) {
        if (exitCodeOut) *exitCodeOut = -1;
        return @"";
    }
    if (exitCodeOut) *exitCodeOut = task.terminationStatus;
    NSData *data = [[outPipe fileHandleForReading] readDataToEndOfFile];
    return [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] ?: @"";
}

- (void)applyStatusStyleBg:(uint32_t)bg stroke:(uint32_t)stroke dot:(uint32_t)dot text:(uint32_t)text msg:(NSString *)msg {
    self.statusCard.fillColor = rgbHex(bg);
    self.statusCard.strokeColor = rgbHex(stroke);
    [self.statusCard setNeedsDisplay:YES];
    self.statusDot.dotColor = rgbHex(dot);
    [self.statusDot setNeedsDisplay:YES];
    self.statusLabel.textColor = rgbHex(text);
    self.statusLabel.stringValue = msg;
}

- (void)refreshStatus {
    if (self.busy) return;
    NSString *appPath = [self.pathField.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    NSString *targetLib = [appPath stringByAppendingPathComponent:@"Contents/Libraries/libBMDDavUI.dylib"];
    BOOL appExists = [[NSFileManager defaultManager] fileExistsAtPath:targetLib];

    if (!appExists) {
        [self applyStatusStyleBg:0x2B1F21 stroke:0x563237 dot:0xE05A47 text:0xF5CCC7
                             msg:@"未找到 DaVinci Resolve.app，请点击下方「浏览…」手动选择"];
        self.installButton.enabled = NO;
        self.uninstallButton.enabled = NO;
        return;
    }

    if ([self isResolveRunning]) {
        [self applyStatusStyleBg:0x2A241B stroke:0x524228 dot:0xE5A93B text:0xF4DFB8
                             msg:@"检测到 DaVinci Resolve 正在运行，请先保存工程并退出软件"];
        self.installButton.enabled = YES;
        self.uninstallButton.enabled = YES;
        return;
    }

    int rc = 0;
    NSString *out = [self runReadOnlyStatusForApp:appPath exitCode:&rc];
    if ([out containsString:@"已挂载"] && ![out containsString:@"未挂载"] && ![out containsString:@"不完整"]) {
        [self applyStatusStyleBg:0x1F2623 stroke:0x2D463B dot:0x3EB489 text:0xCDECE0
                             msg:@"已检测到 DaVinci Resolve，当前状态：已安装（可一键覆盖更新）"];
        self.installButton.enabled = YES;
        self.uninstallButton.enabled = YES;
    } else if ([out containsString:@"不完整"]) {
        [self applyStatusStyleBg:0x2A241B stroke:0x524228 dot:0xE5A93B text:0xF4DFB8
                             msg:@"检测到挂载不完整（可能刚更新过汉化包或达芬奇），点击一键修复"];
        self.installButton.enabled = YES;
        self.uninstallButton.enabled = YES;
    } else {
        [self applyStatusStyleBg:0x1E232B stroke:0x313D52 dot:0x4A90E2 text:0xD2E0F4
                             msg:@"已检测到 DaVinci Resolve，当前状态：未安装（点击下方一键安装）"];
        self.installButton.enabled = YES;
        self.uninstallButton.enabled = YES;
    }
}

- (void)browseClicked:(id)sender {
    (void)sender;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.title = @"选择 DaVinci Resolve.app";
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowsMultipleSelection = NO;
    panel.treatsFilePackagesAsDirectories = NO;
    panel.directoryURL = [NSURL fileURLWithPath:@"/Applications/DaVinci Resolve"];
    if ([panel runModal] == NSModalResponseOK && panel.URL) {
        self.pathField.stringValue = panel.URL.path;
        [self refreshStatus];
    }
}

- (void)runPrivilegedAction:(NSString *)action title:(NSString *)title {
    NSString *appPath = [self.pathField.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    NSString *targetLib = [appPath stringByAppendingPathComponent:@"Contents/Libraries/libBMDDavUI.dylib"];
    if (![[NSFileManager defaultManager] fileExistsAtPath:targetLib]) {
        NSAlert *alert = [[NSAlert alloc] init];
        alert.alertStyle = NSAlertStyleCritical;
        alert.messageText = @"未找到 DaVinci Resolve";
        alert.informativeText = @"请先选择有效的 DaVinci Resolve.app 路径。";
        [alert runModal];
        return;
    }

    if ([self isResolveRunning]) {
        NSAlert *alert = [[NSAlert alloc] init];
        alert.alertStyle = NSAlertStyleWarning;
        alert.messageText = @"请先关闭 DaVinci Resolve";
        alert.informativeText = @"检测到 DaVinci Resolve 正在运行。请先保存工程并完全退出（Command+Q），再点击继续。";
        [alert runModal];
        [self refreshStatus];
        return;
    }

    self.busy = YES;
    self.installButton.enabled = NO;
    self.uninstallButton.enabled = NO;
    self.browseButton.enabled = NO;
    [self applyStatusStyleBg:0x1E232B stroke:0x313D52 dot:0x4A90E2 text:0xD2E0F4
                         msg:[NSString stringWithFormat:@"正在%@，请在系统弹窗中输入 Mac 开机密码授权…", title]];

    NSString *script = [self installerScriptPath];
    NSString *shellCmd = [NSString stringWithFormat:@"/usr/bin/python3 -B %@ --app %@ %@ --apply",
                          [self shellQuote:script], [self shellQuote:appPath], action];
    NSString *appleScript = [NSString stringWithFormat:@"do shell script \"%@\" with administrator privileges",
                             [self appleScriptEscape:shellCmd]];

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSTask *task = [[NSTask alloc] init];
        task.launchPath = @"/usr/bin/osascript";
        task.arguments = @[@"-e", appleScript];
        NSPipe *pipe = [NSPipe pipe];
        task.standardOutput = pipe;
        task.standardError = pipe;
        int rc = -1;
        @try {
            [task launch];
            [task waitUntilExit];
            rc = task.terminationStatus;
        } @catch (NSException *) {
            rc = -1;
        }
        NSData *data = [[pipe fileHandleForReading] readDataToEndOfFile];
        NSString *output = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] ?: @"";

        dispatch_async(dispatch_get_main_queue(), ^{
            self.busy = NO;
            self.browseButton.enabled = YES;
            [self refreshStatus];

            if (rc == 0) {
                NSAlert *ok = [[NSAlert alloc] init];
                ok.alertStyle = NSAlertStyleInformational;
                ok.messageText = [action isEqualToString:@"install"]
                    ? @"安装完成！"
                    : @"卸载还原完成！";
                ok.informativeText = [action isEqualToString:@"install"]
                    ? @"脏鱼达芬奇字体选择器已安装或更新。重新打开 DaVinci Resolve 即可使用。\n\n提示：在弹窗内右键或顶部菜单「帮助 → 脏鱼_FantaSkyChaos → 字体快速搜索」可随时换主题色、开关或管理分组。"
                    : @"脏鱼达芬奇字体选择器已完整卸载（未影响其他已安装的汉化/启动图补丁）。请重新打开 DaVinci Resolve。";
                [ok runModal];
            } else if ([output containsString:@"Operation not permitted"] || [output containsString:@"Errno 1"]) {
                NSAlert *perm = [[NSAlert alloc] init];
                perm.alertStyle = NSAlertStyleWarning;
                perm.messageText = @"需要 macOS「App 管理」权限";
                perm.informativeText = @"macOS 隐私保护拦截了对「应用程序」中 DaVinci Resolve.app 的修改。\n\n你可以选择：\n1. 点击「前往系统设置授权」，在「隐私与安全性 → App 管理」中开启本安装器开关后重试；\n2. 或直接点击「用终端快速完成」，借用系统终端输入开机密码立即完成操作。";
                [perm addButtonWithTitle:@"用终端快速完成"];
                [perm addButtonWithTitle:@"前往系统设置授权"];
                [perm addButtonWithTitle:@"取消"];
                NSModalResponse resp = [perm runModal];
                if (resp == NSAlertFirstButtonReturn) {
                    NSString *termScript = [NSString stringWithFormat:
                        @"tell application \"Terminal\"\n"
                        @"  activate\n"
                        @"  do script \"clear && echo '=== 脏鱼达芬奇字体选择器（%@）===' && echo '请输入 Mac 开机密码（输入时不显示字符）并按回车：' && sudo %@\"\n"
                        @"end tell",
                        title, [self appleScriptEscape:shellCmd]];
                    NSTask *t = [[NSTask alloc] init];
                    t.launchPath = @"/usr/bin/osascript";
                    t.arguments = @[@"-e", termScript];
                    @try { [t launch]; } @catch (NSException *) {}
                } else if (resp == NSAlertSecondButtonReturn) {
                    NSURL *prefUrl = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_AppBundles"];
                    [[NSWorkspace sharedWorkspace] openURL:prefUrl];
                }
            } else if (![output containsString:@"-128"] && ![output containsString:@"User canceled"]) {
                NSAlert *err = [[NSAlert alloc] init];
                err.alertStyle = NSAlertStyleCritical;
                err.messageText = [NSString stringWithFormat:@"%@失败", title];
                err.informativeText = output.length > 0 ? output : @"执行未成功，请确认已退出达芬奇并重试。";
                [err runModal];
            }
        });
    });
}

- (void)installClicked:(id)sender {
    (void)sender;
    [self runPrivilegedAction:@"install" title:@"安装"];
}

- (void)uninstallClicked:(id)sender {
    (void)sender;
    [self runPrivilegedAction:@"rollback" title:@"卸载还原"];
}

- (void)controlTextDidChange:(NSNotification *)obj {
    (void)obj;
    [self refreshStatus];
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    const CGFloat W = 560.0;
    const CGFloat H = 342.0;

    NSRect frame = NSMakeRect(0, 0, W, H);
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
    self.window = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:style
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    self.window.title = @"脏鱼达芬奇字体选择器 安装程序";
    self.window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    self.window.backgroundColor = rgbHex(0x18181C);
    self.window.titlebarAppearsTransparent = NO;
    [self.window center];

    NSView *root = self.window.contentView;
    root.wantsLayer = YES;
    root.layer.backgroundColor = rgbHex(0x18181C).CGColor;

    // 1. Header: Avatar + Title + Subtitle + Version Badge
    NSImageView *avatarView = [[NSImageView alloc] initWithFrame:NSMakeRect(24, H - 72, 46, 46)];
    avatarView.wantsLayer = YES;
    avatarView.layer.cornerRadius = 11.0;
    avatarView.layer.masksToBounds = YES;
    avatarView.layer.borderWidth = 1.0;
    avatarView.layer.borderColor = rgbHex(0x3C3C48).CGColor;
    NSString *avatarPath = [[[NSBundle mainBundle] resourcePath] stringByAppendingPathComponent:@"dirty-fish-avatar.png"];
    NSImage *avatarImg = [[NSImage alloc] initWithContentsOfFile:avatarPath];
    if (avatarImg) {
        avatarView.image = avatarImg;
        avatarView.imageScaling = NSImageScaleProportionallyUpOrDown;
    }
    [root addSubview:avatarView];

    NSTextField *titleLabel = [NSTextField labelWithString:@"脏鱼达芬奇字体选择器"];
    titleLabel.frame = NSMakeRect(84, H - 51, 320, 26);
    titleLabel.font = [NSFont systemFontOfSize:19 weight:NSFontWeightSemibold];
    titleLabel.textColor = rgbHex(0xF5F5FA);
    [root addSubview:titleLabel];

    NSTextField *subLabel = [NSTextField labelWithString:@"即点即搜 · Tab 字幕试字 · 自定义多组 · 自由换主题色"];
    subLabel.frame = NSMakeRect(84, H - 72, 340, 18);
    subLabel.font = [NSFont systemFontOfSize:12 weight:NSFontWeightRegular];
    subLabel.textColor = rgbHex(0x8E8E9E);
    [root addSubview:subLabel];

    DarkCardView *badge = [[DarkCardView alloc] initWithFrame:NSMakeRect(W - 148, H - 58, 124, 24)];
    badge.fillColor = rgbHex(0x25252D);
    badge.strokeColor = rgbHex(0x3A3A46);
    badge.cornerRadius = 12.0;
    NSTextField *badgeText = [NSTextField labelWithString:[NSString stringWithFormat:@"v%s · macOS", FONT_PICKER_VERSION]];
    badgeText.frame = NSMakeRect(0, 3, 124, 17);
    badgeText.alignment = NSTextAlignmentCenter;
    badgeText.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightMedium];
    badgeText.textColor = rgbHex(0xD2D2DE);
    [badge addSubview:badgeText];
    [root addSubview:badge];

    // 2. Status Bar
    self.statusCard = [[DarkCardView alloc] initWithFrame:NSMakeRect(24, H - 126, W - 48, 38)];
    self.statusCard.cornerRadius = 8.0;
    self.statusDot = [[StatusDotView alloc] initWithFrame:NSMakeRect(12, 12, 14, 14)];
    [self.statusCard addSubview:self.statusDot];

    self.statusLabel = [NSTextField labelWithString:@""];
    self.statusLabel.frame = NSMakeRect(32, 9, W - 92, 19);
    self.statusLabel.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightRegular];
    self.statusLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.statusCard addSubview:self.statusLabel];
    [root addSubview:self.statusCard];

    // 3. Directory Card
    DarkCardView *dirCard = [[DarkCardView alloc] initWithFrame:NSMakeRect(24, H - 222, W - 48, 82)];
    dirCard.fillColor = rgbHex(0x212127);
    dirCard.strokeColor = rgbHex(0x32323C);
    dirCard.cornerRadius = 8.0;

    NSTextField *dirCaption = [NSTextField labelWithString:@"DaVinci Resolve 应用程序路径"];
    dirCaption.frame = NSMakeRect(14, 52, 300, 18);
    dirCaption.font = [NSFont systemFontOfSize:12 weight:NSFontWeightRegular];
    dirCaption.textColor = rgbHex(0x9A9AA8);
    [dirCard addSubview:dirCaption];

    DarkCardView *inputBox = [[DarkCardView alloc] initWithFrame:NSMakeRect(14, 14, W - 48 - 28 - 84, 32)];
    inputBox.fillColor = rgbHex(0x16161A);
    inputBox.strokeColor = rgbHex(0x3A3A46);
    inputBox.cornerRadius = 6.0;

    self.pathField = [[NSTextField alloc] initWithFrame:NSMakeRect(9, 6, inputBox.bounds.size.width - 18, 20)];
    self.pathField.stringValue = @"/Applications/DaVinci Resolve/DaVinci Resolve.app";
    self.pathField.bordered = NO;
    self.pathField.drawsBackground = NO;
    self.pathField.focusRingType = NSFocusRingTypeNone;
    self.pathField.font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightRegular];
    self.pathField.textColor = rgbHex(0xE2E2EC);
    self.pathField.delegate = self;
    [inputBox addSubview:self.pathField];
    [dirCard addSubview:inputBox];

    self.browseButton = [[DarkActionButton alloc] initWithFrame:NSMakeRect(W - 48 - 14 - 76, 14, 76, 32)];
    self.browseButton.title = @"浏览…";
    self.browseButton.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightMedium];
    self.browseButton.normalBg = rgbHex(0x2B2B34);
    self.browseButton.hoverBg = rgbHex(0x363642);
    self.browseButton.pressBg = rgbHex(0x22222A);
    self.browseButton.borderColor = rgbHex(0x40404E);
    self.browseButton.textColor = rgbHex(0xE6E6F0);
    self.browseButton.cornerRadius = 6.0;
    self.browseButton.target = self;
    self.browseButton.action = @selector(browseClicked:);
    [dirCard addSubview:self.browseButton];
    [root addSubview:dirCard];

    // 4. Primary & Secondary Action Buttons
    const CGFloat btnY = 58.0;
    const CGFloat totalW = W - 48;
    const CGFloat gap = 10.0;
    const CGFloat installW = floor((totalW - gap) * 0.58);
    const CGFloat uninstallW = totalW - gap - installW;

    self.installButton = [[DarkActionButton alloc] initWithFrame:NSMakeRect(24, btnY, installW, 40)];
    self.installButton.title = @"一键安装 / 更新";
    self.installButton.font = [NSFont systemFontOfSize:14 weight:NSFontWeightSemibold];
    self.installButton.normalBg = rgbHex(0xE05A47);
    self.installButton.hoverBg = rgbHex(0xEB6B59);
    self.installButton.pressBg = rgbHex(0xC84D3C);
    self.installButton.borderColor = nil;
    self.installButton.textColor = [NSColor whiteColor];
    self.installButton.cornerRadius = 7.0;
    self.installButton.target = self;
    self.installButton.action = @selector(installClicked:);
    [root addSubview:self.installButton];

    self.uninstallButton = [[DarkActionButton alloc] initWithFrame:NSMakeRect(24 + installW + gap, btnY, uninstallW, 40)];
    self.uninstallButton.title = @"卸载还原";
    self.uninstallButton.font = [NSFont systemFontOfSize:13.5 weight:NSFontWeightMedium];
    self.uninstallButton.normalBg = rgbHex(0x26262E);
    self.uninstallButton.hoverBg = rgbHex(0x30303A);
    self.uninstallButton.pressBg = rgbHex(0x1E1E24);
    self.uninstallButton.borderColor = rgbHex(0x3C3C48);
    self.uninstallButton.textColor = rgbHex(0xD4D4E0);
    self.uninstallButton.cornerRadius = 7.0;
    self.uninstallButton.target = self;
    self.uninstallButton.action = @selector(uninstallClicked:);
    [root addSubview:self.uninstallButton];

    // 5. Footer Divider & Caption
    NSView *divider = [[NSView alloc] initWithFrame:NSMakeRect(24, 42, W - 48, 1)];
    divider.wantsLayer = YES;
    divider.layer.backgroundColor = rgbHex(0x282830).CGColor;
    [root addSubview:divider];

    NSTextField *footerLeft = [NSTextField labelWithString:@"独立插件 · 增量挂载，与脏鱼汉化包及启动图互不冲突"];
    footerLeft.frame = NSMakeRect(24, 16, 360, 17);
    footerLeft.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular];
    footerLeft.textColor = rgbHex(0x767686);
    [root addSubview:footerLeft];

    NSTextField *footerRight = [NSTextField labelWithString:@"Universal · 免终端脚本"];
    footerRight.frame = NSMakeRect(W - 184, 16, 160, 17);
    footerRight.alignment = NSTextAlignmentRight;
    footerRight.font = [NSFont systemFontOfSize:11.5 weight:NSFontWeightRegular];
    footerRight.textColor = rgbHex(0x767686);
    [root addSubview:footerRight];

    [self refreshStatus];
    self.pollTimer = [NSTimer scheduledTimerWithTimeInterval:1.5
                                                      target:self
                                                    selector:@selector(refreshStatus)
                                                    userInfo:nil
                                                     repeats:YES];

    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return YES;
}

@end

int main(int argc, const char *argv[]) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        InstallerAppDelegate *delegate = [[InstallerAppDelegate alloc] init];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
