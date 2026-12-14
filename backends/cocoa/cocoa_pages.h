#include "../common/document_tabs.h"
#include "../common/stack_pages.h"

// A segmented control normally tracks until mouse-up itself. Track the tab
// instead so a release can also land on a different window's strip.
@interface RAPDocumentStrip : NSSegmentedControl
{
@public
    doc_tabs::state* tabs;
    rap::window* owner;
    std::function<void()> refresh;
}
@end

@implementation RAPDocumentStrip
- (int)indexAt:(NSPoint)point
{
    if (!self.segmentCount || !NSPointInRect(point, self.bounds)) return -1;
    return int(point.x * self.segmentCount / NSWidth(self.bounds));
}
- (NSMenu*)menuForEvent:(NSEvent*)event
{
    int i = [self indexAt:[self convertPoint:event.locationInWindow fromView:nil]];
    return tabs ? make_menu(tabs->context_menu(i)) : nil;
}
- (void)mouseDown:(NSEvent*)event
{
    NSPoint start = [self convertPoint:event.locationInWindow fromView:nil];
    int from = [self indexAt:start];
    if (!tabs || from < 0 || from >= tabs->count()) return;
    std::string id = tabs->tabs[from].id;
    bool dragging = false;
    while (tabs)
    {
        NSEvent* next =
            [self.window nextEventMatchingMask:NSEventMaskLeftMouseDragged |
                                               NSEventMaskLeftMouseUp | NSEventMaskKeyDown];
        if (!next || !tabs || next.type == NSEventTypeKeyDown)
        {
            if (dragging) [NSCursor.arrowCursor set];
            if (tabs) self.selectedSegment = tabs->current;
            return;
        }
        NSPoint point = [self convertPoint:next.locationInWindow fromView:nil];
        if ((from = tabs->index_of(id)) < 0) return;
        if (hypot(point.x - start.x, point.y - start.y) >= 4) dragging = true;
        int to = [self indexAt:point];
        if (next.type != NSEventTypeLeftMouseUp)
        {
            if (dragging)
            {
                [NSCursor.closedHandCursor set];
                self.selectedSegment = to >= 0 ? to : tabs->current;
            }
            continue;
        }
        self.selectedSegment = tabs->current;
        if (!dragging)
        {
            if (to == from)
            {
                self.selectedSegment = from;
                tabs->picked(from);
            }
            return;
        }
        [NSCursor.arrowCursor set];
        NSPoint screen = [self.window convertPointToScreen:next.locationInWindow];
        NSInteger number = [NSWindow windowNumberAtPoint:screen belowWindowWithWindowNumber:0];
        auto* target = [NSApp windowWithWindowNumber:number];
        if (target && target != self.window)
        {
            NSPoint p = [target convertPointFromScreen:screen];
            NSView* hit = [target.contentView hitTest:p];
            while (hit && ![hit isKindOfClass:RAPDocumentStrip.class]) hit = hit.superview;
            if (auto* other = (RAPDocumentStrip*)hit;
                other && other->tabs && tabs->same_group(*other->tabs))
            {
                NSPoint at = [other convertPoint:p fromView:nil];
                int index = int(at.x * other.segmentCount / NSWidth(other.bounds) + 0.5);
                other->tabs->received(tabs->transfer_of(from, index, owner));
                return;
            }
        }
        auto frame = self.window.frame;
        NSRect row = [self.window convertRectToScreen:[self convertRect:self.bounds toView:nil]];
        if (tabs->on_detach &&
            doc_tabs::past_tear(screen.x, screen.y, NSMinY(row), NSMaxY(row), NSMinX(frame),
                                NSMaxX(frame), doc_tabs::tear_distance))
        {
            point_f where{float(screen.x),
                          float(NSMaxY(NSScreen.screens.firstObject.frame) - screen.y)};
            if (auto* made = tabs->detach_asked(from, where)) made->show();
            return;
        }
        if (to < 0)
            to = std::clamp(int(point.x * self.segmentCount / NSWidth(self.bounds)), 0,
                            tabs->count() - 1);
        if (tabs->move(from, to))
        {
            refresh();
            tabs->reordered(to);
        }
        return;
    }
}
@end

namespace rap::cocoa
{
using widget_list = std::vector<std::unique_ptr<widget>>;
struct page
{
    NSView* root = nil;
    widget_list widgets;
    __weak NSView* focus = nil;
};
using build_page = std::function<page(const node&)>;

// Only the selected page participates in Auto Layout. A detached page keeps
// its native view hierarchy, selection and scroll position.
class cocoa_stack final : public control<rap::stack>
{
public:
    cocoa_stack(NSView* v, build_page build)
        : control(v)
        , build_(std::move(build))
    {
    }
    void add(const std::string& id, node n) override
    {
        if (pages.contains(id)) return;
        pages.add(id, build_(n));
        if (pages.size() == 1) attach(false);
    }
    void remove(const std::string& id) override
    {
        int i = pages.index_of(id);
        if (i < 0) return;
        bool current = pages.shown() == i;
        bool focused = current && has_focus();
        auto removed = pages.take(i);
        [removed.page.root removeFromSuperview];
        dead.bury(std::move(removed.page),
                  [](auto f)
                  {
                      dispatch_async(dispatch_get_main_queue(), ^{
                        f();
                      });
                  });
        if (current) attach(focused);
    }
    void show(const std::string& id) override
    {
        int i = pages.index_of(id);
        if (i < 0 || pages.shown() == i) return;
        auto& old = pages.shown_entry()->page;
        bool focused = has_focus();
        if (focused) old.focus = (NSView*)view.window.firstResponder;
        [old.root removeFromSuperview];
        pages.set_shown(i);
        attach(focused);
    }
    std::string shown() const override { return pages.shown_id(); }
    std::vector<std::string> ids() const override { return pages.ids(); }

private:
    void attach(bool focus)
    {
        auto* item = pages.shown_entry();
        if (!item) return;
        pin(item->page.root, view, 0);
        if (focus)
            [view.window makeFirstResponder:item->page.focus ?: item->page.root.nextValidKeyView];
    }
    stack_pages::pages<page> pages;
    stack_pages::graveyard<page> dead;
    build_page build_;
};

class cocoa_tabs final : public control<tabs, NSStackView>
{
public:
    cocoa_tabs(NSStackView* v, const spec::tabs& s, build_page build)
        : control(v)
        , titles(s.titles)
        , icons(s.icons)
        , visible(s.visible)
        , hide(s.hide_single_tab)
        , lazy(s.lazy)
        , build_(std::move(build))
    {
        int count = int(s.pages.size());
        visible.resize(count, true);
        icons.resize(count);
        lazy.resize(count);
        pages.resize(count);
        for (int i = 0; i < count; ++i)
            if (!lazy[i]) pages[i] = build_(s.pages[i]);
        if (s.sidebar)
        {
            v.alignment = NSLayoutAttributeCenterX;
            v.spacing = 18;
        }
        [v addArrangedSubview:strip];
        [v addArrangedSubview:host];
        [host.widthAnchor constraintEqualToAnchor:v.widthAnchor].active = YES;
        [strip setContentHuggingPriority:NSLayoutPriorityRequired
                          forOrientation:NSLayoutConstraintOrientationVertical];
        [strip setContentCompressionResistancePriority:200
                                        forOrientation:NSLayoutConstraintOrientationHorizontal];
        connect(strip,
                [this]
                {
                    int selected = int(strip.selectedSegment);
                    if (selected < 0 || selected >= int(indices.size())) return;
                    int prev = index;
                    set_current(indices[selected]);
                    if (auto f = changed; f && index != prev && index >= 0) f(index);
                });
        index = first_visible_page(visible, count);
        refresh();
    }
    int current() const override { return index; }
    void set_current(int i) override
    {
        if (!page_visible(i) || index == i) return;
        index = i;
        refresh();
    }
    void on_changed(std::function<void(int)> f) override { changed = std::move(f); }
    void set_page_visible(int i, bool show) override
    {
        if (i < 0 || i >= int(visible.size()) || visible[i] == show) return;
        visible[i] = show;
        if (index == i || index < 0)
            index = nearest_visible_page(visible, int(visible.size()), index);
        refresh();
    }
    bool page_visible(int i) const override
    {
        return i >= 0 && i < int(visible.size()) && visible[i];
    }
    void set_page_icon(int i, const icon& value) override
    {
        if (i >= 0 && i < int(icons.size()))
        {
            icons[i] = value;
            refresh();
        }
    }
    void set_page_title(int i, const std::string& t) override
    {
        if (i >= 0 && i < int(titles.size()))
        {
            titles[i] = t;
            refresh();
        }
    }
    void set_hide_single_tab(bool on) override
    {
        hide = on;
        refresh();
    }
    bool hide_single_tab() const override { return hide; }

private:
    void refresh()
    {
        indices.clear();
        for (int i = 0; i < int(visible.size()); ++i)
            if (visible[i]) indices.push_back(i);
        strip.segmentCount = indices.size();
        strip.hidden = !tabs_strip_shown(visible, int(visible.size()), hide);
        for (size_t j = 0; j < indices.size(); ++j)
        {
            int i = indices[j];
            [strip setLabel:title(titles[i]) forSegment:j];
            [strip setImage:symbol(icons[i]) forSegment:j];
            if (i == index) strip.selectedSegment = j;
        }
        if (index >= 0 && lazy[index])
        {
            int i = index;
            auto f = std::exchange(lazy[i], {});
            pages[i] = build_(f());
        }
        // Only the selected page takes part in layout. A tab appearing
        // in the background must not move an enclosing divider.
        NSView* next = index < 0 ? nil : pages[index].root;
        if (host.subviews.firstObject == next) return;
        [host.subviews.firstObject removeFromSuperview];
        // Fill the host before honouring a nested splitter's preferred
        // sizes (250). A page with only a label can leave space below it.
        if (next) pin(next, host, 0, true, 300);
    }
    NSSegmentedControl* strip = [NSSegmentedControl new];
    NSView* host = [NSView new];
    std::vector<std::string> titles;
    std::vector<icon> icons;
    std::vector<bool> visible;
    bool hide;
    std::vector<std::function<node()>> lazy;
    build_page build_;
    std::vector<page> pages;
    std::vector<int> indices;
    int index = -1;
    std::function<void(int)> changed;
};

class cocoa_documents final : public control<document_tabs, NSStackView>
{
public:
    cocoa_documents(NSStackView* v, const spec::document_tabs& s, rap::window* owner)
        : control(v)
    {
        strip->tabs = &state;
        strip->owner = owner;
        strip->refresh = [this] { refresh(); };
        for (auto& t : s.items) state.insert(-1, t);
        if (int i = state.index_of(s.current); i >= 0) state.current = i;
        auto button = [&](NSString* name, NSString* tip, RAPAction* a)
        {
            auto* b = [NSButton buttonWithImage:[NSImage imageWithSystemSymbolName:name
                                                          accessibilityDescription:tip]
                                         target:a
                                         action:@selector(invoke:)];
            b.bordered = NO;
            b.toolTip = tip;
            return b;
        };
        close->perform = [this] { state.close_asked(state.current); };
        plus->perform = [this] { state.new_asked(); };
        [v addArrangedSubview:button(@"xmark", @"Close Tab", close)];
        [v addArrangedSubview:strip];
        [v addArrangedSubview:button(@"plus", @"New Tab", plus)];
        [v addArrangedSubview:[NSView new]];
        [strip setContentCompressionResistancePriority:200
                                        forOrientation:NSLayoutConstraintOrientationHorizontal];
        strip.segmentDistribution = NSSegmentDistributionFillEqually;
        strip.segmentStyle = NSSegmentStyleSeparated;
        connect(strip, [this] { state.picked(int(strip.selectedSegment)); });
        refresh();
    }
    ~cocoa_documents()
    {
        strip->tabs = nullptr;
        strip->refresh = {};
    }
    bool handle(key_event e)
    {
        if (view.hidden) return false;
        if (e.modifiers & mod_meta) e.modifiers = (e.modifiers & ~mod_meta) | mod_ctrl;
        return state.key(
            e, [this](int i) { strip.selectedSegment = i; }, [this](int, int) { refresh(); });
    }
    void insert(int i, const document_tab& t) override
    {
        state.insert(i, t);
        refresh();
    }
    void remove(const std::string& id) override
    {
        state.remove(id);
        refresh();
    }
    void update(const document_tab& t) override
    {
        if (int i = state.index_of(t.id); i >= 0)
        {
            state.tabs[i] = t;
            refresh();
        }
    }
    void select(const std::string& id) override
    {
        if (int i = state.index_of(id); i >= 0)
        {
            state.current = i;
            strip.selectedSegment = i;
        }
    }
    std::string current() const override { return state.current_id(); }
    std::vector<std::string> ids() const override { return state.ids(); }
    void on_select(std::function<void(const std::string&)> f) override
    {
        state.on_select = std::move(f);
    }
    void on_close(std::function<void(const std::string&)> f) override
    {
        state.on_close = std::move(f);
    }
    void on_new(std::function<void()> f) override { state.on_new = std::move(f); }
    void on_reorder(std::function<void(const std::string&, int)> f) override
    {
        state.on_reorder = std::move(f);
    }
    void on_detach(detach_fn f) override { state.on_detach = std::move(f); }
    void on_receive(receive_fn f) override { state.on_receive = std::move(f); }
    void set_group(const std::string& group) override { state.group = group; }
    void on_context_menu(std::function<menu(const std::string&)> f) override
    {
        state.on_context_menu = std::move(f);
    }

private:
    void refresh()
    {
        strip.segmentCount = state.count();
        for (int i = 0; i < state.count(); ++i)
        {
            auto& t = state.tabs[i];
            [strip setLabel:str(t.title) forSegment:i];
            [strip setToolTip:str(t.tooltip) forSegment:i];
            [strip setImage:symbol(t.icon) forSegment:i];
            [strip setWidth:pixels(18_ch) forSegment:i];
        }
        strip.selectedSegment = state.current;
    }
    doc_tabs::state state;
    RAPDocumentStrip* strip = [RAPDocumentStrip new];
    RAPAction* close = [RAPAction new];
    RAPAction* plus = [RAPAction new];
};
}  // namespace rap::cocoa
