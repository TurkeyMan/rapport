#pragma once
#import <Foundation/Foundation.h>

// Only values from the shell provider cross the extension's sandbox boundary.
// The provider keeps the selection and resolves the action, never accepting
// an executable or command line over XPC.
@protocol RAPShell
- (void)configuration:(void (^)(NSArray<NSString*>* directories,
                                NSDictionary<NSString*, NSString*>* badges))reply;
- (void)menuForPaths:(NSArray<NSString*>*)paths
          background:(BOOL)background
            extended:(BOOL)extended
               reply:(void (^)(NSArray<NSDictionary*>*, NSUUID*))reply;
- (void)invoke:(NSString*)item inMenu:(NSUUID*)menu;
- (void)badgeForPath:(NSString*)path reply:(void (^)(NSString*))reply;
@end

@protocol RAPBadges
- (void)badgesChanged:(NSArray<NSString*>*)paths;
@end

static NSXPCInterface* shellInterface()
{
    NSXPCInterface* api = [NSXPCInterface interfaceWithProtocol:@protocol(RAPShell)];
    [api setClasses:[NSSet setWithObjects:NSArray.class, NSDictionary.class, NSString.class,
                                          NSNumber.class, nil]
          forSelector:@selector(menuForPaths:background:extended:reply:)
        argumentIndex:0
              ofReply:YES];
    [api setClasses:[NSSet setWithObjects:NSDictionary.class, NSString.class, nil]
          forSelector:@selector(configuration:)
        argumentIndex:1
              ofReply:YES];
    return api;
}
