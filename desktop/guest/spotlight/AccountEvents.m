// SPDX-License-Identifier: GPL-3.0-or-later
// The existing GUI login agent has an AppKit run loop. Use it to register
// the native Intel jobs once per GUI session at first use. No polling,
// privileged helpers, account database access or application activity logs.
#import <AppKit/AppKit.h>
#import <unistd.h>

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

static BOOL registerJobs(void) {
    NSString *domain=[NSString stringWithFormat:@"gui/%u",getuid()];
    BOOL ready=YES;
    for (NSString *name in @[@"identityservicesd",@"imagent",@"amsaccountsd"]) {
        NSString *label=[@"com.apple." stringByAppendingString:name];
        NSString *file=[jobDirectory stringByAppendingPathComponent:[label stringByAppendingString:@".plist"]];
        // A firmware variant may already supply the service under another label.
        if (![NSFileManager.defaultManager fileExistsAtPath:file]) continue;
        NSArray *query=@[@"print",[domain stringByAppendingPathComponent:label]];
        // A live App Store session may already have Apple's media agent.
        // Never replace, unload or restart an existing provider.
        if (launchctl(query)) continue;
        if (![NSFileManager.defaultManager isReadableFileAtPath:file]) {ready=NO;continue;}
        launchctl(@[@"bootstrap",domain,file]);
        if (!launchctl(query)) ready=NO;
    }
    return ready;
}
static void requested(void) {
    // Coalesce launch+activation. A failed registration can be retried on
    // a later activation. launchctl never runs on a UI or indexing queue.
    dispatch_async(dispatch_get_main_queue(),^{
        static BOOL pending, ready;
        if (pending || ready) return;
        pending=YES;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
            @autoreleasepool {
                BOOL result=registerJobs();
                dispatch_async(dispatch_get_main_queue(),^{ready=result;pending=NO;});
            }
        });
    });
}

void StartAccountEvents(void) {
    if (!getuid() || getuid()!=geteuid() || ![NSFileManager.defaultManager isReadableFileAtPath:jobDirectory]) return;
    NSArray *clients=@[@"com.apple.systempreferences",@"com.apple.MobileSMS",
        @"com.apple.iChat",@"com.apple.FaceTime",@"com.apple.AppStore",
        @"com.apple.AppleIDSetupUIService",@"com.apple.Internet-Accounts-Settings.extension"];
    NSNotificationCenter *nc=NSWorkspace.sharedWorkspace.notificationCenter;
    for (NSString *event in @[NSWorkspaceDidLaunchApplicationNotification,NSWorkspaceDidActivateApplicationNotification]) {
        [nc addObserverForName:event object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n) {
            NSRunningApplication *app=n.userInfo[NSWorkspaceApplicationKey];
            if (app.bundleIdentifier && [clients containsObject:app.bundleIdentifier]) requested();
        }];
    }
    [NSNotificationCenter.defaultCenter addObserverForName:NSUbiquityIdentityDidChangeNotification
        object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n) {
            (void)n;requested();
        }];
    // Account apps may already be open at login. Check only those clients.
    for (NSString *bundle in clients) {
        if ([NSRunningApplication runningApplicationsWithBundleIdentifier:bundle].count) {requested();break;}
    }
    // A configured Drive also needs the native jobs on subsequent logins.
    // Use only Foundation's availability signal. Never serialize the value.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{
        @autoreleasepool {if (NSFileManager.defaultManager.ubiquityIdentityToken!=nil) requested();}
    });
}
