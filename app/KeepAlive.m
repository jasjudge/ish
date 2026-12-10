//
//  KeepAlive.m
//  Shellix
//

#import <BackgroundTasks/BackgroundTasks.h>
#import <UIKit/UIKit.h>
#include <stdlib.h>
#import "KeepAlive.h"
#include "fs/proc/shellix.h"

// The longest time that can be chosen
static const NSInteger kMaxSeconds = 24 * 60 * 60;

// Only used on the main thread
static BGTask *currentTask API_AVAILABLE(ios(26.0));
static NSTimer *timer;
static NSDate *endDate;
static NSInteger totalSeconds;
static NSString *state = @"off";
// What the last one did, for the status
static NSString *lastResult;

// Read from other threads, so only with describedLock
static NSString *describedState = @"off\n";
static NSObject *describedLock;
static void setDescription(NSString *text) {
    @synchronized (describedLock) {
        describedState = [text copy];
    }
}

static NSString *formatDuration(NSInteger seconds) {
    if (seconds < 0)
        seconds = 0;
    return [NSString stringWithFormat:@"%ld:%02ld:%02ld", (long) (seconds / 3600), (long) (seconds / 60 % 60), (long) (seconds % 60)];
}

static NSString *friendlyTimeLeft(NSInteger seconds) {
    if (seconds >= 3600)
        return [NSString stringWithFormat:@"%ld h %ld min left", (long) (seconds / 3600), (long) (seconds / 60 % 60)];
    if (seconds >= 60)
        return [NSString stringWithFormat:@"%ld min left", (long) ((seconds + 59) / 60)];
    return [NSString stringWithFormat:@"%ld s left", (long) seconds];
}

static void updateDescription(void) {
    NSString *text;
    if (currentTask != nil || [state isEqualToString:@"starting"]) {
        NSInteger left = (NSInteger) ceil([endDate timeIntervalSinceNow]);
        text = currentTask == nil ? @"starting\n" :
            [NSString stringWithFormat:@"on, %@ left of %@\n", formatDuration(left), formatDuration(totalSeconds)];
    } else {
        text = @"off\n";
    }
    if (lastResult != nil && currentTask == nil)
        text = [text stringByAppendingFormat:@"last time: %@\n", lastResult];
    setDescription(text);
}

static void finish(BOOL success, NSString *result) API_AVAILABLE(ios(26.0)) {
    [timer invalidate];
    timer = nil;
    BGTask *task = currentTask;
    currentTask = nil;
    state = @"off";
    lastResult = result;
    [task setTaskCompletedWithSuccess:success];
    updateDescription();
}

static void tick(void) API_AVAILABLE(ios(26.0)) {
    BGContinuedProcessingTask *task = (BGContinuedProcessingTask *) currentTask;
    if (task == nil)
        return;
    NSInteger left = (NSInteger) ceil([endDate timeIntervalSinceNow]);
    if (left <= 0) {
        task.progress.completedUnitCount = totalSeconds;
        finish(YES, [NSString stringWithFormat:@"ran for the whole %@", formatDuration(totalSeconds)]);
        return;
    }
    // The progress is the part of the chosen time that has passed
    task.progress.completedUnitCount = totalSeconds - left;
    [task updateTitle:@"Shellix is running in the background" subtitle:friendlyTimeLeft(left)];
    updateDescription();
}

static void run(BGContinuedProcessingTask *task) API_AVAILABLE(ios(26.0)) {
    currentTask = task;
    state = @"on";
    endDate = [NSDate dateWithTimeIntervalSinceNow:totalSeconds];
    task.progress.totalUnitCount = totalSeconds;
    task.progress.completedUnitCount = 0;
    __weak BGContinuedProcessingTask *weakTask = task;
    task.expirationHandler = ^{
        // When iOS needs the resources, or the user stops it
        dispatch_async(dispatch_get_main_queue(), ^{
            if (currentTask == weakTask) {
                NSInteger ran = totalSeconds - (NSInteger) ceil([endDate timeIntervalSinceNow]);
                finish(NO, [NSString stringWithFormat:@"stopped by iOS after %@", formatDuration(ran)]);
            }
        });
    };
    timer = [NSTimer scheduledTimerWithTimeInterval:1 repeats:YES block:^(NSTimer *t) {
        tick();
    }];
    tick();
}

static void start(NSInteger seconds) API_AVAILABLE(ios(26.0)) {
    if (currentTask != nil)
        finish(YES, @"replaced by a new one");
    totalSeconds = seconds;
    endDate = [NSDate dateWithTimeIntervalSinceNow:seconds];
    lastResult = nil;
    // Each one needs its own identifier, which has to match BGTaskSchedulerPermittedIdentifiers
    NSString *identifier = [NSString stringWithFormat:@"%@.keepalive.%@", NSBundle.mainBundle.bundleIdentifier, NSUUID.UUID.UUIDString];
    BOOL registered = [BGTaskScheduler.sharedScheduler registerForTaskWithIdentifier:identifier usingQueue:nil launchHandler:^(BGTask *task) {
        dispatch_async(dispatch_get_main_queue(), ^{
            run((BGContinuedProcessingTask *) task);
        });
    }];
    if (!registered) {
        state = @"off";
        lastResult = @"couldn't start: iOS didn't accept the task";
        updateDescription();
        return;
    }
    BGContinuedProcessingTaskRequest *request = [[BGContinuedProcessingTaskRequest alloc] initWithIdentifier:identifier
                                                                                                        title:@"Shellix is running in the background"
                                                                                                     subtitle:friendlyTimeLeft(seconds)];
    request.strategy = BGContinuedProcessingTaskRequestSubmissionStrategyFail;
    NSError *error;
    if (![BGTaskScheduler.sharedScheduler submitTaskRequest:request error:&error]) {
        state = @"off";
        lastResult = [NSString stringWithFormat:@"couldn't start: %@", error.localizedDescription];
    } else {
        state = @"starting";
    }
    updateDescription();
}

static void stop(void) {
    if (@available(iOS 26, *)) {
        if (currentTask != nil)
            finish(YES, @"stopped with keepalive stop");
    }
}

static NSString *iosVersion(void) {
    return [NSString stringWithFormat:@"%@ %@", UIDevice.currentDevice.systemName, UIDevice.currentDevice.systemVersion];
}

static int control(const char *data, size_t size) {
    NSString *command = [[[NSString alloc] initWithBytes:data length:size encoding:NSUTF8StringEncoding]
                         stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (command == nil)
        return -1;
    if ([command isEqualToString:@"stop"]) {
        dispatch_async(dispatch_get_main_queue(), ^{ stop(); });
        return 0;
    }
    NSScanner *scanner = [NSScanner scannerWithString:command];
    NSInteger seconds;
    if (![scanner scanInteger:&seconds] || !scanner.atEnd || seconds <= 0 || seconds > kMaxSeconds)
        return -1;
    if (@available(iOS 26, *)) {
        // The app has to be on the screen to start one, which it is while someone types the command
        setDescription(@"starting\n");
        dispatch_async(dispatch_get_main_queue(), ^{
            state = @"starting";
            start(seconds);
        });
        return 0;
    }
    return -2;
}

static void describe(char *buf, size_t size) {
    NSString *text;
    if (@available(iOS 26, *))
        @synchronized (describedLock) {
            text = describedState;
        }
    else
        text = [NSString stringWithFormat:@"unavailable: this needs iOS 26 or later, and this device has %@\n", iosVersion()];
    strlcpy(buf, text.UTF8String, size);
}

void KeepAliveInstall(void) {
    describedLock = [NSObject new];
    proc_shellix_keepalive_control = control;
    proc_shellix_keepalive_describe = describe;
}
