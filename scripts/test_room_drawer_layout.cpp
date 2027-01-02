// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomDrawerLayout.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <iostream>
#include <numeric>

namespace
{

void testSettingsColumnAndStacking()
{
    // Narrow widths (< 360px) stack labels above controls with zero left indent.
    for (int width : {200, 320, 359}) {
        assert(roomdrawer::shouldStackSettingsRows(width));
        assert(roomdrawer::settingsLeftIndent(width) == 0);
    }

    // 360px and wider use a proportional left column clamped to [96, 138].
    assert(!roomdrawer::shouldStackSettingsRows(360));
    const int indent360 = roomdrawer::settingsLeftIndent(360);
    assert(indent360 >= roomdrawer::kMinSettingsLeftIndent);
    assert(indent360 <= roomdrawer::kMaxSettingsLeftIndent);

    assert(!roomdrawer::shouldStackSettingsRows(400));
    const int indent400 = roomdrawer::settingsLeftIndent(400);
    assert(indent400 >= roomdrawer::kMinSettingsLeftIndent);
    assert(indent400 <= roomdrawer::kMaxSettingsLeftIndent);
    assert(indent400 >= indent360);

    // Modal dialog (500px) keeps the full 138px left column.
    assert(!roomdrawer::shouldStackSettingsRows(500));
    assert(roomdrawer::settingsLeftIndent(500) == 138);
}

void testStreamControlsPreferredHeight()
{
    // Side-by-side at 400px and 500px: 2 rows without cable hint, 4 rows with cable hint.
    for (int width : {400, 500}) {
        assert(roomdrawer::streamControlsPreferredHeight({width, 24, false, false}) == 48);
        assert(roomdrawer::streamControlsPreferredHeight({width, 24, true, false}) == 48);
        assert(roomdrawer::streamControlsPreferredHeight({width, 24, true, true}) == 96);
    }

    // Stacked at 200px and 320px: label (20) + chooser (24) + optional action (24) + detail (24) + optional hint (72).
    for (int width : {200, 320}) {
        const int noAction = roomdrawer::streamControlsPreferredHeight({width, 24, false, false});
        const int withAction = roomdrawer::streamControlsPreferredHeight({width, 24, true, false});
        const int withHint = roomdrawer::streamControlsPreferredHeight({width, 24, true, true});
        assert(noAction == 20 + 24 + 24);
        assert(withAction == noAction + 24);
        assert(withHint == withAction + 72);
        assert(withAction > roomdrawer::streamControlsPreferredHeight({400, 24, true, false}));
        assert(withHint > roomdrawer::streamControlsPreferredHeight({400, 24, true, true}));
    }
}

void testSettingsPreferredHeight()
{
    // Wide drawer (400px) and modal dialog (500px) match the historical 548px baseline
    // (120px top controls + 428px device selector).
    for (int width : {400, 500}) {
        roomdrawer::SettingsHeightSpec spec;
        spec.width = width;
        spec.itemHeight = 24;
        spec.streamHasActionRow = true;
        spec.streamHasCableHint = false;
        assert(roomdrawer::settingsPreferredHeight(spec) == 548);
    }

    // Narrow drawer (200px, 320px) expands dynamically so deviceSelector keeps its full 428px space.
    for (int width : {200, 320}) {
        roomdrawer::SettingsHeightSpec spec;
        spec.width = width;
        spec.itemHeight = 24;
        spec.streamHasActionRow = true;
        spec.streamHasCableHint = false;
        const int h = roomdrawer::settingsPreferredHeight(spec);
        // automaticLatency(24) + sendFormat(20+24) + sendChannels(20+24) + stream(20+24+24+24) + deviceSelector(428)
        assert(h == 24 + 44 + 44 + 92 + 428);
        assert(h > 548);

        spec.streamHasCableHint = true;
        assert(roomdrawer::settingsPreferredHeight(spec) == h + 72);

        spec.streamHasCableHint = false;
        spec.showPrivacyToggle = true;
        assert(roomdrawer::settingsPreferredHeight(spec) == h + 44);
    }
}

void testPeerActionButtonsWrapping()
{
    // Below 320px (e.g. 200px, 319px): two rows ([bypass, edit, remove] equal thirds; [up, down] equal halves).
    for (int width : {200, 319}) {
        assert(roomdrawer::shouldWrapPeerActionButtons(width));
        const auto layout = roomdrawer::computePeerActionButtonWidths(width);
        assert(layout.wrapped);
        assert(layout.widths[0] + layout.widths[1] + layout.widths[2] == width);
        assert(layout.widths[3] + layout.widths[4] == width);
        assert(layout.widths[0] == width / 3);
        assert(layout.widths[1] == width / 3);
        assert(layout.widths[3] == width / 2);
        assert(roomdrawer::peerActionButtonsHeight(width, 30, 4) == 64);
    }

    // At 320px and wider (320px, 400px, 500px): single row with all five buttons summing to available width.
    for (int width : {320, 400, 500}) {
        assert(!roomdrawer::shouldWrapPeerActionButtons(width));
        const auto layout = roomdrawer::computePeerActionButtonWidths(width);
        assert(!layout.wrapped);
        const int total = std::accumulate(layout.widths.begin(), layout.widths.end(), 0);
        assert(total == width);
        for (int w : layout.widths)
            assert(w > 0);
        assert(roomdrawer::peerActionButtonsHeight(width, 30, 4) == 30);
    }

    // Preferred height grows by exactly one button row + gap when narrow, and stays compact when wide.
    const int base = 400;
    const int h200 = roomdrawer::peerReceivePreferredHeight({200, 12, base, 30, 4});
    const int h320 = roomdrawer::peerReceivePreferredHeight({320, 12, base, 30, 4});
    const int h368 = roomdrawer::peerReceivePreferredHeight({368, 12, base, 30, 4});
    const int h400 = roomdrawer::peerReceivePreferredHeight({400, 12, base, 30, 4});
    const int h500 = roomdrawer::peerReceivePreferredHeight({500, 12, base, 30, 4});

    // At 200px and 320px view width, available width (minus 24px padding) is 176px and 296px (< 320px) -> wrapped.
    assert(h200 == base + 64);
    assert(h320 == base + 64);
    // At 368px (floating window), 400px, 500px view width, available width is >= 344px (>= 320px) -> single row.
    assert(h368 == base + 30);
    assert(h400 == base + 30);
    assert(h500 == base + 30);
}

} // namespace

int main()
{
    testSettingsColumnAndStacking();
    testStreamControlsPreferredHeight();
    testSettingsPreferredHeight();
    testPeerActionButtonsWrapping();
    std::cout << "test_room_drawer_layout: all tests passed.\n";
    return 0;
}
