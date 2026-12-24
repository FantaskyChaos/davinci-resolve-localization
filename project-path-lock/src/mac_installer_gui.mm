// 脏鱼项目路径锁（ProjectPathLock）macOS 原生深色图形化安装器 v1.0.1
// - 仅做 2 项必要检查（DaVinci Resolve 目录 + 进程运行检测）
// - 预检通过后直接自动唤起系统「终端」完成（避免 macOS App 管理 TCC 必然拦截导致重复输密码）
// - 界面自动监听安装结果，完成后即时更新绿字状态；同时保留「打开系统设置 → App 管理」备用入口

#import <Cocoa/Cocoa.h>
#include <sys/stat.h>

#ifndef PPL_VERSION
#define PPL_VERSION "1.0.1"
#endif

static NSString *const kDefaultAppPath = @"/Applications/DaVinci Resolve/DaVinci Resolve.app";

@interface InstallerController : NSObject <NSApplicationDelegate>
@property (strong) NSWindow *window;
@property (strong) NSTextField *pathField;
@property (strong) NSTextField *statusLabel;
@property (strong) NSTextView *logView;
@property (strong) NSButton *installBtn;
@property (strong) NSButton *uninstallBtn;
@property (strong) NSTimer *pollTimer;
@property (copy) NSString *pendingAction;
@property (assign) NSInteger pollCount;
@end

@implementation InstallerController

- (NSString *)resourceScriptPath {
    return [[[NSBundle mainBundle] resourcePath] stringByAppendingPathComponent:@"scripts/install_macos.py"];
}

- (void)appendLog:(NSString *)text {
    dispatch_async(dispatch_get_main_queue(), ^{
        NSAttributedString *attr = [[NSAttributedString alloc]
            initWithString:[text stringByAppendingString:@"\n"]
                attributes:@{
                    NSForegroundColorAttributeName: [NSColor colorWithWhite:0.86 alpha:1.0],
                    NSFontAttributeName: [NSFont monospacedSystemFontOfSize:11.5 weight:NSFontWeightRegular]
                }];
        [[self.logView textStorage] appendAttributedString:attr];
        [self.logView scrollRangeToVisible:NSMakeRange(self.logView.string.length, 0)];
    });
}

- (NSString *)escapeAppleScriptString:(NSString *)s {
    NSString *r = [s stringByReplacingOccurrencesOfString:@"\\" withString:@"\\\\"];
    return [r stringByReplacingOccurrencesOfString:@"\"" withString:@"\\\""];
}

- (BOOL)isResolveRunning {
    NSTask *task = [[NSTask alloc] init];
    task.launchPath = @"/usr/bin/pgrep";
    task.arguments = @[@"-x", @"Resolve"];
    task.standardOutput = [NSPipe pipe];
    task.standardError = [NSPipe pipe];
    @try {
        [task launch];
        [task waitUntilExit];
        return task.terminationStatus == 0;
    } @catch (NSException *e) {
        return NO;
    }
}

- (BOOL)isPluginInstalledAtApp:(NSString *)appPath {
    NSString *dylib = [appPath stringByAppendingPathComponent:@"Contents/Libraries/ProjectPathLock.dylib"];
    return [[NSFileManager defaultManager] fileExistsAtPath:dylib];
}

- (void)startPollingForAction:(NSString *)action appPath:(NSString *)appPath {
    [self.pollTimer invalidate];
    self.pendingAction = action;
    self.pollCount = 0;
    self.pollTimer = [NSTimer scheduledTimerWithTimeInterval:1.0 repeats:YES block:^(NSTimer *timer) {
        self.pollCount++;
        BOOL installed = [self isPluginInstalledAtApp:appPath];
        if ([action isEqualToString:@"install"] && installed) {
            [timer invalidate];
            self.statusLabel.textColor = [NSColor colorWithRed:0.35 green:0.86 blue:0.55 alpha:1.0];
            self.statusLabel.stringValue = @"✅ 安装完成！现在可以启动 DaVinci Resolve（帮助 → 脏鱼项目路径锁）";
            [self appendLog:@"✅ 已检测到 ProjectPathLock.dylib 就位，安装成功！"];
        } else if ([action isEqualToString:@"uninstall"] && !installed) {
            [timer invalidate];
            self.statusLabel.textColor = [NSColor colorWithRed:0.35 green:0.86 blue:0.55 alpha:1.0];
            self.statusLabel.stringValue = @"✅ 卸载完成！已彻底清除本插件（其他插件完整保留）";
            [self appendLog:@"✅ 已检测到 ProjectPathLock.dylib 移除，卸载成功！"];
        } else if (self.pollCount >= 120) {
            [timer invalidate];
        }
    }];
}

- (void)runActionInTerminal:(NSString *)action {
    NSString *appPath = [self.pathField.stringValue stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    NSString *hostLib = [appPath stringByAppendingPathComponent:@"Contents/Libraries/libBMDDavUI.dylib"];
    NSString *actionZh = [action isEqualToString:@"install"] ? @"安装 / 覆盖更新" : @"卸载";

    // 检查 1：确认目标目录为 DaVinci Resolve
    if (![[NSFileManager defaultManager] fileExistsAtPath:hostLib]) {
        self.statusLabel.textColor = [NSColor colorWithRed:1.0 green:0.45 blue:0.45 alpha:1.0];
        self.statusLabel.stringValue = @"未找到 DaVinci Resolve，请点右侧「选择…」重新定位";
        [self appendLog:[NSString stringWithFormat:@"错误：无效的 DaVinci Resolve.app 路径：%@", appPath]];
        return;
    }

    // 检查 2：确认 DaVinci Resolve 未在运行
    if ([self isResolveRunning]) {
        self.statusLabel.textColor = [NSColor colorWithRed:1.0 green:0.75 blue:0.35 alpha:1.0];
        self.statusLabel.stringValue = @"检测到 DaVinci Resolve 正在运行，请先保存工程并完全退出后再点一次";
        [self appendLog:@"提示：请先保存工程并退出 DaVinci Resolve。"];
        return;
    }

    NSString *scriptPath = [self resourceScriptPath];
    NSString *tmpPath = [NSTemporaryDirectory() stringByAppendingPathComponent:
                         [NSString stringWithFormat:@"dirtyfish_ppl_%@.command", action]];
    NSString *sqScript = [scriptPath stringByReplacingOccurrencesOfString:@"'" withString:@"'\\''"];
    NSString *sqApp = [appPath stringByReplacingOccurrencesOfString:@"'" withString:@"'\\''"];
    NSString *scriptContent = [NSString stringWithFormat:
                               @"#!/usr/bin/env bash\n"
                               "clear\n"
                               "echo '=================================================='\n"
                               "echo '  脏鱼项目路径锁（ProjectPathLock）%@'\n"
                               "echo '=================================================='\n"
                               "echo ''\n"
                               "echo '请输入 Mac 开机密码（输入时不显示字符），然后按回车：'\n"
                               "echo ''\n"
                               "sudo /usr/bin/python3 -B '%@' %@ --app '%@' --apply\n"
                               "RC=$?\n"
                               "echo ''\n"
                               "if [ $RC -eq 0 ]; then\n"
                               "  echo '✅ 操作完成！可以关闭此窗口并启动 DaVinci Resolve。'\n"
                               "else\n"
                               "  echo '❌ 操作未完成（错误码: '$RC'），请检查上方提示。'\n"
                               "fi\n"
                               "rm -f \"$0\" 2>/dev/null || true\n"
                               "read -r -p '按回车键关闭窗口…' _ || true\n",
                               actionZh, sqScript, action, sqApp];

    NSError *wErr = nil;
    if (![scriptContent writeToFile:tmpPath atomically:YES encoding:NSUTF8StringEncoding error:&wErr]) {
        self.statusLabel.textColor = [NSColor colorWithRed:1.0 green:0.45 blue:0.45 alpha:1.0];
        self.statusLabel.stringValue = @"创建临时脚本失败，请查看下方日志";
        [self appendLog:wErr.localizedDescription ?: @"writeToFile failed"];
        return;
    }
    chmod(tmpPath.UTF8String, 0755);

    NSURL *fileURL = [NSURL fileURLWithPath:tmpPath];
    NSURL *termURL = [NSURL fileURLWithPath:@"/System/Applications/Utilities/Terminal.app"];
    if ([[NSFileManager defaultManager] fileExistsAtPath:termURL.path]) {
        NSWorkspaceOpenConfiguration *cfg = [NSWorkspaceOpenConfiguration configuration];
        cfg.activates = YES;
        [[NSWorkspace sharedWorkspace] openURLs:@[fileURL]
                           withApplicationAtURL:termURL
                                  configuration:cfg
                              completionHandler:^(NSRunningApplication *app, NSError *err) {
                                  if (err) {
                                      [self appendLog:[NSString stringWithFormat:@"唤起终端失败：%@", err.localizedDescription]];
                                  }
                              }];
    } else {
        [[NSWorkspace sharedWorkspace] openURL:fileURL];
    }

    self.statusLabel.textColor = [NSColor colorWithRed:0.45 green:0.78 blue:1.0 alpha:1.0];
    self.statusLabel.stringValue = [NSString stringWithFormat:@"已唤起终端执行%@：输入 1 次开机密码回车即完成", actionZh];
    [self appendLog:[NSString stringWithFormat:@"▶ 已打开终端窗口执行%@，等待输入密码完成…", actionZh]];
    [self startPollingForAction:action appPath:appPath];
}

- (void)onInstall:(id)sender { [self runActionInTerminal:@"install"]; }
- (void)onUninstall:(id)sender { [self runActionInTerminal:@"uninstall"]; }

- (void)onBrowse:(id)sender {
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowedFileTypes = @[@"app"];
    panel.directoryURL = [NSURL fileURLWithPath:@"/Applications/DaVinci Resolve"];
    if ([panel runModal] == NSModalResponseOK && panel.URL) {
        self.pathField.stringValue = panel.URL.path;
    }
}

- (void)onOpenTccSettings:(id)sender {
    NSURL *url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_AppBundles"];
    [[NSWorkspace sharedWorkspace] openURL:url];
}

- (NSButton *)makeActionButton:(NSString *)title frame:(NSRect)frame primary:(BOOL)primary action:(SEL)sel {
    NSButton *btn = [[NSButton alloc] initWithFrame:frame];
    btn.title = title;
    btn.target = self;
    btn.action = sel;
    btn.bordered = NO;
    btn.wantsLayer = YES;
    btn.layer.cornerRadius = 8.0;
    btn.layer.masksToBounds = YES;
    btn.layer.backgroundColor = primary
        ? [NSColor colorWithRed:0.16 green:0.49 blue:0.96 alpha:1.0].CGColor
        : [NSColor colorWithRed:0.24 green:0.26 blue:0.30 alpha:1.0].CGColor;

    NSMutableParagraphStyle *ps = [[NSMutableParagraphStyle alloc] init];
    ps.alignment = NSTextAlignmentCenter;
    btn.attributedTitle = [[NSAttributedString alloc] initWithString:title attributes:@{
        NSForegroundColorAttributeName: [NSColor whiteColor],
        NSFontAttributeName: [NSFont systemFontOfSize:13.5 weight:NSFontWeightMedium],
        NSParagraphStyleAttributeName: ps
    }];
    return btn;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    [NSApp setAppearance:[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua]];

    NSRect frame = NSMakeRect(0, 0, 560, 420);
    self.window = [[NSWindow alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.window.title = [NSString stringWithFormat:@"脏鱼项目路径锁安装器 v%s", PPL_VERSION];
    self.window.backgroundColor = [NSColor colorWithRed:0.11 green:0.12 blue:0.14 alpha:1.0];
    [self.window center];

    NSView *content = self.window.contentView;

    // 品牌头像
    NSString *avatarPath = [[[NSBundle mainBundle] resourcePath] stringByAppendingPathComponent:@"avatar.png"];
    NSImage *avatarImg = [[NSImage alloc] initWithContentsOfFile:avatarPath];
    NSImageView *avatarView = [[NSImageView alloc] initWithFrame:NSMakeRect(24, 338, 56, 56)];
    avatarView.image = avatarImg;
    avatarView.imageScaling = NSImageScaleProportionallyUpOrDown;
    avatarView.wantsLayer = YES;
    avatarView.layer.cornerRadius = 12;
    avatarView.layer.masksToBounds = YES;
    [content addSubview:avatarView];

    NSTextField *titleLbl = [NSTextField labelWithString:@"脏鱼项目路径锁（ProjectPathLock）"];
    titleLbl.frame = NSMakeRect(94, 368, 440, 26);
    titleLbl.font = [NSFont systemFontOfSize:18 weight:NSFontWeightSemibold];
    titleLbl.textColor = [NSColor whiteColor];
    [content addSubview:titleLbl];

    NSTextField *subLbl = [NSTextField labelWithString:@"自动锁定 10_Cache / 09_Output / 08_Subtitles · 外置盘离线防拉垃圾 · 插盘自动归位"];
    subLbl.frame = NSMakeRect(94, 344, 446, 20);
    subLbl.font = [NSFont systemFontOfSize:12];
    subLbl.textColor = [NSColor colorWithWhite:0.72 alpha:1.0];
    [content addSubview:subLbl];

    NSTextField *pathLbl = [NSTextField labelWithString:@"DaVinci Resolve.app 路径："];
    pathLbl.frame = NSMakeRect(24, 304, 220, 18);
    pathLbl.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    pathLbl.textColor = [NSColor colorWithWhite:0.85 alpha:1.0];
    [content addSubview:pathLbl];

    self.pathField = [[NSTextField alloc] initWithFrame:NSMakeRect(24, 274, 434, 26)];
    self.pathField.stringValue = kDefaultAppPath;
    self.pathField.font = [NSFont systemFontOfSize:12];
    [content addSubview:self.pathField];

    NSButton *browseBtn = [NSButton buttonWithTitle:@"选择…" target:self action:@selector(onBrowse:)];
    browseBtn.frame = NSMakeRect(466, 272, 70, 30);
    [content addSubview:browseBtn];

    self.installBtn = [self makeActionButton:@"一键安装 / 覆盖更新" frame:NSMakeRect(24, 218, 250, 38) primary:YES action:@selector(onInstall:)];
    self.installBtn.keyEquivalent = @"\r";
    [content addSubview:self.installBtn];

    self.uninstallBtn = [self makeActionButton:@"一键彻底卸载" frame:NSMakeRect(286, 218, 250, 38) primary:NO action:@selector(onUninstall:)];
    [content addSubview:self.uninstallBtn];

    self.statusLabel = [NSTextField labelWithString:@"准备就绪：退出 DaVinci Resolve 后点击安装，将直接唤起终端输一次密码完成。"];
    self.statusLabel.frame = NSMakeRect(24, 186, 512, 20);
    self.statusLabel.font = [NSFont systemFontOfSize:12 weight:NSFontWeightMedium];
    self.statusLabel.textColor = [NSColor colorWithRed:0.45 green:0.78 blue:1.0 alpha:1.0];
    [content addSubview:self.statusLabel];

    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(24, 46, 512, 130)];
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    self.logView = [[NSTextView alloc] initWithFrame:scroll.bounds];
    self.logView.editable = NO;
    self.logView.backgroundColor = [NSColor colorWithRed:0.07 green:0.08 blue:0.10 alpha:1.0];
    scroll.documentView = self.logView;
    [content addSubview:scroll];

    NSButton *tccBtn = [NSButton buttonWithTitle:@"系统设置 → App 管理" target:self action:@selector(onOpenTccSettings:)];
    tccBtn.frame = NSMakeRect(386, 12, 150, 26);
    tccBtn.font = [NSFont systemFontOfSize:11];
    [content addSubview:tccBtn];

    BOOL already = [self isPluginInstalledAtApp:kDefaultAppPath];
    [self appendLog:[NSString stringWithFormat:@"脏鱼项目路径锁 v%s 已就绪（当前状态：%@，增量共存不覆盖其他插件）。",
                     PPL_VERSION, already ? @"已安装，可覆盖更新或卸载" : @"未安装"]];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    return YES;
}

@end

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        InstallerController *ctrl = [[InstallerController alloc] init];
        app.delegate = ctrl;
        [app run];
    }
    return 0;
}
