//
//  UIViewController+Extras.m
//  Shellix
//
//  Created by Theodore Dubois on 9/23/18.
//

#import "UIViewController+Extras.h"

@implementation UIViewController (Extras)

- (void)presentError:(NSError *)error title:(NSString *)title {
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:title message:error.localizedDescription preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)askToReopenWithMessage:(NSString *)message cancelTitle:(NSString *)cancelTitle cancelHandler:(void (^)(void))cancelHandler {
    id observer = [NSNotificationCenter.defaultCenter addObserverForName:UIApplicationDidEnterBackgroundNotification object:nil queue:nil usingBlock:^(NSNotification *notification) {
        [NSUserDefaults.standardUserDefaults synchronize];
        exit(0);
    }];
    UIAlertController *alert = [UIAlertController alertControllerWithTitle:@"Open Shellix again to finish"
                                                                   message:message
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:cancelTitle style:UIAlertActionStyleCancel handler:^(UIAlertAction *action) {
        [NSNotificationCenter.defaultCenter removeObserver:observer];
        cancelHandler();
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

@end
