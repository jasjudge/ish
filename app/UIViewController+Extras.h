//
//  UIViewController+Extras.h
//  Shellix
//
//  Created by Theodore Dubois on 9/23/18.
//

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@interface UIViewController (Extras)

- (void)presentError:(NSError *)error title:(NSString *)title;

// For changes that need the app to start again. Apps shouldn't close themselves while they're on
// the screen, so this happens when it goes to the background.
- (void)askToReopenWithMessage:(NSString *)message cancelTitle:(NSString *)cancelTitle cancelHandler:(void (^)(void))cancelHandler;

@end

NS_ASSUME_NONNULL_END
