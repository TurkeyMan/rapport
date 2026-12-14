#include "cocoa_painter.h"
#include "rapport/backend.h"
#include "rapport/sys.h"
#import <QuartzCore/QuartzCore.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <deque>
#include <mutex>

using namespace rap;
using namespace rap::cocoa;

// Controls hold their target weakly. The corresponding Rapport widget owns it.
@interface RAPAction : NSObject <NSComboBoxDelegate, NSTextViewDelegate>
{
@public
    std::function<void()> perform, changed;
}
@end
@implementation RAPAction
- (void)invoke:(id)sender
{
    if (auto f = perform) f();
}
- (void)edit:(id)sender
{
    if (auto f = changed) f();
}
- (void)controlTextDidChange:(NSNotification*)note
{
    if (auto f = changed) f();
}
- (void)comboBoxSelectionDidChange:(NSNotification*)note
{
    // The selection notification precedes AppKit copying the choice into
    // the editor. Rapport callbacks read the field immediately.
    NSComboBox* combo = note.object;
    if (combo.indexOfSelectedItem < 0) return;
    combo.stringValue = combo.objectValueOfSelectedItem;
    if (auto f = changed) f();
}
- (void)textDidChange:(NSNotification*)note
{
    if (auto f = changed) f();
}
@end

namespace rap::cocoa
{
static NSString* title(const std::string& s)
{
    std::string out;
    for (size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] == '_' && i + 1 < s.size()) ++i;
        out += s[i];
    }
    return str(out);
}

static NSString* stock(dialog_role role)
{
    using enum dialog_role;
    switch (role)
    {
    case ok: return @"OK";
    case cancel: return @"Cancel";
    case apply: return @"Apply";
    case close: return @"Close";
    case yes: return @"Yes";
    case no: return @"No";
    case help: return @"Help";
    case reset: return @"Reset";
    case none: return @"";
    }
}

static CGFloat pixels(extent e, CGFloat fallback = 0)
{
    if (e.unit == extent::unit::chars)
        return ceil(e.value * [@"0" sizeWithAttributes:attributes({})].width);
    if (e.unit == extent::unit::lines)
        return ceil(e.value * [@"Ag" sizeWithAttributes:attributes({})].height);
    return e.unit == extent::unit::px ? e.value : fallback;
}

static NSImage* symbol(const icon& i)
{
    if (i.draw)
    {
        auto draw = i.draw;
        return [NSImage
             imageWithSize:NSMakeSize(16, 16)
                   flipped:YES
            drawingHandler:^BOOL(NSRect r) {
              auto context = NSGraphicsContext.currentContext.CGContext;
              cocoa_painter p(CGContextConvertSizeToDeviceSpace(context, CGSizeMake(1, 0)).width);
              draw(p, dimensions(r.size));
              return YES;
            }];
    }
    if (!i.file.empty())
    {
        auto* type = i.file.ends_with("/")
                         ? UTTypeFolder
                         : [UTType typeWithFilenameExtension:str(i.file).pathExtension];
        return [NSWorkspace.sharedWorkspace iconForContentType:type ?: UTTypeData];
    }
    NSString* name = @{
        @"edit-find-symbolic" : @"magnifyingglass",
        @"zoom-original" : @"1.magnifyingglass",
        @"edit-copy" : @"doc.on.doc",
        @"view-fullscreen" : @"arrow.up.left.and.arrow.down.right"
    }[str(i.name)];
    return name ? [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil] : nil;
}

static unsigned key_modifiers(NSEventModifierFlags m)
{
    return (m & NSEventModifierFlagShift ? mod_shift : 0) |
           (m & NSEventModifierFlagControl ? mod_ctrl : 0) |
           (m & NSEventModifierFlagOption ? mod_alt : 0) |
           (m & NSEventModifierFlagCommand ? mod_meta : 0);
}

static unsigned modifiers(NSEvent* event)
{
    return key_modifiers(event.modifierFlags);
}

static key_event key_pressed(NSEvent* event)
{
    key_event e{.press = event.type == NSEventTypeKeyDown,
                .modifiers = modifiers(event),
                .repeat = bool(event.isARepeat)};
    NSString* s = event.charactersIgnoringModifiers.lowercaseString;
    if (!s.length) return e;
    unichar c = [s characterAtIndex:0];
    switch (c)
    {
    case NSBackTabCharacter:
    case '\t': e.key = key::tab; break;
    case NSHomeFunctionKey: e.key = key::home; break;
    case NSEndFunctionKey: e.key = key::end; break;
    case NSDeleteFunctionKey: e.key = key::delete_; break;
    case NSDeleteCharacter:
    case NSBackspaceCharacter: e.key = key::backspace; break;
    case NSPageUpFunctionKey: e.key = key::page_up; break;
    case NSPageDownFunctionKey: e.key = key::page_down; break;
    case 27: e.key = key::escape; break;
    case NSEnterCharacter:
    case '\r': e.key = key::enter; break;
    case ' ': e.key = key::space; break;
    case NSLeftArrowFunctionKey: e.key = key::left; break;
    case NSRightArrowFunctionKey: e.key = key::right; break;
    case NSUpArrowFunctionKey: e.key = key::up; break;
    case NSDownArrowFunctionKey: e.key = key::down; break;
    default:
        if (c >= NSF1FunctionKey && c <= NSF12FunctionKey)
            e.key = key(int(key::f1) + c - NSF1FunctionKey);
        else
        {
            e.key = key::character;
            e.codepoint = c;
        }
    }
    return e;
}

template <class Base, class View = NSView>
class control : public Base
{
public:
    explicit control(View* v)
        : view(v)
    {
    }
    void set_enabled(bool enabled) override
    {
        if ([view isKindOfClass:NSControl.class]) [(NSControl*)view setEnabled:enabled];
    }
    void set_visible(bool show) override
    {
        // In a form the label belongs to the same row as its field.
        if ([view.superview isKindOfClass:NSGridView.class])
        {
            auto* grid = (NSGridView*)view.superview;
            auto* cell = [grid cellForView:view];
            if (cell.column == [grid columnAtIndex:1])
            {
                cell.row.hidden = !show;
                return;
            }
        }
        view.hidden = !show;
    }
    void set_tooltip(const std::string& t) override { view.toolTip = str(t); }
    void focus() override { [view.window makeFirstResponder:view]; }
    bool has_focus() const override
    {
        auto* r = view.window.firstResponder;
        return r == view || ([r isKindOfClass:NSView.class] && [(NSView*)r isDescendantOf:view]);
    }
    View* view;

protected:
    void connect(NSControl* sender, std::function<void()> f)
    {
        if (!action) action = [RAPAction new];
        action->perform = std::move(f);
        sender.target = action;
        sender.action = @selector(invoke:);
    }
    RAPAction* action = nil;
};

class cocoa_label : public control<label>
{
public:
    cocoa_label(NSView* v, const spec::label& s)
        : control(v)
    {
        if (s.link)
        {
            auto* b = (NSButton*)v;
            b.bordered = NO;
            b.contentTintColor = NSColor.linkColor;
            b.image = symbol(s.icon);
            b.imagePosition = b.image ? NSImageLeft : NSNoImage;
            connect(b, s.on_click);
        }
        set_text(s.text);
    }
    void set_text(const std::string& t) override
    {
        if ([view isKindOfClass:NSButton.class])
            ((NSButton*)view).attributedTitle = [[NSAttributedString alloc]
                initWithString:str(t)
                    attributes:@{
                        NSForegroundColorAttributeName : NSColor.linkColor,
                        NSFontAttributeName : [NSFont systemFontOfSize:NSFont.systemFontSize]
                    }];
        else
            ((NSTextField*)view).stringValue = str(t);
    }
};

class cocoa_button : public control<button, NSButton>
{
public:
    using control::control;
    void set_text(const std::string& s) override { view.title = title(s); }
    void set_icon(const icon& i) override
    {
        view.image = symbol(i);
        if (view.imagePosition != NSImageOnly)
            view.imagePosition = view.image ? NSImageLeft : NSNoImage;
    }
    void on_click(std::function<void()> fn) override { connect(view, std::move(fn)); }
};

class cocoa_tool : public control<tool_button, NSButton>
{
public:
    using control::control;
    void set_icon(const icon& i) override { view.image = symbol(i); }
    bool checked() const override { return view.state == NSControlStateValueOn; }
    void set_checked(bool on) override
    {
        view.state = on ? NSControlStateValueOn : NSControlStateValueOff;
    }
    void on_click(std::function<void()> f) override { connect(view, std::move(f)); }
    void on_toggled(std::function<void(bool)> f) override
    {
        connect(view,
                [this, f]
                {
                    if (f) f(checked());
                });
    }
};

static void set_check_state(NSButton* button, check_state state)
{
    button.allowsMixedState = state == check_state::indeterminate;
    button.state = button.allowsMixedState         ? NSControlStateValueMixed
                   : state == check_state::checked ? NSControlStateValueOn
                                                   : NSControlStateValueOff;
}

class cocoa_check : public control<check, NSButton>
{
public:
    using control::control;
    bool checked() const override { return view.state == NSControlStateValueOn; }
    void set_checked(bool on) override
    {
        set_state(on ? check_state::checked : check_state::unchecked);
    }
    check_state state() const override
    {
        return view.state == NSControlStateValueMixed ? check_state::indeterminate
               : checked()                            ? check_state::checked
                                                      : check_state::unchecked;
    }
    void set_state(check_state s) override { set_check_state(view, s); }
    void on_toggled(std::function<void(bool)> f) override
    {
        connect(view,
                [this, f]
                {
                    if (f) f(checked());
                });
    }
};

class cocoa_slider : public control<slider, NSSlider>
{
public:
    cocoa_slider(NSSlider* v, const spec::slider& s)
        : control(v)
        , map(s.map)
    {
        set_range(s.min, s.max);
        set_value(s.value);
        set_marks(s.marks);
    }
    double value() const override { return map.value(view.doubleValue); }
    void set_value(double v) override { view.doubleValue = map.track(v); }
    void set_range(double a, double b) override
    {
        view.minValue = map.track(a);
        view.maxValue = map.track(b);
    }
    void set_marks(std::vector<std::pair<double, std::string>> marks) override
    {
        // NSSlider ticks are evenly spaced only.
        view.numberOfTickMarks = 0;
        for (size_t i = 0; i < marks.size(); ++i)
            if (marks.size() < 2 ||
                map.track(marks[i].first) !=
                    view.minValue + (view.maxValue - view.minValue) * i / (marks.size() - 1))
                return;
        view.numberOfTickMarks = marks.size();
    }
    void on_changed(std::function<void(double)> f) override
    {
        connect(view,
                [this, f]
                {
                    if (f) f(value());
                });
    }

private:
    slider_map map;
};

class cocoa_spin : public control<spin, NSStackView>
{
public:
    cocoa_spin(NSStackView* row, const spec::spin& s)
        : control(row)
    {
        [field_.widthAnchor constraintEqualToConstant:48].active = YES;
        [row addArrangedSubview:field_];
        [row addArrangedSubview:stepper];
        stepper.increment = s.step;
        stepper.valueWraps = NO;
        field_.formatter = [NSNumberFormatter new];
        ((NSNumberFormatter*)field_.formatter).maximumFractionDigits = s.digits;
        set_range(s.min, s.max);
        set_value(s.value);
        connect(stepper,
                [this]
                {
                    set_value(stepper.doubleValue);
                    if (changed) changed(value());
                });
        field_.target = action;
        field_.action = @selector(edit:);
        action->changed = [this]
        {
            set_value(field_.doubleValue);
            if (changed) changed(value());
        };
    }
    void set_enabled(bool enabled) override { stepper.enabled = field_.enabled = enabled; }
    void focus() override { [field_.window makeFirstResponder:field_]; }
    double value() const override
    {
        return std::clamp(field_.doubleValue, stepper.minValue, stepper.maxValue);
    }
    void set_value(double v) override
    {
        stepper.doubleValue = std::clamp(v, stepper.minValue, stepper.maxValue);
        field_.doubleValue = stepper.doubleValue;
    }
    void set_range(double a, double b) override
    {
        stepper.minValue = a;
        stepper.maxValue = b;
    }
    void on_changed(std::function<void(double)> f) override { changed = std::move(f); }

private:
    NSTextField* field_ = [NSTextField new];
    NSStepper* stepper = [NSStepper new];
    std::function<void(double)> changed;
};

class cocoa_well : public control<color_button, NSColorWell>
{
public:
    using control::control;
    rap::color color() const override { return rgba(view.color); }
    void set_color(rap::color c) override { view.color = native(c); }
    void on_changed(std::function<void(rap::color)> f) override
    {
        connect(view,
                [this, f]
                {
                    if (f) f(color());
                });
    }
};

class cocoa_combo : public control<combo, NSComboBox>
{
public:
    cocoa_combo(NSComboBox* v, const spec::combo& s)
        : control(v)
    {
        connect(v, {});
        set_items(s.items);
        set_text(s.text);
    }
    void set_items(std::vector<std::string> items) override
    {
        view.delegate = nil;
        [view removeAllItems];
        for (auto& item : items) [view addItemWithObjectValue:str(item)];
        view.delegate = action;
    }
    std::string text() const override { return view.stringValue.UTF8String; }
    void set_text(const std::string& s) override { view.stringValue = str(s); }
    void on_changed(std::function<void(const std::string&)> f) override
    {
        action->changed = [this, f]
        {
            if (f) f(text());
        };
    }
    void on_activate(std::function<void()> f) override { action->perform = std::move(f); }
};

class cocoa_text : public control<text_view, NSScrollView>
{
public:
    cocoa_text(NSScrollView* v, const spec::text_view& s)
        : control(v)
        , field((NSTextView*)v.documentView)
        , monospace(s.monospace)
    {
        action = [RAPAction new];
        field.delegate = action;
        field.richText = NO;
        field.allowsUndo = YES;
        if (!s.wrap)
        {
            v.hasHorizontalScroller = YES;
            field.horizontallyResizable = YES;
            field.textContainer.widthTracksTextView = NO;
            field.textContainer.containerSize = NSMakeSize(CGFLOAT_MAX, CGFLOAT_MAX);
        }
        field.textContainerInset = s.compact ? NSMakeSize(2, 4) : NSMakeSize(4, 6);
        if (s.monospace)
            field.font = [NSFont monospacedSystemFontOfSize:NSFont.systemFontSize
                                                     weight:NSFontWeightRegular];
        field.string = str(s.text);
        set_read_only(s.read_only);
    }
    std::string text() const override { return field.string.UTF8String; }
    void set_text(const std::string& s, std::vector<span> spans) override
    {
        field.string = str(s);
        [field.textStorage setAttributes:attributes({.monospace = monospace})
                                   range:NSMakeRange(0, field.string.length)];
        [field scrollRangeToVisible:NSMakeRange(0, 0)];
        // Diff spans are UTF-8 byte offsets. Walk the text once, even for
        // large patches, and keep the base font on coloured lines.
        size_t byte = 0;
        NSUInteger index = 0;
        auto offset = [&](size_t end)
        {
            end = std::min(end, s.size());
            if (end < byte) byte = index = 0;
            for (; byte < end; ++byte)
            {
                auto c = static_cast<unsigned char>(s[byte]);
                if ((c & 0xc0) != 0x80) index += c >= 0xf0 ? 2 : 1;
            }
            return index;
        };
        [field.textStorage beginEditing];
        for (auto& part : spans)
        {
            auto start = offset(part.begin), end = offset(part.end);
            if (start >= end || end > field.string.length) continue;
            part.style.monospace |= monospace;
            [field.textStorage addAttributes:attributes(part.style)
                                       range:NSMakeRange(start, end - start)];
        }
        [field.textStorage endEditing];
    }
    void append(const std::string& s, const text_style& style) override
    {
        [field.textStorage
            appendAttributedString:[[NSAttributedString alloc] initWithString:str(s)
                                                                   attributes:attributes(style)]];
    }
    void set_read_only(bool ro) override { field.editable = !ro; }
    void on_changed(std::function<void()> f) override { action->changed = std::move(f); }
    std::pair<size_t, size_t> selection() const override
    {
        NSRange r = field.selectedRange;
        auto index = [&](NSUInteger i)
        {
            return
                [[field.string substringToIndex:i] lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
        };
        return {index(r.location), index(NSMaxRange(r))};
    }
    void focus() override { [field.window makeFirstResponder:field]; }
    void select(size_t a, size_t b) override
    {
        field.selectedRange = range(text(), a, b);
        [field scrollRangeToVisible:field.selectedRange];
    }

private:
    static NSRange range(const std::string& s, size_t a, size_t b)
    {
        NSUInteger start = str(s.substr(0, a)).length;
        return NSMakeRange(start, str(s.substr(0, b)).length - start);
    }
    NSTextView* field;
    bool monospace;
};
}  // namespace rap::cocoa
#include "cocoa_canvas.h"
#include "cocoa_controls.h"
#include "cocoa_table.h"
#include "cocoa_tree.h"

@interface RAPWindow : NSWindow <NSWindowDelegate>
{
@public
    std::function<bool()> closing;
    std::function<void(dialog_role)> finished;
    std::function<void(bool)> fullscreenChanged;
    std::function<bool(const key_event&)> keyHandler;
    std::function<bool(key_event)> documentKey;
    __weak NSView* documentStrip;
    std::function<void(const std::vector<std::string>&)> filesDropped;
    BOOL dialog;
    std::vector<menu_bar_item> menus;
    bool menusVisible;
}
@end
#include "cocoa_menus.h"
@implementation RAPWindow
- (void)windowDidBecomeKey:(NSNotification*)note
{
    install_menu(self);
}
- (void)windowDidResignKey:(NSNotification*)note
{
    if (menu_owner == self) install_menu();
}
- (void)newDocumentTab:(id)sender
{
    if (auto f = documentKey) f({.key = key::character, .codepoint = 't', .modifiers = mod_ctrl});
}
- (void)closeDocumentTab:(id)sender
{
    if (auto f = documentKey) f({.key = key::character, .codepoint = 'w', .modifiers = mod_ctrl});
}
- (void)previousDocumentTab:(id)sender
{
    if (auto f = documentKey) f({.key = key::tab, .modifiers = mod_ctrl | mod_shift});
}
- (void)nextDocumentTab:(id)sender
{
    if (auto f = documentKey) f({.key = key::tab, .modifiers = mod_ctrl});
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender
{
    return filesDropped && [sender.draggingPasteboard.types containsObject:NSPasteboardTypeFileURL]
               ? NSDragOperationCopy
               : NSDragOperationNone;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender
{
    auto dropped = filesDropped;
    if (!dropped) return NO;
    std::vector<std::string> paths;
    for (NSURL* url in [sender.draggingPasteboard
             readObjectsForClasses:@[ NSURL.class ]
                           options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}])
        if (url.isFileURL && url.fileSystemRepresentation)
            paths.emplace_back(url.fileSystemRepresentation);
    if (paths.empty()) return NO;
    dropped(paths);
    return YES;
}
- (void)finish:(dialog_role)role
{
    if (self.sheetParent)
        [self.sheetParent endSheet:self];
    else
        [self orderOut:nil];
    if (auto f = std::exchange(finished, {})) f(role);
}
- (BOOL)windowShouldClose:(id)sender
{
    if (auto f = closing; f && !f()) return NO;
    if (dialog)
        [self finish:dialog_role::cancel];
    else
    {
        [self orderOut:nil];
        if (!closing)
        {
            for (NSWindow* w in NSApp.windows)
                if ([w isKindOfClass:RAPWindow.class] && w.visible) return NO;
            [NSApp stop:nil];
        }
    }
    return NO;
}
- (void)cancelOperation:(id)sender
{
    if (dialog) [self performClose:sender];
}
- (void)windowDidEnterFullScreen:(NSNotification*)note
{
    if (auto f = fullscreenChanged) f(true);
}
- (void)windowDidExitFullScreen:(NSNotification*)note
{
    if (auto f = fullscreenChanged) f(false);
}
// Translate the shared window commands, leaving text editing and other
// key equivalents to AppKit's responder chain.
- (BOOL)performKeyEquivalent:(NSEvent*)e
{
    if (e.type == NSEventTypeKeyDown && (e.modifierFlags & NSEventModifierFlagCommand))
    {
        auto k = key_pressed(e);
        NSTextView* editor = [self.firstResponder isKindOfClass:NSTextView.class]
                                 ? (NSTextView*)self.firstResponder
                                 : nil;
        if (editor.hasMarkedText) return [super performKeyEquivalent:e];
        if (auto f = documentKey; f && f(k)) return YES;
        if (auto f = keyHandler; f && (k.modifiers & ~mod_shift) == mod_meta)
        {
            if (k.modifiers == mod_meta && k.codepoint == 'r')
            {
                if (f({.key = key::f5})) return YES;
            }
            else if ((!editor && k.codepoint == 'z') ||
                     (k.modifiers == mod_meta &&
                      (k.key == key::enter || k.codepoint == 'f' || k.codepoint == 's')))
            {
                k.modifiers = (k.modifiers & mod_shift) | mod_ctrl;
                if (f(k)) return YES;
            }
        }
    }
    return [super performKeyEquivalent:e];
}
- (void)sendEvent:(NSEvent*)e
{
    if (e.type == NSEventTypeKeyDown)
    {
        auto k = key_pressed(e);
        bool editing = [self.firstResponder isKindOfClass:NSTextView.class] &&
                       [(NSTextView*)self.firstResponder isEditable];
        if (!editing || ![(NSTextView*)self.firstResponder hasMarkedText])
        {
            if (auto f = documentKey; f && f(k)) return;
            if (!editing || k.key == key::escape || k.key == key::f3 || k.key == key::f5 ||
                (k.modifiers == mod_ctrl && k.codepoint == 'f'))
                if (auto f = keyHandler; f && f(k)) return;
        }
    }
    [super sendEvent:e];
}
@end

namespace rap::cocoa
{
class cocoa_splitter : public control<splitter, NSSplitView>
{
public:
    using control::control;
    ~cocoa_splitter()
    {
        if (observer) [NSNotificationCenter.defaultCenter removeObserver:observer];
    }
    std::vector<float> sizes() const override
    {
        std::vector<float> result;
        for (NSView* v in view.arrangedSubviews)
            result.push_back(view.vertical ? v.frame.size.width : v.frame.size.height);
        return result;
    }
    void set_sizes(const std::vector<float>& sizes) override
    {
        [view.window.contentView layoutSubtreeIfNeeded];
        CGFloat pos = 0;
        for (size_t i = 0; i < sizes.size() && i + 1 < view.arrangedSubviews.count; ++i)
        {
            [view setPosition:pos + sizes[i] ofDividerAtIndex:i];
            pos += sizes[i] + divider();
        }
    }
    void on_moved(std::function<void()> f) override
    {
        if (observer) [NSNotificationCenter.defaultCenter removeObserver:observer];
        observer = [NSNotificationCenter.defaultCenter
            addObserverForName:NSSplitViewDidResizeSubviewsNotification
                        object:view
                         queue:nil
                    usingBlock:^(NSNotification*) {
                      if (f) f();
                    }];
    }
    float divider() const override { return view.dividerThickness; }

private:
    id observer = nil;
};

static NSStackView* stack(bool vertical = false)
{
    auto* s = [NSStackView new];
    s.orientation = vertical ? NSUserInterfaceLayoutOrientationVertical
                             : NSUserInterfaceLayoutOrientationHorizontal;
    s.alignment = vertical ? NSLayoutAttributeLeading : NSLayoutAttributeCenterY;
    s.distribution = NSStackViewDistributionFill;
    s.spacing = vertical ? 10 : 8;
    s.detachesHiddenViews = YES;
    return s;
}

static void pin(NSView* view, NSView* parent, CGFloat margin, bool fill = true,
                NSLayoutPriority bottomPriority = NSLayoutPriorityRequired)
{
    view.translatesAutoresizingMaskIntoConstraints = NO;
    [parent addSubview:view];
    auto* bottom = [view.bottomAnchor constraintEqualToAnchor:parent.bottomAnchor constant:-margin];
    if (bottomPriority < NSLayoutPriorityRequired)
    {
        bottom.priority = bottomPriority;
        [view.bottomAnchor constraintLessThanOrEqualToAnchor:parent.bottomAnchor constant:-margin]
            .active = YES;
    }
    [NSLayoutConstraint activateConstraints:@[
        [view.leadingAnchor constraintEqualToAnchor:parent.leadingAnchor constant:margin],
        [view.topAnchor constraintEqualToAnchor:parent.topAnchor constant:margin],
        fill ? [view.trailingAnchor constraintEqualToAnchor:parent.trailingAnchor constant:-margin]
             : [view.trailingAnchor constraintLessThanOrEqualToAnchor:parent.trailingAnchor
                                                             constant:-margin],
        bottom
    ]];
}

}  // namespace rap::cocoa
#include "cocoa_pages.h"
namespace rap::cocoa
{
class cocoa_window final : public rap::window
{
public:
    cocoa_window(const window_spec& spec, NSWindow* parent, build_sink& sink, float row_height)
        : sink_(sink)
        , row_height_(row_height)
    {
        NSWindowStyleMask style =
            NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
        if (spec.resizable) style |= NSWindowStyleMaskResizable;
        if (spec.dialog && spec.modal) parent_ = parent;
        win = [[RAPWindow alloc]
            initWithContentRect:NSMakeRect(0, 0, pixels(spec.width, 540), pixels(spec.height, 400))
                      styleMask:style
                        backing:NSBackingStoreBuffered
                          defer:NO];
        win.releasedWhenClosed = NO;
        win.delegate = win;
        win->dialog = spec.dialog;
        win->menus = spec.menu_bar;
        win->menusVisible = true;
        set_title(spec.title);
        NSView* content = build(spec.content, true);
        if (spec.tabs)
        {
            auto& docs = add<cocoa_documents>(*spec.tabs, stack(), *spec.tabs, this);
            win.tabbingMode = NSWindowTabbingModeDisallowed;
            win->documentStrip = docs.view;
            win->documentKey = [&docs](key_event e) { return docs.handle(e); };
            auto* column = stack(true);
            [column addArrangedSubview:docs.view];
            [column addArrangedSubview:content];
            [docs.view.widthAnchor constraintEqualToAnchor:column.widthAnchor].active = YES;
            [content.widthAnchor constraintEqualToAnchor:column.widthAnchor].active = YES;
            [docs.view.heightAnchor constraintEqualToConstant:26].active = YES;
            content = column;
        }
        CGFloat margin = spec.margins ? (spec.dialog ? 20 : 12) : 0;
        pin(content, win.contentView, margin);
        [win.contentView layoutSubtreeIfNeeded];
        auto fit = win.contentView.fittingSize;
        CGFloat width = MAX(fit.width, pixels(spec.width, spec.dialog ? 520 : 700));
        resize({float(width), float(MAX(fit.height, pixels(spec.height, spec.dialog ? 0 : 460)))});
        [win center];
    }
    ~cocoa_window()
    {
        if (destroyed_) destroyed_();
        if (menu_owner == win) install_menu();
        win.delegate = nil;
        win->closing = {};
        win->finished = {};
        win->fullscreenChanged = {};
        win->keyHandler = {};
        win->documentKey = {};
        win->filesDropped = {};
        close();
        widgets_.clear();
        [win close];
    }
    void set_title(const std::string& s) override { win.title = str(s); }
    void show() override
    {
        if (parent_ && !win.sheetParent)
            [parent_ beginSheet:win completionHandler:nil];
        else
        {
            if (getenv("RAPPORT_NO_ACTIVATE"))
                [win orderFront:nil];
            else
                [win makeKeyAndOrderFront:nil];
            // A command-line launch may show a window before the application
            // is active. Install its shortcuts even without a key window.
            if (!NSApp.keyWindow && menu_owner != win) install_menu(win);
        }
    }
    void present() override
    {
        if (win.miniaturized) [win deminiaturize:nil];
        show();
        // A forwarded request reaches an existing window while the file
        // manager is still active. A cooperative activate can leave it behind.
        if (!getenv("RAPPORT_NO_ACTIVATE")) [NSApp activateIgnoringOtherApps:YES];
    }
    void close() override
    {
        if (win.sheetParent)
            [win.sheetParent endSheet:win];
        else
            [win orderOut:nil];
    }
    size_f size() const override { return dimensions(win.contentView.bounds.size); }
    void resize(size_f s) override
    {
        // A saved size can come from a larger screen or a different layout.
        auto area = [win contentRectForFrameRect:(win.screen ?: NSScreen.mainScreen).visibleFrame];
        [win setContentSize:NSMakeSize(MIN(s.w, NSWidth(area)), MIN(s.h, NSHeight(area)))];
        [win.contentView layoutSubtreeIfNeeded];
    }
    void set_min_size(size_f s) override { win.contentMinSize = NSMakeSize(s.w, s.h); }
    std::optional<point_f> position() const override
    {
        return point_f{float(NSMinX(win.frame)),
                       float(NSMaxY(NSScreen.screens.firstObject.frame) - NSMaxY(win.frame))};
    }
    void move(point_f p) override
    {
        [win setFrameTopLeftPoint:NSMakePoint(p.x,
                                              NSMaxY(NSScreen.screens.firstObject.frame) - p.y)];
    }
    rect_f work_area() const override
    {
        NSRect r = (win.screen ?: NSScreen.mainScreen).visibleFrame;
        return {float(r.origin.x), float(NSMaxY(NSScreen.screens.firstObject.frame) - NSMaxY(r)),
                float(r.size.width), float(r.size.height)};
    }
    bool fullscreen() const override { return win.styleMask & NSWindowStyleMaskFullScreen; }
    bool maximized() const override { return win.zoomed; }
    void set_fullscreen(bool on) override
    {
        if (on != fullscreen()) [win toggleFullScreen:nil];
    }
    void on_fullscreen_changed(std::function<void(bool)> f) override
    {
        win->fullscreenChanged = std::move(f);
    }
    void set_icon(const icon&) override {}
    void set_app_id(const std::string&) override {}
    void set_menu_bar_visible(bool visible) override
    {
        win->menusVisible = visible;
        if (menu_owner == win) install_menu(win);
    }
    void on_key(std::function<bool(const key_event&)> f) override
    {
        win->keyHandler = std::move(f);
    }
    void on_finished(std::function<void(dialog_role)> f) override { win->finished = std::move(f); }
    void on_close_request(std::function<bool()> f) override { win->closing = std::move(f); }
    void on_destroyed(std::function<void()> f) override { destroyed_ = std::move(f); }
    void on_files_dropped(std::function<void(const std::vector<std::string>&)> f) override
    {
        win->filesDropped = std::move(f);
        if (win->filesDropped)
            [win registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
        else
            [win unregisterDraggedTypes];
    }
    void busy_changed(bool) override {}
    RAPWindow* win;

private:
    template <class T, class S, class... Args>
    T& add(const S& s, Args&&... args)
    {
        auto w = std::make_unique<T>(std::forward<Args>(args)...);
        auto& result = *w;
        owner_->push_back(std::move(w));
        sink_.created(s, result);
        return result;
    }

    NSView* build(const node& n, bool vertical, bool pane = false)
    {
        auto* v =
            std::visit([&](const auto& s) -> NSView* { return make(n, s, vertical); }, n.spec);
        v.translatesAutoresizingMaskIntoConstraints = NO;
        // A split view uses its panes' initial frames. A fixed constraint
        // here would pull the divider back after every drag.
        if (pane)
            [v setFrameSize:NSMakeSize(pixels(n.common.width), pixels(n.common.height))];
        else
        {
            if (auto width = pixels(n.common.width))
                [v.widthAnchor constraintEqualToConstant:width].active = YES;
            if (auto height = pixels(n.common.height))
            {
                if (vertical && n.common.stretch)
                    [v.heightAnchor constraintGreaterThanOrEqualToConstant:height].active = YES;
                else
                    [v.heightAnchor constraintEqualToConstant:height].active = YES;
            }
        }
        if (n.common.stretch || std::holds_alternative<spec::spacer>(n.spec))
        {
            auto axis = vertical ? NSLayoutConstraintOrientationVertical
                                 : NSLayoutConstraintOrientationHorizontal;
            [v setContentHuggingPriority:1 forOrientation:axis];
            [v setContentCompressionResistancePriority:250 forOrientation:axis];
        }
        else if (!pixels(n.common.height) && vertical && [v isKindOfClass:NSStackView.class] &&
                 [(NSStackView*)v orientation] == NSUserInterfaceLayoutOrientationHorizontal)
        {
            // A wrapping label's height depends on its current text and width.
            for (NSView* child in [(NSStackView*)v arrangedSubviews])
                if ([child isKindOfClass:NSTextField.class] && [(NSTextField*)child cell].wraps)
                {
                    auto* fit = [v.heightAnchor constraintEqualToAnchor:child.heightAnchor];
                    fit.priority = NSLayoutPriorityDefaultHigh;
                    fit.active = YES;
                    return v;
                }
            auto* height = [v.heightAnchor constraintEqualToConstant:v.fittingSize.height];
            height.priority = NSLayoutPriorityDefaultHigh;
            height.active = YES;
        }
        return v;
    }
    NSView* box(const node& n, const nodes& items, bool vertical)
    {
        auto* row = stack(vertical);
        for (auto& child : items)
        {
            auto* v = build(child, vertical);
            [row addArrangedSubview:v];
            if (vertical && !pixels(child.common.width))
                [v.widthAnchor constraintEqualToAnchor:row.widthAnchor].active = YES;
            if (!vertical && [v isKindOfClass:NSStackView.class] && !child.common.stretch &&
                !pixels(child.common.width))
            {
                auto* natural = [v.widthAnchor constraintEqualToConstant:v.fittingSize.width];
                natural.priority = 200;
                natural.active = YES;
            }
        }
        if (n.common.handle || !n.common.visible || !n.common.tooltip.empty())
            add<control<widget>>(n, row);
        return row;
    }
    // Dynamic pages own their bindings, so removing a tab releases its models
    // and controls independently of the window and its other tabs.
    page build_child(const node& n)
    {
        page p;
        auto* previous = std::exchange(owner_, &p.widgets);
        p.root = build(n, false);
        owner_ = previous;
        return p;
    }
    NSView* make(const node& n, const spec::group& s, bool)
    {
        auto* box = [NSBox new];
        box.titlePosition = NSNoTitle;
        box.contentViewMargins = NSMakeSize(14, 12);
        auto* content = build(s.content.front(), true);
        // A fixed-width field should not force every sibling group to that width.
        pin(content, box.contentView, 0, !pixels(s.content.front().common.width));
        auto* width = [box.widthAnchor
            constraintGreaterThanOrEqualToConstant:content.fittingSize.width +
                                                   2 * box.contentViewMargins.width];
        width.priority = NSLayoutPriorityDefaultHigh;
        width.active = YES;
        auto* height = [box.heightAnchor
            constraintGreaterThanOrEqualToAnchor:content.heightAnchor
                                        constant:2 * box.contentViewMargins.height];
        height.active = YES;
        if (s.title.empty()) return add<control<widget>>(n, box).view;

        // Keep the section heading clear of the rounded top of the box.
        auto* section = stack(true);
        section.spacing = 6;
        auto* heading = [NSTextField labelWithString:title(s.title)];
        heading.font = [NSFont systemFontOfSize:NSFont.systemFontSize weight:NSFontWeightSemibold];
        [box setAccessibilityTitleUIElement:heading];
        [section addArrangedSubview:heading];
        [section addArrangedSubview:box];
        [box.widthAnchor constraintEqualToAnchor:section.widthAnchor].active = YES;
        return add<control<widget>>(n, section).view;
    }
    NSView* make(const node& n, const spec::stack& s, bool)
    {
        auto& pages = add<cocoa_stack>(n, [NSView new],
                                       [this](const node& child) { return build_child(child); });
        for (size_t i = 0; i < s.ids.size(); ++i) pages.add(s.ids[i], s.pages[i]);
        return pages.view;
    }
    NSView* make(const node& n, const spec::tabs& s, bool)
    {
        return add<cocoa_tabs>(n, stack(true), s,
                               [this](const node& child) { return build_child(child); })
            .view;
    }
    NSView* make(const node& n, const spec::box& s, bool)
    {
        if (s.deferred) return build(s.deferred(), s.dir == orientation::vertical);
        return box(n, s.items, s.dir == orientation::vertical);
    }
    NSView* make(const node& n, const spec::toolbar& s, bool) { return box(n, s.items, false); }
    NSView* make(const node&, const spec::spacer&, bool) { return [NSView new]; }
    NSView* make(const node&, const spec::separator&, bool vertical)
    {
        auto* line = [NSBox new];
        line.boxType = NSBoxSeparator;
        if (vertical)
            [line.heightAnchor constraintEqualToConstant:1].active = YES;
        else
        {
            [line.widthAnchor constraintEqualToConstant:1].active = YES;
            [line.heightAnchor constraintEqualToConstant:20].active = YES;
        }
        return line;
    }
    NSView* make(const node& n, const spec::label& s, bool)
    {
        NSView* v;
        if (s.link)
            v = [NSButton buttonWithTitle:@"" target:nil action:nil];
        else
        {
            auto* field = s.wrap ? [NSTextField wrappingLabelWithString:str(s.text)]
                                 : [NSTextField labelWithString:str(s.text)];
            field.selectable = s.selectable;
            if (s.wrap && !n.common.stretch) field.preferredMaxLayoutWidth = 480;
            if (s.ellipsize) field.lineBreakMode = NSLineBreakByTruncatingTail;
            v = field;
        }
        add<cocoa_label>(n, v, s);
        return v;
    }
    NSView* make(const node& n, const spec::button& s, bool)
    {
        auto* b = [NSButton buttonWithTitle:title(s.text) target:nil action:nil];
        b.bordered = !s.flat;
        auto& widget = add<cocoa_button>(n, b);
        widget.set_icon(s.icon);
        if (s.icon_only && b.image)
        {
            b.imagePosition = NSImageOnly;
            b.toolTip = b.title;
        }
        return b;
    }
    NSView* make(const node& n, const spec::tool_button& s, bool)
    {
        auto* b = [NSButton buttonWithTitle:title(s.label) target:nil action:nil];
        b.toolTip = b.title;
        if (s.toggle) [b setButtonType:NSButtonTypePushOnPushOff];
        auto& widget = add<cocoa_tool>(n, b);
        widget.set_icon(s.icon);
        if (b.image) b.imagePosition = NSImageOnly;
        widget.set_checked(s.checked);
        return b;
    }
    NSView* make(const node& n, const spec::check& s, bool)
    {
        auto* b = [NSButton checkboxWithTitle:title(s.text) target:nil action:nil];
        add<cocoa_check>(n, b).set_state(s.state);
        return b;
    }
    NSView* make(const node& n, const spec::menu_button& s, bool)
    {
        auto* b = [NSButton buttonWithTitle:title(s.text) target:nil action:nil];
        return add<cocoa_menu_button>(n, b, s).view;
    }
    NSView* make(const node& n, const spec::entry& s, bool)
    {
        NSTextField* field;
        if (s.password)
            field = [NSSecureTextField new];
        else if (s.clearable)
            field = [NSSearchField new];
        else
            field = [NSTextField new];
        return add<cocoa_entry>(n, field, s).with_actions(s);
    }
    NSView* make(const node& n, const spec::drop_down& s, bool)
    {
        auto& w = add<cocoa_dropdown>(n, [[NSPopUpButton alloc] initWithFrame:NSZeroRect
                                                                    pullsDown:NO]);
        w.set_items(s.items);
        w.set_current(s.current);
        return w.view;
    }
    NSView* make(const node& n, const spec::progress_bar&, bool)
    {
        auto* bar = [NSProgressIndicator new];
        bar.style = NSProgressIndicatorStyleBar;
        return add<cocoa_progress>(n, bar).view;
    }
    NSView* make(const node& n, const spec::date_picker& s, bool)
    {
        auto* picker = [NSDatePicker new];
        picker.datePickerElements = NSDatePickerElementFlagYearMonthDay;
        add<cocoa_date>(n, picker).set_date(s.date);
        return picker;
    }
    NSView* make(const node& n, const spec::combo& s, bool)
    {
        return add<cocoa_combo>(n, [NSComboBox new], s).view;
    }
    NSView* make(const node& n, const spec::slider& s, bool)
    {
        return add<cocoa_slider>(n, [NSSlider new], s).view;
    }
    NSView* make(const node& n, const spec::color_button& s, bool)
    {
        auto* well = [NSColorWell new];
        well.color = native(s.color);
        [well.widthAnchor constraintEqualToConstant:44].active = YES;
        [well.heightAnchor constraintEqualToConstant:26].active = YES;
        add<cocoa_well>(n, well);
        return well;
    }
    NSView* make(const node& n, const spec::spin& s, bool)
    {
        return add<cocoa_spin>(n, stack(), s).view;
    }
    NSView* make(const node& n, const spec::canvas& s, bool)
    {
        auto* v = [RAPCanvas new];
        v->focusable = s.focusable;
        add<cocoa_canvas>(n, v);
        return v;
    }
    NSView* make(const node& n, const spec::text_view& s, bool)
    {
        auto* scroll = NSTextView.scrollableTextView;
        scroll.borderType = s.frame ? NSBezelBorder : NSNoBorder;
        add<cocoa_text>(n, scroll, s);
        return scroll;
    }
    NSView* make(const node& n, const spec::tree& s, bool)
    {
        return add<cocoa_tree>(n, [NSScrollView new], s, row_height_).view;
    }
    NSView* make(const node& n, const spec::list& s, bool)
    {
        return add<cocoa_table>(n, [NSScrollView new], s, row_height_).view;
    }
    NSView* make(const node& n, const spec::splitter& s, bool)
    {
        auto* split = [NSSplitView new];
        split.vertical = s.dir == orientation::horizontal;
        split.dividerStyle = s.thin ? NSSplitViewDividerStyleThin : NSSplitViewDividerStyleThick;
        for (auto& pane : s.panes)
        {
            auto* child = build(pane, !split.vertical, true);
            [split addArrangedSubview:child];
            // Hold the divider more strongly than a tab fills its host (300),
            // but let a drag override it (490).
            if (!split.vertical && std::holds_alternative<spec::tabs>(pane.spec))
                [split setHoldingPriority:400 forSubviewAtIndex:split.arrangedSubviews.count - 1];
            auto* dimension = split.vertical ? child.widthAnchor : child.heightAnchor;
            // Give the extra space to the stretching pane until the divider is dragged.
            if (!split.vertical && !pane.common.stretch && !pixels(pane.common.height))
            {
                auto* fit = [dimension constraintEqualToConstant:child.fittingSize.height];
                fit.priority = 200;
                fit.active = YES;
            }
            // Keep enough space for at least a header and a few rows.
            [dimension constraintGreaterThanOrEqualToConstant:96].active = YES;
        }
        if (s.panes.size() == 2 && s.panes[0].common.stretch && s.panes[1].common.stretch)
        {
            auto* a = split.arrangedSubviews.firstObject;
            auto* b = split.arrangedSubviews.lastObject;
            CGFloat ratio = CGFloat(s.panes[0].common.stretch) / s.panes[1].common.stretch;
            auto* hint = [(split.vertical ? a.widthAnchor : a.heightAnchor)
                constraintEqualToAnchor:(split.vertical ? b.widthAnchor : b.heightAnchor)
                             multiplier:ratio];
            hint.priority = 200;
            hint.active = YES;
        }
        add<cocoa_splitter>(n, split);
        return split;
    }
    NSView* make(const node& n, const spec::form& s, bool)
    {
        auto* grid = [NSGridView new];
        grid.rowSpacing = 12;
        grid.yPlacement = NSGridCellPlacementCenter;
        grid.columnSpacing = 10;
        for (size_t i = 0; i < s.fields.size(); ++i)
        {
            bool has_widget = i < s.label_widgets.size() && s.label_widgets[i];
            NSView* label = has_widget ? build(*s.label_widgets[i], false)
                                       : [NSTextField labelWithString:title(s.labels[i])];
            auto* field = build(s.fields[i], false);
            auto* row = [grid addRowWithViews:@[ label, field ]];
            row.hidden = !s.fields[i].common.visible;

            // Explanatory text below a control occupies an unlabelled row.
            auto* text = std::get_if<spec::label>(&s.fields[i].spec);
            if (!text || has_widget || !s.labels[i].empty()) continue;
            if (text->link)
                [grid cellForView:field].xPlacement = NSGridCellPlacementLeading;
            else
            {
                auto* help = (NSTextField*)field;
                help.textColor = NSColor.secondaryLabelColor;
                help.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
            }
        }
        CGFloat width = 0;
        for (NSUInteger i = 0; i < s.fields.size(); ++i)
            width = MAX(width, [grid cellAtColumnIndex:0 rowIndex:i].contentView.fittingSize.width);
        auto* labels = [grid columnAtIndex:0];
        if (!s.align_group.empty())
        {
            // Lazy pages can add wider labels after the first form was built.
            auto* key = str(s.align_group);
            auto* columns = form_groups_[key];
            if (!columns)
            {
                columns = [NSHashTable weakObjectsHashTable];
                form_groups_[key] = columns;
            }
            for (NSGridColumn* column in columns) width = MAX(width, column.width);
            for (NSGridColumn* column in columns) column.width = width;
            [columns addObject:labels];
        }
        labels.width = width;
        labels.xPlacement = NSGridCellPlacementTrailing;
        [grid columnAtIndex:1].xPlacement = NSGridCellPlacementFill;
        for (size_t i = 0; i < s.fields.size(); ++i)
            if (pixels(s.fields[i].common.width))
                [grid cellAtColumnIndex:1 rowIndex:i].xPlacement = NSGridCellPlacementLeading;
        // Let controls keep their intrinsic height when the form grows new rows.
        [grid setContentHuggingPriority:NSLayoutPriorityDefaultLow
                         forOrientation:NSLayoutConstraintOrientationVertical];
        if (n.common.handle) add<control<widget>>(n, grid);
        return grid;
    }
    NSView* make(const node&, const spec::buttons& s, bool)
    {
        auto* row = stack();
        [row addArrangedSubview:[NSView new]];
        for (bool primary : {false, true})
            for (auto& item : s.buttons)
            {
                auto role = item.role;
                if (primary != (role == dialog_role::ok || role == dialog_role::yes)) continue;
                auto* button =
                    [NSButton buttonWithTitle:item.text.empty() ? stock(role) : title(item.text)
                                       target:nil
                                       action:nil];
                [button.widthAnchor constraintGreaterThanOrEqualToConstant:80].active = YES;
                if (primary) button.keyEquivalent = @"\r";
                if (role == dialog_role::cancel || role == dialog_role::close)
                    button.keyEquivalent = @"\033";
                auto& w = add<cocoa_button>(item, button);
                if (!item.on_click) w.on_click([this, role] { [win finish:role]; });
                [row addArrangedSubview:button];
            }
        return row;
    }
    template <class T>
    NSView* make(const node& n, const T&, bool)
    {
        throw std::runtime_error("Unsupported Cocoa widget " + std::to_string(n.spec.index()));
    }
    build_sink& sink_;
    float row_height_;
    __weak NSWindow* parent_ = nil;
    NSMutableDictionary<NSString*, NSHashTable<NSGridColumn*>*>* form_groups_ =
        [NSMutableDictionary new];
    widget_list widgets_;
    widget_list* owner_ = &widgets_;
    std::function<void()> destroyed_;
};
}  // namespace rap::cocoa

@interface RAPApplicationDelegate : NSObject <NSApplicationDelegate>
@end
@implementation RAPApplicationDelegate
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender
{
    // Give each window its usual chance to save or veto the close. The
    // last window's normal close handler can finish its work before quit.
    bool closed = false;
    for (NSWindow* w in sender.windows)
    {
        if (![w isKindOfClass:RAPWindow.class] || (!w.visible && !w.miniaturized)) continue;
        if (w.attachedSheet || w.sheetParent) return NSTerminateCancel;
        [w performClose:nil];
        if (w.visible || w.miniaturized) return NSTerminateCancel;
        closed = true;
    }
    if (!closed) [sender stop:nil];
    return NSTerminateCancel;
}
- (void)applicationDidFinishLaunching:(NSNotification*)note
{
    if (!getenv("RAPPORT_NO_ACTIVATE")) [NSApp activate];
}
@end

namespace rap::cocoa
{
static RAPWindow* handle(window* w)
{
    return w ? static_cast<cocoa_window*>(w)->win : nil;
}

class cocoa_backend final : public backend
{
public:
    static backend* create(int*, char**, const look_options& look)
    {
        if (!NSThread.isMainThread) return nullptr;
        @autoreleasepool
        {
            [NSApplication sharedApplication];
            [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
            auto* result = new cocoa_backend;
            NSApp.delegate = result->delegate;
            install_menu();
            result->row_height = look.row_height;
            result->set_color_scheme(look.color_scheme);
            return result;
        }
    }
    ~cocoa_backend()
    {
        NSApp.delegate = nil;
        queue.reset();
    }
    std::string_view name() const override { return "cocoa"; }
    std::unique_ptr<window> create_window(const window_spec& spec, window* parent,
                                          build_sink& sink) override
    {
        @autoreleasepool
        {
            return std::make_unique<cocoa_window>(spec, handle(parent), sink, row_height);
        }
    }
    int run() override
    {
        @autoreleasepool
        {
            if (!quitting) [NSApp run];
        }
        // A startup prompt can run its own loop before the main window.
        quitting = false;
        return std::exchange(code, 0);
    }
    void quit(int status) override
    {
        quitting = true;
        code = status;
        [NSApp stop:nil];
        // stop: only takes effect at the next event, including when called by a timer.
        [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                            location:NSZeroPoint
                                       modifierFlags:0
                                           timestamp:0
                                        windowNumber:0
                                             context:nil
                                             subtype:0
                                               data1:0
                                               data2:0]
                 atStart:NO];
    }
    void set_color_scheme(color_scheme c) override
    {
        if (auto theme = sys::env("RAPPORT_THEME"))
        {
            if (*theme == "dark") c = color_scheme::dark;
            if (*theme == "light") c = color_scheme::light;
        }
        NSApp.appearance =
            c == color_scheme::system
                ? nil
                : [NSAppearance appearanceNamed:c == color_scheme::dark ? NSAppearanceNameDarkAqua
                                                                        : NSAppearanceNameAqua];
    }
    void post(std::function<void()> f) override
    {
        // The backend owns pending callbacks, GCD only holds a weak reference.
        std::weak_ptr<pending> weak = queue;
        {
            std::lock_guard guard(queue->mutex);
            queue->items.push_back(std::move(f));
        }
        dispatch_async(dispatch_get_main_queue(), ^{
          if (auto q = weak.lock())
          {
              std::function<void()> fn;
              {
                  std::lock_guard guard(q->mutex);
                  fn = std::move(q->items.front());
                  q->items.pop_front();
              }
              fn();
          }
        });
    }
    subscription timer(int ms, bool repeat, std::function<void()> fn) override
    {
        auto* timer = [NSTimer timerWithTimeInterval:ms / 1000.
                                             repeats:repeat
                                               block:^(NSTimer*) {
                                                 fn();
                                               }];
        [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
        return subscription([timer] { [timer invalidate]; });
    }
    void message(window* parent, const message_spec& m,
                 std::function<void(dialog_role)> done) override
    {
        auto* alert = [NSAlert new];
        alert.messageText = str(m.title);
        alert.informativeText = str(m.detail.empty() ? m.text : m.text + "\n\n" + m.detail);
        alert.alertStyle = m.icon == message_spec::icon::error     ? NSAlertStyleCritical
                           : m.icon == message_spec::icon::warning ? NSAlertStyleWarning
                                                                   : NSAlertStyleInformational;
        auto roles = m.buttons;
        for (auto role : roles) [alert addButtonWithTitle:stock(role)];
        auto complete = ^(NSModalResponse response) {
          size_t index = response - NSAlertFirstButtonReturn;
          if (done) done(index < roles.size() ? roles[index] : dialog_role::cancel);
        };
        if (parent)
            [alert beginSheetModalForWindow:handle(parent) completionHandler:complete];
        else
            post([alert, complete] { complete([alert runModal]); });
    }
    void choose_files(window* parent, const file_dialog_spec& spec,
                      std::function<void(std::vector<std::string>)> done) override
    {
        using mode = enum file_dialog_spec::mode;
        NSSavePanel* panel;
        if (spec.mode == mode::save)
            panel = NSSavePanel.savePanel;
        else
        {
            auto* open = NSOpenPanel.openPanel;
            open.canChooseDirectories = spec.mode == mode::folder;
            open.canChooseFiles = !open.canChooseDirectories;
            open.allowsMultipleSelection = spec.mode == mode::open_many;
            panel = open;
        }
        panel.title = str(spec.title);
        if (!spec.initial_path.empty())
            panel.directoryURL = [NSURL fileURLWithPath:str(spec.initial_path)];
        auto complete = ^(NSModalResponse response) {
          std::vector<std::string> paths;
          if (response == NSModalResponseOK)
          {
              NSArray<NSURL*>* urls = [panel isKindOfClass:NSOpenPanel.class]
                                          ? ((NSOpenPanel*)panel).URLs
                                          : @[ panel.URL ];
              for (NSURL* url in urls) paths.emplace_back(url.fileSystemRepresentation);
          }
          done(std::move(paths));
        };
        if (parent)
            [panel beginSheetModalForWindow:handle(parent) completionHandler:complete];
        else
            [panel beginWithCompletionHandler:complete];
    }
    void print(window*, print_job job) override
    {
        if (job.done) job.done(false, "Printing is unavailable in the Cocoa preview.");
    }
    void set_clipboard(const std::string& text) override
    {
        auto* pb = NSPasteboard.generalPasteboard;
        [pb clearContents];
        [pb setString:str(text) forType:NSPasteboardTypeString];
    }
    void read_clipboard_text(std::function<void(std::optional<std::string>)> done) override
    {
        auto* text = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
        done(text ? std::optional<std::string>(text.UTF8String) : std::nullopt);
    }
    void set_clipboard_image(int w, int h, pixel_format fmt, const uint8_t* data,
                             size_t stride) override
    {
        bitmap img(w, h, fmt, data, stride);
        auto* pb = NSPasteboard.generalPasteboard;
        [pb clearContents];
        [pb writeObjects:@[ img.value ]];
    }
    void read_clipboard_image(std::function<void(std::optional<sys::decoded_image>)> done) override
    {
        auto* data = [NSPasteboard.generalPasteboard dataForType:NSPasteboardTypeTIFF];
        if (!data) data = [NSPasteboard.generalPasteboard dataForType:NSPasteboardTypePNG];
        done(data ? sys::decode_image({static_cast<const uint8_t*>(data.bytes), data.length})
                  : std::nullopt);
    }
    std::unique_ptr<rap::image> create_image(int w, int h, pixel_format fmt, const uint8_t* data,
                                             size_t stride) override
    {
        if (w <= 0 || h <= 0 || !data || stride < size_t(w) * 4) return {};
        return std::make_unique<bitmap>(w, h, fmt, data, stride);
    }
    bool save_snapshot(window* w, const std::string& path) override
    {
        NSWindow* target = handle(w);
        if (!target)
            for (NSWindow* candidate in NSApp.orderedWindows)
                if ([candidate isKindOfClass:RAPWindow.class])
                {
                    target = candidate;
                    break;
                }
        auto* content = target.contentView;
        if (!content) return false;
        [content layoutSubtreeIfNeeded];
        auto* rep = [content bitmapImageRepForCachingDisplayInRect:content.bounds];
        [content cacheDisplayInRect:content.bounds toBitmapImageRep:rep];
        // The standard window background is behind the content view.
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext =
            [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
        [NSColor.windowBackgroundColor setFill];
        NSRectFillUsingOperation(content.bounds, NSCompositingOperationDestinationOver);
        [NSGraphicsContext restoreGraphicsState];
        return [[rep representationUsingType:NSBitmapImageFileTypePNG
                                  properties:@{}] writeToFile:str(path) atomically:YES];
    }
    void set_busy(bool) override {}

private:
    float row_height = 0;
    RAPApplicationDelegate* delegate = [RAPApplicationDelegate new];
    struct pending
    {
        std::mutex mutex;
        std::deque<std::function<void()>> items;
    };
    std::shared_ptr<pending> queue = std::make_shared<pending>();
    int code = 0;
    bool quitting = false;
};
}  // namespace rap::cocoa

RAPPORT_BACKEND_ENTRY(cocoa, rap::cocoa::cocoa_backend)
