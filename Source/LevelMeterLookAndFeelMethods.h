// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

// Slim overrides on top of deps/ff_meters/LookAndFeel/LevelMeterLookAndFeelMethods.h
// (inherited via SonoLookAndFeelBase in SonoLookAndFeel.h).

#define LEVELMETERMAXTEXTWIDTH 50.0f
#define LEVELMETERMINTEXTWIDTH 40.0f

void setupDefaultMeterColours () override
{
    SonoLookAndFeelBase::setupDefaultMeterColours();

    setColour (foleys::LevelMeter::lmTicksColour,            juce::Colour (0x20ffffff));
    setColour (foleys::LevelMeter::lmOutlineColour,          juce::Colours::darkgrey);
    setColour (foleys::LevelMeter::lmBackgroundColour,       juce::Colour (0x00050a29));
    setColour (foleys::LevelMeter::lmMeterOutlineColour,     juce::Colour (0x55909090));
    setColour (foleys::LevelMeter::lmMeterBackgroundColour,  juce::Colour (0xff000000));
    setColour (foleys::LevelMeter::lmMeterGradientMidColour, juce::Colours::yellow);
}

void updateMeterGradients () override
{
    SonoLookAndFeelBase::updateMeterGradients();
    sonoHorizontalGradient.clearColours();
    sonoVerticalGradient.clearColours();
}

juce::Rectangle<float> getMeterBarBounds (juce::Rectangle<float> bounds,
                                          foleys::LevelMeter::MeterFlags meterType) const override
{
    if (meterType & foleys::LevelMeter::Minimal)
    {
        if (meterType & foleys::LevelMeter::Horizontal)
        {
            const auto margin = bounds.getHeight() * 0.05f;
            const auto h      = bounds.getHeight() - 2.0f * margin;
            const auto w      = (meterType & foleys::LevelMeter::MaxNumber)
                                    ? std::max (std::min (h * 2, LEVELMETERMAXTEXTWIDTH), LEVELMETERMINTEXTWIDTH)
                                    : h;
            const auto left   = bounds.getX() + margin;
            const auto right  = bounds.getRight() - (4.0f * margin + w);
            return juce::Rectangle<float> (bounds.getX() + margin,
                                           bounds.getY() + margin,
                                           right - left,
                                           h);
        }

        const auto margin = bounds.getWidth() * 0.05f;
        const auto cliph  = jmin (bounds.getWidth() * 0.5f, 7.0f);
        const auto top    = bounds.getY() + 2.0f * margin + cliph;
        const auto bottom = (meterType & foleys::LevelMeter::MaxNumber)
                                ? bounds.getBottom() - (3.0f * margin + (bounds.getWidth() - margin * 2.0f))
                                : bounds.getBottom() - margin;
        return juce::Rectangle<float> (bounds.getX() + margin, top,
                                       bounds.getWidth() - margin * 2.0f, bottom - top);
    }

    return SonoLookAndFeelBase::getMeterBarBounds (bounds, meterType);
}

juce::Rectangle<float> getMeterTickmarksBounds (juce::Rectangle<float> bounds,
                                                foleys::LevelMeter::MeterFlags meterType) const override
{
    if (meterType & foleys::LevelMeter::Minimal)
    {
        if (meterType & foleys::LevelMeter::Horizontal)
            return getMeterBarBounds (bounds, meterType).reduced (0.0, 0.0);

        return getMeterBarBounds (bounds, meterType).reduced (2.0, 0.0);
    }

    if (meterType & foleys::LevelMeter::Vintage)
        return bounds;

    if (meterType & foleys::LevelMeter::Horizontal)
    {
        const auto margin = bounds.getHeight() * 0.05f;
        const auto h      = bounds.getHeight() * 0.5f - 2.0f * margin;
        const auto w      = (meterType & foleys::LevelMeter::MaxNumber)
                                ? std::max (std::min (h * 2, LEVELMETERMAXTEXTWIDTH), LEVELMETERMINTEXTWIDTH)
                                : h;
        const auto left   = 60.0f + 3.0f * margin;
        const auto right  = bounds.getRight() - (4.0f * margin + w * 0.5f);
        return juce::Rectangle<float> (bounds.getX() + left,
                                       bounds.getCentreY() + margin,
                                       right - left,
                                       h);
    }

    const auto margin = bounds.getWidth() * 0.05f;
    const auto w      = bounds.getWidth() * 0.45f;
    const auto cliph  = jmin (bounds.getWidth() * 0.5f, 7.0f);
    const auto top    = bounds.getY() + 2.0f * margin + cliph + 2.0f;
    const auto bottom = bounds.getBottom() - (2.0f * margin + 25.0f + 2.0f);
    return juce::Rectangle<float> (bounds.getCentreX(), top, w, bottom - top);
}

juce::Rectangle<float> getMeterClipIndicatorBounds (juce::Rectangle<float> bounds,
                                                    foleys::LevelMeter::MeterFlags meterType) const override
{
    if (meterType & foleys::LevelMeter::Minimal)
    {
        if (meterType & foleys::LevelMeter::Horizontal)
        {
            const auto margin = bounds.getHeight() * 0.05f;
            const auto h      = bounds.getHeight() - 2.0f * margin;
            const auto w      = (meterType & foleys::LevelMeter::MaxNumber)
                                    ? std::max (std::min (h * 2, LEVELMETERMAXTEXTWIDTH), LEVELMETERMINTEXTWIDTH)
                                    : h;
            return juce::Rectangle<float> (bounds.getRight() - (margin + w),
                                           bounds.getY() + margin,
                                           w,
                                           h);
        }

        const auto margin = bounds.getWidth() * 0.05f;
        const auto w      = bounds.getWidth() - margin * 2.0f;
        const auto h      = jmin (w * 0.5f, 7.0f);
        return juce::Rectangle<float> (bounds.getX() + margin,
                                       bounds.getY() + margin,
                                       w,
                                       h);
    }

    return SonoLookAndFeelBase::getMeterClipIndicatorBounds (bounds, meterType);
}

juce::Rectangle<float> getMeterMaxNumberBounds (juce::Rectangle<float> bounds,
                                                foleys::LevelMeter::MeterFlags meterType) const override
{
    if ((meterType & foleys::LevelMeter::Minimal)
        && (meterType & foleys::LevelMeter::MaxNumber)
        && (meterType & foleys::LevelMeter::Horizontal))
    {
        const auto margin = bounds.getHeight() * 0.05f;
        const auto h      = bounds.getHeight() - 2.0f * margin;
        const auto w      = std::max (std::min (h * 2, LEVELMETERMAXTEXTWIDTH), LEVELMETERMINTEXTWIDTH);
        return juce::Rectangle<float> (bounds.getRight() - (margin + w),
                                       bounds.getY() + margin,
                                       w,
                                       h);
    }

    return SonoLookAndFeelBase::getMeterMaxNumberBounds (bounds, meterType);
}

void drawMeterBars (juce::Graphics& g,
                    foleys::LevelMeter::MeterFlags meterType,
                    juce::Rectangle<float> bounds,
                    const foleys::LevelMeterSource* source,
                    int fixedNumChannels,
                    int selectedChannel) override
{
    if (source == nullptr)
        return;

    if (! (meterType & foleys::LevelMeter::Minimal))
    {
        SonoLookAndFeelBase::drawMeterBars (g, meterType, bounds, source, fixedNumChannels, selectedChannel);
        return;
    }

    const juce::Rectangle<float> innerBounds = getMeterInnerBounds (bounds, meterType);
    const int numChannels      = source->getNumChannels();
    const int numDrawnChannels = fixedNumChannels < 0 ? numChannels : fixedNumChannels;
    const int startCh          = selectedChannel < 0 ? 0 : selectedChannel;

    if (meterType & foleys::LevelMeter::Horizontal)
    {
        const float height = innerBounds.getHeight() / numDrawnChannels;
        juce::Rectangle<float> meter = innerBounds.withHeight (height);
        int dispch = 0;
        for (int channel = startCh; channel < numChannels && dispch < numDrawnChannels; ++channel, ++dispch)
        {
            meter.setY (height * dispch);
            juce::Rectangle<float> meterBarBounds = getMeterBarBounds (meter, meterType);
            drawMeterBar (g, meterType, meterBarBounds,
                          source->getRMSLevel (channel),
                          source->getMaxLevel (channel));
            const float reduction = source->getReductionLevel (channel);
            if (reduction < 1.0)
                drawMeterReduction (g, meterType,
                                    meterBarBounds.withBottom (meterBarBounds.getCentreY()),
                                    reduction);

            juce::Rectangle<float> clip = getMeterClipIndicatorBounds (meter, meterType);
            if (! clip.isEmpty())
                drawClipIndicator (g, meterType, clip, source->getClipFlag (channel));

            juce::Rectangle<float> maxNum = getMeterMaxNumberBounds (meter, meterType);
            if (! maxNum.isEmpty())
                drawMaxNumber (g, meterType, maxNum, source->getMaxOverallLevel (channel));

            juce::Rectangle<float> ticks = getMeterTickmarksBounds (meter, meterType);
            if (! ticks.isEmpty())
                drawTickMarks (g, meterType, ticks);
        }
    }
    else
    {
        const float width = innerBounds.getWidth() / numDrawnChannels;
        juce::Rectangle<float> meter = innerBounds.withWidth (width);
        int dispch = 0;
        for (int channel = startCh; channel < numChannels && dispch < numDrawnChannels; ++channel, ++dispch)
        {
            meter.setX (width * dispch);
            juce::Rectangle<float> meterBarBounds = getMeterBarBounds (meter, meterType);
            drawMeterBar (g, meterType, meterBarBounds,
                          source->getRMSLevel (channel),
                          source->getMaxLevel (channel));
            const float reduction = source->getReductionLevel (channel);
            if (reduction < 1.0)
                drawMeterReduction (g, meterType,
                                    meterBarBounds.withLeft (meterBarBounds.getCentreX()),
                                    reduction);

            juce::Rectangle<float> clip = getMeterClipIndicatorBounds (meter, meterType);
            if (! clip.isEmpty())
                drawClipIndicator (g, meterType, clip, source->getClipFlag (channel));

            juce::Rectangle<float> maxNum = getMeterMaxNumberBounds (
                innerBounds.withWidth (width).withX (innerBounds.getX() + channel * width), meterType);
            if (! maxNum.isEmpty())
                drawMaxNumber (g, meterType, maxNum, source->getMaxOverallLevel (channel));

            juce::Rectangle<float> ticks = getMeterTickmarksBounds (meter, meterType);
            if (! ticks.isEmpty())
                drawTickMarks (g, meterType, ticks);
        }
    }
}

void drawMeterBarsBackground (juce::Graphics& g,
                              foleys::LevelMeter::MeterFlags meterType,
                              juce::Rectangle<float> bounds,
                              int numChannels,
                              int fixedNumChannels) override
{
    if (! (meterType & foleys::LevelMeter::Minimal))
    {
        SonoLookAndFeelBase::drawMeterBarsBackground (g, meterType, bounds, numChannels, fixedNumChannels);
        return;
    }

    const juce::Rectangle<float> innerBounds = getMeterInnerBounds (bounds, meterType);
    const int numDrawnChannels = fixedNumChannels < 0 ? numChannels : fixedNumChannels;
    if (meterType & foleys::LevelMeter::Horizontal)
    {
        const float height = innerBounds.getHeight() / numDrawnChannels;
        juce::Rectangle<float> meter = innerBounds.withHeight (height);
        for (int channel = 0; channel < numDrawnChannels; ++channel)
        {
            meter.setY (height * channel);
            drawMeterBarBackground (g, meterType, getMeterBarBounds (meter, meterType));
            juce::Rectangle<float> clip = getMeterClipIndicatorBounds (meter, meterType);
            if (! clip.isEmpty())
                drawClipIndicatorBackground (g, meterType, clip);
        }
    }
    else
    {
        const float width = innerBounds.getWidth() / numDrawnChannels;
        juce::Rectangle<float> meter = innerBounds.withWidth (width);
        for (int channel = 0; channel < numDrawnChannels; ++channel)
        {
            meter.setX (width * channel);
            drawMeterBarBackground (g, meterType, getMeterBarBounds (meter, meterType));
            juce::Rectangle<float> clip = getMeterClipIndicatorBounds (meter, meterType);
            if (! clip.isEmpty())
                drawClipIndicatorBackground (g, meterType, clip);
        }
    }
}

void drawMeterBar (juce::Graphics& g,
                   foleys::LevelMeter::MeterFlags meterType,
                   juce::Rectangle<float> bounds,
                   float rms, float peak) override
{
    if (meterType & (foleys::LevelMeter::Vintage | foleys::LevelMeter::Reduction))
    {
        SonoLookAndFeelBase::drawMeterBar (g, meterType, bounds, rms, peak);
        return;
    }

    const auto infinity = -80.0f;
    const auto rmsDb    = juce::Decibels::gainToDecibels (rms,  infinity);
    const auto peakDb   = juce::Decibels::gainToDecibels (peak, infinity);

    const juce::Rectangle<float> floored (ceilf (bounds.getX()) + 1.0f, ceilf (bounds.getY()) + 1.0f,
                                          floorf (bounds.getRight()) - (ceilf (bounds.getX() + 2.0f)),
                                          floorf (bounds.getBottom()) - (ceilf (bounds.getY()) + 2.0f));

    if (meterType & foleys::LevelMeter::Horizontal)
    {
        if (sonoHorizontalGradient.getNumColours() < 2)
        {
            sonoHorizontalGradient = juce::ColourGradient (findColour (foleys::LevelMeter::lmMeterGradientLowColour),
                                                           floored.getX(), floored.getY(),
                                                           findColour (foleys::LevelMeter::lmMeterGradientMaxColour),
                                                           floored.getRight(), floored.getY(), false);
            sonoHorizontalGradient.addColour (0.5, findColour (foleys::LevelMeter::lmMeterGradientLowColour));
            sonoHorizontalGradient.addColour (0.75, findColour (foleys::LevelMeter::lmMeterGradientMidColour));
        }
        g.setGradientFill (sonoHorizontalGradient);
        g.fillRect (floored.withRight (floored.getRight() - rmsDb * floored.getWidth() / infinity));

        if (peakDb > -49.0)
        {
            g.setColour (findColour ((peakDb > -0.3f) ? foleys::LevelMeter::lmMeterMaxOverColour :
                                     ((peakDb > -5.0) ? foleys::LevelMeter::lmMeterMaxWarnColour :
                                      foleys::LevelMeter::lmMeterMaxNormalColour)));
            g.drawVerticalLine (juce::roundToInt (floored.getRight() - juce::jmax (peakDb * floored.getWidth() / infinity, 0.0f)),
                                floored.getY(), floored.getBottom());
        }
    }
    else
    {
        if (sonoVerticalGradient.getNumColours() < 2)
        {
            sonoVerticalGradient = juce::ColourGradient (findColour (foleys::LevelMeter::lmMeterGradientLowColour),
                                                         floored.getX(), floored.getBottom(),
                                                         findColour (foleys::LevelMeter::lmMeterGradientMaxColour),
                                                         floored.getX(), floored.getY(), false);
            sonoVerticalGradient.addColour (0.5f, findColour (foleys::LevelMeter::lmMeterGradientLowColour));
            sonoVerticalGradient.addColour (0.75f, findColour (foleys::LevelMeter::lmMeterGradientMidColour));
        }
        g.setGradientFill (sonoVerticalGradient);
        g.fillRect (floored.withTop (floored.getY() + rmsDb * floored.getHeight() / infinity));

        if (peakDb > -49.0f)
        {
            g.setColour (findColour ((peakDb > -0.3f) ? foleys::LevelMeter::lmMeterMaxOverColour :
                                     ((peakDb > -5.0f) ? foleys::LevelMeter::lmMeterMaxWarnColour :
                                      foleys::LevelMeter::lmMeterMaxNormalColour)));
            g.drawHorizontalLine (juce::roundToInt (floored.getY() + juce::jmax (peakDb * floored.getHeight() / infinity, 0.0f)),
                                  floored.getX(), floored.getRight());
        }
    }
}

void drawTickMarks (juce::Graphics& g,
                    foleys::LevelMeter::MeterFlags meterType,
                    juce::Rectangle<float> bounds) override
{
    if (! (meterType & foleys::LevelMeter::Minimal)
        && ((meterType & foleys::LevelMeter::Vintage) || (meterType & foleys::LevelMeter::Horizontal)))
    {
        SonoLookAndFeelBase::drawTickMarks (g, meterType, bounds);
        return;
    }

    const auto infinity = meterType & foleys::LevelMeter::Reduction ? -30.0f : -80.0f;

    g.setColour (findColour (foleys::LevelMeter::lmTicksColour));
    if (meterType & foleys::LevelMeter::Minimal)
    {
        if (meterType & foleys::LevelMeter::Horizontal)
        {
            for (int i = 1; i < 10; ++i)
                g.drawVerticalLine (juce::roundToInt (bounds.getX() + i * 0.1f * bounds.getWidth()),
                                    bounds.getY() + 4,
                                    bounds.getBottom() - 4);
        }
        else
        {
            const auto h = (bounds.getHeight() - 2.0f) * 0.1f;
            for (int i = 1; i < 10; ++i)
                g.drawHorizontalLine (juce::roundToInt (bounds.getY() + i * h + 1),
                                      bounds.getX() + 2,
                                      bounds.getRight() - 2);
            if (h > 10 && bounds.getWidth() > 20)
            {
                g.setFont (h * 0.5f);
                for (int i = 0; i < 10; ++i)
                    g.drawFittedText (juce::String (i * 0.1 * infinity),
                                      juce::roundToInt (bounds.getX()),
                                      juce::roundToInt (bounds.getY() + i * h + 2),
                                      juce::roundToInt (bounds.getWidth()),
                                      juce::roundToInt (h * 0.6f),
                                      juce::Justification::centredTop, 1);
            }
        }
    }
    else
    {
        const auto h = (bounds.getHeight() - 2.0f) * 0.05f;
        g.setFont (h * 0.8f);
        for (int i = 0; i < 21; ++i)
        {
            const auto y = bounds.getY() + i * h;
            if (i % 2 == 0)
            {
                g.drawHorizontalLine (juce::roundToInt (y + 1),
                                      bounds.getX() + 4,
                                      bounds.getRight());
                if (i < 20)
                    g.drawFittedText (juce::String (i * 0.05 * infinity),
                                      juce::roundToInt (bounds.getX()),
                                      juce::roundToInt (y + 4),
                                      juce::roundToInt (bounds.getWidth()),
                                      juce::roundToInt (h * 0.6f),
                                      juce::Justification::topRight, 1);
            }
            else
            {
                g.drawHorizontalLine (juce::roundToInt (y + 2),
                                      bounds.getX() + 4,
                                      bounds.getCentreX());
            }
        }
    }
}

void drawMaxNumber (juce::Graphics& g,
                    foleys::LevelMeter::MeterFlags meterType,
                    juce::Rectangle<float> bounds,
                    float maxGain) override
{
    juce::ignoreUnused (meterType);

    g.setColour (findColour (foleys::LevelMeter::lmMeterBackgroundColour));
    g.fillRect (bounds);
    const float maxDb = juce::Decibels::gainToDecibels (maxGain, -80.0f);
    g.setColour (findColour (maxDb > 0.0 ? foleys::LevelMeter::lmTextClipColour : foleys::LevelMeter::lmTextColour));
    g.setFont (std::min (12.0f, bounds.getHeight() * 0.75f));
    g.drawFittedText (juce::String (maxDb, 1) + " dB",
                      bounds.reduced (2.0).toNearestInt(),
                      juce::Justification::centred, 1);
    g.setColour (findColour (foleys::LevelMeter::lmMeterOutlineColour));
    g.drawRect (bounds, 1.0);
}

private:

juce::ColourGradient sonoHorizontalGradient;
juce::ColourGradient sonoVerticalGradient;
