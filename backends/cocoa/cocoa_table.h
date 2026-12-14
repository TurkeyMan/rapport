// Text columns for rapport-demo. The model remains owned by the application.
@interface RAPTable : NSObject <NSTableViewDataSource, NSTableViewDelegate>
{
@public
    list_model* model;
    std::function<void()> selectionChanged;
    std::function<void(size_t)> activated;
    std::function<void(size_t, sort_order)> sorted;
}
@end
@implementation RAPTable
- (NSInteger)numberOfRowsInTableView:(NSTableView*)table
{
    return model ? model->row_count() : 0;
}
- (NSView*)tableView:(NSTableView*)table
    viewForTableColumn:(NSTableColumn*)column
                   row:(NSInteger)row
{
    NSTextField* field = [table makeViewWithIdentifier:column.identifier owner:nil];
    if (!field)
    {
        field = [NSTextField labelWithString:@""];
        field.identifier = column.identifier;
    }
    field.stringValue = str(model->text(row, column.identifier.integerValue));
    return field;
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

namespace rap::cocoa
{
class cocoa_table final : public control<list, NSScrollView>, public list_observer
{
public:
    cocoa_table(NSScrollView* scroll, const spec::list& s)
        : control(scroll)
    {
        table.dataSource = source;
        table.delegate = source;
        table.target = source;
        table.doubleAction = @selector(activate:);
        table.allowsMultipleSelection = s.selection == selection_mode::multi;
        if (!s.headers) table.headerView = nil;
        if (s.row_height) table.rowHeight = *s.row_height;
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
    void model_reset() override { [table reloadData]; }
    void rows_inserted(size_t, size_t) override { model_reset(); }
    void rows_removed(size_t, size_t) override { model_reset(); }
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
        return [table rectOfRow:row].origin.y - table.visibleRect.origin.y;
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
            columns[i].width = widths[i];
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
    // Advanced list interactions are outside the text-only demo.
    void on_context_menu(std::function<menu(std::optional<size_t>)>) override {}
    void on_header_menu(std::function<menu(size_t)>) override {}
    void on_cell_context_menu(std::function<menu(size_t, size_t, point_f)>) override {}
    void on_reorder(reorder_fn) override {}
    void on_reorder_or_copy(reorder_copy_fn, unsigned) override {}
    void set_reorderable(bool) override {}
    void on_cell_drag(cell_drag) override {}
    void on_drag_out(drag_out) override {}
    void on_drop_in(drop_in) override {}

private:
    NSTableView* table = [NSTableView new];
    RAPTable* source = [RAPTable new];
    std::vector<NSTableColumn*> columns;
};
}  // namespace rap::cocoa
