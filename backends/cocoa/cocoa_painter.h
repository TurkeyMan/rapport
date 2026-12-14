#pragma once

#include "rapport/widgets.h"
#import <AppKit/AppKit.h>

namespace rap::cocoa
{
inline NSString* str(const std::string& s)
{
    return [[NSString alloc] initWithBytes:s.data() length:s.size() encoding:NSUTF8StringEncoding]
               ?: @"";
}

inline NSColor* native(color c)
{
    return [NSColor colorWithSRGBRed:c.r / 255. green:c.g / 255. blue:c.b / 255. alpha:c.a / 255.];
}

inline color rgba(NSColor* c)
{
    c = [c colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    auto byte = [](CGFloat v) { return uint8_t(std::lround(std::clamp(v, 0., 1.) * 255)); };
    return {byte(c.redComponent), byte(c.greenComponent), byte(c.blueComponent),
            byte(c.alphaComponent)};
}

inline NSColor* native(const paint& p)
{
    if (auto* c = std::get_if<color>(&p)) return native(*c);
    if (auto* c = std::get_if<scheme_color>(&p))
    {
        // Attributed strings and table cells can outlive an appearance change.
        const auto pair = *c;
        return [NSColor
              colorWithName:nil
            dynamicProvider:^NSColor*(NSAppearance* appearance) {
              auto match = [appearance bestMatchFromAppearancesWithNames:@[
                  NSAppearanceNameAqua, NSAppearanceNameDarkAqua
              ]];
              return native([match isEqual:NSAppearanceNameDarkAqua] ? pair.dark : pair.light);
            }];
    }
    using enum theme_color;
    switch (std::get<theme_color>(p))
    {
    case window: return NSColor.windowBackgroundColor;
    case window_text: return NSColor.labelColor;
    case text: return NSColor.textColor;
    case base: return NSColor.textBackgroundColor;
    case alternate_base: return NSColor.alternatingContentBackgroundColors.lastObject;
    case placeholder_text: return NSColor.secondaryLabelColor;
    case highlight: return NSColor.selectedContentBackgroundColor;
    case highlight_text: return NSColor.selectedMenuItemTextColor;
    case highlight_inactive: return NSColor.unemphasizedSelectedContentBackgroundColor;
    case highlight_inactive_text: return NSColor.unemphasizedSelectedTextColor;
    case accent: return NSColor.controlAccentColor;
    case link: return NSColor.linkColor;
    case positive: return NSColor.systemGreenColor;
    case negative: return NSColor.systemRedColor;
    case warning: return NSColor.systemOrangeColor;
    case neutral:
    case mid: return NSColor.systemGrayColor;
    case header:
    case card:
    case tooltip: return NSColor.controlBackgroundColor;
    case header_text:
    case tooltip_text: return NSColor.controlTextColor;
    case hover: return NSColor.quaternaryLabelColor;
    case pressed: return NSColor.tertiaryLabelColor;
    case focus: return NSColor.keyboardFocusIndicatorColor;
    case border:
    case divider: return NSColor.separatorColor;
    case disabled_text: return NSColor.disabledControlTextColor;
    }
}

inline NSDictionary* attributes(const text_style& style)
{
    CGFloat size = style.size ?: NSFont.systemFontSize;
    CGFloat weight = style.bold ? NSFontWeightBold : NSFontWeightRegular;
    NSFont* font = style.monospace ? [NSFont monospacedSystemFontOfSize:size weight:weight]
                                   : [NSFont systemFontOfSize:size weight:weight];
    if (style.italic)
        font = [NSFontManager.sharedFontManager convertFont:font toHaveTrait:NSItalicFontMask];
    NSMutableDictionary* result = [@{
        NSFontAttributeName : font,
        NSForegroundColorAttributeName : style.fg ? native(*style.fg) : NSColor.labelColor
    } mutableCopy];
    if (style.bg) result[NSBackgroundColorAttributeName] = native(*style.bg);
    return result;
}

inline NSRect bounds(rect_f r)
{
    return NSMakeRect(r.x, r.y, r.w, r.h);
}
inline NSPoint point(point_f p)
{
    return NSMakePoint(p.x, p.y);
}
inline size_f dimensions(NSSize s)
{
    return {float(s.width), float(s.height)};
}

class bitmap final : public rap::image
{
public:
    bitmap(int w, int h, pixel_format format, const uint8_t* pixels, size_t stride)
        : w_(w)
        , h_(h)
        , format_(format)
    {
        update(pixels, stride);
    }
    int width() const override { return w_; }
    int height() const override { return h_; }
    void update(const uint8_t* pixels, size_t stride) override
    {
        auto* data = [NSData dataWithBytes:pixels length:stride * (h_ - 1) + w_ * 4];
        auto provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)data);
        auto space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGBitmapInfo info =
            format_ == pixel_format::rgba8
                ? kCGImageAlphaLast
                : unsigned(kCGBitmapByteOrder32Little) | unsigned(kCGImageAlphaPremultipliedFirst);
        auto cg = CGImageCreate(w_, h_, 8, 32, stride, space, info, provider, nullptr, true,
                                kCGRenderingIntentDefault);
        value = [[NSImage alloc] initWithCGImage:cg size:NSMakeSize(w_, h_)];
        CGImageRelease(cg);
        CGColorSpaceRelease(space);
        CGDataProviderRelease(provider);
    }
    NSImage* value;

private:
    int w_, h_;
    pixel_format format_;
};

// AppKit draws into a flipped view, in points, with the current appearance.
class cocoa_painter final : public painter
{
public:
    explicit cocoa_painter(CGFloat scale)
        : scale_(scale)
    {
    }
    float device_scale() const override { return scale_; }
    color resolve(const paint& p) const override { return rgba(native(p)); }
    void line(point_f a, point_f b, const paint& ink, float width, line_cap cap) override
    {
        auto* path = NSBezierPath.bezierPath;
        [path moveToPoint:point(a)];
        [path lineToPoint:point(b)];
        draw(path, {}, ink, width, cap);
    }
    void curve(point_f a, point_f c1, point_f c2, point_f b, const paint& ink, float width) override
    {
        auto* path = NSBezierPath.bezierPath;
        [path moveToPoint:point(a)];
        [path curveToPoint:point(b) controlPoint1:point(c1) controlPoint2:point(c2)];
        draw(path, {}, ink, width);
    }
    void circle(point_f c, float r, std::optional<paint> fill, std::optional<paint> stroke) override
    {
        draw([NSBezierPath bezierPathWithOvalInRect:NSMakeRect(c.x - r, c.y - r, 2 * r, 2 * r)],
             fill, stroke);
    }
    void rect(rect_f r, float radius, std::optional<paint> fill,
              std::optional<paint> stroke) override
    {
        draw([NSBezierPath bezierPathWithRoundedRect:bounds(r) xRadius:radius yRadius:radius], fill,
             stroke);
    }
    void polygon(const std::vector<point_f>& points, std::optional<paint> fill,
                 std::optional<paint> stroke, float width) override
    {
        if (points.empty()) return;
        auto* path = NSBezierPath.bezierPath;
        [path moveToPoint:point(points.front())];
        for (size_t i = 1; i < points.size(); ++i) [path lineToPoint:point(points[i])];
        [path closePath];
        draw(path, fill, stroke, width);
    }
    void arc(point_f centre, float radius, float start, float end, const paint& ink, float width,
             line_cap cap) override
    {
        auto* path = NSBezierPath.bezierPath;
        constexpr double degrees = 180.0 / M_PI;
        [path appendBezierPathWithArcWithCenter:point(centre)
                                         radius:radius
                                     startAngle:start * degrees
                                       endAngle:end * degrees
                                      clockwise:end < start];
        draw(path, {}, ink, width, cap);
    }
    void image(const rap::image& img, rect_f src, rect_f dst, filter f = filter::linear,
               float alpha = 1) override
    {
        auto* value = static_cast<const bitmap&>(img).value;
        src.y = img.height() - src.y - src.h;
        [value drawInRect:bounds(dst)
                  fromRect:bounds(src)
                 operation:NSCompositingOperationSourceOver
                  fraction:alpha
            respectFlipped:YES
                     hints:@{
                         NSImageHintInterpolation :
                             @(f == filter::nearest ? NSImageInterpolationNone
                                                    : NSImageInterpolationHigh)
                     }];
    }
    void push_clip(rect_f r) override
    {
        [NSGraphicsContext saveGraphicsState];
        NSRectClip(bounds(r));
    }
    void pop_clip() override { [NSGraphicsContext restoreGraphicsState]; }
    void text(point_f at, const std::string& s, const text_style& style) override
    {
        [str(s) drawAtPoint:point(at) withAttributes:attributes(style)];
    }
    size_f measure(const std::string& s, const text_style& style) const override
    {
        return dimensions([str(s) sizeWithAttributes:attributes(style)]);
    }

private:
    static void draw(NSBezierPath* path, const std::optional<paint>& fill,
                     const std::optional<paint>& stroke, float width = 1,
                     line_cap cap = line_cap::butt)
    {
        if (fill)
        {
            [native(*fill) setFill];
            [path fill];
        }
        if (stroke)
        {
            path.lineWidth = width;
            path.lineCapStyle = cap == line_cap::round ? NSLineCapStyleRound : NSLineCapStyleButt;
            [native(*stroke) setStroke];
            [path stroke];
        }
    }
    float scale_;
};
}  // namespace rap::cocoa
