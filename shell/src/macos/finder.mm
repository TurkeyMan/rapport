// The containing app opens System Settings and tells its extension when
// to ask the provider for a fresh list of directories.
#import <FinderSync/FinderSync.h>
#include <notify.h>
#include <rapport/shell.h>

namespace rap::shell
{
void show_finder_settings()
{
    [FIFinderSyncController showExtensionManagementInterface];
}

void monitored_directories_changed()
{
    @autoreleasepool
    {
        NSString* name = [NSBundle.mainBundle.bundleIdentifier
            stringByAppendingString:@".Finder.directoriesChanged"];
        if (name) notify_post(name.UTF8String);
    }
}
}  // namespace rap::shell
