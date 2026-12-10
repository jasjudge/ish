//
//  UpgradeRootViewController.h
//  Shellix
//
//  Created by Theodore Dubois on 11/27/21.
//

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

// Runs apk in a terminal
@interface UpgradeRootViewController : UIViewController

// If this is set, install these packages instead of upgrading
@property (nonatomic, nullable) NSArray<NSString *> *packages;

@end

NS_ASSUME_NONNULL_END
