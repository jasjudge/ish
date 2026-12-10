//
//  AppDelegate.h
//  Shellix
//
//  Created by Theodore Dubois on 10/17/17.
//

#import <UIKit/UIKit.h>

@interface AppDelegate : UIResponder <UIApplicationDelegate>

@property (strong, nonatomic) UIWindow *window;

+ (int)bootError;

@end

extern NSString *const ProcessExitedNotification;

