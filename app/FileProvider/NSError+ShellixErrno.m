//
//  NSError+ShellixErrno.m
//  Shellix
//
//  Created by Theodore Dubois on 12/15/18.
//

#import <FileProvider/FileProvider.h>
#import "NSError+ShellixErrno.h"
#include "kernel/errno.h"

@implementation NSError (ShellixErrno)

+ (NSError *)errorWithShellixErrno:(long)err itemIdentifier:(nonnull NSFileProviderItemIdentifier)identifier {
    switch (err) {
        case _ENOENT:
            return [NSError fileProviderErrorForNonExistentItemWithIdentifier:identifier];
    }
    return [NSError errorWithDomain:ShellixErrnoDomain
                               code:err
                           userInfo:@{NSLocalizedDescriptionKey: [NSString stringWithFormat:@"error code %ld", err]}];
}

@end

NSString *const ShellixErrnoDomain = @"ShellixErrnoDomain";
