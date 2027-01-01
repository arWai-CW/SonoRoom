#include "../Source/SonobusPluginProcessorInternal.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <vector>

struct OscChatSecurityTestAccess {
    static void setJoinedGroup(SonobusAudioProcessor& processor, const String& group)
    {
        const ScopedLock sl(processor.mClientLock);
        processor.mCurrentJoinedGroup = group;
    }

    static SonobusAudioProcessor::EndpointState* addEndpoint(SonobusAudioProcessor& processor, const char* ipv4,
                                                             uint16_t port)
    {
        struct sockaddr_in addr {
        };
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        inet_pton(AF_INET, ipv4, &addr.sin_addr);
        return processor.findOrAddRawEndpoint(&addr, 0);
    }

    static SonobusAudioProcessor::RemotePeer* addPeer(SonobusAudioProcessor& processor,
                                                      SonobusAudioProcessor::EndpointState* endpoint,
                                                      const String& userName, const String& groupName,
                                                      const String& advertisedNickname = {})
    {
        auto* peer = processor.doAddRemotePeerIfNecessary(endpoint, AOO_ID_NONE, userName, groupName);
        if (peer != nullptr && advertisedNickname.isNotEmpty()) {
            const ScopedLock sl(peer->advertisedNicknameLock);
            peer->advertisedNickname = advertisedNickname;
        }
        return peer;
    }

    static bool dispatchMessage(SonobusAudioProcessor& processor, SonobusAudioProcessor::EndpointState* endpoint,
                                const char* data, int32_t size)
    {
        return processor.handleOtherMessage(endpoint, data, size);
    }

    static void callHandleLatInfo(SonobusAudioProcessor& processor, const juce::var& info,
                                  const String& expectedDestName)
    {
        processor.handleLatInfo(info, expectedDestName);
    }

    static void clearLatInfo(SonobusAudioProcessor& processor)
    {
        const ScopedLock sl(processor.mLatInfoLock);
        processor.mLatInfoList.clearQuick();
    }

    static void clearChatEvents(SonobusAudioProcessor& processor) { processor.mAllChatEvents.clearQuick(); }
};

namespace
{
class RecordingClientListener final : public SonobusAudioProcessor::ClientListener
{
public:
    struct LatSuggestEvent {
        String username;
        float latency = 0.0f;
    };

    struct GroupSuggestEvent {
        String username;
        String newGroup;
        String groupPass;
        bool isPublic = false;
        StringArray others;
    };

    void sbChatEventReceived(SonobusAudioProcessor*, const SBChatEvent& chatevent) override
    {
        chatEvents.push_back(chatevent);
    }

    void peerRequestedLatencyMatch(SonobusAudioProcessor*, const String& username, float latency) override
    {
        latSuggestEvents.push_back({username, latency});
    }

    void peerSuggestedNewGroup(SonobusAudioProcessor*, const String& username, const String& newgroup,
                               const String& grouppass, bool isPublic, const StringArray& others) override
    {
        groupSuggestEvents.push_back({username, newgroup, grouppass, isPublic, others});
    }

    void clear()
    {
        chatEvents.clear();
        latSuggestEvents.clear();
        groupSuggestEvents.clear();
    }

    std::vector<SBChatEvent> chatEvents;
    std::vector<LatSuggestEvent> latSuggestEvents;
    std::vector<GroupSuggestEvent> groupSuggestEvents;
};

std::vector<char> makeChatPacket(const String& group, const String& from, const String& targets, const String& tags,
                                 const String& text)
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream out(buf, sizeof(buf));
    out << osc::BeginMessage(SONOBUS_FULLMSG_CHAT) << group.toRawUTF8() << from.toRawUTF8() << targets.toRawUTF8()
        << tags.toRawUTF8() << text.toRawUTF8() << osc::EndMessage;
    return std::vector<char>(out.Data(), out.Data() + out.Size());
}

std::vector<char> makeReqLatInfoPacket()
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream out(buf, sizeof(buf));
    out << osc::BeginMessage(SONOBUS_FULLMSG_REQLATINFO) << osc::EndMessage;
    return std::vector<char>(out.Data(), out.Data() + out.Size());
}

std::vector<char> makeLatInfoPacket(const juce::var& latInfoArray)
{
    const String jsonStr = JSON::toString(latInfoArray, true, 6);
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream out(buf, sizeof(buf));
    out << osc::BeginMessage(SONOBUS_FULLMSG_LATINFO)
        << osc::Blob(jsonStr.toRawUTF8(), static_cast<int>(jsonStr.getNumBytesAsUTF8())) << osc::EndMessage;
    return std::vector<char>(out.Data(), out.Data() + out.Size());
}

std::vector<char> makeSuggestLatPacket(const String& username, float latency)
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream out(buf, sizeof(buf));
    out << osc::BeginMessage(SONOBUS_FULLMSG_SUGGESTLAT) << username.toRawUTF8() << latency << osc::EndMessage;
    return std::vector<char>(out.Data(), out.Data() + out.Size());
}

std::vector<char> makeSuggestGroupPacket(const String& user, const String& group, const String& pass, bool isPublic)
{
    DynamicObject::Ptr obj = new DynamicObject();
    obj->setProperty("user", user);
    obj->setProperty("group", group);
    obj->setProperty("group_pass", pass);
    obj->setProperty("public", isPublic);
    obj->setProperty("others", StringArray{"Alice", "Bob"});
    const String jsonStr = JSON::toString(obj.get(), true, 6);

    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream out(buf, sizeof(buf));
    out << osc::BeginMessage(SONOBUS_FULLMSG_SUGGEST_GROUP)
        << osc::Blob(jsonStr.toRawUTF8(), static_cast<int>(jsonStr.getNumBytesAsUTF8())) << osc::EndMessage;
    return std::vector<char>(out.Data(), out.Data() + out.Size());
}

std::vector<char> makeSessionModePacket(int32_t mode)
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream out(buf, sizeof(buf));
    out << osc::BeginMessage(SONOBUS_FULLMSG_SESSIONMODE) << mode << osc::EndMessage;
    return std::vector<char>(out.Data(), out.Data() + out.Size());
}

std::vector<char> makeRoomTitlePacket(const String& title)
{
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream out(buf, sizeof(buf));
    out << osc::BeginMessage(SONOBUS_FULLMSG_ROOMTITLE) << title.toRawUTF8() << osc::EndMessage;
    return std::vector<char>(out.Data(), out.Data() + out.Size());
}

juce::var makeLatEntry(const String& src, const String& dest, float latMs)
{
    DynamicObject::Ptr item = new DynamicObject();
    item->setProperty("srcname", src);
    item->setProperty("destname", dest);
    item->setProperty("latms", latMs);
    return item.get();
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    const auto check = [](bool condition, const char* label) {
        if (!condition)
            std::cerr << "FAIL: " << label << '\n';
        return condition;
    };

    bool ok = true;

    auto processor = std::make_unique<SonobusAudioProcessor>();
    RecordingClientListener listener;
    processor->addClientListener(&listener);
    processor->setCurrentUsername("SelfUser");

    // Set up endpoints:
    // 1. Unconnected external UDP endpoint
    auto* unknownEp = OscChatSecurityTestAccess::addEndpoint(*processor, "127.0.0.1", 41001);
    // 2. Same-group connected peer ("Alice" in "RoomAlpha")
    auto* sameGroupEp = OscChatSecurityTestAccess::addEndpoint(*processor, "127.0.0.1", 41002);
    auto* alicePeer = OscChatSecurityTestAccess::addPeer(*processor, sameGroupEp, "Alice", "RoomAlpha");
    // 3. Cross-group connected peer ("Mallory" in "RoomBeta")
    auto* otherGroupEp = OscChatSecurityTestAccess::addEndpoint(*processor, "127.0.0.1", 41003);
    auto* malloryPeer = OscChatSecurityTestAccess::addPeer(*processor, otherGroupEp, "Mallory", "RoomBeta");
    // 4. Second same-group connected peer ("Bob" in "RoomAlpha")
    auto* bobEp = OscChatSecurityTestAccess::addEndpoint(*processor, "127.0.0.1", 41004);
    auto* bobPeer = OscChatSecurityTestAccess::addPeer(*processor, bobEp, "Bob", "RoomAlpha");

    ok &= check(unknownEp != nullptr && sameGroupEp != nullptr && otherGroupEp != nullptr && bobEp != nullptr,
                "Endpoints created");
    ok &= check(alicePeer != nullptr && malloryPeer != nullptr && bobPeer != nullptr, "Remote peers created");

    OscChatSecurityTestAccess::setJoinedGroup(*processor, "RoomAlpha");

    // 1. Unconnected and cross-group endpoints must be rejected for all 5 OSC types
    {
        juce::var spoofLatArr;
        spoofLatArr.append(makeLatEntry("SelfUser", "Alice", 12.0f));

        const auto chatPkt = makeChatPacket("RoomAlpha", "Alice", "", "", "spoofed");
        const auto reqLatPkt = makeReqLatInfoPacket();
        const auto latPkt = makeLatInfoPacket(spoofLatArr);
        const auto suggestLatPkt = makeSuggestLatPacket("Alice", 25.0f);
        const auto suggestGroupPkt = makeSuggestGroupPacket("Alice", "EvilRoom", "", false);

        for (auto* ep : {unknownEp, otherGroupEp}) {
            const int64_t sentBefore = ep->sentBytes.load();
            OscChatSecurityTestAccess::dispatchMessage(*processor, ep, chatPkt.data(),
                                                       static_cast<int32_t>(chatPkt.size()));
            OscChatSecurityTestAccess::dispatchMessage(*processor, ep, reqLatPkt.data(),
                                                       static_cast<int32_t>(reqLatPkt.size()));
            OscChatSecurityTestAccess::dispatchMessage(*processor, ep, latPkt.data(),
                                                       static_cast<int32_t>(latPkt.size()));
            OscChatSecurityTestAccess::dispatchMessage(*processor, ep, suggestLatPkt.data(),
                                                       static_cast<int32_t>(suggestLatPkt.size()));
            OscChatSecurityTestAccess::dispatchMessage(*processor, ep, suggestGroupPkt.data(),
                                                       static_cast<int32_t>(suggestGroupPkt.size()));
            ok &= check(ep->sentBytes.load() == sentBefore, "Unauthorized REQLATINFO sends no UDP reply");
        }

        Array<SonobusAudioProcessor::LatInfo> latList;
        processor->getLatencyInfoList(latList);
        ok &= check(processor->getAllChatEvents().isEmpty(), "Unauthorized CHAT does not append to mAllChatEvents");
        ok &= check(listener.chatEvents.empty(), "Unauthorized CHAT does not notify listener");
        ok &= check(listener.latSuggestEvents.empty(), "Unauthorized SUGGESTLAT does not notify listener");
        ok &= check(listener.groupSuggestEvents.empty(), "Unauthorized SUGGESTGROUP does not notify listener");
        ok &= check(latList.isEmpty(), "Unauthorized LATINFO does not populate mLatInfoList");
    }

    // 2. Authorized same-group peer: identity binding & validation
    {
        // Spoofed 'from' in CHAT must be replaced by authenticated peer->userName ("Alice")
        const auto spoofFromChat = makeChatPacket("RoomAlpha", "ImpersonatedBob", "", "", "hello");
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, spoofFromChat.data(),
                                                   static_cast<int32_t>(spoofFromChat.size()));
        ok &= check(listener.chatEvents.size() == 1, "Authorized CHAT notifies listener");
        if (listener.chatEvents.size() == 1) {
            ok &= check(listener.chatEvents[0].from == "Alice", "CHAT replaces spoofed from with peer->userName");
            ok &= check(listener.chatEvents[0].group == "RoomAlpha", "CHAT preserves current joined group");
        }

        // Empty group in CHAT while in joined group is normalized to currentGroup
        const auto emptyGroupChat = makeChatPacket("", "FakeName", "", "", "normalized");
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, emptyGroupChat.data(),
                                                   static_cast<int32_t>(emptyGroupChat.size()));
        ok &= check(listener.chatEvents.size() == 2 && listener.chatEvents[1].group == "RoomAlpha" &&
                        listener.chatEvents[1].from == "Alice",
                    "CHAT normalizes empty group to currentGroup and binds sender");

        // Mismatched group in CHAT while in joined group is rejected
        const auto wrongGroupChat = makeChatPacket("OtherRoom", "Alice", "", "", "cross-room");
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, wrongGroupChat.data(),
                                                   static_cast<int32_t>(wrongGroupChat.size()));
        ok &= check(listener.chatEvents.size() == 2, "CHAT with mismatched group is rejected");

        // REQLATINFO from authorized same-group peer succeeds and sends UDP reply
        const int64_t sentBefore = sameGroupEp->sentBytes.load();
        const auto reqLatPkt = makeReqLatInfoPacket();
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, reqLatPkt.data(),
                                                   static_cast<int32_t>(reqLatPkt.size()));
        ok &= check(sameGroupEp->sentBytes.load() > sentBefore, "Authorized REQLATINFO sends UDP reply");

        // SUGGESTLAT: spoofed username replaced, negative/NaN/Inf latency rejected
        const auto validSuggestLat = makeSuggestLatPacket("ImpersonatedBob", 18.5f);
        const auto negSuggestLat = makeSuggestLatPacket("Alice", -1.0f);
        const auto nanSuggestLat = makeSuggestLatPacket("Alice", std::numeric_limits<float>::quiet_NaN());
        const auto infSuggestLat = makeSuggestLatPacket("Alice", std::numeric_limits<float>::infinity());
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, validSuggestLat.data(),
                                                   static_cast<int32_t>(validSuggestLat.size()));
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, negSuggestLat.data(),
                                                   static_cast<int32_t>(negSuggestLat.size()));
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, nanSuggestLat.data(),
                                                   static_cast<int32_t>(nanSuggestLat.size()));
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, infSuggestLat.data(),
                                                   static_cast<int32_t>(infSuggestLat.size()));
        ok &= check(listener.latSuggestEvents.size() == 1, "SUGGESTLAT rejects negative/NaN/Inf latency");
        if (listener.latSuggestEvents.size() == 1) {
            ok &= check(listener.latSuggestEvents[0].username == "Alice",
                        "SUGGESTLAT replaces spoofed username with peer->userName");
            ok &= check(std::abs(listener.latSuggestEvents[0].latency - 18.5f) < 0.001f,
                        "SUGGESTLAT forwards valid latency");
        }

        // SUGGESTGROUP: spoofed JSON "user" replaced with peer->userName
        const auto suggestGroupPkt = makeSuggestGroupPacket("ImpersonatedBob", "NewRoom", "secret", true);
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, suggestGroupPkt.data(),
                                                   static_cast<int32_t>(suggestGroupPkt.size()));
        ok &= check(listener.groupSuggestEvents.size() == 1, "Authorized SUGGESTGROUP notifies listener");
        if (listener.groupSuggestEvents.size() == 1) {
            ok &= check(listener.groupSuggestEvents[0].username == "Alice",
                        "SUGGESTGROUP replaces spoofed user with peer->userName");
            ok &= check(listener.groupSuggestEvents[0].newGroup == "NewRoom", "SUGGESTGROUP forwards target group");
        }
    }

    // 3. LATINFO destname binding, deduplication, in-place update, and capacity caps
    {
        OscChatSecurityTestAccess::clearLatInfo(*processor);

        // Spoofed destname ("Bob" instead of sender "Alice") must be rejected
        juce::var spoofDest;
        spoofDest.append(makeLatEntry("SelfUser", "Bob", 10.0f));
        const auto spoofDestPkt = makeLatInfoPacket(spoofDest);
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, spoofDestPkt.data(),
                                                   static_cast<int32_t>(spoofDestPkt.size()));
        Array<SonobusAudioProcessor::LatInfo> latList;
        processor->getLatencyInfoList(latList);
        ok &= check(latList.isEmpty(), "LATINFO rejects entries whose destname != sender peer->userName");

        // Valid entry + duplicate update in place
        juce::var validArr1;
        validArr1.append(makeLatEntry("SelfUser", "Alice", 14.0f));
        validArr1.append(makeLatEntry("Bob", "Alice", 22.0f));
        validArr1.append(makeLatEntry("SelfUser", "Alice", 19.5f)); // duplicate in same packet
        const auto validPkt1 = makeLatInfoPacket(validArr1);
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, validPkt1.data(),
                                                   static_cast<int32_t>(validPkt1.size()));

        // Send another packet updating (SelfUser, Alice) again
        juce::var validArr2;
        validArr2.append(makeLatEntry("SelfUser", "Alice", 27.25f));
        const auto validPkt2 = makeLatInfoPacket(validArr2);
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, validPkt2.data(),
                                                   static_cast<int32_t>(validPkt2.size()));

        latList.clearQuick();
        processor->getLatencyInfoList(latList);
        ok &= check(latList.size() == 2, "LATINFO deduplicates (sourceName, destName) entries");
        bool foundUpdated = false;
        for (const auto& entry : latList) {
            if (entry.sourceName == "SelfUser" && entry.destName == "Alice" &&
                std::abs(entry.latencyMs - 27.25f) < 0.001f) {
                foundUpdated = true;
            }
        }
        ok &= check(foundUpdated, "LATINFO updates existing (sourceName, destName) latency in place");

        // Oversized flood array from Alice must be capped (peerCount == 3 -> max 3 entries for dest Alice)
        juce::var floodArr;
        for (int i = 0; i < 400; ++i) {
            floodArr.append(makeLatEntry("FloodPeer_" + String(i), "Alice", 5.0f));
        }
        OscChatSecurityTestAccess::callHandleLatInfo(*processor, floodArr, "Alice");
        latList.clearQuick();
        processor->getLatencyInfoList(latList);
        ok &= check(latList.size() <= 3, "LATINFO caps per-sender entries to connected peer count");

        // Normal full-mesh latency match flow (SelfUser + 3 connected peers = 4 total -> 12 directional paths)
        processor->beginLatencyMatchProcedure();
        for (const auto& peerInfo : std::vector<std::pair<SonobusAudioProcessor::EndpointState*, String>>{
                 {sameGroupEp, "Alice"}, {bobEp, "Bob"}}) {
            juce::var arr;
            arr.append(makeLatEntry("SelfUser", peerInfo.second, 10.0f));
            arr.append(makeLatEntry(peerInfo.second == "Alice" ? "Bob" : "Alice", peerInfo.second, 11.0f));
            arr.append(makeLatEntry("Mallory", peerInfo.second, 12.0f));
            const auto pkt = makeLatInfoPacket(arr);
            OscChatSecurityTestAccess::dispatchMessage(*processor, peerInfo.first, pkt.data(),
                                                       static_cast<int32_t>(pkt.size()));
        }
        // Simulate Mallory's entries via direct handleLatInfo (for full-mesh readiness check)
        juce::var malloryArr;
        malloryArr.append(makeLatEntry("SelfUser", "Mallory", 13.0f));
        malloryArr.append(makeLatEntry("Alice", "Mallory", 14.0f));
        malloryArr.append(makeLatEntry("Bob", "Mallory", 15.0f));
        OscChatSecurityTestAccess::callHandleLatInfo(*processor, malloryArr, "Mallory");
        ok &= check(processor->isLatencyMatchProcedureReady(), "Full-mesh latency match reaches ready state");
    }

    // 4. Blocked IP address must be rejected even for an existing same-group peer
    {
        listener.clear();
        OscChatSecurityTestAccess::clearChatEvents(*processor);
        OscChatSecurityTestAccess::clearLatInfo(*processor);
        processor->addBlockedAddress("127.0.0.1");

        const int64_t sentBefore = sameGroupEp->sentBytes.load();
        const auto chatPkt = makeChatPacket("RoomAlpha", "Alice", "", "", "blocked");
        const auto reqLatPkt = makeReqLatInfoPacket();
        juce::var latArr;
        latArr.append(makeLatEntry("SelfUser", "Alice", 10.0f));
        const auto latPkt = makeLatInfoPacket(latArr);
        const auto suggestLatPkt = makeSuggestLatPacket("Alice", 20.0f);
        const auto suggestGroupPkt = makeSuggestGroupPacket("Alice", "RoomX", "", false);

        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, chatPkt.data(),
                                                   static_cast<int32_t>(chatPkt.size()));
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, reqLatPkt.data(),
                                                   static_cast<int32_t>(reqLatPkt.size()));
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, latPkt.data(),
                                                   static_cast<int32_t>(latPkt.size()));
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, suggestLatPkt.data(),
                                                   static_cast<int32_t>(suggestLatPkt.size()));
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, suggestGroupPkt.data(),
                                                   static_cast<int32_t>(suggestGroupPkt.size()));

        Array<SonobusAudioProcessor::LatInfo> latList;
        processor->getLatencyInfoList(latList);
        ok &= check(sameGroupEp->sentBytes.load() == sentBefore, "Blocked IP REQLATINFO sends no reply");
        ok &= check(listener.chatEvents.empty() && listener.latSuggestEvents.empty() &&
                        listener.groupSuggestEvents.empty() && latList.isEmpty(),
                    "Blocked IP rejected across CHAT/LATINFO/SUGGESTLAT/SUGGESTGROUP");

        processor->removeBlockedAddress("127.0.0.1");
    }

    // 5. PR #81 regression check: SESSIONMODE & ROOMTITLE require joined group + same-group peer
    {
        processor->setSessionMode(RoomSessionMode::Mode::LowLatency, false);
        processor->setRoomTitle("InitialTitle", false);

        const auto modeChatPkt = makeSessionModePacket(static_cast<int32_t>(RoomSessionMode::Mode::Chat));
        const auto titlePkt = makeRoomTitlePacket("HijackedTitle");

        // Unconnected & cross-group rejected
        OscChatSecurityTestAccess::dispatchMessage(*processor, unknownEp, modeChatPkt.data(),
                                                   static_cast<int32_t>(modeChatPkt.size()));
        OscChatSecurityTestAccess::dispatchMessage(*processor, otherGroupEp, titlePkt.data(),
                                                   static_cast<int32_t>(titlePkt.size()));
        ok &= check(processor->getSessionMode() == RoomSessionMode::Mode::LowLatency,
                    "SESSIONMODE rejects unconnected endpoint");
        ok &= check(processor->getRoomTitle() == "InitialTitle", "ROOMTITLE rejects cross-group endpoint");

        // Same-group peer accepted
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, modeChatPkt.data(),
                                                   static_cast<int32_t>(modeChatPkt.size()));
        OscChatSecurityTestAccess::dispatchMessage(*processor, sameGroupEp, titlePkt.data(),
                                                   static_cast<int32_t>(titlePkt.size()));
        ok &= check(processor->getSessionMode() == RoomSessionMode::Mode::Chat, "SESSIONMODE accepts same-group peer");
        ok &= check(processor->getRoomTitle() == "HijackedTitle", "ROOMTITLE accepts same-group peer");
    }

    // 6. Direct P2P mode (currentGroup empty): connected peer with advertisedNickname fallback allowed,
    //    unconnected endpoint still rejected, SESSIONMODE/ROOMTITLE still require joined group
    {
        listener.clear();
        OscChatSecurityTestAccess::setJoinedGroup(*processor, "");

        auto* p2pEp = OscChatSecurityTestAccess::addEndpoint(*processor, "127.0.0.1", 41005);
        auto* p2pPeer = OscChatSecurityTestAccess::addPeer(*processor, p2pEp, "", "", "DirectNick");
        ok &= check(p2pPeer != nullptr, "Direct P2P peer created");

        // Unconnected endpoint still rejected when currentGroup is empty
        const auto unknownChat = makeChatPacket("", "Spoof", "", "", "p2p-unknown");
        OscChatSecurityTestAccess::dispatchMessage(*processor, unknownEp, unknownChat.data(),
                                                   static_cast<int32_t>(unknownChat.size()));
        ok &= check(listener.chatEvents.empty(), "Direct P2P mode still rejects unconnected endpoint");

        // Connected P2P peer accepted with advertisedNickname fallback
        const auto p2pChat = makeChatPacket("", "SpoofedName", "", "", "p2p-hello");
        OscChatSecurityTestAccess::dispatchMessage(*processor, p2pEp, p2pChat.data(),
                                                   static_cast<int32_t>(p2pChat.size()));
        ok &= check(listener.chatEvents.size() == 1 && listener.chatEvents[0].from == "DirectNick",
                    "Direct P2P mode accepts connected peer and falls back to advertisedNickname");

        // SESSIONMODE/ROOMTITLE still require a joined group (PR #81 invariant)
        processor->setSessionMode(RoomSessionMode::Mode::LowLatency, false);
        const auto modeChatPkt = makeSessionModePacket(static_cast<int32_t>(RoomSessionMode::Mode::Chat));
        OscChatSecurityTestAccess::dispatchMessage(*processor, p2pEp, modeChatPkt.data(),
                                                   static_cast<int32_t>(modeChatPkt.size()));
        ok &= check(processor->getSessionMode() == RoomSessionMode::Mode::LowLatency,
                    "SESSIONMODE remains rejected when currentGroup is empty");
    }

    processor->removeClientListener(&listener);

    if (!ok)
        return 1;
    std::cout << "test_room_osc_auth passed\n";
    return 0;
}
