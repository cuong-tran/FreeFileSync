// Make the 1024 x 1024 app icon for the macOS bundles from the 128 px PNG in FreeFileSync/Build/Resources/Icons.zip (docs/MAC_TEST_REPORT.md, F13).
//
// The source is the largest image of the icon the repository has; it is upstream's own artwork, not taken from the official binaries.
// - sharpness: the 128 px image is enlarged with xBRZ (the repository's xBRZ/, which upstream uses to scale its images), which keeps
//   the edges of the arrows sharp where plain resampling gives a blurred image at 512 and 1024 px
// - macOS 26+ draws an icon that doesn't fill Apple's icon grid on a gray plate: the arrows sit on a white rounded square of 824 px
//   (corner radius 185 px) centered in the 1024 px canvas, with a soft shadow, as Apple's app icon template has it
//
// build and run: see .github/build/resources/README.md (the output is .github/build/resources/<app>-macos.png, used by mac_bundle.sh)
#import <AppKit/AppKit.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>
#include "xBRZ/src/xbrz.h"

static int fail(const char* msg) { fprintf(stderr, "make-mac-icon: %s\n", msg); return 1; }

int main(int argc, const char* argv[])
{
    @autoreleasepool
    {
        if (argc != 3)
            return fail("usage: make-mac-icon <128 px png> <1024 px png>");

        NSBitmapImageRep* src = [NSBitmapImageRep imageRepWithData:[NSData dataWithContentsOfFile:@(argv[1])]];
        if (!src)
            return fail("cannot read the input image");
        const int w = static_cast<int>(src.pixelsWide), h = static_cast<int>(src.pixelsHigh);

        //source as non-premultiplied ARGB, as xBRZ wants it
        std::vector<uint32_t> buf(w * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
            {
                NSColor* c = [[src colorAtX:x y:y] colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
                auto byte = [](CGFloat v) { return static_cast<uint32_t>(std::lround(std::clamp<CGFloat>(v, 0, 1) * 255)); };
                buf[y * w + x] = byte(c.alphaComponent) << 24 | byte(c.redComponent) << 16 | byte(c.greenComponent) << 8 | byte(c.blueComponent);
            }

        const int factor = xbrz::SCALE_FACTOR_MAX; //128 px => 768 px
        const int sw = w * factor, sh = h * factor;
        std::vector<uint32_t> scaled(sw * sh);
        xbrz::scale(factor, buf.data(), scaled.data(), w, h, xbrz::ColorFormat::argb);

        NSBitmapImageRep* art = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:sw pixelsHigh:sh bitsPerSample:8
                                                                   samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
                                                                      bitmapFormat:NSBitmapFormatAlphaNonpremultiplied bytesPerRow:sw * 4 bitsPerPixel:32];
        for (int i = 0; i < sw * sh; ++i)
        {
            const uint32_t p = scaled[i];
            unsigned char* d = art.bitmapData + i * 4;
            d[0] = p >> 16 & 0xff; d[1] = p >> 8 & 0xff; d[2] = p & 0xff; d[3] = p >> 24;
        }

        //1024 px canvas in Apple's icon grid
        const int size = 1024, tile = 824, radius = 185;
        NSBitmapImageRep* out = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:size pixelsHigh:size bitsPerSample:8
                                                                   samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
                                                                       bytesPerRow:0 bitsPerPixel:0];
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext* ctx = [NSGraphicsContext graphicsContextWithBitmapImageRep:out];
        NSGraphicsContext.currentContext = ctx;
        ctx.imageInterpolation = NSImageInterpolationHigh;
        [NSColor.clearColor set];
        NSRectFill(NSMakeRect(0, 0, size, size));

        const NSRect tileRect = NSMakeRect((size - tile) / 2.0, (size - tile) / 2.0 + 10 /*room for the shadow below*/, tile, tile);
        NSBezierPath* tilePath = [NSBezierPath bezierPathWithRoundedRect:tileRect xRadius:radius yRadius:radius];

        //shadow and white tile with a faint gradient
        [NSGraphicsContext saveGraphicsState];
        NSShadow* shadow = [NSShadow new];
        shadow.shadowOffset = NSMakeSize(0, -10);
        shadow.shadowBlurRadius = 24;
        shadow.shadowColor = [NSColor colorWithWhite:0 alpha:0.30];
        [shadow set];
        [NSColor.whiteColor set];
        [tilePath fill];
        [NSGraphicsContext restoreGraphicsState];

        NSGradient* gradient = [[NSGradient alloc] initWithStartingColor:[NSColor colorWithSRGBRed:0.90 green:0.92 blue:0.91 alpha:1]
                                                             endingColor:NSColor.whiteColor];
        [gradient drawInBezierPath:tilePath angle:90];
        [[NSColor colorWithWhite:0 alpha:0.10] set];
        tilePath.lineWidth = 2;
        [tilePath stroke];

        //the arrows: 640 px of the 824 px tile
        const CGFloat artSize = 640;
        NSImage* artImage = [[NSImage alloc] initWithSize:NSMakeSize(sw, sh)];
        [artImage addRepresentation:art];
        [artImage drawInRect:NSMakeRect(NSMidX(tileRect) - artSize / 2, NSMidY(tileRect) - artSize / 2, artSize, artSize)
                    fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1];

        [ctx flushGraphics];
        [NSGraphicsContext restoreGraphicsState];

        if (![[out representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@(argv[2]) atomically:YES])
            return fail("cannot write the output image");
    }
    return 0;
}
