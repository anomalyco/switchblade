// Floating timer pill AppKit view hierarchy and layout (macOS).
// Kept header-only so offscreen preview/test harnesses can render the exact pill view without
// linking the full desktop host or ordering any window on screen.
#pragma once

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#include <math.h>
#include <stdint.h>
#include "switchblade_abi.h"

static const CGFloat kSBFloatTimerHeight = 36.0;
static const CGFloat kSBFloatTimerTopInset = 16.0;
static const CGFloat kSBFloatTimerRingSize = 14.0;
static const CGFloat kSBFloatTimerBtnSize = 22.0;
static const CGFloat kSBFloatTimerMaxLabelW = 132.0;

@interface SBFloatingTimerRingView : NSView
@property (nonatomic, assign) uint64_t timerState;
@property (nonatomic, assign) uint64_t progressPermille;
@end

@implementation SBFloatingTimerRingView

- (BOOL)mouseDownCanMoveWindow {
    return YES;
}

- (BOOL)isOpaque {
    return NO;
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = self.bounds;
    CGPoint c = CGPointMake(NSMidX(b), NSMidY(b));
    uint64_t st = self.timerState;
    uint64_t pm = self.progressPermille;

    if (st == SWITCHBLADE_FLOAT_TIMER_DONE) {
        // Calm monochrome completion badge: subtle filled disc + crisp white checkmark.
        CGFloat r = 6.5;
        NSRect disc = NSMakeRect(c.x - r, c.y - r, r * 2.0, r * 2.0);
        [[NSColor colorWithWhite:1.0 alpha:0.92] setFill];
        [[NSBezierPath bezierPathWithOvalInRect:disc] fill];

        NSBezierPath *check = [NSBezierPath bezierPath];
        check.lineWidth = 1.6;
        check.lineCapStyle = NSLineCapStyleRound;
        check.lineJoinStyle = NSLineJoinStyleRound;
        [check moveToPoint:NSMakePoint(c.x - 3.0, c.y + 0.1)];
        [check lineToPoint:NSMakePoint(c.x - 0.8, c.y - 2.2)];
        [check lineToPoint:NSMakePoint(c.x + 3.2, c.y + 2.2)];
        [[NSColor colorWithWhite:0.08 alpha:0.92] setStroke];
        [check stroke];
        return;
    }

    BOOL paused = (st == SWITCHBLADE_FLOAT_TIMER_PAUSED);
    NSColor *activeColor = paused
        ? [NSColor colorWithSRGBRed:1.0 green:0.77 blue:0.34 alpha:0.90]
        : [NSColor colorWithWhite:1.0 alpha:0.92];

    if (pm > 1000uLL) {
        // Stopwatch: quiet outer ring with a centered status dot.
        CGFloat ringR = 5.5;
        NSBezierPath *track = [NSBezierPath bezierPathWithOvalInRect:NSMakeRect(c.x - ringR, c.y - ringR, ringR * 2.0, ringR * 2.0)];
        track.lineWidth = 1.4;
        [[NSColor colorWithWhite:1.0 alpha:(paused ? 0.14 : 0.22)] setStroke];
        [track stroke];

        CGFloat dotR = 2.4;
        [activeColor setFill];
        [[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(c.x - dotR, c.y - dotR, dotR * 2.0, dotR * 2.0)] fill];
        return;
    }

    // Countdown: thin circular progress ring showing remaining fraction clockwise from 12 o'clock.
    CGFloat stroke = 1.75;
    CGFloat r = (MIN(NSWidth(b), NSHeight(b)) - stroke) * 0.5 - 0.5;
    NSBezierPath *track = [NSBezierPath bezierPathWithOvalInRect:NSMakeRect(c.x - r, c.y - r, r * 2.0, r * 2.0)];
    track.lineWidth = stroke;
    [[NSColor colorWithWhite:1.0 alpha:(paused ? 0.13 : 0.18)] setStroke];
    [track stroke];

    if (pm > 0uLL) {
        CGFloat frac = (CGFloat)pm / 1000.0;
        if (frac > 1.0) frac = 1.0;
        NSBezierPath *arc = [NSBezierPath bezierPath];
        arc.lineWidth = stroke;
        arc.lineCapStyle = NSLineCapStyleRound;
        if (frac >= 0.999) {
            [arc appendBezierPathWithOvalInRect:NSMakeRect(c.x - r, c.y - r, r * 2.0, r * 2.0)];
        } else {
            CGFloat startDeg = 90.0;
            CGFloat endDeg = 90.0 - frac * 360.0;
            [arc appendBezierPathWithArcWithCenter:c radius:r startAngle:startDeg endAngle:endDeg clockwise:YES];
        }
        [activeColor setStroke];
        [arc stroke];
    }
}

@end

@interface SBFloatingTimerIconButton : NSButton
@property (nonatomic, assign) CGFloat baseAlpha;
@property (nonatomic, assign) CGFloat hoverAlpha;
@property (nonatomic, assign) BOOL hovered;
@end

@implementation SBFloatingTimerIconButton {
    NSTrackingArea *_tracking;
}

- (instancetype)initWithFrame:(NSRect)frameRect {
    self = [super initWithFrame:frameRect];
    if (self) {
        self.bordered = NO;
        self.title = @"";
        self.imagePosition = NSImageOnly;
        self.imageScaling = NSImageScaleNone;
        self.refusesFirstResponder = YES;
        [self setButtonType:NSButtonTypeMomentaryChange];
        self.wantsLayer = YES;
        self.layer.cornerRadius = kSBFloatTimerBtnSize * 0.5;
        self.layer.cornerCurve = kCACornerCurveContinuous;
        self.layer.masksToBounds = YES;
        self.baseAlpha = 0.72;
        self.hoverAlpha = 0.98;
    }
    return self;
}

- (BOOL)mouseDownCanMoveWindow {
    return NO;
}

- (BOOL)acceptsFirstMouse:(NSEvent *)event {
    (void)event;
    return YES;
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_tracking) [self removeTrackingArea:_tracking];
    NSTrackingAreaOptions opts = NSTrackingMouseEnteredAndExited |
                                 NSTrackingActiveAlways |
                                 NSTrackingInVisibleRect;
    _tracking = [[NSTrackingArea alloc] initWithRect:NSZeroRect options:opts owner:self userInfo:nil];
    [self addTrackingArea:_tracking];
}

- (void)sb_applyVisualState {
    CGFloat bgAlpha = self.hovered ? 0.11 : 0.0;
    self.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:bgAlpha].CGColor;
    self.contentTintColor = [NSColor colorWithWhite:1.0 alpha:(self.hovered ? self.hoverAlpha : self.baseAlpha)];
}

- (void)mouseEntered:(NSEvent *)event {
    (void)event;
    self.hovered = YES;
    [self sb_applyVisualState];
}

- (void)mouseExited:(NSEvent *)event {
    (void)event;
    self.hovered = NO;
    [self sb_applyVisualState];
}

- (void)sb_setSymbol:(NSString *)name pointSize:(CGFloat)pt weight:(NSFontWeight)weight
           baseAlpha:(CGFloat)baseAlpha label:(NSString *)label {
    self.baseAlpha = baseAlpha;
    NSImage *img = [NSImage imageWithSystemSymbolName:name accessibilityDescription:label];
    if (img) {
        NSImageSymbolConfiguration *cfg = [NSImageSymbolConfiguration configurationWithPointSize:pt weight:weight];
        self.image = [img imageWithSymbolConfiguration:cfg];
    } else {
        self.image = nil;
    }
    self.accessibilityLabel = label;
    self.toolTip = label;
    [self sb_applyVisualState];
}

@end

@interface SBFloatingTimerPillView : NSVisualEffectView
@property (nonatomic, strong, readonly) SBFloatingTimerRingView *ringView;
@property (nonatomic, strong, readonly) NSTextField *titleField;
@property (nonatomic, strong, readonly) NSTextField *clockField;
@property (nonatomic, strong, readonly) NSView *dividerView;
@property (nonatomic, strong, readonly) SBFloatingTimerIconButton *toggleButton;
@property (nonatomic, strong, readonly) SBFloatingTimerIconButton *dismissButton;
- (CGFloat)applyState:(uint64_t)state label:(NSString *)label clock:(NSString *)clock progressPermille:(uint64_t)progressPermille;
@end

@implementation SBFloatingTimerPillView

- (instancetype)initWithFrame:(NSRect)frameRect {
    self = [super initWithFrame:frameRect];
    if (self) {
        self.material = NSVisualEffectMaterialHUDWindow;
        self.blendingMode = NSVisualEffectBlendingModeBehindWindow;
        self.state = NSVisualEffectStateActive;
        self.appearance = [NSAppearance appearanceNamed:NSAppearanceNameVibrantDark];
        self.wantsLayer = YES;
        self.layer.cornerRadius = kSBFloatTimerHeight * 0.5;
        self.layer.cornerCurve = kCACornerCurveContinuous;
        self.layer.masksToBounds = YES;
        self.layer.borderWidth = 0.5;
        self.layer.borderColor = [NSColor colorWithWhite:1.0 alpha:0.20].CGColor;
        self.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

        _ringView = [[SBFloatingTimerRingView alloc] initWithFrame:NSMakeRect(0, 0, kSBFloatTimerRingSize, kSBFloatTimerRingSize)];
        [self addSubview:_ringView];

        _titleField = [NSTextField labelWithString:@""];
        _titleField.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightMedium];
        _titleField.alignment = NSTextAlignmentLeft;
        _titleField.lineBreakMode = NSLineBreakByTruncatingTail;
        _titleField.maximumNumberOfLines = 1;
        _titleField.usesSingleLineMode = YES;
        _titleField.cell.scrollable = NO;
        [self addSubview:_titleField];

        _clockField = [NSTextField labelWithString:@""];
        _clockField.font = [NSFont monospacedDigitSystemFontOfSize:13.0 weight:NSFontWeightSemibold];
        _clockField.alignment = NSTextAlignmentLeft;
        _clockField.lineBreakMode = NSLineBreakByClipping;
        _clockField.maximumNumberOfLines = 1;
        _clockField.usesSingleLineMode = YES;
        [self addSubview:_clockField];

        _dividerView = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 0.5, 14.0)];
        _dividerView.wantsLayer = YES;
        _dividerView.layer.backgroundColor = [NSColor colorWithWhite:1.0 alpha:0.18].CGColor;
        [self addSubview:_dividerView];

        _toggleButton = [[SBFloatingTimerIconButton alloc] initWithFrame:NSMakeRect(0, 0, kSBFloatTimerBtnSize, kSBFloatTimerBtnSize)];
        [self addSubview:_toggleButton];

        _dismissButton = [[SBFloatingTimerIconButton alloc] initWithFrame:NSMakeRect(0, 0, kSBFloatTimerBtnSize, kSBFloatTimerBtnSize)];
        [self addSubview:_dismissButton];
    }
    return self;
}

- (BOOL)mouseDownCanMoveWindow {
    return YES;
}

- (CGFloat)applyState:(uint64_t)state label:(NSString *)label clock:(NSString *)clock progressPermille:(uint64_t)progressPermille {
    BOOL paused = (state == SWITCHBLADE_FLOAT_TIMER_PAUSED);
    BOOL done = (state == SWITCHBLADE_FLOAT_TIMER_DONE);
    NSString *lbl = label ?: @"";
    NSString *clk = clock ?: @"";

    _ringView.timerState = state;
    _ringView.progressPermille = progressPermille;
    _ringView.needsDisplay = YES;

    const CGFloat h = kSBFloatTimerHeight;
    // Concentric with the 18 pt capsule endcaps: (36 - 14) / 2 = 11 pt left, (36 - 22) / 2 = 7 pt right.
    const CGFloat padLeft = 11.0;
    const CGFloat padRight = 7.0;
    const CGFloat ringGap = 6.0;
    const CGFloat labelClockGap = 3.0;
    const CGFloat preDivGap = 8.0;
    const CGFloat divW = 0.5;
    const CGFloat divH = 14.0;
    const CGFloat postDivGap = 4.0;
    const CGFloat btnGap = 0.0;

    CGFloat x = padLeft;
    _ringView.frame = NSMakeRect(x, round((h - kSBFloatTimerRingSize) * 0.5), kSBFloatTimerRingSize, kSBFloatTimerRingSize);
    x += kSBFloatTimerRingSize + ringGap;

    // Measure clock first so the optional label shares its exact typographic baseline.
    _clockField.textColor = [NSColor colorWithWhite:1.0 alpha:(paused ? 0.58 : 0.96)];
    // Set alignment before sizeToFit so cell width measurement matches rendering.
    _clockField.alignment = NSTextAlignmentLeft;
    _clockField.stringValue = clk;
    [_clockField sizeToFit];
    CGFloat cw = ceil(_clockField.frame.size.width);
    CGFloat ch = ceil(_clockField.frame.size.height);
    CGFloat clockY = round((h - ch) * 0.5);

    if (lbl.length > 0) {
        _titleField.hidden = NO;
        _titleField.textColor = [NSColor colorWithWhite:1.0 alpha:(paused ? 0.44 : 0.62)];
        _titleField.alignment = NSTextAlignmentLeft;
        _titleField.stringValue = lbl;
        [_titleField sizeToFit];
        CGFloat lw = ceil(_titleField.frame.size.width);
        CGFloat lh = ceil(_titleField.frame.size.height);
        if (lw > kSBFloatTimerMaxLabelW) lw = kSBFloatTimerMaxLabelW;
        CGFloat titleY = clockY + (_clockField.baselineOffsetFromBottom - _titleField.baselineOffsetFromBottom);
        _titleField.frame = NSMakeRect(x, round(titleY * 2.0) * 0.5, lw, lh);
        x += lw + labelClockGap;
    } else {
        _titleField.hidden = YES;
        _titleField.stringValue = @"";
    }

    _clockField.frame = NSMakeRect(x, clockY, cw, ch);
    x += cw + preDivGap;

    _dividerView.frame = NSMakeRect(x, round((h - divH) * 0.5), divW, divH);
    x += divW + postDivGap;

    CGFloat btnY = round((h - kSBFloatTimerBtnSize) * 0.5);
    if (done) {
        _toggleButton.hidden = YES;
        _toggleButton.hovered = NO;
        [_toggleButton sb_applyVisualState];
    } else {
        _toggleButton.hidden = NO;
        if (paused) {
            [_toggleButton sb_setSymbol:@"play.fill" pointSize:9.5 weight:NSFontWeightSemibold
                              baseAlpha:0.86 label:@"Resume timer"];
        } else {
            [_toggleButton sb_setSymbol:@"pause.fill" pointSize:9.5 weight:NSFontWeightSemibold
                              baseAlpha:0.80 label:@"Pause timer"];
        }
        _toggleButton.frame = NSMakeRect(round(x), btnY, kSBFloatTimerBtnSize, kSBFloatTimerBtnSize);
        x = round(x) + kSBFloatTimerBtnSize + btnGap;
    }

    [_dismissButton sb_setSymbol:@"xmark" pointSize:9.0 weight:NSFontWeightSemibold
                       baseAlpha:(done ? 0.78 : 0.58)
                           label:(done ? @"Dismiss timer" : @"Hide floating timer")];
    _dismissButton.frame = NSMakeRect(round(x), btnY, kSBFloatTimerBtnSize, kSBFloatTimerBtnSize);
    x = round(x) + kSBFloatTimerBtnSize + padRight;

    CGFloat totalW = ceil(x);
    self.frame = NSMakeRect(0, 0, totalW, h);
    return totalW;
}

@end

static inline NSRect sb_floating_timer_default_frame(NSRect visibleFrame, CGFloat width) {
    CGFloat x = round(NSMidX(visibleFrame) - width * 0.5);
    CGFloat y = round(NSMaxY(visibleFrame) - kSBFloatTimerHeight - kSBFloatTimerTopInset);
    return NSMakeRect(x, y, width, kSBFloatTimerHeight);
}

static inline NSRect sb_floating_timer_anchored_frame(NSRect visibleFrame, NSPoint center, CGFloat width) {
    const CGFloat margin = 8.0;
    CGFloat x = round(center.x - width * 0.5);
    CGFloat y = round(center.y - kSBFloatTimerHeight * 0.5);
    CGFloat minX = NSMinX(visibleFrame) + margin;
    CGFloat maxX = NSMaxX(visibleFrame) - width - margin;
    CGFloat minY = NSMinY(visibleFrame) + margin;
    CGFloat maxY = NSMaxY(visibleFrame) - kSBFloatTimerHeight - margin;
    if (maxX >= minX) {
        if (x < minX) x = minX;
        if (x > maxX) x = maxX;
    }
    if (maxY >= minY) {
        if (y < minY) y = minY;
        if (y > maxY) y = maxY;
    }
    return NSMakeRect(x, y, width, kSBFloatTimerHeight);
}
