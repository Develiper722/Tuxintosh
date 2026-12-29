// SPDX-License-Identifier: GPL-3.0-or-later
// The existing GUI login agent has an AppKit run loop. Use it to register
// the native Intel services in the GUI domain. No polling,
// privileged helpers, account database access or application activity logs.
#import <AppKit/AppKit.h>
#import <unistd.h>
#import <CommonCrypto/CommonDigest.h>
#include <sys/stat.h>

static NSString *const jobDirectory=@"/Library/Application Support/Apfelkern/AccountJobs";

static BOOL launchctl(NSArray<NSString *> *args) {
    NSTask *t=[NSTask new];
    t.executableURL=[NSURL fileURLWithPath:@"/bin/launchctl"];
    t.arguments=args;
    t.standardInput=NSFileHandle.fileHandleWithNullDevice;
    t.standardOutput=NSFileHandle.fileHandleWithNullDevice;
    t.standardError=NSFileHandle.fileHandleWithNullDevice;
    if (![t launchAndReturnError:nil]) return NO;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,10*NSEC_PER_SEC),
                   dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{
        if (t.running) [t terminate];
    });
    [t waitUntilExit];
    return t.terminationStatus==0;
}

// These two optional, demand-only jobs are present in the unmodified
// LaunchAgents backup shipped with this Intel guest. Pin whole definitions,
// including program, Mach endpoints and events. Never load a user plist.
static BOOL stockJob(NSString *name, NSString *path) {
    NSString *digest = @{
        @"commerce": @"e689d71759aafc764992de840af294409f55076759e4a971063855f399c0f7dc",
        @"amsengagementd": @"f48563661ca9c77653f0b0dd99c88c1773fbb8065f0603e1ae93ec4fd692f572"
    }[name];
    struct stat st;
    if (!digest || lstat(path.fileSystemRepresentation,&st) || !S_ISREG(st.st_mode) ||
        (st.st_mode & 022) || st.st_size<1 || st.st_size>65536) return NO;
    NSData *data=[NSData dataWithContentsOfFile:path];
    if (!data || data.length!=(NSUInteger)st.st_size) return NO;
    unsigned char hash[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(data.bytes,(CC_LONG)data.length,hash);
    NSMutableString *hex=[NSMutableString stringWithCapacity:sizeof(hash)*2];
    for (NSUInteger i=0;i<sizeof(hash);i++) [hex appendFormat:@"%02x",hash[i]];
    return [digest isEqualToString:hex];
}

static void registerJob(NSString *domain,NSString *name,BOOL stock) {
    NSString *label=[@"com.apple." stringByAppendingString:name];
    NSString *target=[domain stringByAppendingPathComponent:label];
    // launchd may already own this job (including the live-network startup case).
    if (launchctl(@[@"print",target])) return;
    NSString *directory=stock?@"/System/Library/LaunchAgents.orig":jobDirectory;
    NSString *file=[directory stringByAppendingPathComponent:[label stringByAppendingString:@".plist"]];
    if (![NSFileManager.defaultManager isReadableFileAtPath:file]) return;
    if (stock && !stockJob(name,file)) return;
    launchctl(@[@"bootstrap",domain,file]);
}

static void prepare(BOOL store) {
    NSString *domain=[NSString stringWithFormat:@"gui/%u",getuid()];
    // These definitions have neither RunAtLoad nor KeepAlive. Register the
    // endpoints before the first client request without starting a login.
    for (NSString *name in @[@"amsaccountsd",@"identityservicesd",@"imagent"])
        registerJob(domain,name,NO);
    for (NSString *name in @[@"commerce",@"amsengagementd"])
        registerJob(domain,name,YES);
    if (!store) return;
    // A Mac can come online after login. Reuse the native catalogue jobs on
    // Store activation. Without -k, kickstart leaves running instances alone.
    for (NSString *name in @[@"com.apple.appstorecomponentsd",@"com.apple.appstoreagent"])
        launchctl(@[@"kickstart",[domain stringByAppendingPathComponent:name]]);
}

static void requested(BOOL store) {
    // Coalesce a launch + activation. Remember a Store launch arriving during
    // the initial registration. Later activations retry failed registrations.
    dispatch_async(dispatch_get_main_queue(),^{
        static BOOL busy, queued, wantStore;
        wantStore |= store;
        if (busy) {queued=YES;return;}
        BOOL next=wantStore;
        busy=YES; queued=NO; wantStore=NO;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{
            @autoreleasepool {prepare(next);}
            dispatch_async(dispatch_get_main_queue(),^{
                busy=NO;
                if (queued) requested(wantStore);
            });
        });
    });
}

void StartAccountEvents(void) {
    if (!getuid() || getuid()!=geteuid()) return;
    NSString *store=@"com.apple.AppStore";
    NSArray *clients=@[@"com.apple.systempreferences",@"com.apple.MobileSMS",
        @"com.apple.iChat",@"com.apple.FaceTime",store,@"com.apple.AppleIDSetupUIService",
        @"com.apple.Internet-Accounts-Settings.extension"];
    NSNotificationCenter *nc=NSWorkspace.sharedWorkspace.notificationCenter;
    for (NSString *event in @[NSWorkspaceDidLaunchApplicationNotification,NSWorkspaceDidActivateApplicationNotification]) {
        [nc addObserverForName:event object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n) {
            NSRunningApplication *app=n.userInfo[NSWorkspaceApplicationKey];
            NSString *bundle=app.bundleIdentifier;
            if (bundle && [clients containsObject:bundle]) requested([bundle isEqualToString:store]);
        }];
    }
    [NSNotificationCenter.defaultCenter addObserverForName:NSUbiquityIdentityDidChangeNotification
        object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n) {
            (void)n;requested(NO);
        }];
    // No need to query a user's identity token. Services stay on demand.
    requested([NSRunningApplication runningApplicationsWithBundleIdentifier:store].count!=0);
}
