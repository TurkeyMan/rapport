// Each menu owns its actions for the duration of tracking. Rebuild it at
// open time so enabled states and checkmarks follow the current selection.
@interface RAPMenuItem : NSMenuItem
{
@public
    std::function<void()> invoke;
    bool available;
}
@end
@implementation RAPMenuItem
- (BOOL)validateMenuItem:(NSMenuItem*)sender
{
    return available;
}
- (void)choose:(id)sender
{
    if (auto f = invoke) f();
}
@end

namespace rap::cocoa
{
// Shared menus describe the primary modifier as Ctrl. On the Mac the
// Find Next/Previous equivalents are Command-G and Shift-Command-G.
static void equivalent(NSMenuItem* item, std::string_view hint)
{
    NSEventModifierFlags flags = 0;
    if (hint.starts_with("Ctrl+"))
    {
        flags |= NSEventModifierFlagCommand;
        hint.remove_prefix(5);
    }
    if (hint.starts_with("Shift+"))
    {
        flags |= NSEventModifierFlagShift;
        hint.remove_prefix(6);
    }
    if (hint == "F3")
    {
        flags |= NSEventModifierFlagCommand;
        hint = "G";
    }
    if (hint.size() != 1 || !flags) return;
    item.keyEquivalent = str(std::string(hint)).lowercaseString;
    item.keyEquivalentModifierMask = flags;
}

static NSMenu* make_menu(const menu& items, bool bar = false)
{
    auto* result = [NSMenu new];
    result.autoenablesItems = NO;
    for (const auto& item : items)
    {
        if (item.is_separator())
        {
            [result addItem:NSMenuItem.separatorItem];
            continue;
        }
        auto* entry = [[RAPMenuItem alloc] initWithTitle:title(item.label)
                                                  action:@selector(choose:)
                                           keyEquivalent:@""];
        entry.target = entry;
        entry->invoke = item.action;
        entry->available = item.enabled;
        entry.enabled = item.enabled;
        if (bar) equivalent(entry, item.shortcut);
        entry.image = symbol(item.icon);
        if (item.checked.value_or(false)) entry.state = NSControlStateValueOn;
        if (!item.children.empty()) entry.submenu = make_menu(item.children, bar);
        [result addItem:entry];
    }
    return result;
}

static void popup(NSButton* b, const std::function<menu()>& callback)
{
    if (auto f = callback)
        [make_menu(f())
            popUpMenuPositioningItem:nil
                          atLocation:NSMakePoint(0, b.isFlipped ? b.bounds.size.height : 0)
                              inView:b];
}

class cocoa_menu_button final : public control<menu_button, NSButton>
{
public:
    cocoa_menu_button(NSButton* b, const spec::menu_button& s)
        : control(b)
    {
        [b setButtonType:NSButtonTypeMomentaryPushIn];
        b.bezelStyle = NSBezelStylePush;
        b.lineBreakMode = NSLineBreakByTruncatingMiddle;
        set_icon(s.icon);
        set_pushed(s.pushed);
    }
    void set_text(const std::string& s) override { view.title = str(s); }
    void set_icon(const icon& i) override
    {
        view.image = symbol(i)
                         ?: [NSImage imageWithSystemSymbolName:@"chevron.down"
                                      accessibilityDescription:nil];
        view.imagePosition = i ? NSImageLeft : NSImageRight;
    }
    void set_pushed(bool on) override
    {
        view.contentTintColor = on ? NSColor.controlAccentColor : nil;
    }
    void on_menu(std::function<menu()> f) override
    {
        connect(view, [this, f] { popup(view, f); });
    }
};

class cocoa_entry_action final : public entry_action
{
public:
    cocoa_entry_action(const spec::entry_action& s)
    {
        button.bordered = NO;
        button.bezelStyle = NSBezelStyleToolbar;
        button.target = action;
        button.action = @selector(invoke:);
        set_icon(s.icon);
        set_tooltip(s.tooltip);
        [button.widthAnchor constraintEqualToConstant:24].active = YES;
        if (s.on_menu)
            on_menu(s.on_menu);
        else
            action->perform = s.on_click;
        if (s.bind) *s.bind = this;
    }
    void set_icon(const icon& i) override
    {
        button.image = i.name == "edit-find-symbolic"
                           ? [NSImage imageWithSystemSymbolName:@"line.3.horizontal.decrease.circle"
                                       accessibilityDescription:nil]
                           : symbol(i);
    }
    void set_tooltip(const std::string& t) override
    {
        button.toolTip = str(t);
        [button setAccessibilityLabel:str(t)];
    }
    void set_checked(bool value) override
    {
        checked_ = value;
        button.contentTintColor = value ? NSColor.controlAccentColor : nil;
    }
    bool checked() const override { return checked_; }
    void set_enabled(bool enabled) override { button.enabled = enabled; }
    void on_menu(std::function<menu()> f) override
    {
        action->perform = [this, f] { popup(button, f); };
    }
    NSButton* button = [NSButton new];

private:
    RAPAction* action = [RAPAction new];
    bool checked_ = false;
};

class cocoa_entry final : public control<entry, NSTextField>
{
public:
    cocoa_entry(NSTextField* field, const spec::entry& s)
        : control(field)
    {
        connect(field, {});
        field.delegate = action;
        field.usesSingleLineMode = YES;
        field.cell.sendsActionOnEndEditing = NO;
        set_text(s.text);
        set_placeholder(s.placeholder);
        if ([field isKindOfClass:NSSearchField.class])
            [(NSSearchField*)field setSendsWholeSearchString:YES];
    }
    NSView* with_actions(const spec::entry& s)
    {
        if (s.actions.empty()) return view;
        auto* row = [NSStackView new];
        row.spacing = 5;
        // The action buttons live outside the field. Leave room for the
        // search glyph, editable text and the clear button between them.
        [view.widthAnchor constraintGreaterThanOrEqualToConstant:pixels(16_ch)].active = YES;
        row.alignment = NSLayoutAttributeCenterY;
        [row addArrangedSubview:view];
        [view setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
        [view setContentCompressionResistancePriority:200
                                       forOrientation:NSLayoutConstraintOrientationHorizontal];
        for (auto& item : s.actions)
        {
            auto& a = actions.emplace_back(std::make_unique<cocoa_entry_action>(item));
            if (item.leading)
                [row insertArrangedSubview:a->button atIndex:0];
            else
                [row addArrangedSubview:a->button];
        }
        return row;
    }
    std::string text() const override { return view.stringValue.UTF8String; }
    void set_text(const std::string& s) override { view.stringValue = str(s); }
    void set_placeholder(const std::string& s) override { view.placeholderString = str(s); }
    void set_read_only(bool ro) override { view.editable = !ro; }
    void set_frame(bool framed) override { view.bezeled = framed; }
    bool has_focus() const override { return view.currentEditor != nil; }
    void on_changed(std::function<void(const std::string&)> f) override
    {
        action->changed = [this, f]
        {
            if (f) f(text());
        };
    }
    void on_activate(std::function<void()> f) override { action->perform = std::move(f); }

private:
    std::vector<std::unique_ptr<cocoa_entry_action>> actions;
};

class cocoa_dropdown final : public control<drop_down, NSPopUpButton>
{
public:
    using control::control;
    void set_items(std::vector<std::string> items) override
    {
        [view removeAllItems];
        for (auto& item : items) [view addItemWithTitle:str(item)];
    }
    int current() const override { return int(view.indexOfSelectedItem); }
    void set_current(int index) override { [view selectItemAtIndex:index]; }
    void on_changed(std::function<void(int)> f) override
    {
        connect(view,
                [this, f]
                {
                    if (f) f(current());
                });
    }
};

class cocoa_progress final : public control<progress_bar, NSProgressIndicator>
{
public:
    using control::control;
    void set_fraction(float fraction) override
    {
        [view stopAnimation:nil];
        view.indeterminate = NO;
        view.doubleValue = fraction * view.maxValue;
    }
    void pulse() override
    {
        view.indeterminate = YES;
        [view startAnimation:nil];
    }
};

class cocoa_date final : public control<date_picker, NSDatePicker>
{
public:
    using control::control;
    rap::date date() const override
    {
        auto* c = [NSCalendar.currentCalendar
            components:NSCalendarUnitYear | NSCalendarUnitMonth | NSCalendarUnitDay
              fromDate:view.dateValue];
        return {int(c.year), int(c.month), int(c.day)};
    }
    void set_date(rap::date d) override
    {
        auto* c = [NSDateComponents new];
        c.year = d.year;
        c.month = d.month;
        c.day = d.day;
        if (auto* value = [NSCalendar.currentCalendar dateFromComponents:c]) view.dateValue = value;
    }
    void on_changed(std::function<void(rap::date)> f) override
    {
        connect(view,
                [this, f]
                {
                    if (f) f(date());
                });
    }
};
}  // namespace rap::cocoa
