// Resolve the row as AppKit draws it. View reuse and inserting a batch of
// rows can both change the row underneath a cell. Never keep the model in
// the cell -- detaching the data source also detaches every visible cell.
@class RAPTable;
@interface RAPPaintedCell : NSView
@property(weak) NSTableView* table;
@end

@interface RAPRow : NSTableRowView
@end
@implementation RAPRow
- (void)drawSelectionInRect:(NSRect)dirty
{
    [[NSColor.controlAccentColor colorWithAlphaComponent:self.emphasized ? 0.24 : 0.15] setFill];
    NSRectFillUsingOperation(dirty, NSCompositingOperationSourceOver);
}
@end

static NSPasteboardType const rowType = @"org.rapport.rows";

static NSPasteboardType dragType(const std::string& mime)
{
    if (mime == "text/plain") return NSPasteboardTypeString;
    return [UTType typeWithMIMEType:str(mime)].identifier ?: str(mime);
}

@interface RAPTable : NSObject <NSTableViewDataSource, NSTableViewDelegate>
{
@public
    list_model* model;
    bool reorderable;
    unsigned copyKeys;
    list::reorder_fn reorder;
    list::reorder_copy_fn reorderCopy;
    list::cell_drag cellDrag;
    list::drag_out outgoing;
    list::drop_in incoming;
    std::optional<list::cell_drag_start> label;
    std::vector<size_t> dragged;
    std::vector<rap::column> columns;
    bool soft, selectable, checkboxes;
    std::function<void()> selectionChanged;
    std::function<void(size_t)> activated;
    std::function<void(size_t, sort_order)> sorted;
    std::function<menu(std::optional<size_t>)> rowMenu;
    std::function<menu(size_t, size_t, point_f)> cellMenu;
    std::function<menu(size_t)> headerMenu;
}
@end

@implementation RAPPaintedCell
- (BOOL)isFlipped
{
    return YES;
}
- (void)viewDidChangeEffectiveAppearance
{
    [super viewDidChangeEffectiveAppearance];
    self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty
{
    NSTableView* table = self.table;
    auto* source = (RAPTable*)table.dataSource;
    NSInteger row = [table rowForView:self];
    if (!source || !source->model || row < 0 || size_t(row) >= source->model->row_count()) return;
    cocoa_painter p(self.window.backingScaleFactor ?: 1);
    NSRectClip(self.bounds);
    source->model->paint(row, self.identifier.integerValue, p,
                         {dimensions(self.bounds.size), bool([table isRowSelected:row]),
                          table.window.firstResponder == table});
}
@end

// A list and an outline share the same optional checkbox and file icon.
// Resolve the row from the button on click, as AppKit reuses these cells.
@interface RAPItemCell : NSTableCellView
@property(strong) NSButton* check;
- (void)configure:(NSString*)text
            image:(NSImage*)image
            check:(std::optional<check_state>)state
           target:(id)target;
@end
@implementation RAPItemCell
- (void)configure:(NSString*)text
            image:(NSImage*)image
            check:(std::optional<check_state>)state
           target:(id)target
{
    if (!self.textField)
    {
        auto* field = [NSTextField labelWithString:@""];
        field.lineBreakMode = NSLineBreakByTruncatingTail;
        [self addSubview:field];
        self.textField = field;
    }
    self.textField.stringValue = text;
    if (state)
    {
        if (!_check)
        {
            _check = [NSButton checkboxWithTitle:@"" target:target action:@selector(toggle:)];
            _check.controlSize = NSControlSizeSmall;
            [self addSubview:_check];
        }
        set_check_state(_check, *state);
        [_check setAccessibilityLabel:text];
    }
    _check.hidden = !state;
    if (image && !self.imageView)
    {
        auto* icon = [NSImageView new];
        [self addSubview:icon];
        self.imageView = icon;
    }
    self.imageView.image = image;
    self.needsLayout = YES;
}
- (void)layout
{
    [super layout];
    CGFloat x = 2, y = floor((NSHeight(self.bounds) - 16) / 2);
    if (_check && !_check.hidden)
    {
        _check.frame = NSMakeRect(x, y, 18, 16);
        x += 21;
    }
    if (self.imageView.image)
    {
        self.imageView.frame = NSMakeRect(x, y, 16, 16);
        x += 20;
    }
    self.textField.frame = NSMakeRect(x, y, MAX(0, NSWidth(self.bounds) - x), 16);
}
@end

@implementation RAPTable
// One pasteboard item for the whole selection. Keep row indexes local to
// this table. Other windows and processes see only the formats offered by
// the application, never indexes supplied by another process.
- (id<NSPasteboardWriting>)tableView:(NSTableView*)table pasteboardWriterForRow:(NSInteger)row
{
    if (!model || row < 0 || size_t(row) >= model->row_count()) return nil;
    NSIndexSet* rows = table.selectedRowIndexes;
    if (label || ![rows containsIndex:row]) rows = [NSIndexSet indexSetWithIndex:row];
    if (row != rows.firstIndex) return nil;
    dragged.clear();
    for (NSUInteger i = rows.firstIndex; i != NSNotFound; i = [rows indexGreaterThanIndex:i])
        dragged.push_back(i);
    auto* item = [NSPasteboardItem new];
    if (label || (reorderable && (reorder || reorderCopy)))
        [item setString:label ? str(label->label) : @"" forType:rowType];
    if (!label && outgoing.begin)
        if (auto offer = outgoing.begin(dragged))
            for (auto& [mime, bytes] : offer->formats)
                [item setData:[NSData dataWithBytes:bytes.data() length:bytes.size()]
                      forType:dragType(mime)];
    return item.types.count ? item : nil;
}

- (void)tableView:(NSTableView*)table
    draggingSession:(NSDraggingSession*)session
       endedAtPoint:(NSPoint)point
          operation:(NSDragOperation)operation
{
    dragged.clear();
    label.reset();
}

- (NSDragOperation)tableView:(NSTableView*)table
                        drag:(id<NSDraggingInfo>)info
                         row:(NSInteger)row
                   operation:(NSTableViewDropOperation)op
                      accept:(BOOL)accept
{
    if (!model) return NSDragOperationNone;
    const size_t count = model->row_count();
    bool local = info.draggingSource == table;
    if (local && (dragged.empty() || dragged.back() >= count)) return NSDragOperationNone;
    NSPoint point = [table convertPoint:info.draggingLocation fromView:nil];
    if (local && label)
    {
        row = [table rowAtPoint:point];
        if (row < 0 || size_t(row) >= count || !cellDrag.drop ||
            (cellDrag.can_drop && !cellDrag.can_drop(dragged.front(), row, label->data)))
            return NSDragOperationNone;
        if (accept)
        {
            auto drop = cellDrag.drop;
            drop(dragged.front(), row, std::string(label->data));
        }
        else
            [table setDropRow:row dropOperation:NSTableViewDropOn];
        return NSDragOperationMove;
    }
    // AppKit suggests dropping on the row in its middle third. For a
    // sequence of commits the destination is always an insertion point.
    if (row < 0 || size_t(row) > count) return NSDragOperationNone;
    if (op == NSTableViewDropOn && size_t(row) < count && point.y >= NSMidY([table rectOfRow:row]))
        ++row;
    if (!accept) [table setDropRow:row dropOperation:NSTableViewDropAbove];
    if (local)
    {
        if (!reorderable || (!reorder && !reorderCopy)) return NSDragOperationNone;
        bool copy = reorderCopy && copyKeys &&
                    (key_modifiers(NSEvent.modifierFlags) & copyKeys) == copyKeys;
        if (accept)
        {
            auto rows = dragged;
            bool ok = reorderCopy
                          ? reorderCopy(rows, row, copy ? drop_action::copy : drop_action::move)
                          : reorder(rows, row);
            if (!ok) return NSDragOperationNone;
        }
        return copy ? NSDragOperationCopy : NSDragOperationMove;
    }
    if (!incoming.drop) return NSDragOperationNone;
    for (auto& type : incoming.types)
    {
        NSPasteboardType native = dragType(type);
        if (![info.draggingPasteboard.types containsObject:native]) continue;
        if (incoming.can_drop && !incoming.can_drop(row, type)) return NSDragOperationNone;
        if (accept)
        {
            NSData* bytes = [info.draggingPasteboard dataForType:native];
            if (!bytes ||
                !incoming.drop(row, type, std::string((const char*)bytes.bytes, bytes.length)))
                return NSDragOperationNone;
        }
        return NSDragOperationCopy;
    }
    return NSDragOperationNone;
}
- (NSDragOperation)tableView:(NSTableView*)table
                validateDrop:(id<NSDraggingInfo>)info
                 proposedRow:(NSInteger)row
       proposedDropOperation:(NSTableViewDropOperation)op
{
    return [self tableView:table drag:info row:row operation:op accept:NO];
}
- (BOOL)tableView:(NSTableView*)table
       acceptDrop:(id<NSDraggingInfo>)info
              row:(NSInteger)row
    dropOperation:(NSTableViewDropOperation)op
{
    return [self tableView:table drag:info row:row operation:op accept:YES] != NSDragOperationNone;
}
- (NSInteger)numberOfRowsInTableView:(NSTableView*)table
{
    return model ? model->row_count() : 0;
}
- (BOOL)tableView:(NSTableView*)table shouldSelectRow:(NSInteger)row
{
    return selectable;
}
- (NSTableRowView*)tableView:(NSTableView*)table rowViewForRow:(NSInteger)row
{
    if (!soft) return nil;
    auto* view = (RAPRow*)[table makeViewWithIdentifier:@"softRow" owner:nil] ?: [RAPRow new];
    view.identifier = @"softRow";
    return view;
}
- (NSView*)tableView:(NSTableView*)table
    viewForTableColumn:(NSTableColumn*)column
                   row:(NSInteger)row
{
    if (!model || row < 0 || size_t(row) >= model->row_count()) return nil;
    size_t col = column.identifier.integerValue;
    auto& spec = columns[col];
    NSString* text = str(model->text(row, col));
    NSView* reused = [table makeViewWithIdentifier:column.identifier owner:nil];
    if (spec.painted)
    {
        auto* cell = (RAPPaintedCell*)reused ?: [RAPPaintedCell new];
        cell.identifier = column.identifier;
        cell.table = table;
        cell.needsDisplay = YES;
        [cell setAccessibilityElement:YES];
        [cell setAccessibilityRole:NSAccessibilityStaticTextRole];
        [cell setAccessibilityLabel:text];
        return cell;
    }
    auto icon = model->icon(row, col);
    bool box = checkboxes && col == 0;
    auto* item = (RAPItemCell*)reused ?: [RAPItemCell new];
    item.identifier = column.identifier;
    [item configure:text
              image:symbol(icon)
              check:(box ? std::optional(model->checked(row)) : std::nullopt)target:self];
    auto* field = item.textField;

    field.lineBreakMode = NSLineBreakByTruncatingTail;
    field.alignment = spec.align == align::end      ? NSTextAlignmentRight
                      : spec.align == align::center ? NSTextAlignmentCenter
                                                    : NSTextAlignmentLeft;
    auto style = model->style(row, col);
    field.font = attributes(style)[NSFontAttributeName];
    field.textColor = style.fg ? native(*style.fg) : NSColor.labelColor;
    return item;
}
- (void)toggle:(NSButton*)button
{
    auto* table = (NSTableView*)[button enclosingScrollView].documentView;
    NSInteger row = [table rowForView:button];
    if (model && row >= 0 && size_t(row) < model->row_count()) model->toggle_checked(row);
}
- (void)tableViewSelectionDidChange:(NSNotification*)note
{
    if (auto f = selectionChanged) f();
}
- (void)activate:(NSTableView*)table
{
    if (auto f = activated; f && table.clickedRow >= 0) f(table.clickedRow);
}
- (void)tableView:(NSTableView*)table didClickTableColumn:(NSTableColumn*)column
{
    if (auto f = sorted)
        f(column.identifier.integerValue, [table indicatorImageInTableColumn:column] ==
                                                  [NSImage imageNamed:@"NSAscendingSortIndicator"]
                                              ? sort_order::descending
                                              : sort_order::ascending);
}
@end

@interface RAPList : NSTableView
@end
@implementation RAPList
- (void)mouseDown:(NSEvent*)event
{
    auto* source = (RAPTable*)self.dataSource;
    if (source && source->cellDrag.begin)
    {
        source->label.reset();
        NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
        NSInteger row = [self rowAtPoint:p], col = [self columnAtPoint:p];
        if (row >= 0 && col >= 0)
        {
            auto rect = [self frameOfCellAtColumn:col row:row];
            source->label =
                source->cellDrag.begin(row, self.tableColumns[col].identifier.integerValue,
                                       {float(p.x - rect.origin.x), float(p.y - rect.origin.y)});
            if (source->label && self.numberOfSelectedRows > 1)
                [self selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
        }
    }
    [super mouseDown:event];
}
- (NSMenu*)menuForEvent:(NSEvent*)event
{
    auto* source = (RAPTable*)self.dataSource;
    if (!source) return nil;
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    NSInteger r = [self rowAtPoint:p], c = [self columnAtPoint:p];
    if (r >= 0 && ![self isRowSelected:r])
        [self selectRowIndexes:[NSIndexSet indexSetWithIndex:r] byExtendingSelection:NO];
    if (r >= 0 && c >= 0 && source->cellMenu)
    {
        NSRect rect = [self frameOfCellAtColumn:c row:r];
        return make_menu(
            source->cellMenu(r, self.tableColumns[c].identifier.integerValue,
                             {float(p.x - rect.origin.x), float(p.y - rect.origin.y)}));
    }
    if (source->rowMenu)
        return make_menu(source->rowMenu(r < 0 ? std::nullopt : std::optional<size_t>(r)));
    return nil;
}
- (void)keyDown:(NSEvent*)event
{
    auto* source = (RAPTable*)self.dataSource;
    if (source && source->checkboxes && source->model && self.selectedRow >= 0 &&
        key_pressed(event).key == key::space)
    {
        source->model->toggle_checked(self.selectedRow);
        return;
    }
    if (source && source->activated && self.selectedRow >= 0 &&
        key_pressed(event).key == key::enter)
    {
        auto f = source->activated;
        f(self.selectedRow);
        return;
    }
    [super keyDown:event];
}
@end

@interface RAPHeader : NSTableHeaderView
@end
@implementation RAPHeader
- (NSMenu*)menuForEvent:(NSEvent*)event
{
    auto* source = (RAPTable*)self.tableView.dataSource;
    NSInteger c = [self columnAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
    if (!source || !source->headerMenu || c < 0) return nil;
    return make_menu(source->headerMenu(self.tableView.tableColumns[c].identifier.integerValue));
}
@end

namespace rap::cocoa
{
class cocoa_table final : public control<list, NSScrollView>, public list_observer
{
public:
    cocoa_table(NSScrollView* scroll, const spec::list& s, float default_height)
        : control(scroll)
    {
        source->columns = s.columns;
        source->soft = s.soft_selection;
        source->checkboxes = s.checkboxes;
        source->selectable = s.selection != selection_mode::none;
        table.style = NSTableViewStylePlain;
        // No vertical gutters: graph strokes cross row boundaries.
        table.intercellSpacing = NSMakeSize(1, 0);
        table.usesAutomaticRowHeights = NO;
        table.columnAutoresizingStyle = NSTableViewUniformColumnAutoresizingStyle;
        table.dataSource = source;
        table.delegate = source;
        table.target = source;
        table.doubleAction = @selector(activate:);
        table.allowsMultipleSelection = s.selection == selection_mode::multi;
        table.headerView =
            s.headers ? [[RAPHeader alloc] initWithFrame:table.headerView.frame] : nil;
        if (auto h = s.row_height.value_or(default_height); h > 0)
            table.rowHeight = std::max(18.f, h);
        if (s.frame) scroll.borderType = NSBezelBorder;
        scroll.hasVerticalScroller = YES;
        scroll.hasHorizontalScroller = YES;
        for (auto& c : s.columns)
        {
            auto* col = [[NSTableColumn alloc] initWithIdentifier:@(columns.size()).stringValue];
            col.title = str(c.title);
            col.hidden = !c.visible;
            col.width = pixels(c.width, MAX(90, col.headerCell.cellSize.width + 16));
            col.resizingMask = c.stretch
                                   ? NSTableColumnAutoresizingMask | NSTableColumnUserResizingMask
                                   : NSTableColumnUserResizingMask;
            [table addTableColumn:col];
            columns.push_back(col);
        }
        scroll.documentView = table;
    }
    ~cocoa_table()
    {
        table.delegate = nil;
        table.dataSource = nil;
        if (source->model) source->model->remove_observer(this);
    }
    void set_model(list_model* m) override
    {
        if (source->model) source->model->remove_observer(this);
        source->model = m;
        if (m) m->add_observer(this);
        model_reset();
    }
    void focus() override { [table.window makeFirstResponder:table]; }
    void model_reset() override
    {
        source->dragged.clear();
        // A reset can put an entirely different item at the selected index.
        if (source->model && table.selectedRow >= 0) [table deselectAll:nil];
        [table reloadData];
    }
    void rows_inserted(size_t, size_t) override { [table reloadData]; }
    void rows_removed(size_t, size_t) override { [table reloadData]; }
    void rows_changed(size_t first, size_t count) override
    {
        [table
            reloadDataForRowIndexes:[NSIndexSet
                                        indexSetWithIndexesInRange:NSMakeRange(first, count)]
                      columnIndexes:[NSIndexSet
                                        indexSetWithIndexesInRange:NSMakeRange(0, columns.size())]];
    }
    std::vector<size_t> selection() const override
    {
        std::vector<size_t> result;
        auto* indexes = table.selectedRowIndexes;
        for (auto i = indexes.firstIndex; i != NSNotFound; i = [indexes indexGreaterThanIndex:i])
            result.push_back(i);
        return result;
    }
    std::optional<size_t> current() const override
    {
        if (table.selectedRow < 0) return {};
        return table.selectedRow;
    }
    void select(const std::vector<size_t>& rows) override
    {
        auto* indexes = [NSMutableIndexSet new];
        for (auto r : rows)
            if (r < size_t(table.numberOfRows)) [indexes addIndex:r];
        [table selectRowIndexes:indexes byExtendingSelection:NO];
    }
    void set_current(size_t row) override { select({row}); }
    void scroll_to(size_t row, scroll_align align) override
    {
        if (row >= size_t(table.numberOfRows)) return;
        [table.window.contentView layoutSubtreeIfNeeded];
        if (align == scroll_align::nearest)
        {
            [table scrollRowToVisible:row];
            return;
        }
        float space = table.visibleRect.size.height - [table rectOfRow:row].size.height;
        set_row_offset(row, align == scroll_align::start    ? 0
                            : align == scroll_align::center ? space / 2
                                                            : space);
    }
    std::optional<float> row_offset(size_t row) const override
    {
        if (row >= size_t(table.numberOfRows)) return {};
        [table.window.contentView layoutSubtreeIfNeeded];
        NSRect rect = [table rectOfRow:row];
        if (!NSIntersectsRect(rect, table.visibleRect)) return {};
        return rect.origin.y - table.visibleRect.origin.y;
    }
    void set_row_offset(size_t row, float offset) override
    {
        if (row < size_t(table.numberOfRows))
            [table scrollPoint:NSMakePoint(table.visibleRect.origin.x,
                                           [table rectOfRow:row].origin.y - offset)];
    }
    void set_sort_indicator(std::optional<size_t> index, sort_order order) override
    {
        auto name = order == sort_order::ascending ? @"NSAscendingSortIndicator"
                                                   : @"NSDescendingSortIndicator";
        for (size_t i = 0; i < columns.size(); ++i)
            [table setIndicatorImage:index == i ? [NSImage imageNamed:name] : nil
                       inTableColumn:columns[i]];
    }
    std::vector<float> column_widths() const override
    {
        std::vector<float> result;
        for (auto* c : columns) result.push_back(c.width);
        return result;
    }
    void set_column_widths(const std::vector<float>& widths) override
    {
        for (size_t i = 0; i < std::min(widths.size(), columns.size()); ++i)
            if (widths[i] > 0) columns[i].width = widths[i];
    }
    bool column_visible(size_t i) const override
    {
        return i < columns.size() && !columns[i].hidden;
    }
    void set_column_visible(size_t i, bool show) override
    {
        if (i < columns.size()) columns[i].hidden = !show;
    }
    std::vector<size_t> column_order() const override
    {
        std::vector<size_t> result;
        for (NSTableColumn* c in table.tableColumns) result.push_back(c.identifier.integerValue);
        return result;
    }
    void set_column_order(const std::vector<size_t>& order) override
    {
        if (!is_column_order(order, columns.size())) return;
        for (size_t i = 0; i < order.size(); ++i)
            [table moveColumn:[table columnWithIdentifier:columns[order[i]].identifier] toColumn:i];
    }
    void on_selection_changed(std::function<void()> f) override
    {
        source->selectionChanged = std::move(f);
    }
    void on_activate(std::function<void(size_t)> f) override { source->activated = std::move(f); }
    void on_sort_requested(std::function<void(size_t, sort_order)> f) override
    {
        source->sorted = std::move(f);
    }
    void on_context_menu(std::function<menu(std::optional<size_t>)> f) override
    {
        source->rowMenu = std::move(f);
    }
    void on_header_menu(std::function<menu(size_t)> f) override
    {
        source->headerMenu = std::move(f);
    }
    void on_cell_context_menu(std::function<menu(size_t, size_t, point_f)> f) override
    {
        source->cellMenu = std::move(f);
    }
    void on_reorder(reorder_fn f) override
    {
        source->reorder = std::move(f);
        set_reorderable(bool(source->reorder));
    }
    void on_reorder_or_copy(reorder_copy_fn f, unsigned keys) override
    {
        source->reorderCopy = std::move(f);
        source->copyKeys = keys;
        set_reorderable(bool(source->reorderCopy));
    }
    void set_reorderable(bool enabled) override
    {
        source->reorderable = enabled;
        update_drag();
    }
    void on_cell_drag(cell_drag f) override
    {
        source->cellDrag = std::move(f);
        update_drag();
    }
    void on_drag_out(drag_out f) override
    {
        source->outgoing = std::move(f);
        update_drag();
    }
    void on_drop_in(drop_in f) override
    {
        source->incoming = std::move(f);
        update_drag();
    }

private:
    void update_drag()
    {
        auto* types = [NSMutableArray array];
        if (source->reorderable || source->cellDrag.begin) [types addObject:rowType];
        for (auto& type : source->incoming.types) [types addObject:dragType(type)];
        [table registerForDraggedTypes:types];
        NSDragOperation external =
            source->outgoing.begin ? NSDragOperationCopy : NSDragOperationNone;
        [table setDraggingSourceOperationMask:external forLocal:NO];
        [table setDraggingSourceOperationMask:NSDragOperationMove | external |
                                              (source->reorderCopy ? NSDragOperationCopy
                                                                   : NSDragOperationNone)
                                     forLocal:YES];
    }
    NSTableView* table = [RAPList new];
    RAPTable* source = [RAPTable new];
    std::vector<NSTableColumn*> columns;
};
}  // namespace rap::cocoa
