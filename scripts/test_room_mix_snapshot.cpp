// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
#include "../Source/RoomMixSnapshot.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

int main()
{
    using namespace roommixsnapshot;

    // 1. Filename sanitization
    assert(sanitizeFileName("Show \"A\" / Night 1?") == "Show__A____Night_1_");
    assert(sanitizeFileName("   ") == "snapshot");
    assert(sanitizeFileName("...lead") == "lead");

    // 2. Full XML round-trip with special characters
    MixSnapshotData snap;
    snap.name = "Podcast \"Live\" & Guests <Ep.1> 'Final'";
    snap.roomHint = "Room & <Studio>";
    snap.savedAtEpochMs = 1735450000123LL;
    snap.self.streamGain = 1.25f;
    snap.self.streamPan = -0.35f;
    snap.self.streamMuted = true;
    snap.self.streamAudition = true;
    snap.self.streamVcaGroup = 2;
    snap.self.sharedAux2SendGain = 0.65f;

    snap.buses.sharedReverbLevel = 0.42f;
    snap.buses.sharedReverbHearEnabled = false;
    snap.buses.sharedReverbSendMuted = true;
    snap.buses.sharedReverbBypassed = true;
    snap.buses.sharedReverbPreFader = true;
    snap.buses.sharedAux2ReturnGain = 1.4f;
    snap.buses.sharedAux2Muted = true;
    snap.buses.sharedAux2Soloed = true;
    snap.buses.sharedAux2Bypassed = true;
    snap.buses.sharedAux2ToMonitor = false;
    snap.buses.sharedAux2ToStream = false;

    snap.vca.gains = {0.5f, 1.0f, 1.5f, 0.0f};
    snap.vca.mutes = {false, true, false, true};

    snap.peers.push_back({"Alice & Co <Host>", 1.5f, -0.75f, true, false, 2, 0.8f, 0});
    snap.peers.push_back({"Bob \"Mic\" '2'", 0.35f, 0.5f, false, true, 1, 1.2f, 3});

    const std::string xml = serializeXml(snap);
    MixSnapshotData loaded;
    assert(deserializeXml(xml, loaded));
    assert(loaded == snap);

    // 3. Numeric clamping on out-of-range / NaN / garbage attributes
    const std::string badNums = R"(<?xml version="1.0" encoding="UTF-8"?>
<MixSnapshot version="0" name="Clamp Test" savedAtEpochMs="-5">
  <Self streamGain="9.5" streamPan="-4.0" streamMuted="1" streamVcaGroup="9" sharedAux2SendGain="-2.0"/>
  <Buses sharedReverbLevel="nan" sharedAux2ReturnGain="3.5" sharedReverbHearEnabled="0"/>
  <Vca g0="-1.0" m0="1" g1="5.0" g2="abc" g3="0.5"/>
  <Peer userName="Tester" levelGain="99" pan="2.5" muted="true" soloed="0" sharedReverbTapMode="7" sharedAux2SendGain="-0.5" vcaGroup="-4"/>
</MixSnapshot>)";
    MixSnapshotData clamped;
    assert(deserializeXml(badNums, clamped));
    assert(clamped.version == 1);
    assert(clamped.savedAtEpochMs == 0);
    assert(std::fabs(clamped.self.streamGain - 2.0f) < 1e-5f);
    assert(std::fabs(clamped.self.streamPan - (-1.0f)) < 1e-5f);
    assert(clamped.self.streamMuted);
    assert(clamped.self.streamVcaGroup == -1);
    assert(std::fabs(clamped.self.sharedAux2SendGain - 0.0f) < 1e-5f);
    assert(std::fabs(clamped.buses.sharedReverbLevel - 0.25f) < 1e-5f);
    assert(std::fabs(clamped.buses.sharedAux2ReturnGain - 2.0f) < 1e-5f);
    assert(!clamped.buses.sharedReverbHearEnabled);
    assert(std::fabs(clamped.vca.gains[0] - 0.0f) < 1e-5f);
    assert(clamped.vca.mutes[0]);
    assert(std::fabs(clamped.vca.gains[1] - 2.0f) < 1e-5f);
    assert(std::fabs(clamped.vca.gains[2] - 1.0f) < 1e-5f);
    assert(std::fabs(clamped.vca.gains[3] - 0.5f) < 1e-5f);
    assert(clamped.peers.size() == 1);
    assert(std::fabs(clamped.peers[0].levelGain - 2.0f) < 1e-5f);
    assert(std::fabs(clamped.peers[0].pan - 1.0f) < 1e-5f);
    assert(clamped.peers[0].muted);
    assert(!clamped.peers[0].soloed);
    assert(clamped.peers[0].sharedReverbTapMode == 2);
    assert(std::fabs(clamped.peers[0].sharedAux2SendGain - 0.0f) < 1e-5f);
    assert(clamped.peers[0].vcaGroup == -1);

    // 4. Missing optional sections use defaults cleanly
    const std::string minimal = R"(<MixSnapshot name="Minimal"></MixSnapshot>)";
    MixSnapshotData minLoaded;
    assert(deserializeXml(minimal, minLoaded));
    assert(minLoaded.name == "Minimal");
    assert(minLoaded.peers.empty());
    assert(std::fabs(minLoaded.self.streamGain - 1.0f) < 1e-5f);
    assert(std::fabs(minLoaded.buses.sharedReverbLevel - 0.25f) < 1e-5f);
    assert(std::fabs(minLoaded.vca.gains[0] - 1.0f) < 1e-5f);

    // 5. Reject invalid XML
    MixSnapshotData invalid;
    assert(!deserializeXml("", invalid));
    assert(!deserializeXml("<Other name=\"x\"/>", invalid));
    assert(!deserializeXml("<MixSnapshot name=\"\"/>", invalid));

    // 6. matchPeers with present, missing, extra, and duplicate users
    MixSnapshotData matchSnap;
    matchSnap.name = "Match";
    matchSnap.peers.push_back({"Alice"});
    matchSnap.peers.push_back({"Bob"});
    matchSnap.peers.push_back({"Carol"});
    matchSnap.peers.push_back({"Alice"}); // duplicate ignored

    const auto mr = matchPeers(matchSnap, {"Bob", "Dave", "Alice", "Eve", "Dave"});
    assert((mr.matched == std::vector<std::string>{"Alice", "Bob"}));
    assert((mr.missingInRoom == std::vector<std::string>{"Carol"}));
    assert((mr.extraInRoom == std::vector<std::string>{"Dave", "Eve"}));

    std::cout << "test_room_mix_snapshot PASSED\n";
    return 0;
}
