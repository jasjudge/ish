//
//  DebugReport.m
//  Shellix
//

#import <MessageUI/MessageUI.h>
#include <sys/sysctl.h>
#import "DebugReport.h"
#include "fs/proc/shellix.h"

NSNotificationName const DebugReportUpdatedNotification = @"DebugReportUpdatedNotification";
static NSString *const kReportAddress = @"shellix@jasjudge.com";

static NSObject *reportLock;
static NSFileHandle *incoming;
static NSURL *incomingFile;

NSString *DebugReportDeviceModel(void) {
    NSString *simulated = NSProcessInfo.processInfo.environment[@"SIMULATOR_MODEL_IDENTIFIER"];
    if (simulated != nil)
        return simulated;
    char model[64] = {};
    size_t size = sizeof(model) - 1;
    if (sysctlbyname("hw.machine", model, &size, NULL, 0) != 0)
        return UIDevice.currentDevice.model;
    return [NSString stringWithUTF8String:model];
}

static NSString *version(void) {
    return [NSString stringWithFormat:@"%@-%@",
            [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"],
            [NSBundle.mainBundle objectForInfoDictionaryKey:(NSString *) kCFBundleVersionKey]];
}

// Like Shellix_1.0-824_iOS27.3_iPhone19,4_2026-12-10_2144.txt
static NSString *reportName(void) {
    NSDateFormatter *formatter = [NSDateFormatter new];
    formatter.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    formatter.dateFormat = @"yyyy-MM-dd_HHmm";
    return [NSString stringWithFormat:@"Shellix_%@_iOS%@_%@_%@.txt", version(), UIDevice.currentDevice.systemVersion,
            DebugReportDeviceModel(), [formatter stringFromDate:NSDate.date]];
}

static NSURL *reportsDirectory(void) {
    NSURL *support = [NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask][0];
    return [support URLByAppendingPathComponent:@"DebugReport" isDirectory:YES];
}

static void nameCallback(char *buf, size_t size) {
    strlcpy(buf, reportName().UTF8String, size);
}

// The report as written: the file name on the first line, then the report. It's kept as it arrives, and
// split when it's sent.
static int writeCallback(const char *data, size_t size, off_t off) {
    @synchronized (reportLock) {
        NSURL *dir = reportsDirectory();
        if (off == 0) {
            [incoming closeFile];
            incoming = nil;
            [NSFileManager.defaultManager removeItemAtURL:dir error:nil];
            if (![NSFileManager.defaultManager createDirectoryAtURL:dir withIntermediateDirectories:YES attributes:nil error:nil])
                return -1;
            incomingFile = [dir URLByAppendingPathComponent:@"report"];
            if (![NSFileManager.defaultManager createFileAtPath:incomingFile.path contents:nil attributes:nil])
                return -1;
            incoming = [NSFileHandle fileHandleForWritingAtPath:incomingFile.path];
        }
        if (incoming == nil)
            return -1;
        NSError *error;
        if (![incoming seekToOffset:off error:&error] ||
                ![incoming writeData:[NSData dataWithBytes:data length:size] error:&error])
            return -1;
        [incoming synchronizeAndReturnError:nil];
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter postNotificationName:DebugReportUpdatedNotification object:nil];
    });
    return 0;
}

void DebugReportInstall(void) {
    reportLock = [NSObject new];
    proc_shellix_report_name = nameCallback;
    proc_shellix_report_write = writeCallback;
}

BOOL DebugReportIsShown(void) {
    // A copy from the App Store has a receipt named "receipt". TestFlight's is "sandboxReceipt", and
    // builds from Xcode don't have one.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    NSURL *receipt = NSBundle.mainBundle.appStoreReceiptURL;
#pragma clang diagnostic pop
    BOOL fromAppStore = [receipt.lastPathComponent isEqualToString:@"receipt"] &&
        [NSFileManager.defaultManager fileExistsAtPath:receipt.path];
    return !fromAppStore;
}

NSURL *DebugReportFile(void) {
    NSURL *file = [reportsDirectory() URLByAppendingPathComponent:@"report"];
    NSDictionary *attributes = [NSFileManager.defaultManager attributesOfItemAtPath:file.path error:nil];
    return [attributes fileSize] > 0 ? file : nil;
}

NSDate *DebugReportDate(void) {
    NSURL *file = DebugReportFile();
    if (file == nil)
        return nil;
    return [NSFileManager.defaultManager attributesOfItemAtPath:file.path error:nil].fileModificationDate;
}

// Splits the saved report into its file name and the report itself
static BOOL readReport(NSString **name, NSData **contents) {
    NSURL *file = DebugReportFile();
    NSData *data = file ? [NSData dataWithContentsOfURL:file] : nil;
    if (data == nil)
        return NO;
    NSRange newline = [data rangeOfData:[@"\n" dataUsingEncoding:NSUTF8StringEncoding] options:0 range:NSMakeRange(0, MIN(data.length, 512))];
    NSString *first = newline.location == NSNotFound ? nil :
        [[NSString alloc] initWithData:[data subdataWithRange:NSMakeRange(0, newline.location)] encoding:NSUTF8StringEncoding];
    if (first.length > 0 && first.length < 200 && ![first containsString:@"/"] && ![first hasPrefix:@"."]) {
        *name = first;
        *contents = [data subdataWithRange:NSMakeRange(newline.location + 1, data.length - newline.location - 1)];
    } else {
        *name = reportName();
        *contents = data;
    }
    return YES;
}

@interface DebugReportMailDelegate : NSObject <MFMailComposeViewControllerDelegate>
@end
@implementation DebugReportMailDelegate
- (void)mailComposeController:(MFMailComposeViewController *)controller didFinishWithResult:(MFMailComposeResult)result error:(NSError *)error {
    [controller dismissViewControllerAnimated:YES completion:nil];
}
@end
static DebugReportMailDelegate *mailDelegate;

void DebugReportSend(UIViewController *presenter, UIView *sourceView) {
    NSString *name;
    NSData *contents;
    if (!readReport(&name, &contents))
        return;
    NSString *subject = [NSString stringWithFormat:@"Shellix test results (build %@)",
                         [NSBundle.mainBundle objectForInfoDictionaryKey:(NSString *) kCFBundleVersionKey]];
    if (MFMailComposeViewController.canSendMail) {
        MFMailComposeViewController *mail = [MFMailComposeViewController new];
        if (mailDelegate == nil)
            mailDelegate = [DebugReportMailDelegate new];
        mail.mailComposeDelegate = mailDelegate;
        [mail setToRecipients:@[kReportAddress]];
        [mail setSubject:subject];
        [mail setMessageBody:[NSString stringWithFormat:@"Anything else we should know?\n\n\n\nShellix %@, iOS %@, %@\n",
                              version(), UIDevice.currentDevice.systemVersion, DebugReportDeviceModel()] isHTML:NO];
        [mail addAttachmentData:contents mimeType:@"text/plain" fileName:name];
        [presenter presentViewController:mail animated:YES completion:nil];
        return;
    }
    // No Mail account: share the file, so it can go out with another app
    NSURL *dir = [NSFileManager.defaultManager.temporaryDirectory URLByAppendingPathComponent:NSUUID.UUID.UUIDString isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:dir withIntermediateDirectories:YES attributes:nil error:nil];
    NSURL *copy = [dir URLByAppendingPathComponent:name];
    if (![contents writeToURL:copy atomically:YES])
        return;
    UIActivityViewController *sheet = [[UIActivityViewController alloc] initWithActivityItems:@[copy] applicationActivities:nil];
    sheet.completionWithItemsHandler = ^(UIActivityType type, BOOL completed, NSArray *items, NSError *error) {
        [NSFileManager.defaultManager removeItemAtURL:dir error:nil];
    };
    sheet.popoverPresentationController.sourceView = sourceView;
    sheet.popoverPresentationController.sourceRect = sourceView.bounds;
    [presenter presentViewController:sheet animated:YES completion:nil];
}
