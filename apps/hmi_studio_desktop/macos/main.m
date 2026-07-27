#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#import <signal.h>

static NSString *const AppName = @"按摩椅 HMI Studio";
static NSString *const AppVersion = @"0.1.0";
static NSString *const ErrorDomain = @"com.newdisplay.hmistudio.desktop";

static NSError *MakeError(NSInteger code, NSString *message) {
    return [NSError errorWithDomain:ErrorDomain code:code
                           userInfo:@{NSLocalizedDescriptionKey: message}];
}

static NSString *Usage(void) {
    return @"用法：MassageChairHMIStudio [选项]\n"
            "  --project <目录>   指定可编辑工程目录\n"
            "  --output <目录>    指定 UI IR/.uipkg 输出目录\n"
            "  --template <目录>  新工程模板目录\n"
            "  --python <路径>    指定 Python 3.9+ 解释器\n"
            "  --self-test        检查桌面宿主、资源和 Python\n"
            "  --version          显示版本\n";
}

@interface PythonCommand : NSObject
@property(nonatomic, strong) NSURL *executable;
@property(nonatomic, copy) NSArray<NSString *> *prefix;
@property(nonatomic, copy) NSString *label;
@end
@implementation PythonCommand
@end

@interface AppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate,
    WKNavigationDelegate, WKUIDelegate, WKDownloadDelegate>
@property(nonatomic, strong) NSWindow *window;
@property(nonatomic, strong) WKWebView *webView;
@property(nonatomic, strong) NSTask *serverTask;
@property(nonatomic, strong) NSURL *serverURL;
@property(nonatomic, strong) NSURL *projectURL;
@property(nonatomic, strong) NSURL *outputURL;
@property(nonatomic, strong) NSURL *templateURL;
@property(nonatomic, strong) NSURL *logURL;
@property(nonatomic, strong) NSMutableData *stdoutBuffer;
@property(nonatomic, strong) NSMutableData *stderrBuffer;
@property(nonatomic) dispatch_queue_t ioQueue;
@property(nonatomic) dispatch_block_t timeoutBlock;
@property(nonatomic) BOOL shuttingDown;
@property(nonatomic, copy) NSDictionary<NSString *, id> *options;
@end

@implementation AppDelegate

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    NSError *error = nil;
    self.options = [self parseOptions:&error];
    if (!self.options) { [self fatal:error]; return; }
    if ([self.options[@"help"] boolValue]) {
        fputs(Usage().UTF8String, stdout); [NSApp terminate:nil]; return;
    }
    if ([self.options[@"version"] boolValue]) {
        printf("%s %s\n", AppName.UTF8String, AppVersion.UTF8String);
        [NSApp terminate:nil]; return;
    }
    NSURL *resources = [self resourceRoot:&error];
    if (!resources || ![self preparePaths:resources error:&error]) {
        [self fatal:error]; return;
    }
    PythonCommand *python = [self findPython:resources error:&error];
    if (!python) { [self fatal:error]; return; }
    if ([self.options[@"selfTest"] boolValue]) {
        if (![self selfTest:resources python:python error:&error]) [self fatal:error];
        else [NSApp terminate:nil];
        return;
    }
    [self makeMenus];
    [self makeWindow];
    [self loading:@"正在启动本机 Studio 核心…"];
    if (![self startServer:resources python:python error:&error]) [self fatal:error];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender { return YES; }
- (void)applicationWillTerminate:(NSNotification *)note { [self stopServer]; }
- (void)windowWillClose:(NSNotification *)note { [self stopServer]; }

- (NSDictionary<NSString *, id> *)parseOptions:(NSError **)error {
    NSMutableDictionary *result = [@{@"selfTest": @NO, @"version": @NO, @"help": @NO} mutableCopy];
    NSArray<NSString *> *args = NSProcessInfo.processInfo.arguments;
    NSSet *withValue = [NSSet setWithArray:@[@"--project", @"--output", @"--template", @"--python"]];
    for (NSUInteger i = 1; i < args.count;) {
        NSString *arg = args[i];
        if ([arg hasPrefix:@"-psn_"]) { ++i; continue; }
        if ([arg isEqualToString:@"--self-test"]) { result[@"selfTest"] = @YES; ++i; continue; }
        if ([arg isEqualToString:@"--version"]) { result[@"version"] = @YES; ++i; continue; }
        if ([arg isEqualToString:@"--help"] || [arg isEqualToString:@"-h"]) { result[@"help"] = @YES; ++i; continue; }
        if (![withValue containsObject:arg]) {
            if (error) *error = MakeError(1, [NSString stringWithFormat:@"未知参数：%@\n\n%@", arg, Usage()]);
            return nil;
        }
        if (i + 1 >= args.count) {
            if (error) *error = MakeError(2, [NSString stringWithFormat:@"%@ 缺少路径参数", arg]);
            return nil;
        }
        NSString *value = [args[i + 1] stringByExpandingTildeInPath];
        NSString *key = [arg substringFromIndex:2];
        if ([arg isEqualToString:@"--python"]) result[key] = value;
        else {
            if (![value isAbsolutePath]) value = [NSFileManager.defaultManager.currentDirectoryPath stringByAppendingPathComponent:value];
            result[key] = [NSURL fileURLWithPath:value].URLByStandardizingPath;
        }
        i += 2;
    }
    return result;
}

- (NSURL *)resourceRoot:(NSError **)error {
    NSURL *root = NSBundle.mainBundle.resourceURL;
    NSArray *required = @[@"tools/hmi_studio/server.py", @"tools/hmi_studio/static/index.html",
        @"tools/uipkg_tool.py", @"docs/contracts/ui_semantic_registry_v1.yaml",
        @"examples/itsu_ui/project.yaml"];
    if (!root) { if (error) *error = MakeError(10, @"缺少 Contents/Resources"); return nil; }
    for (NSString *relative in required) {
        if (![NSFileManager.defaultManager fileExistsAtPath:[root URLByAppendingPathComponent:relative].path]) {
            if (error) *error = MakeError(11, [@"桌面程序资源不完整：" stringByAppendingString:relative]);
            return nil;
        }
    }
    return root;
}

- (BOOL)preparePaths:(NSURL *)resources error:(NSError **)error {
    NSFileManager *fm = NSFileManager.defaultManager;
    NSString *homeOverride = NSProcessInfo.processInfo.environment[@"HMI_STUDIO_HOME"];
    NSURL *base = homeOverride.length
        ? [NSURL fileURLWithPath:homeOverride.stringByExpandingTildeInPath isDirectory:YES]
        : [[[fm URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask] firstObject]
            URLByAppendingPathComponent:@"MassageChairHMIStudio" isDirectory:YES];
    if (![fm createDirectoryAtURL:base withIntermediateDirectories:YES attributes:nil error:error]) return NO;
    self.projectURL = self.options[@"project"] ?: [base URLByAppendingPathComponent:@"workspace" isDirectory:YES];
    self.outputURL = self.options[@"output"] ?: [base URLByAppendingPathComponent:@"output" isDirectory:YES];
    self.templateURL = self.options[@"template"] ?: [resources URLByAppendingPathComponent:@"examples/itsu_ui" isDirectory:YES];
    NSURL *logs = [base URLByAppendingPathComponent:@"logs" isDirectory:YES];
    if (![fm createDirectoryAtURL:self.outputURL withIntermediateDirectories:YES attributes:nil error:error] ||
        ![fm createDirectoryAtURL:logs withIntermediateDirectories:YES attributes:nil error:error]) return NO;
    self.logURL = [logs URLByAppendingPathComponent:@"desktop.log"];
    self.stdoutBuffer = NSMutableData.data;
    self.stderrBuffer = NSMutableData.data;
    self.ioQueue = dispatch_queue_create("com.newdisplay.hmistudio.io", DISPATCH_QUEUE_SERIAL);
    return YES;
}

- (void)addPython:(NSString *)path label:(NSString *)label to:(NSMutableArray *)list {
    path = path.stringByExpandingTildeInPath;
    if (![NSFileManager.defaultManager isExecutableFileAtPath:path]) return;
    PythonCommand *cmd = PythonCommand.new;
    cmd.executable = [NSURL fileURLWithPath:path]; cmd.prefix = @[]; cmd.label = label ?: path;
    [list addObject:cmd];
}

- (PythonCommand *)findPython:(NSURL *)resources error:(NSError **)error {
    NSMutableArray<PythonCommand *> *list = NSMutableArray.array;
    NSString *explicit = self.options[@"python"];
    if (explicit.length) [self addPython:explicit label:nil to:list];
    NSString *envPython = NSProcessInfo.processInfo.environment[@"HMI_STUDIO_PYTHON"];
    if (envPython.length) [self addPython:envPython label:nil to:list];
    [self addPython:[resources URLByAppendingPathComponent:@"python/bin/python3"].path label:@"bundled Python" to:list];
    for (NSString *path in @[@"/opt/homebrew/bin/python3", @"/usr/local/bin/python3", @"/usr/bin/python3", @"~/.pyenv/shims/python3"])
        [self addPython:path label:nil to:list];
    if ([NSFileManager.defaultManager isExecutableFileAtPath:@"/usr/bin/env"]) {
        PythonCommand *cmd = PythonCommand.new;
        cmd.executable = [NSURL fileURLWithPath:@"/usr/bin/env"]; cmd.prefix = @[@"python3"]; cmd.label = @"PATH 中的 python3";
        [list addObject:cmd];
    }
    for (PythonCommand *cmd in list) {
        NSTask *task = NSTask.new;
        task.executableURL = cmd.executable;
        task.arguments = [cmd.prefix arrayByAddingObjectsFromArray:@[@"-c", @"import sys; raise SystemExit(0 if sys.version_info >= (3,9) else 9)"]];
        task.standardOutput = NSFileHandle.fileHandleWithNullDevice; task.standardError = NSFileHandle.fileHandleWithNullDevice;
        if ([task launchAndReturnError:nil]) { [task waitUntilExit]; if (task.terminationStatus == 0) return cmd; }
    }
    if (error) *error = MakeError(20, @"未找到 Python 3.9 或更高版本。请安装 Python，或设置 HMI_STUDIO_PYTHON/使用 --python 指定解释器。");
    return nil;
}

- (BOOL)selfTest:(NSURL *)resources python:(PythonCommand *)python error:(NSError **)error {
    NSTask *task = NSTask.new; NSPipe *pipe = NSPipe.pipe;
    task.executableURL = python.executable;
    task.arguments = [python.prefix arrayByAddingObjectsFromArray:@[@"-B", [resources URLByAppendingPathComponent:@"tools/hmi_studio/server.py"].path, @"--help"]];
    task.standardOutput = pipe; task.standardError = pipe;
    if (![task launchAndReturnError:error]) return NO;
    [task waitUntilExit];
    if (task.terminationStatus != 0) { if (error) *error = MakeError(21, @"server.py --help 失败"); return NO; }
    printf("desktop_self_test=PASS\nversion=%s\nresources=%s\npython=%s\ntemplate=%s\nproject=%s\noutput=%s\n",
        AppVersion.UTF8String, resources.path.UTF8String, python.label.UTF8String, self.templateURL.path.UTF8String,
        self.projectURL.path.UTF8String, self.outputURL.path.UTF8String);
    return YES;
}

- (void)makeMenus {
    NSMenu *main = NSMenu.new; NSApp.mainMenu = main;
    NSMenuItem *appItem = NSMenuItem.new; [main addItem:appItem];
    NSMenu *app = NSMenu.new; appItem.submenu = app;
    NSMenuItem *about = [app addItemWithTitle:[@"关于 " stringByAppendingString:AppName] action:@selector(showAbout:) keyEquivalent:@""]; about.target = self;
    [app addItem:NSMenuItem.separatorItem]; [app addItemWithTitle:[@"退出 " stringByAppendingString:AppName] action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenuItem *fileItem = NSMenuItem.new; [main addItem:fileItem];
    NSMenu *file = [[NSMenu alloc] initWithTitle:@"文件"]; fileItem.submenu = file;
    NSMenuItem *p = [file addItemWithTitle:@"显示工程目录" action:@selector(revealProject:) keyEquivalent:@"o"]; p.target = self;
    NSMenuItem *o = [file addItemWithTitle:@"显示输出目录" action:@selector(revealOutput:) keyEquivalent:@"O"]; o.target = self;
    [file addItem:NSMenuItem.separatorItem]; NSMenuItem *r = [file addItemWithTitle:@"重新载入" action:@selector(reloadStudio:) keyEquivalent:@"r"]; r.target = self;
    NSMenuItem *editItem = NSMenuItem.new; [main addItem:editItem];
    NSMenu *edit = [[NSMenu alloc] initWithTitle:@"编辑"]; editItem.submenu = edit;
    [edit addItemWithTitle:@"撤销" action:NSSelectorFromString(@"undo:") keyEquivalent:@"z"];
    [edit addItemWithTitle:@"重做" action:NSSelectorFromString(@"redo:") keyEquivalent:@"Z"];
    [edit addItem:NSMenuItem.separatorItem];
    [edit addItemWithTitle:@"剪切" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"复制" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"粘贴" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"全选" action:@selector(selectAll:) keyEquivalent:@"a"];
}

- (void)makeWindow {
    WKWebViewConfiguration *config = WKWebViewConfiguration.new;
    config.defaultWebpagePreferences.allowsContentJavaScript = YES;
    self.webView = [[WKWebView alloc] initWithFrame:NSZeroRect configuration:config];
    self.webView.navigationDelegate = self; self.webView.UIDelegate = self; self.webView.allowsMagnification = YES;
    self.window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0,0,1440,920)
        styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable|NSWindowStyleMaskResizable|NSWindowStyleMaskFullSizeContentView
        backing:NSBackingStoreBuffered defer:NO];
    self.window.title = AppName; self.window.minSize = NSMakeSize(1100,720); self.window.contentView = self.webView; self.window.delegate = self;
    [self.window center]; [self.window makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES];
}

- (void)loading:(NSString *)message {
    NSString *escaped = [[[message stringByReplacingOccurrencesOfString:@"&" withString:@"&amp;"] stringByReplacingOccurrencesOfString:@"<" withString:@"&lt;"] stringByReplacingOccurrencesOfString:@">" withString:@"&gt;"];
    NSString *html = [NSString stringWithFormat:@"<!doctype html><meta charset='utf-8'><style>html,body{height:100%%;margin:0;background:#0d1219;color:#e8edf4;font-family:-apple-system}main{height:100%%;display:grid;place-items:center;text-align:center}.s{width:36px;height:36px;margin:auto;border:3px solid #2b3543;border-top-color:#48b8a7;border-radius:50%%;animation:r .8s linear infinite}@keyframes r{to{transform:rotate(360deg)}}p{color:#9aa9bb}</style><main><div><div class=s></div><h2>%@</h2><p>%@</p></div></main>", AppName, escaped];
    [self.webView loadHTMLString:html baseURL:nil];
}

- (BOOL)startServer:(NSURL *)resources python:(PythonCommand *)python error:(NSError **)error {
    NSTask *task = NSTask.new; NSPipe *out = NSPipe.pipe; NSPipe *err = NSPipe.pipe;
    task.executableURL = python.executable;
    task.arguments = [python.prefix arrayByAddingObjectsFromArray:@[@"-u", @"-B", [resources URLByAppendingPathComponent:@"tools/hmi_studio/server.py"].path,
        @"--project", self.projectURL.path, @"--output", self.outputURL.path, @"--template", self.templateURL.path,
        @"--host", @"127.0.0.1", @"--port", @"0", @"--no-browser"]];
    task.currentDirectoryURL = resources;
    NSMutableDictionary *env = NSProcessInfo.processInfo.environment.mutableCopy; env[@"PYTHONUNBUFFERED"] = @"1"; env[@"PYTHONDONTWRITEBYTECODE"] = @"1"; task.environment = env;
    task.standardOutput = out; task.standardError = err;
    __weak typeof(self) weak = self;
    out.fileHandleForReading.readabilityHandler = ^(NSFileHandle *h){ NSData *d = h.availableData; if (d.length) [weak consume:d error:NO]; };
    err.fileHandleForReading.readabilityHandler = ^(NSFileHandle *h){ NSData *d = h.availableData; if (d.length) [weak consume:d error:YES]; };
    task.terminationHandler = ^(NSTask *done){ dispatch_async(dispatch_get_main_queue(), ^{ AppDelegate *s=weak; if(s && !s.shuttingDown) [s fatal:MakeError(30,[NSString stringWithFormat:@"Studio 核心进程退出码 %d。日志：%@",done.terminationStatus,s.logURL.path])]; }); };
    if (![task launchAndReturnError:error]) return NO;
    self.serverTask = task; [self appendLog:[NSString stringWithFormat:@"desktop: launched %@ pid=%d\n",python.label,task.processIdentifier]];
    self.timeoutBlock = dispatch_block_create(0, ^{ AppDelegate *s=weak; if(s && !s.serverURL) [s fatal:MakeError(31,@"Studio 核心服务启动超时。")]; });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 15*NSEC_PER_SEC), dispatch_get_main_queue(), self.timeoutBlock);
    return YES;
}

- (void)consume:(NSData *)data error:(BOOL)isError {
    __weak typeof(self) weak=self;
    dispatch_async(self.ioQueue, ^{ AppDelegate *s=weak; if(!s)return; [s appendLogData:data]; NSMutableData *b=isError?s.stderrBuffer:s.stdoutBuffer; [b appendData:data]; [s drain:b inspect:!isError]; });
}
- (void)drain:(NSMutableData *)buffer inspect:(BOOL)inspect {
    NSData *nl=[NSData dataWithBytes:"\n" length:1];
    while(YES){ NSRange r=[buffer rangeOfData:nl options:0 range:NSMakeRange(0,buffer.length)]; if(r.location==NSNotFound)break; NSData *d=[buffer subdataWithRange:NSMakeRange(0,r.location)]; [buffer replaceBytesInRange:NSMakeRange(0,NSMaxRange(r)) withBytes:NULL length:0]; NSString *line=[[NSString alloc]initWithData:d encoding:NSUTF8StringEncoding]; if(inspect && [line hasPrefix:@"HMI Studio: "]){ NSURL *u=[NSURL URLWithString:[[line substringFromIndex:12] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]]; if(u)dispatch_async(dispatch_get_main_queue(),^{[self announced:u];}); } }
}
- (void)announced:(NSURL *)url { if(self.serverURL)return; self.serverURL=url; if(self.timeoutBlock)dispatch_block_cancel(self.timeoutBlock); [self waitReady:url attempts:80]; }
- (void)waitReady:(NSURL *)url attempts:(NSInteger)n {
    if(n<=0){[self fatal:MakeError(32,@"Studio 核心服务启动超时。")];return;}
    NSMutableURLRequest *req=[NSMutableURLRequest requestWithURL:[url URLByAppendingPathComponent:@"api/bootstrap"]]; req.timeoutInterval=1;
    __weak typeof(self) weak=self;
    [[NSURLSession.sharedSession dataTaskWithRequest:req completionHandler:^(NSData*d,NSURLResponse*r,NSError*e){NSInteger status=[(NSHTTPURLResponse*)r statusCode];dispatch_async(dispatch_get_main_queue(),^{AppDelegate*s=weak;if(!s)return;if(status==200&&d.length){[s.webView loadRequest:[NSURLRequest requestWithURL:url]];s.window.title=[NSString stringWithFormat:@"%@ — %@",AppName,s.projectURL.lastPathComponent];}else dispatch_after(dispatch_time(DISPATCH_TIME_NOW,NSEC_PER_SEC/10),dispatch_get_main_queue(),^{[s waitReady:url attempts:n-1];});});}] resume];
}

- (void)appendLog:(NSString *)text { [self appendLogData:[text dataUsingEncoding:NSUTF8StringEncoding]]; }
- (void)appendLogData:(NSData *)data { if(!self.logURL||!data.length)return; NSFileManager*fm=NSFileManager.defaultManager;if(![fm fileExistsAtPath:self.logURL.path]){[data writeToURL:self.logURL atomically:YES];return;}NSFileHandle*h=[NSFileHandle fileHandleForWritingAtPath:self.logURL.path];@try{[h seekToEndOfFile];[h writeData:data];[h closeFile];}@catch(__unused NSException*e){} }
- (void)stopServer { if(self.shuttingDown)return;self.shuttingDown=YES;if(self.timeoutBlock)dispatch_block_cancel(self.timeoutBlock);NSTask*t=self.serverTask;if(!t.running)return;pid_t pid=t.processIdentifier;[t terminate];dispatch_after(dispatch_time(DISPATCH_TIME_NOW,3*NSEC_PER_SEC/2),dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{if(t.running)kill(pid,SIGKILL);}); }
- (void)fatal:(NSError *)error { [self stopServer];NSString*m=error.localizedDescription?:@"未知错误";if(self.webView)[self loading:m];NSAlert*a=NSAlert.new;a.alertStyle=NSAlertStyleCritical;a.messageText=[AppName stringByAppendingString:@" 无法启动"];a.informativeText=m;[a addButtonWithTitle:@"退出"];if(self.window)[a beginSheetModalForWindow:self.window completionHandler:^(__unused NSModalResponse r){[NSApp terminate:nil];}];else{[a runModal];[NSApp terminate:nil];} }

- (void)showAbout:(id)sender { [NSApp orderFrontStandardAboutPanelWithOptions:@{NSAboutPanelOptionApplicationName:AppName,NSAboutPanelOptionApplicationVersion:AppVersion,NSAboutPanelOptionCredits:[[NSAttributedString alloc]initWithString:@"阶段 A 桌面低代码 HMI 工具\n仅使用公共 UI 语义和 Mock 椅型；不包含真实 UART/Profile 映射。"]}]; }
- (void)revealProject:(id)sender { [NSWorkspace.sharedWorkspace openURL:self.projectURL]; }
- (void)revealOutput:(id)sender { [NSWorkspace.sharedWorkspace openURL:self.outputURL]; }
- (void)reloadStudio:(id)sender { if(self.serverURL)[self.webView loadRequest:[NSURLRequest requestWithURL:self.serverURL]]; }
- (BOOL)allowed:(NSURL *)u { return self.serverURL && [u.scheme isEqual:self.serverURL.scheme] && [u.host isEqual:self.serverURL.host] && ((u.port==nil&&self.serverURL.port==nil)||[u.port isEqual:self.serverURL.port]); }

- (void)webView:(WKWebView*)w decidePolicyForNavigationAction:(WKNavigationAction*)a preferences:(WKWebpagePreferences*)p decisionHandler:(void(^)(WKNavigationActionPolicy,WKWebpagePreferences*))done {
    NSURL *url = a.request.URL;
    if (!url) {
        done(WKNavigationActionPolicyCancel, p);
        return;
    }
    // 本机 Studio 页面必须先按普通导航加载。下载只依据响应中的
    // Content-Disposition 判定，否则 WKWebView 可能把程序化首页导航误判为下载。
    if ([url.scheme isEqualToString:@"about"] || [self allowed:url]) {
        done(WKNavigationActionPolicyAllow, p);
        return;
    }
    NSBeep();
    done(WKNavigationActionPolicyCancel, p);
}
- (void)webView:(WKWebView*)w decidePolicyForNavigationResponse:(WKNavigationResponse*)n decisionHandler:(void(^)(WKNavigationResponsePolicy))done {
    NSURL *url = n.response.URL;
    NSString *disposition = [(NSHTTPURLResponse *)n.response allHeaderFields][@"Content-Disposition"];
    BOOL isStudioDownload = [url.path hasPrefix:@"/api/download/"] &&
        [disposition rangeOfString:@"attachment" options:NSCaseInsensitiveSearch].location != NSNotFound;
    done(isStudioDownload ? WKNavigationResponsePolicyDownload : WKNavigationResponsePolicyAllow);
}
- (void)webView:(WKWebView*)w navigationAction:(WKNavigationAction*)a didBecomeDownload:(WKDownload*)d {
    [self appendLog:[NSString stringWithFormat:@"desktop: download action %@\n", a.request.URL.absoluteString ?: @"(unknown)"]];
    d.delegate = self;
}
- (void)webView:(WKWebView*)w navigationResponse:(WKNavigationResponse*)r didBecomeDownload:(WKDownload*)d {
    [self appendLog:[NSString stringWithFormat:@"desktop: download response %@\n", r.response.URL.absoluteString ?: @"(unknown)"]];
    d.delegate = self;
}
- (void)download:(WKDownload*)d decideDestinationUsingResponse:(NSURLResponse*)r suggestedFilename:(NSString*)name completionHandler:(void(^)(NSURL*))done {
    NSSavePanel *panel = NSSavePanel.savePanel;
    panel.nameFieldStringValue = name;
    panel.directoryURL = self.outputURL;
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse result) {
        done(result == NSModalResponseOK ? panel.URL : nil);
    }];
}
- (void)downloadDidFinish:(WKDownload*)d {
    [self appendLog:@"desktop: download finished\n"];
    [[NSSound soundNamed:@"Glass"] play];
}
- (void)download:(WKDownload*)d didFailWithError:(NSError*)e resumeData:(NSData*)data {
    [self appendLog:[NSString stringWithFormat:@"desktop: download failed domain=%@ code=%ld message=%@\n", e.domain, (long)e.code, e.localizedDescription]];
    if ([e.domain isEqualToString:NSURLErrorDomain] && e.code == NSURLErrorCancelled) return;
    [[NSAlert alertWithError:e] beginSheetModalForWindow:self.window completionHandler:nil];
}
- (void)webView:(WKWebView*)w runOpenPanelWithParameters:(WKOpenPanelParameters*)p initiatedByFrame:(WKFrameInfo*)f completionHandler:(void(^)(NSArray<NSURL*>*))done { NSOpenPanel*o=NSOpenPanel.openPanel;o.allowsMultipleSelection=p.allowsMultipleSelection;o.canChooseDirectories=p.allowsDirectories;o.canChooseFiles=YES;[o beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse x){done(x==NSModalResponseOK?o.URLs:nil);}]; }
- (void)webView:(WKWebView*)w runJavaScriptAlertPanelWithMessage:(NSString*)m initiatedByFrame:(WKFrameInfo*)f completionHandler:(void(^)(void))done { NSAlert*a=NSAlert.new;a.messageText=AppName;a.informativeText=m;[a beginSheetModalForWindow:self.window completionHandler:^(__unused NSModalResponse r){done();}]; }
- (void)webView:(WKWebView*)w runJavaScriptConfirmPanelWithMessage:(NSString*)m initiatedByFrame:(WKFrameInfo*)f completionHandler:(void(^)(BOOL))done { NSAlert*a=NSAlert.new;a.messageText=AppName;a.informativeText=m;[a addButtonWithTitle:@"确定"];[a addButtonWithTitle:@"取消"];[a beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse r){done(r==NSAlertFirstButtonReturn);}]; }
- (void)webView:(WKWebView*)w runJavaScriptTextInputPanelWithPrompt:(NSString*)p defaultText:(NSString*)text initiatedByFrame:(WKFrameInfo*)f completionHandler:(void(^)(NSString*))done { NSAlert*a=NSAlert.new;a.messageText=AppName;a.informativeText=p;[a addButtonWithTitle:@"确定"];[a addButtonWithTitle:@"取消"];NSTextField*i=[NSTextField textFieldWithString:text?:@""];i.frame=NSMakeRect(0,0,360,24);a.accessoryView=i;[a beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse r){done(r==NSAlertFirstButtonReturn?i.stringValue:nil);}]; }
@end

int main(int argc,const char*argv[]){
    @autoreleasepool {
        NSArray<NSString *> *args = NSProcessInfo.processInfo.arguments;
        BOOL headless = [args containsObject:@"--self-test"] ||
                        [args containsObject:@"--version"] ||
                        [args containsObject:@"--help"] ||
                        [args containsObject:@"-h"];
        if (headless) {
            if ([args containsObject:@"--version"]) {
                printf("%s %s\n", AppName.UTF8String, AppVersion.UTF8String);
                return 0;
            }
            if ([args containsObject:@"--help"] || [args containsObject:@"-h"]) {
                fputs(Usage().UTF8String, stdout);
                return 0;
            }
            AppDelegate *delegate = AppDelegate.new;
            NSError *error = nil;
            delegate.options = [delegate parseOptions:&error];
            NSURL *resources = delegate.options ? [delegate resourceRoot:&error] : nil;
            PythonCommand *python = nil;
            if (resources && [delegate preparePaths:resources error:&error]) {
                python = [delegate findPython:resources error:&error];
            }
            if (!resources || !python || ![delegate selfTest:resources python:python error:&error]) {
                fprintf(stderr, "desktop_self_test=FAIL\n%s\n", (error.localizedDescription ?: @"未知错误").UTF8String);
                return 2;
            }
            return 0;
        }
        NSApplication *app = NSApplication.sharedApplication;
        AppDelegate *delegate = AppDelegate.new;
        app.delegate = delegate;
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        [app run];
    }
    return 0;
}
