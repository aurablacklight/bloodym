#import <Cocoa/Cocoa.h>
#import <Security/Security.h>
#import <WebKit/WebKit.h>
#include <libproc.h>
#include <unistd.h>

static NSString *const kService = @"bloodym";
static NSString *const kAccount = @"youtube-music";
static NSString *const kStart = @"https://accounts.google.com/ServiceLogin?service=youtube&continue=https%3A%2F%2Fmusic.youtube.com%2F";

static NSDictionary *vault_key(void) {
    return @{
        (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService: kService,
        (__bridge id)kSecAttrAccount: kAccount,
    };
}

static BOOL vault_clear(void) {
    OSStatus rc = SecItemDelete((__bridge CFDictionaryRef)vault_key());
    return rc == errSecSuccess || rc == errSecItemNotFound;
}

static BOOL vault_save(NSString *cookie) {
    if (!vault_clear()) return NO;
    NSMutableDictionary *item = [vault_key() mutableCopy];
    item[(__bridge id)kSecValueData] = [cookie dataUsingEncoding:NSUTF8StringEncoding];
    item[(__bridge id)kSecAttrLabel] = @"Bloodym YouTube Music session";
    item[(__bridge id)kSecAttrAccessible] = (__bridge id)kSecAttrAccessibleWhenUnlockedThisDeviceOnly;
    return SecItemAdd((__bridge CFDictionaryRef)item, NULL) == errSecSuccess;
}

static NSString *vault_load(void) {
    NSMutableDictionary *query = [vault_key() mutableCopy];
    query[(__bridge id)kSecReturnData] = @YES;
    CFTypeRef found = NULL;
    if (SecItemCopyMatching((__bridge CFDictionaryRef)query, &found) != errSecSuccess) return nil;
    return [[NSString alloc] initWithData:CFBridgingRelease(found) encoding:NSUTF8StringEncoding];
}

static NSString *path_of(pid_t pid) {
    char path[PROC_PIDPATHINFO_MAXSIZE] = {0};
    return proc_pidpath(pid, path, sizeof(path)) > 0 ? @(path) : @"";
}

static BOOL parent_matches_signer(pid_t ppid, NSString *app_dir) {
    SecStaticCodeRef bundle = NULL;
    NSURL *url = [NSURL fileURLWithPath:app_dir];
    if (SecStaticCodeCreateWithPath((__bridge CFURLRef)url, kSecCSDefaultFlags, &bundle) != errSecSuccess) return NO;
    SecRequirementRef rule = NULL;
    OSStatus rc = SecCodeCopyDesignatedRequirement(bundle, kSecCSDefaultFlags, &rule);
    CFRelease(bundle);
    if (rc != errSecSuccess || !rule) return NO;
    CFStringRef text = NULL;
    BOOL adhoc = SecRequirementCopyString(rule, kSecCSDefaultFlags, &text) != errSecSuccess
              || [(__bridge_transfer NSString *)text containsString:@"cdhash"];
    if (adhoc) {
        CFRelease(rule);
        return YES;
    }
    SecCodeRef parent = NULL;
    NSDictionary *attrs = @{(__bridge id)kSecGuestAttributePid: @(ppid)};
    BOOL valid = SecCodeCopyGuestWithAttributes(NULL, (__bridge CFDictionaryRef)attrs, kSecCSDefaultFlags, &parent) == errSecSuccess
              && SecCodeCheckValidity(parent, kSecCSStrictValidate, rule) == errSecSuccess;
    if (parent) CFRelease(parent);
    CFRelease(rule);
    return valid;
}

static BOOL asked_by_bloodym(void) {
    pid_t ppid = getppid();
    NSString *home = path_of(getpid()).stringByDeletingLastPathComponent;
    if (![path_of(ppid) isEqualToString:[home stringByAppendingPathComponent:@"bloodym-gui"]]) return NO;
    NSString *app = home.stringByDeletingLastPathComponent.stringByDeletingLastPathComponent;
    return parent_matches_signer(ppid, app);
}

static int hand_over(NSString *cookie) {
    if (!cookie.length) return 1;
    puts(cookie.UTF8String);
    return fflush(stdout) == 0 ? 0 : 1;
}

static BOOL is_youtube(NSString *domain) {
    return [domain isEqualToString:@"youtube.com"] || [domain hasSuffix:@".youtube.com"];
}

static BOOL has_ctl(NSString *s) {
    return [s rangeOfCharacterFromSet:NSCharacterSet.newlineCharacterSet].location != NSNotFound
        || [s containsString:@";"];
}

static NSString *session_from(NSArray<NSHTTPCookie *> *cookies) {
    NSMutableArray<NSString *> *pairs = [NSMutableArray array];
    NSDate *now = [NSDate date];
    BOOL signed_in = NO;
    for (NSHTTPCookie *c in cookies) {
        if (!is_youtube(c.domain)) continue;
        if (c.expiresDate && [c.expiresDate compare:now] == NSOrderedAscending) continue;
        if (has_ctl(c.name) || has_ctl(c.value) || [c.name containsString:@"="]) continue;
        [pairs addObject:[NSString stringWithFormat:@"%@=%@", c.name, c.value]];
        if ([c.name isEqualToString:@"SAPISID"]) signed_in = YES;
    }
    return signed_in ? [pairs componentsJoinedByString:@"; "] : nil;
}

@interface SignIn : NSObject <NSApplicationDelegate, NSWindowDelegate, WKNavigationDelegate, WKUIDelegate>
@property(nonatomic) NSWindow *window;
@property(nonatomic) WKWebView *web;
@property(nonatomic) dispatch_source_t parent;
@end

@implementation SignIn

- (void)addMenu {
    NSMenu *bar = [NSMenu new];
    NSMenuItem *app = [bar addItemWithTitle:@"" action:nil keyEquivalent:@""];
    app.submenu = [NSMenu new];
    [app.submenu addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];
    [app.submenu addItemWithTitle:@"Cancel Sign In" action:@selector(terminate:) keyEquivalent:@"q"];
    NSMenuItem *edit = [bar addItemWithTitle:@"" action:nil keyEquivalent:@""];
    edit.submenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [edit.submenu addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
    [edit.submenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit.submenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit.submenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit.submenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    NSApp.mainMenu = bar;
}

- (void)leaveWithParent {
    self.parent = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, (uintptr_t)getppid(), DISPATCH_PROC_EXIT, dispatch_get_main_queue());
    dispatch_source_set_event_handler(self.parent, ^{ exit(1); });
    dispatch_resume(self.parent);
}

- (void)stayWithParent {
    pid_t front = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
    BOOL ours = front == getppid() || front == getpid();
    self.window.level = ours ? NSFloatingWindowLevel : NSNormalWindowLevel;
    if (!ours) return;
    [NSApp unhideWithoutActivation];
    [self.window orderFrontRegardless];
}

- (void)followParent {
    NSNotificationCenter *center = NSWorkspace.sharedWorkspace.notificationCenter;
    for (NSNotificationName name in @[NSWorkspaceDidActivateApplicationNotification, NSWorkspaceActiveSpaceDidChangeNotification])
        [center addObserver:self selector:@selector(stayWithParent) name:name object:nil];
}

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    [self addMenu];
    [self leaveWithParent];
    [self followParent];
    WKWebViewConfiguration *config = [WKWebViewConfiguration new];
    config.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
    config.applicationNameForUserAgent = @"Version/26.0 Safari/605.1.15";
    NSRect frame = NSMakeRect(0, 0, 520, 720);
    self.web = [[WKWebView alloc] initWithFrame:frame configuration:config];
    self.web.navigationDelegate = self;
    self.web.UIDelegate = self;
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable;
    self.window = [[NSWindow alloc] initWithContentRect:frame styleMask:style backing:NSBackingStoreBuffered defer:NO];
    self.window.releasedWhenClosed = NO;
    self.window.title = @"Sign in to YouTube Music";
    self.window.contentView = self.web;
    self.window.delegate = self;
    self.window.level = NSFloatingWindowLevel;
    self.window.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace | NSWindowCollectionBehaviorFullScreenAuxiliary;
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [self.web loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:kStart]]];
}

- (void)windowWillClose:(NSNotification *)note { exit(1); }

- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)app { exit(1); }

- (void)webView:(WKWebView *)web didCommitNavigation:(WKNavigation *)nav {
    self.window.subtitle = web.URL.host ?: @"";
}

- (void)webView:(WKWebView *)web didFinishNavigation:(WKNavigation *)nav {
    if (![web.URL.scheme isEqualToString:@"https"] || ![web.URL.host isEqualToString:@"music.youtube.com"]) return;
    [web.configuration.websiteDataStore.httpCookieStore getAllCookies:^(NSArray<NSHTTPCookie *> *cookies) {
        NSString *session = session_from(cookies);
        if (!session) return;
        if (!vault_save(session)) fputs("the Keychain did not keep the session\n", stderr);
        exit(hand_over(session));
    }];
}

- (void)webView:(WKWebView *)web didFailProvisionalNavigation:(WKNavigation *)nav withError:(NSError *)error {
    if (error.code == NSURLErrorCancelled) return;
    self.window.subtitle = error.localizedDescription;
}

- (WKWebView *)webView:(WKWebView *)web createWebViewWithConfiguration:(WKWebViewConfiguration *)config forNavigationAction:(WKNavigationAction *)action windowFeatures:(WKWindowFeatures *)features {
    if ([action.request.URL.scheme isEqualToString:@"https"]) [web loadRequest:action.request];
    return nil;
}

@end

static int run_window(void) {
    NSApplication *app = NSApplication.sharedApplication;
    SignIn *delegate = [SignIn new];
    app.delegate = delegate;
    [app setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [app run];
    return 1;
}

int main(int argc, const char **argv) {
    @autoreleasepool {
        if (argc != 2 || !asked_by_bloodym()) {
            fputs("bloodym-signin is started by bloodym\n", stderr);
            return 2;
        }
        NSString *verb = @(argv[1]);
        if ([verb isEqualToString:@"signin"]) return run_window();
        if ([verb isEqualToString:@"session"]) return hand_over(vault_load());
        if ([verb isEqualToString:@"signout"]) return vault_clear() ? 0 : 1;
        return 2;
    }
}
