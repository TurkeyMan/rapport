// Private XPC service of the sandboxed Finder extension. Keep file
// access, settings and process launch in the application's shell provider.
#include "service.h"
#import <Security/Security.h>
#include <rapport/shell.h>

namespace
{
using namespace rap::shell;

NSArray* nativeItems(const std::vector<menu_item>& items, NSMutableSet* actions)
{
    NSMutableArray* result = [NSMutableArray array];
    for (const auto& item : items)
    {
        if (item.is_separator())
        {
            [result addObject:@{}];
            continue;
        }
        // Windows mnemonics: & marks an accelerator, && a literal ampersand.
        std::string label;
        for (size_t i = 0; i < item.label.size(); ++i)
        {
            if (item.label[i] == '&' && ++i == item.label.size()) break;
            label += item.label[i];
        }
        NSString* key = @(item.id.c_str());
        if (item.enabled && !item.id.empty() && item.submenu.empty()) [actions addObject:key];
        [result addObject:@{
            @"id" : key,
            @"title" : @(label.c_str()) ?: @"",
            @"enabled" : @(item.enabled),
            @"icon" : @(item.icon.c_str()),
            @"children" : nativeItems(item.submenu, actions)
        }];
    }
    return result;
}

// Accept only the signed executable containing this private service. For a
// locally signed build the designated requirement pins the executable hash.
NSString* hostRequirement()
{
    NSURL* host = NSBundle.mainBundle.bundleURL;
    for (int i = 0; i < 3; ++i) host = host.URLByDeletingLastPathComponent;
    SecStaticCodeRef code = nullptr;
    SecRequirementRef req = nullptr;
    CFStringRef text = nullptr;
    if (SecStaticCodeCreateWithPath((__bridge CFURLRef)host, kSecCSDefaultFlags, &code) !=
        errSecSuccess)
        return nil;
    if (SecCodeCopyDesignatedRequirement(code, kSecCSDefaultFlags, &req) == errSecSuccess)
    {
        SecRequirementCopyString(req, kSecCSDefaultFlags, &text);
        CFRelease(req);
    }
    CFRelease(code);
    return CFBridgingRelease(text);
}

// Finder and Open/Save panels can each start a helper. Only start the
// provider's change watcher when a client actually requests a badge.
NSHashTable<NSXPCConnection*>* watchBadges(provider& shell)
{
    NSHashTable<NSXPCConnection*>* clients = [NSHashTable weakObjectsHashTable];
    shell.watch_badges(
        [clients](const auto& paths)
        {
            @autoreleasepool
            {
                NSMutableArray* changed = [NSMutableArray array];
                for (const auto& p : paths)
                    if (NSString* path = @(p.c_str())) [changed addObject:path];
                @synchronized(clients)
                {
                    for (NSXPCConnection* client in clients)
                        [[client remoteObjectProxy] badgesChanged:changed];
                }
            }
        });
    return clients;
}
}  // namespace

// One session per connection. An action belongs to the exact selection used
// when building the menu, even if Finder's selection has changed since.
@interface ShellSession : NSObject <RAPShell>
@end

@implementation ShellSession
{
    std::unique_ptr<provider> _provider;
    selection _selection;
    NSUUID* _menu;
    NSMutableSet* _actions;
}

- (void)configuration:(void (^)(NSArray<NSString*>*, NSDictionary<NSString*, NSString*>*))reply
{
    auto provider = make_provider();
    NSMutableArray* roots = [NSMutableArray array];
    for (const auto& path : provider->monitored_directories())
        if (path.is_absolute() && path != path.root_path())
            if (NSString* name = @(path.c_str())) [roots addObject:name];
    NSMutableDictionary* badges = [NSMutableDictionary dictionary];
    for (const auto& kind : provider->badge_kinds())
        badges[@(kind.id.c_str())] = @(kind.icon.c_str());
    reply(roots, badges);
}

- (void)menuForPaths:(NSArray<NSString*>*)paths
          background:(BOOL)background
            extended:(BOOL)extended
               reply:(void (^)(NSArray<NSDictionary*>*, NSUUID*))reply
{
    _menu = [NSUUID UUID];
    _actions = [NSMutableSet set];
    _selection = {};
    _selection.extended = extended;
    _selection.background = background;
    for (NSString* path in paths)
    {
        if (!path.isAbsolutePath) return reply(@[], _menu);
        if (background)
            _selection.folder = path.fileSystemRepresentation;
        else
            _selection.paths.emplace_back(path.fileSystemRepresentation);
    }
    if (!paths.count) return reply(@[], _menu);
    if (!background) _selection.folder = _selection.paths.front().parent_path();
    _provider = make_provider();
    reply(nativeItems(_provider->menu(_selection), _actions), _menu);
}

- (void)invoke:(NSString*)item inMenu:(NSUUID*)menu
{
    if (![_menu isEqual:menu] || ![_actions containsObject:item]) return;
    _menu = nil;
    _provider->invoke(item.UTF8String, _selection);
}

- (void)badgeForPath:(NSString*)path reply:(void (^)(NSString*))reply
{
    if (!path.isAbsolutePath || [path containsString:@"\n"]) return reply(@"");
    static auto badges = make_provider();
    static auto clients = watchBadges(*badges);
    @synchronized(clients)
    {
        [clients addObject:NSXPCConnection.currentConnection];
    }
    reply(@(badges->badge(path.fileSystemRepresentation).c_str()));
}
@end

@interface ShellListener : NSObject <NSXPCListenerDelegate>
@end

@implementation ShellListener
- (BOOL)listener:(NSXPCListener*)listener shouldAcceptNewConnection:(NSXPCConnection*)client
{
    NSString* requirement = hostRequirement();
    if (!requirement) return NO;
    [client setCodeSigningRequirement:requirement];
    client.exportedInterface = shellInterface();
    client.exportedObject = [ShellSession new];
    client.remoteObjectInterface = [NSXPCInterface interfaceWithProtocol:@protocol(RAPBadges)];
    [client resume];
    return YES;
}
@end

int main()
{
    @autoreleasepool
    {
        NSXPCListener* listener = NSXPCListener.serviceListener;
        __attribute__((objc_precise_lifetime)) ShellListener* delegate = [ShellListener new];
        listener.delegate = delegate;
        [listener resume];
    }
    return 0;
}
