// AppKit has one menu bar. Install the key window's menus alongside the
// standard responder-chain actions and rebuild their contents on demand.
@interface RAPBarMenu : NSMenu <NSMenuDelegate>
{
@public
    std::function<menu()> build;
    NSInteger start, count;
}
@end
@implementation RAPBarMenu
- (void)menuNeedsUpdate:(NSMenu*)sender
{
    if (!build) return;
    while (count > 0)
    {
        [self removeItemAtIndex:start];
        --count;
    }
    auto* items = make_menu(build(), true);
    for (NSMenuItem* item in items.itemArray)
    {
        [items removeItem:item];
        [self insertItem:item atIndex:start + count++];
    }
}
@end

namespace rap::cocoa
{
static __weak RAPWindow* menu_owner;

static void install_menu(RAPWindow* window = nil)
{
    menu_owner = window;
    auto* bar = [NSMenu new];
    auto add = [&](NSString* name)
    {
        auto* item = [bar addItemWithTitle:name action:nil keyEquivalent:@""];
        auto* submenu = [[RAPBarMenu alloc] initWithTitle:name];
        item.submenu = submenu;
        return submenu;
    };
    NSString* name = NSBundle.mainBundle.infoDictionary[@"CFBundleName"]
                         ?: NSProcessInfo.processInfo.processName;
    auto* app = add(name);
    [app addItemWithTitle:[@"About " stringByAppendingString:name]
                   action:@selector(orderFrontStandardAboutPanel:)
            keyEquivalent:@""];
    [app addItem:NSMenuItem.separatorItem];
    auto* services = [app addItemWithTitle:@"Services" action:nil keyEquivalent:@""];
    services.submenu = [[NSMenu alloc] initWithTitle:@"Services"];
    NSApp.servicesMenu = services.submenu;
    [app addItem:NSMenuItem.separatorItem];
    [app addItemWithTitle:[@"Hide " stringByAppendingString:name]
                   action:@selector(hide:)
            keyEquivalent:@"h"];
    [app addItemWithTitle:@"Hide Others"
                   action:@selector(hideOtherApplications:)
            keyEquivalent:@"h"]
        .keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
    [app addItemWithTitle:@"Show All" action:@selector(unhideAllApplications:) keyEquivalent:@""];
    [app addItem:NSMenuItem.separatorItem];
    [app addItemWithTitle:[@"Quit " stringByAppendingString:name]
                   action:@selector(terminate:)
            keyEquivalent:@"q"];

    auto* file = add(@"File");
    auto* edit = add(@"Edit");
    [edit addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
    [edit addItemWithTitle:@"Redo" action:@selector(redo:) keyEquivalent:@"Z"];
    [edit addItem:NSMenuItem.separatorItem];
    [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    if (window && window->menusVisible)
        for (auto& spec : window->menus)
        {
            NSString* label = title(spec.title);
            auto* target =
                spec.title.empty() ? app : (RAPBarMenu*)[bar itemWithTitle:label].submenu;
            if (!target) target = add(label);
            if (target == edit) [edit addItem:NSMenuItem.separatorItem];
            target->start = target == app ? 2 : target.numberOfItems;
            target->build = spec.menu;
            target.delegate = target;
            [target menuNeedsUpdate:target];
            if (target == app) [app insertItem:NSMenuItem.separatorItem atIndex:2 + target->count];
        }
    bool tabs = window && window->documentKey && !window->documentStrip.hidden;
    if (tabs)
    {
        [file addItemWithTitle:@"New Tab" action:@selector(newDocumentTab:) keyEquivalent:@"t"];
        [file addItemWithTitle:@"Close Tab" action:@selector(closeDocumentTab:) keyEquivalent:@"w"];
    }
    bool hasClose = false;
    for (NSMenuItem* item in file.itemArray) hasClose |= [item.keyEquivalent isEqual:@"w"];
    if (!hasClose)
        [file addItemWithTitle:@"Close Window" action:@selector(performClose:) keyEquivalent:@"w"];
    else if (tabs)
        [file addItemWithTitle:@"Close Window" action:@selector(performClose:) keyEquivalent:@"W"];
    auto* windows = add(@"Window");
    [windows addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [windows addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    [windows addItemWithTitle:@"Enter Full Screen"
                       action:@selector(toggleFullScreen:)
                keyEquivalent:@"f"]
        .keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagControl;
    if (tabs)
    {
        [windows addItem:NSMenuItem.separatorItem];
        [windows addItemWithTitle:@"Show Previous Tab"
                           action:@selector(previousDocumentTab:)
                    keyEquivalent:@"{"];
        [windows addItemWithTitle:@"Show Next Tab"
                           action:@selector(nextDocumentTab:)
                    keyEquivalent:@"}"];
    }
    [windows addItem:NSMenuItem.separatorItem];
    [windows addItemWithTitle:@"Bring All to Front"
                       action:@selector(arrangeInFront:)
                keyEquivalent:@""];
    auto* help = [bar itemWithTitle:@"Help"];
    if (help)
    {
        [bar removeItem:help];
        [bar addItem:help];
    }
    NSApp.mainMenu = bar;
    NSApp.windowsMenu = windows;
    NSApp.helpMenu = help.submenu;
}
}  // namespace rap::cocoa
