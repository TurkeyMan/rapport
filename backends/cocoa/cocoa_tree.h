#include "../common/lazy_tree.h"

// NSOutlineView identifies a row by its object, Rapport by its stable id.
// Preserve selection and expansion by id when replacing a subtree.
@interface RAPNode : NSObject
{
@public
    tree_item item;
    NSArray<RAPNode*>* children;
    __weak RAPNode* parent;
}
@end
@implementation RAPNode
@end

@interface RAPTreeCell : RAPItemCell
@property BOOL separatorBefore;
@end
@implementation RAPTreeCell
- (void)drawRect:(NSRect)dirty
{
    [super drawRect:dirty];
    if (_separatorBefore)
    {
        [NSColor.separatorColor setFill];
        NSRectFill(
            NSMakeRect(0, self.isFlipped ? 0 : NSHeight(self.bounds) - 1, NSWidth(self.bounds), 1));
    }
}
@end

@interface RAPOutline : NSOutlineView <NSOutlineViewDelegate, NSOutlineViewDataSource>
{
@public
    NSArray<RAPNode*>* roots;
    std::unordered_map<std::string, RAPNode*> nodes;
    lazy_tree::tracker lazy;
    bool updating;
    std::function<void()> changed;
    std::function<void(const std::string&)> activated, toggled;
    std::function<menu(std::optional<std::string>)> context;
}
@end
@implementation RAPOutline
- (NSInteger)outlineView:(NSOutlineView*)view numberOfChildrenOfItem:(RAPNode*)node
{
    return node ? node->children.count : roots.count;
}
- (id)outlineView:(NSOutlineView*)view child:(NSInteger)index ofItem:(RAPNode*)node
{
    return node ? node->children[index] : roots[index];
}
- (BOOL)outlineView:(NSOutlineView*)view isItemExpandable:(RAPNode*)node
{
    return node && node->children.count > 0;
}
- (BOOL)outlineView:(NSOutlineView*)view shouldSelectItem:(RAPNode*)node
{
    return !node->item.id.empty();
}
- (NSView*)outlineView:(NSOutlineView*)view
    viewForTableColumn:(NSTableColumn*)column
                  item:(RAPNode*)node
{
    auto* cell = (RAPTreeCell*)[self makeViewWithIdentifier:@"tree" owner:nil] ?: [RAPTreeCell new];
    cell.identifier = @"tree";
    auto& item = node->item;
    cell.separatorBefore = item.separator_before && [self childIndexForItem:node] > 0;
    cell.needsDisplay = YES;
    [cell configure:str(item.label) image:symbol(item.icon) check:item.check target:self];
    return cell;
}
- (void)outlineViewSelectionDidChange:(NSNotification*)note
{
    if (auto f = changed; !updating && f) f();
}
- (void)outlineViewItemDidExpand:(NSNotification*)note
{
    RAPNode* node = note.userInfo[@"NSObject"];
    node->item.expanded = true;
    lazy.opened(node->item.id);
}
- (void)outlineViewItemDidCollapse:(NSNotification*)note
{
    RAPNode* node = note.userInfo[@"NSObject"];
    if (!updating) node->item.expanded = false;
}
- (void)toggle:(NSButton*)button
{
    RAPNode* node = [self itemAtRow:[self rowForView:button]];
    if (auto f = toggled; node && node->item.check && f) f(std::string(node->item.id));
}
- (void)activate:(id)sender
{
    RAPNode* node = [self itemAtRow:self.clickedRow];
    if (auto f = activated; node && !node->item.id.empty() && f) f(std::string(node->item.id));
}
- (void)keyDown:(NSEvent*)event
{
    RAPNode* node = [self itemAtRow:self.selectedRow];
    if (node)
    {
        auto key = key_pressed(event).key;
        if (key == rap::key::space && node->item.check && toggled)
        {
            auto f = toggled;
            f(std::string(node->item.id));
            return;
        }
        if (key == rap::key::enter && activated)
        {
            auto f = activated;
            f(std::string(node->item.id));
            return;
        }
    }
    [super keyDown:event];
}
- (NSMenu*)menuForEvent:(NSEvent*)event
{
    auto f = context;
    if (!f) return nil;
    NSInteger row = [self rowAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
    RAPNode* node = [self itemAtRow:row];
    if (node && node->item.id.empty()) return nil;
    if (node) [self selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
    return make_menu(f(node ? std::optional(node->item.id) : std::nullopt));
}
@end

namespace rap::cocoa
{
class cocoa_tree final : public control<tree, NSScrollView>
{
public:
    cocoa_tree(NSScrollView* scroll, const spec::tree& s, float height)
        : control(scroll)
    {
        auto* column = [[NSTableColumn alloc] initWithIdentifier:@"tree"];
        [outline addTableColumn:column];
        outline.outlineTableColumn = column;
        outline.headerView = nil;
        outline.style = NSTableViewStyleSourceList;
        outline.rowHeight = std::max(20.f, s.row_height.value_or(height));
        outline.dataSource = outline;
        outline.delegate = outline;
        outline.target = outline;
        outline.doubleAction = @selector(activate:);
        scroll.hasVerticalScroller = YES;
        if (s.frame) scroll.borderType = NSBezelBorder;
        scroll.documentView = outline;
        set_items(s.items);
    }
    ~cocoa_tree()
    {
        outline.delegate = nil;
        outline.dataSource = nil;
    }
    void focus() override { [outline.window makeFirstResponder:outline]; }
    void set_items(std::vector<tree_item> items) override { replace(nil, std::move(items)); }
    std::optional<std::string> selected() const override
    {
        RAPNode* node = [outline itemAtRow:outline.selectedRow];
        if (!node) return {};
        return node->item.id;
    }
    void select(const std::string& id) override
    {
        lazy_tree::tracker::batch batch(outline->lazy);
        outline->updating = true;
        auto* node = find(id);
        if (node)
        {
            open_parents(node);
            [outline.window.contentView layoutSubtreeIfNeeded];
            NSInteger row = [outline rowForItem:node];
            if (row >= 0)
            {
                [outline selectRowIndexes:[NSIndexSet indexSetWithIndex:row]
                     byExtendingSelection:NO];
                [outline scrollRowToVisible:row];
            }
        }
        else
            [outline deselectAll:nil];
        outline->updating = false;
    }
    void set_expanded(const std::string& id, bool on) override
    {
        if (auto* node = find(id))
        {
            lazy_tree::tracker::batch batch(outline->lazy);
            if (on)
                [outline expandItem:node];
            else
                [outline collapseItem:node];
        }
    }
    void set_check(const std::string& id, check_state value) override
    {
        if (auto* node = find(id); node && node->item.check)
        {
            node->item.check = value;
            [outline reloadItem:node];
        }
    }
    void set_children(const std::string& id, std::vector<tree_item> items) override
    {
        if (auto* node = find(id)) replace(node, std::move(items));
    }
    void update_item(const std::string& id, const std::string& label, const icon& image,
                     bool has_children) override
    {
        auto* node = find(id);
        if (!node) return;
        node->item.label = label;
        node->item.icon = image;
        if (!has_children && outline->lazy.unloaded(id))
            replace(node, {});
        else if (has_children && !node->children.count)
        {
            outline->lazy.mark(id);
            node->children = @[ [RAPNode new] ];
            [outline reloadItem:node reloadChildren:YES];
        }
        else
            [outline reloadItem:node];
    }
    void set_separator_before(const std::string& id, bool on) override
    {
        if (auto* node = find(id))
        {
            node->item.separator_before = on;
            [outline reloadItem:node];
        }
    }
    void on_selection_changed(std::function<void()> f) override { outline->changed = std::move(f); }
    void on_activate(std::function<void(const std::string&)> f) override
    {
        outline->activated = std::move(f);
    }
    void on_toggled(std::function<void(const std::string&)> f) override
    {
        outline->toggled = std::move(f);
    }
    void on_context_menu(std::function<menu(std::optional<std::string>)> f) override
    {
        outline->context = std::move(f);
    }
    void on_expanding(std::function<void(const std::string&)> f) override
    {
        outline->lazy.on_request(std::move(f));
    }

private:
    RAPNode* find(const std::string& id) const
    {
        auto i = outline->nodes.find(id);
        return i == outline->nodes.end() ? nil : i->second;
    }
    void open_parents(RAPNode* node)
    {
        if (auto* parent = node->parent)
        {
            open_parents(parent);
            [outline expandItem:parent];
        }
    }
    using expansion = std::unordered_map<std::string, bool>;
    void forget(NSArray<RAPNode*>* items, expansion& open)
    {
        for (RAPNode* node in items)
        {
            open[node->item.id] = node->item.expanded;
            forget(node->children, open);
            outline->lazy.forget(node->item.id);
            outline->nodes.erase(node->item.id);
        }
    }
    NSArray<RAPNode*>* build(RAPNode* parent, std::vector<tree_item> items, const expansion& open)
    {
        auto* result = [NSMutableArray<RAPNode*> new];
        for (auto& item : items)
        {
            auto* node = [RAPNode new];
            if (auto i = open.find(item.id); i != open.end()) item.expanded = i->second;
            outline->nodes[item.id] = node;
            node->parent = parent;
            auto children = std::move(item.children);
            node->item = std::move(item);
            if (node->item.has_children && children.empty())
            {
                outline->lazy.mark(node->item.id);
                node->children = @[ [RAPNode new] ];
            }
            else
                node->children = build(node, std::move(children), open);
            [result addObject:node];
        }
        return result;
    }
    void replace(RAPNode* parent, std::vector<tree_item> items)
    {
        lazy_tree::tracker::batch batch(outline->lazy);
        auto keep = selected();
        outline->updating = true;
        auto* old = parent ? parent->children : outline->roots;
        if (parent) outline->lazy.forget(parent->item.id);
        expansion open;
        forget(old, open);
        auto* next = build(parent, std::move(items), open);
        if (parent)
        {
            parent->children = next;
            if (!next.count)
            {
                parent->item.expanded = false;
                [outline collapseItem:parent];
            }
        }
        else
            outline->roots = next;
        [outline reloadData];
        for (NSInteger i = 0; i < outline.numberOfRows; ++i)
        {
            RAPNode* node = [outline itemAtRow:i];
            if (node->item.expanded) [outline expandItem:node];
        }
        outline->updating = false;
        select(keep.value_or(""));
    }
    RAPOutline* outline = [RAPOutline new];
};
}  // namespace rap::cocoa
