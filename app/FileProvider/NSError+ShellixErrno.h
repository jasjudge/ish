//
//  NSError+ShellixErrno.h
//  Shellix
//
//  Created by Theodore Dubois on 12/15/18.
//

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@interface NSError (ShellixErrno)

+ (NSError *)errorWithShellixErrno:(long)err itemIdentifier:(NSFileProviderItemIdentifier)identifier;

@end

extern NSString *const ShellixErrnoDomain;

NS_ASSUME_NONNULL_END
