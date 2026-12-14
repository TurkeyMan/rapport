// The provider runs in a private XPC service embedded in the Finder extension.
#import <Foundation/Foundation.h>
#include <rapport/shell.h>

std::filesystem::path rap::shell::host_executable()
{
    @autoreleasepool
    {
        NSURL* url = NSBundle.mainBundle.bundleURL;
        while (url.path.length > 1)
        {
            if ([url.pathExtension isEqualToString:@"app"])
            {
                NSURL* exe = [NSBundle bundleWithURL:url].executableURL;
                if (exe) return exe.fileSystemRepresentation;
                break;
            }
            url = url.URLByDeletingLastPathComponent;
        }
        return {};
    }
}
