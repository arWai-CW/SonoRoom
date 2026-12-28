// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception

#pragma once

#include <JuceHeader.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace roomrendercache
{

inline int quantizeScale(float displayScale) noexcept
{
    if (!std::isfinite(displayScale) || displayScale <= 0.0f)
        return 100;
    return juce::jmax(1, (int)std::lround((double)displayScale * 100.0));
}

// ---------------------------------------------------------------------------
// Shared drop-shadow mask cache for uniform-sized ParticipantTile cards.
// Stores at most 7 discrete SingleChannel blurred masks (radii 12..18 px)
// for the active tile geometry + display scale so memory stays under 1.5 MB
// and steady-state 30/60 Hz speaking frames execute zero CPU blurs.
// ---------------------------------------------------------------------------
class TileShadowCache
{
public:
    static constexpr int minRadius = 12;
    static constexpr int maxRadius = 18;
    static constexpr int maxEntries = maxRadius - minRadius + 1;
    static constexpr int maxRisePx = 10;
    static constexpr int shadowOffsetX = 0;
    static constexpr int shadowOffsetY = 4;
    static constexpr float tileInset = 1.5f;
    static constexpr float tileCornerRadius = 14.0f;

    struct GeometryKey
    {
        int width = 0;
        int height = 0;
        int scaleKey = 0;

        bool operator==(const GeometryKey& other) const noexcept
        {
            return width == other.width && height == other.height && scaleKey == other.scaleKey;
        }

        bool operator!=(const GeometryKey& other) const noexcept
        {
            return !(*this == other);
        }
    };

    static int clampRadius(int radius) noexcept
    {
        return juce::jlimit(minRadius, maxRadius, radius);
    }

    static int radiusForGlow(float glow) noexcept
    {
        return clampRadius(minRadius + (int)(juce::jlimit(0.0f, 1.0f, glow) * 6.0f));
    }

    void invalidate()
    {
        activeGeometry = {};
        for (auto& img : entries)
            img = {};
    }

    const juce::Image& getOrCreate(int tileWidth, int tileHeight, float displayScale, int radius)
    {
        static const juce::Image empty;
        if (tileWidth <= 2 || tileHeight <= 2)
            return empty;

        const int r = clampRadius(radius);
        const GeometryKey key { tileWidth, tileHeight, quantizeScale(displayScale) };
        if (key != activeGeometry) {
            invalidate();
            activeGeometry = key;
        }

        auto& slot = entries[(size_t)(r - minRadius)];
        if (slot.isValid()) {
            ++hitCount;
            return slot;
        }

        const juce::Rectangle<float> tileRect(tileInset,
                                              tileInset,
                                              (float)tileWidth - 2.0f * tileInset,
                                              (float)tileHeight - 2.0f * tileInset);
        if (tileRect.getWidth() <= 0.0f || tileRect.getHeight() <= 0.0f)
            return empty;

        juce::Path tilePath;
        tilePath.addRoundedRectangle(tileRect, tileCornerRadius);

        const int pad = r + 1;
        const juce::Rectangle<int> cropArea(0, -maxRisePx, tileWidth, tileHeight + maxRisePx);
        const juce::Rectangle<int> blurArea = (tileRect.getSmallestIntegerContainer()
                                               + juce::Point<int>(shadowOffsetX, shadowOffsetY))
                                                  .expanded(pad)
                                                  .getUnion(cropArea);

        juce::Image workImage(juce::Image::SingleChannel, blurArea.getWidth(), blurArea.getHeight(), true);
        workImage.setBackupEnabled(false);

        {
            juce::Graphics g2(workImage);
            g2.setColour(juce::Colours::white);
            g2.fillPath(tilePath,
                        juce::AffineTransform::translation((float)(shadowOffsetX - blurArea.getX()),
                                                           (float)(shadowOffsetY - blurArea.getY())));
        }

        workImage.getPixelData()->applySingleChannelBoxBlurEffect(r);
        ++blurCount;

        juce::Image cropped(juce::Image::SingleChannel, cropArea.getWidth(), cropArea.getHeight(), false);
        cropped.setBackupEnabled(false);

        {
            const juce::Image::BitmapData src(workImage, juce::Image::BitmapData::readOnly);
            juce::Image::BitmapData dst(cropped, juce::Image::BitmapData::writeOnly);
            const int srcOffsetX = cropArea.getX() - blurArea.getX();
            const int srcOffsetY = cropArea.getY() - blurArea.getY();
            const size_t rowBytes = (size_t)cropArea.getWidth();
            for (int y = 0; y < cropArea.getHeight(); ++y) {
                const uint8_t* srcRow = src.getLinePointer(srcOffsetY + y) + srcOffsetX;
                uint8_t* dstRow = dst.getLinePointer(y);
                std::memcpy(dstRow, srcRow, rowBytes);
            }
        }

        slot = std::move(cropped);
        return slot;
    }

    void drawShadow(juce::Graphics& g,
                    int tileWidth,
                    int tileHeight,
                    int radius,
                    float rise,
                    juce::Colour colour)
    {
        const float displayScale = g.getInternalContext().getPhysicalPixelScaleFactor();
        const auto& mask = getOrCreate(tileWidth, tileHeight, displayScale, radius);
        if (!mask.isValid())
            return;

        g.setColour(colour);
        const int yOffset = -maxRisePx + (int)std::lround((double)juce::jlimit(0.0f, (float)maxRisePx, rise));
        g.drawImageAt(mask, 0, yOffset, true);
    }

    size_t cachedEntryCount() const noexcept
    {
        size_t count = 0;
        for (const auto& img : entries)
            if (img.isValid())
                ++count;
        return count;
    }

    size_t estimatedMemoryBytes() const noexcept
    {
        size_t bytes = 0;
        for (const auto& img : entries)
            if (img.isValid())
                bytes += (size_t)img.getWidth() * (size_t)img.getHeight();
        return bytes;
    }

    GeometryKey currentGeometry() const noexcept { return activeGeometry; }
    uint64_t getBlurCount() const noexcept { return blurCount; }
    uint64_t getHitCount() const noexcept { return hitCount; }

private:
    GeometryKey activeGeometry;
    std::array<juce::Image, maxEntries> entries;
    uint64_t blurCount = 0;
    uint64_t hitCount = 0;
};

// ---------------------------------------------------------------------------
// Offscreen cache for RoomSurface's static background fill + radial gradient.
// Regenerated only when logical dimensions or display scale change.
// ---------------------------------------------------------------------------
class RoomBackgroundCache
{
public:
    void invalidate()
    {
        image = {};
        cachedWidth = 0;
        cachedHeight = 0;
        cachedScaleKey = 0;
    }

    void invalidateIfSizeChanged(int width, int height)
    {
        if (width != cachedWidth || height != cachedHeight)
            invalidate();
    }

    const juce::Image& getOrCreate(int width,
                                   int height,
                                   float displayScale,
                                   juce::Colour bgColour,
                                   juce::Colour glowColour)
    {
        static const juce::Image empty;
        if (width <= 0 || height <= 0)
            return empty;

        const int scaleKey = quantizeScale(displayScale);
        if (image.isValid() && cachedWidth == width && cachedHeight == height && cachedScaleKey == scaleKey) {
            ++hitCount;
            return image;
        }

        const float effectiveScale = (std::isfinite(displayScale) && displayScale > 0.0f) ? displayScale : 1.0f;
        const int pixelW = juce::jmax(1, (int)std::ceil((double)width * (double)effectiveScale));
        const int pixelH = juce::jmax(1, (int)std::ceil((double)height * (double)effectiveScale));

        juce::Image nextImage(juce::Image::RGB, pixelW, pixelH, false);
        nextImage.setBackupEnabled(false);

        {
            juce::Graphics bg(nextImage);
            const float scaleX = (float)pixelW / (float)width;
            const float scaleY = (float)pixelH / (float)height;
            if (scaleX != 1.0f || scaleY != 1.0f)
                bg.addTransform(juce::AffineTransform::scale(scaleX, scaleY));

            bg.fillAll(bgColour);
            juce::ColourGradient glow(glowColour.withAlpha(0.55f),
                                      (float)width * 0.5f,
                                      (float)height * 0.92f,
                                      bgColour.withAlpha(0.0f),
                                      (float)width * 0.5f,
                                      (float)height * 0.1f,
                                      true);
            bg.setGradientFill(glow);
            bg.fillRect(0, 0, width, height);
        }

        image = std::move(nextImage);
        cachedWidth = width;
        cachedHeight = height;
        cachedScaleKey = scaleKey;
        ++renderCount;
        return image;
    }

    void paint(juce::Graphics& g,
               int width,
               int height,
               juce::Colour bgColour,
               juce::Colour glowColour)
    {
        const float scale = g.getInternalContext().getPhysicalPixelScaleFactor();
        const auto& cached = getOrCreate(width, height, scale, bgColour, glowColour);
        if (!cached.isValid())
            return;

        if (cached.getWidth() == width && cached.getHeight() == height)
            g.drawImageAt(cached, 0, 0);
        else
            g.drawImage(cached, juce::Rectangle<float>(0.0f, 0.0f, (float)width, (float)height));
    }

    uint64_t getRenderCount() const noexcept { return renderCount; }
    uint64_t getHitCount() const noexcept { return hitCount; }

private:
    juce::Image image;
    int cachedWidth = 0;
    int cachedHeight = 0;
    int cachedScaleKey = 0;
    uint64_t renderCount = 0;
    uint64_t hitCount = 0;
};

// ---------------------------------------------------------------------------
// Exact dirty rectangle enclosing RoomSurface::paintWaitingFigure.
// Ripple rings expand to r = 26 + phase * 30 <= 56 px with 1.5 px stroke,
// centered at (peers.centreX, peers.centreY - 14). A 2 px stroke+AA margin
// yields a 116x116 px dirty rect (< 5% of a 960x640 window).
// ---------------------------------------------------------------------------
inline constexpr float waitingFigureOffsetY = -14.0f;
inline constexpr float waitingMaxRippleRadius = 56.0f;
inline constexpr float waitingStrokeMargin = 2.0f;

inline juce::Rectangle<int> waitingFigureBounds(juce::Rectangle<int> peersBounds,
                                                juce::Rectangle<int> surfaceBounds) noexcept
{
    if (peersBounds.isEmpty() || surfaceBounds.isEmpty())
        return {};

    const auto wb = peersBounds.toFloat();
    const float cx = wb.getCentreX();
    const float cy = wb.getCentreY() + waitingFigureOffsetY;
    constexpr float halfExtent = waitingMaxRippleRadius + waitingStrokeMargin;
    const juce::Rectangle<float> figureRect(cx - halfExtent,
                                            cy - halfExtent,
                                            halfExtent * 2.0f,
                                            halfExtent * 2.0f);
    return figureRect.getSmallestIntegerContainer().getIntersection(surfaceBounds);
}

// ---------------------------------------------------------------------------
// Noise-floor and speaking-activity tracker updated in ParticipantTile::tick
// so ParticipantTile::paint stays pure and idle tiles suppress repaints.
// ---------------------------------------------------------------------------
class SpeakingActivityTracker
{
public:
    // Advances smoothing and returns true iff the tile needs a repaint.
    bool tick(float rawLevel, double nowMs, bool mutedNow, bool entranceRunning) noexcept
    {
        const double dtMs = (lastTickMs > 0.0) ? juce::jmax(1.0, nowMs - lastTickMs) : 33.333;
        lastTickMs = nowMs;

        // Ambient noise floor: slow minimum tracking, so a constant room hiss
        // or fan never counts as 'speaking'.
        const double floorDt = nowMs - floorMs;
        if (floorDt > 40.0) {
            floorMs = nowMs;
            if (rawLevel < noiseFloor)
                noiseFloor += (rawLevel - noiseFloor) * 0.5f;   // drop fast to follow quieter input
            else
                noiseFloor += (rawLevel - noiseFloor) * 0.008f; // rise very slowly
            noiseFloor = juce::jlimit(0.0f, 0.5f, noiseFloor);
        }

        const float prevActivity = activity;
        const bool muteChanged = hasMutedState && (mutedNow != lastMuted);
        lastMuted = mutedNow;
        hasMutedState = true;

        const float act = juce::jlimit(0.0f, 1.0f, (rawLevel - noiseFloor - 0.05f) / 0.15f);
        const float stepFactor = (float)juce::jlimit(0.0, 2.0, dtMs / 33.333);
        const float alpha = 1.0f - std::pow(1.0f - 0.22f, stepFactor);
        activity = activity + (act - activity) * alpha;
        if (mutedNow)
            activity *= std::pow(0.85f, stepFactor);
        if (act == 0.0f && activity < 0.001f)
            activity = 0.0f;

        const bool glowAnimating = activity > 0.02f;
        const bool activityChanged = std::abs(activity - prevActivity) > 0.002f
                                  || (activity == 0.0f && prevActivity != 0.0f);
        return entranceRunning || muteChanged || glowAnimating || activityChanged;
    }

    float currentGlow() const noexcept { return juce::jlimit(0.0f, 1.0f, activity); }
    float currentActivity() const noexcept { return activity; }
    float currentNoiseFloor() const noexcept { return noiseFloor; }

private:
    float activity = 0.0f;
    float noiseFloor = 0.02f;
    double floorMs = 0.0;
    double lastTickMs = 0.0;
    bool lastMuted = false;
    bool hasMutedState = false;
};

} // namespace roomrendercache
