// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#include "../Source/RoomRenderCache.h"

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace
{

struct PixelDiffStats {
    int maxDiff = 0;
    int mismatchCount = 0;
    int firstX = -1;
    int firstY = -1;
    juce::Colour firstA;
    juce::Colour firstB;
};

PixelDiffStats compareImagePixels(const juce::Image& a, const juce::Image& b)
{
    PixelDiffStats stats;
    if (a.getWidth() != b.getWidth() || a.getHeight() != b.getHeight()) {
        stats.maxDiff = 255;
        stats.mismatchCount = 1;
        return stats;
    }

    const juce::Image::BitmapData dataA(a, juce::Image::BitmapData::readOnly);
    const juce::Image::BitmapData dataB(b, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < a.getHeight(); ++y) {
        for (int x = 0; x < a.getWidth(); ++x) {
            const auto ca = dataA.getPixelColour(x, y);
            const auto cb = dataB.getPixelColour(x, y);
            int d = std::abs((int)ca.getRed() - (int)cb.getRed());
            d = juce::jmax(d, std::abs((int)ca.getGreen() - (int)cb.getGreen()));
            d = juce::jmax(d, std::abs((int)ca.getBlue() - (int)cb.getBlue()));
            d = juce::jmax(d, std::abs((int)ca.getAlpha() - (int)cb.getAlpha()));
            if (d > 0) {
                if (stats.mismatchCount == 0) {
                    stats.firstX = x;
                    stats.firstY = y;
                    stats.firstA = ca;
                    stats.firstB = cb;
                }
                ++stats.mismatchCount;
                stats.maxDiff = juce::jmax(stats.maxDiff, d);
            }
        }
    }
    return stats;
}

int maxPixelChannelDiff(const juce::Image& a, const juce::Image& b)
{
    return compareImagePixels(a, b).maxDiff;
}

} // namespace

int main()
{
    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << "FAIL: " << label << '\n';
        return condition;
    };

    bool ok = true;

    // 1. Shadow cache reuse, bounded entries, memory budget, and zero steady-state blurs.
    {
        roomrendercache::TileShadowCache cache;
        constexpr int tileW = 400;
        constexpr int tileH = 260;

        // Warm up all 7 discrete radii (12..18).
        for (int r = roomrendercache::TileShadowCache::minRadius; r <= roomrendercache::TileShadowCache::maxRadius;
             ++r) {
            const auto& img = cache.getOrCreate(tileW, tileH, 1.0f, r);
            ok &= check(img.isValid(), "shadow warmup produces valid mask");
        }
        ok &= check(cache.cachedEntryCount() == 7, "shadow cache holds exactly 7 discrete radius entries");
        ok &= check(cache.getBlurCount() == 7, "warmup ran exactly 7 CPU blurs");
        ok &= check(cache.estimatedMemoryBytes() < 1500000u, "multi-peer shadow cache stays well under 1.5 MB");

        // 300 consecutive active speaking frames across 8 uniform tiles: zero new blurs.
        const uint64_t blursAfterWarmup = cache.getBlurCount();
        for (int frame = 0; frame < 300; ++frame) {
            for (int peer = 0; peer < 8; ++peer) {
                const float glow = 0.5f + 0.5f * std::sin((float)(frame * 7 + peer * 13) * 0.1f);
                const int r = roomrendercache::TileShadowCache::radiusForGlow(glow);
                const auto& img = cache.getOrCreate(tileW, tileH, 1.0f, r);
                ok &= check(img.isValid(), "steady-state shadow lookup valid");
            }
        }
        ok &= check(cache.getBlurCount() == blursAfterWarmup, "300 steady-state 8-peer frames execute zero CPU blurs");
        ok &= check(cache.getHitCount() >= 300u * 8u, "steady-state frames hit shadow cache");

        // Verify memory budget even at max solo tile dimensions (640x320) with all 7 radii cached.
        for (int r = roomrendercache::TileShadowCache::minRadius; r <= roomrendercache::TileShadowCache::maxRadius;
             ++r) {
            cache.getOrCreate(640, 320, 1.0f, r);
        }
        ok &= check(cache.cachedEntryCount() == 7, "solo tile shadow cache bounded to 7 entries");
        ok &= check(cache.estimatedMemoryBytes() < 1500000u, "max solo tile (640x320) shadow cache stays under 1.5 MB");
    }

    // 2. Shadow cache invalidation on tile size change and display scale change.
    {
        roomrendercache::TileShadowCache cache;
        cache.getOrCreate(400, 260, 1.0f, 12);
        cache.getOrCreate(400, 260, 1.0f, 15);
        ok &= check(cache.cachedEntryCount() == 2, "two radii cached before resize");
        ok &= check(cache.getBlurCount() == 2, "two blurs before resize");

        // Tile width changes -> cache invalidates and drops old entries.
        cache.getOrCreate(360, 260, 1.0f, 12);
        ok &= check(cache.cachedEntryCount() == 1, "width change invalidates previous geometry entries");
        ok &= check(cache.getBlurCount() == 3, "width change triggers fresh blur");

        // Display scale changes (e.g. 1.0 -> 2.0 HiDPI) -> cache invalidates.
        cache.getOrCreate(360, 260, 2.0f, 12);
        ok &= check(cache.cachedEntryCount() == 1, "display scale change invalidates previous entries");
        ok &= check(cache.getBlurCount() == 4, "display scale change triggers fresh blur");

        // Same geometry and scale -> cache hit, no blur.
        cache.getOrCreate(360, 260, 2.0f, 12);
        ok &= check(cache.getBlurCount() == 4, "repeat lookup at 2x scale does not re-blur");
        ok &= check(cache.getHitCount() == 1, "repeat lookup increments hit counter");
    }

    // 3. Pixel-level parity between TileShadowCache::drawShadow and DropShadow::drawForPath.
    {
        roomrendercache::TileShadowCache cache;
        constexpr int tileW = 240;
        constexpr int tileH = 160;
        const juce::Colour shadowColour(0x59000000);

        for (const int radius : {12, 15, 18}) {
            for (const float rise : {0.0f, 5.0f, 10.0f}) {
                juce::Image refImg(juce::Image::ARGB, tileW, tileH, true);
                juce::Image cachedImg(juce::Image::ARGB, tileW, tileH, true);

                {
                    juce::Graphics gRef(refImg);
                    const auto bounds = juce::Rectangle<float>(0.0f, 0.0f, (float)tileW, (float)tileH)
                                            .reduced(1.5f)
                                            .translated(0.0f, rise);
                    juce::Path p;
                    p.addRoundedRectangle(bounds, 14.0f);
                    juce::DropShadow(shadowColour, radius, {0, 4}).drawForPath(gRef, p);
                }

                {
                    juce::Graphics gCached(cachedImg);
                    cache.drawShadow(gCached, tileW, tileH, radius, rise, shadowColour);
                }

                const auto diffStats = compareImagePixels(refImg, cachedImg);
                if (diffStats.maxDiff != 0) {
                    std::cerr << "FAIL detail: radius=" << radius << " rise=" << rise
                              << " maxDiff=" << diffStats.maxDiff << " mismatches=" << diffStats.mismatchCount
                              << " first=(" << diffStats.firstX << "," << diffStats.firstY << ") ref=0x"
                              << diffStats.firstA.toDisplayString(true) << " cached=0x"
                              << diffStats.firstB.toDisplayString(true) << '\n';
                }
                ok &= check(diffStats.maxDiff == 0,
                            "cached tile shadow matches DropShadow::drawForPath pixel-for-pixel");
            }
        }
    }

    // 4. RoomBackgroundCache reuse, invalidation on resize/scale, and pixel parity.
    {
        roomrendercache::RoomBackgroundCache bgCache;
        const juce::Colour inkBg(0xff12101a);
        const juce::Colour inkGlow(0xff241c38);
        constexpr int w = 480;
        constexpr int h = 320;

        juce::Image directImg(juce::Image::RGB, w, h, false);
        {
            juce::Graphics g(directImg);
            g.fillAll(inkBg);
            juce::ColourGradient glow(inkGlow.withAlpha(0.55f), (float)w * 0.5f, (float)h * 0.92f,
                                      inkBg.withAlpha(0.0f), (float)w * 0.5f, (float)h * 0.1f, true);
            g.setGradientFill(glow);
            g.fillRect(0, 0, w, h);
        }

        juce::Image cachedImg(juce::Image::RGB, w, h, false);
        {
            juce::Graphics g(cachedImg);
            bgCache.paint(g, w, h, inkBg, inkGlow);
            bgCache.paint(g, w, h, inkBg, inkGlow);
        }

        ok &= check(bgCache.getRenderCount() == 1, "background cache renders once for repeated paints");
        ok &= check(bgCache.getHitCount() == 1, "second background paint hits cache");
        ok &= check(maxPixelChannelDiff(directImg, cachedImg) == 0,
                    "cached background matches direct radial gradient pixel-for-pixel");

        // Resize invalidates and regenerates.
        const auto& resizedImg = bgCache.getOrCreate(640, 400, 1.0f, inkBg, inkGlow);
        ok &= check(resizedImg.getWidth() == 640 && resizedImg.getHeight() == 400,
                    "resized background has new logical dimensions");
        ok &= check(bgCache.getRenderCount() == 2, "resize triggers background regeneration");

        // Display scale change (2x HiDPI) invalidates and regenerates at 2x resolution.
        const auto& hidpiImg = bgCache.getOrCreate(640, 400, 2.0f, inkBg, inkGlow);
        ok &= check(hidpiImg.getWidth() == 1280 && hidpiImg.getHeight() == 800,
                    "HiDPI background renders at 2x physical pixels");
        ok &= check(bgCache.getRenderCount() == 3, "display scale change triggers background regeneration");
    }

    // 5. Waiting-figure dirty rectangle bounds and area budget (< 5% of 960x640).
    {
        const juce::Rectangle<int> surface(0, 0, 960, 640);
        const juce::Rectangle<int> peers(0, 88, 960, 442);
        const auto dirty = roomrendercache::waitingFigureBounds(peers, surface);

        ok &= check(!dirty.isEmpty(), "waitingFigureBounds is non-empty");
        ok &= check(surface.contains(dirty), "waitingFigureBounds stays inside surface bounds");

        const float cx = peers.toFloat().getCentreX();
        const float cy = peers.toFloat().getCentreY() - 14.0f;
        const float maxStrokeRadius = 56.0f + 0.75f; // max ripple radius 56 + half of 1.5px stroke
        const juce::Rectangle<float> strokeExtents(cx - maxStrokeRadius, cy - maxStrokeRadius, maxStrokeRadius * 2.0f,
                                                   maxStrokeRadius * 2.0f);
        ok &= check(dirty.toFloat().contains(strokeExtents),
                    "waitingFigureBounds encloses all paintWaitingFigure strokes");

        const double areaRatio =
            (double)(dirty.getWidth() * dirty.getHeight()) / (double)(surface.getWidth() * surface.getHeight());
        ok &= check(areaRatio < 0.05, "waitingFigureBounds covers less than 5% of 960x640 window");
        ok &= check(dirty.getWidth() <= 118 && dirty.getHeight() <= 118, "waitingFigureBounds is ~116x116 px");

        ok &= check(roomrendercache::waitingFigureBounds({}, surface).isEmpty(),
                    "empty peers bounds yields empty waiting rect");
    }

    // 6. SpeakingActivityTracker idle repaint suppression and active tracking.
    {
        roomrendercache::SpeakingActivityTracker tracker;
        double nowMs = 1000.0;

        // Entrance animation always requests repaint.
        ok &= check(tracker.tick(0.0f, nowMs, false, true), "entrance animation requests repaint");

        // After entrance with silence: suppresses repaints across 300 frames.
        int idleRepaints = 0;
        for (int i = 0; i < 300; ++i) {
            nowMs += 16.667;
            if (tracker.tick(0.0f, nowMs, false, false))
                ++idleRepaints;
        }
        ok &= check(idleRepaints == 0, "silent idle frames suppress repaints");

        // Constant low ambient hiss below noiseFloor + 0.05 also suppresses repaints.
        int hissRepaints = 0;
        for (int i = 0; i < 300; ++i) {
            nowMs += 16.667;
            if (tracker.tick(0.04f, nowMs, false, false))
                ++hissRepaints;
        }
        ok &= check(hissRepaints == 0, "constant low ambient noise suppresses repaints");

        // Active speaking triggers repaints and raises glow.
        bool speakingTriggered = false;
        for (int i = 0; i < 20; ++i) {
            nowMs += 16.667;
            speakingTriggered |= tracker.tick(0.35f, nowMs, false, false);
        }
        ok &= check(speakingTriggered, "active speaking requests repaints");
        ok &= check(tracker.currentGlow() > 0.2f, "active speaking raises glow");

        // Returning to silence decays smoothly and then settles with zero repaints.
        for (int i = 0; i < 200; ++i) {
            nowMs += 16.667;
            tracker.tick(0.0f, nowMs, false, false);
        }
        ok &= check(tracker.currentActivity() == 0.0f, "activity settles cleanly to zero after speaking");
        int postDecayRepaints = 0;
        for (int i = 0; i < 100; ++i) {
            nowMs += 16.667;
            if (tracker.tick(0.0f, nowMs, false, false))
                ++postDecayRepaints;
        }
        ok &= check(postDecayRepaints == 0, "post-decay idle frames suppress repaints");

        // Toggling mute while idle triggers a single repaint for the muted overlay.
        nowMs += 16.667;
        ok &= check(tracker.tick(0.0f, nowMs, true, false), "mute toggle triggers repaint");
        nowMs += 16.667;
        ok &= check(!tracker.tick(0.0f, nowMs, true, false), "steady muted idle suppresses repaint");
    }

    if (!ok)
        return 1;

    std::cout << "room_render_cache tests passed.\n";
    return 0;
}
