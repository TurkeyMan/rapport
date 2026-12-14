// An AppKit view owns drawing and input. The C++ widget detaches its callbacks
// before the view can outlive the window.
@interface RAPCanvas : NSView
{
@public
    std::function<void(painter&, size_f)> paint;
    std::function<void(size_f)> resized;
    std::function<void(const frame_target&)> targetChanged;
    std::function<bool(const pointer_event&)> pointer;
    std::function<bool(const scroll_event&)> scroll;
    std::function<bool(const key_event&)> keyHandler;
    std::shared_ptr<const rap::image> frameImage;
    NSCursor* cursorShape;
    NSTrackingArea* tracking;
    BOOL focusable;
}
@end
@implementation RAPCanvas
- (BOOL)isFlipped
{
    return YES;
}
- (BOOL)acceptsFirstResponder
{
    return focusable;
}
- (CGFloat)scale
{
    return self.window.backingScaleFactor ?: 1;
}
- (frame_target)frameTarget
{
    NSSize s = [self convertSizeToBacking:self.bounds.size];
    return {int(lround(s.width)), int(lround(s.height)), float(self.scale)};
}
- (void)sizeChanged
{
    if (auto fn = resized) fn(dimensions(self.bounds.size));
    if (auto fn = targetChanged) fn(self.frameTarget);
    self.needsDisplay = YES;
}
- (void)setFrameSize:(NSSize)s
{
    auto old = self.frame.size;
    [super setFrameSize:s];
    if (!NSEqualSizes(old, s)) [self sizeChanged];
}
- (void)viewDidChangeBackingProperties
{
    [super viewDidChangeBackingProperties];
    [self sizeChanged];
}
- (void)viewDidChangeEffectiveAppearance
{
    [super viewDidChangeEffectiveAppearance];
    self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty
{
    cocoa_painter p(self.scale);
    if (auto img = frameImage)
    {
        float w = img->width(), h = img->height(), scale = self.scale;
        p.image(*img, {0, 0, w, h}, {0, 0, w / scale, h / scale});
    }
    if (auto fn = paint) fn(p, dimensions(self.bounds.size));
}
- (void)resetCursorRects
{
    if (cursorShape) [self addCursorRect:self.bounds cursor:cursorShape];
}
- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    if (tracking) [self removeTrackingArea:tracking];
    tracking = [[NSTrackingArea alloc]
        initWithRect:NSZeroRect
             options:NSTrackingInVisibleRect | NSTrackingMouseEnteredAndExited |
                     NSTrackingMouseMoved | NSTrackingActiveInKeyWindow
               owner:self
            userInfo:nil];
    [self addTrackingArea:tracking];
}
- (point_f)position:(NSEvent*)e
{
    auto p = [self convertPoint:e.locationInWindow fromView:nil];
    return {float(p.x), float(p.y)};
}
- (void)sendPointer:(NSEvent*)e type:(pointer_event_type)kind
{
    if (!pointer) return;
    int button = 0, clicks = 1;
    if (kind == pointer_event_type::press || kind == pointer_event_type::release)
    {
        button = e.buttonNumber == 1 ? 3 : e.buttonNumber == 2 ? 2 : int(e.buttonNumber + 1);
        clicks = int(e.clickCount);
    }
    auto fn = pointer;
    fn({kind, [self position:e], button, clicks, modifiers(e)});
}
- (void)mouseDown:(NSEvent*)e
{
    if (focusable) [self.window makeFirstResponder:self];
    [self sendPointer:e type:pointer_event_type::press];
}
- (void)mouseUp:(NSEvent*)e
{
    [self sendPointer:e type:pointer_event_type::release];
}
- (void)rightMouseDown:(NSEvent*)e
{
    [self mouseDown:e];
}
- (void)rightMouseUp:(NSEvent*)e
{
    [self mouseUp:e];
}
- (void)otherMouseDown:(NSEvent*)e
{
    [self mouseDown:e];
}
- (void)otherMouseUp:(NSEvent*)e
{
    [self mouseUp:e];
}
- (void)mouseDragged:(NSEvent*)e
{
    [self mouseMoved:e];
}
- (void)mouseMoved:(NSEvent*)e
{
    [self sendPointer:e type:pointer_event_type::move];
}
- (void)mouseEntered:(NSEvent*)e
{
    [self sendPointer:e type:pointer_event_type::enter];
}
- (void)mouseExited:(NSEvent*)e
{
    [self sendPointer:e type:pointer_event_type::leave];
}
- (void)scrollWheel:(NSEvent*)e
{
    auto fn = scroll;
    if (!fn || !fn({[self position:e], float(-e.scrollingDeltaX), float(-e.scrollingDeltaY),
                    bool(e.hasPreciseScrollingDeltas), modifiers(e)}))
        [super scrollWheel:e];
}
- (void)keyDown:(NSEvent*)e
{
    auto fn = keyHandler;
    if (!fn || !fn(key_pressed(e))) [super keyDown:e];
}
- (void)keyUp:(NSEvent*)e
{
    auto fn = keyHandler;
    if (!fn || !fn(key_pressed(e))) [super keyUp:e];
}
@end

@interface RAPClock : NSObject
{
@public
    std::function<void(double)> frame;
}
@end
@implementation RAPClock
- (void)tick:(CADisplayLink*)link
{
    if (auto fn = frame) fn(link.timestamp);
}
@end

namespace rap::cocoa
{
class cocoa_canvas final : public control<canvas, RAPCanvas>
{
public:
    using control::control;
    ~cocoa_canvas()
    {
        view->paint = {};
        view->resized = {};
        view->pointer = {};
        view->scroll = {};
        view->keyHandler = {};
        view->targetChanged = {};
        view->frameImage.reset();
    }
    void invalidate() override { view.needsDisplay = YES; }
    size_f size() const override { return dimensions(view.bounds.size); }
    float device_scale() const override { return view.scale; }
    void set_cursor(cursor c) override
    {
        switch (c)
        {
        case cursor::pointer: view->cursorShape = NSCursor.pointingHandCursor; break;
        case cursor::text: view->cursorShape = NSCursor.IBeamCursor; break;
        case cursor::crosshair: view->cursorShape = NSCursor.crosshairCursor; break;
        case cursor::grab: view->cursorShape = NSCursor.openHandCursor; break;
        case cursor::grabbing: view->cursorShape = NSCursor.closedHandCursor; break;
        case cursor::zoom_in: view->cursorShape = NSCursor.zoomInCursor; break;
        case cursor::zoom_out: view->cursorShape = NSCursor.zoomOutCursor; break;
        default: view->cursorShape = NSCursor.arrowCursor;
        }
        [view.window invalidateCursorRectsForView:view];
    }
    void on_paint(std::function<void(painter&, size_f)> f) override { view->paint = std::move(f); }
    void on_resize(std::function<void(size_f)> f) override { view->resized = std::move(f); }
    void on_pointer(std::function<bool(const pointer_event&)> f) override
    {
        view->pointer = std::move(f);
    }
    void on_scroll(std::function<bool(const scroll_event&)> f) override
    {
        view->scroll = std::move(f);
    }
    void on_key(std::function<bool(const key_event&)> f) override
    {
        view->keyHandler = std::move(f);
    }
    subscription on_frame(std::function<void(double)> f) override
    {
        auto* clock = [RAPClock new];
        clock->frame = std::move(f);
        auto* link = [view displayLinkWithTarget:clock selector:@selector(tick:)];
        [link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
        return subscription([link] { [link invalidate]; });
    }
    frame_target target() const override { return view.frameTarget; }
    void on_frame_target(std::function<void(const frame_target&)> f) override
    {
        view->targetChanged = std::move(f);
    }
    void present(std::shared_ptr<const rap::image> img, frame_color) override
    {
        view->frameImage = std::move(img);
        invalidate();
    }
    void clear_frame() override
    {
        view->frameImage.reset();
        invalidate();
    }
};
}  // namespace rap::cocoa
