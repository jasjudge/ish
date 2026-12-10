//
//  iOSFS.h
//  Shellix
//
//  Created by Noah Peeters on 26.10.19.
//

extern const struct fs_ops iosfs;
extern const struct fs_ops iosfs_unsafe;

void iosfs_init(void);
void iosfs_clear_all_bookmarks(void); // for recovery
#ifdef __OBJC__
#import <Foundation/Foundation.h>
extern NSString *const kMountBookmarks; // user defaults key
#endif
