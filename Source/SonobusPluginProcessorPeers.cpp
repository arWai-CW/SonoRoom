// SPDX-License-Identifier: GPLv3-or-later WITH Appstore-exception
// Copyright (C) 2020 Jesse Chappell

#include "SonobusPluginProcessorInternal.h"

using namespace SonoAudio;

void SonobusAudioProcessor::setRemoteSendSink(RemotePeer& peer, EndpointState* endpoint, int32_t id, int32_t flags)
{
    if (peer.remoteSinkId != AOO_ID_NONE && peer.remoteSinkId != id)
        peer.oursource->remove_sink(endpoint, peer.remoteSinkId);
    peer.remoteSinkId = id;
    peer.oursource->add_sink(endpoint, id, endpoint_send);
    peer.oursource->set_sinkoption(endpoint, id, aoo_opt_protocol_flags, &flags, sizeof(flags));
    peer.sharedReverbSinkReady = id >= 0 && id < sharedWetSinkOffset;
    markSharedReverbDestinationsDirty();
}

void SonobusAudioProcessor::detachRemoteReceiveSource(RemotePeer& peer, EndpointState* endpoint, int32_t id)
{
    if (peer.oursink && id != AOO_ID_NONE) {
        peer.oursink->uninvite_source(endpoint, id, endpoint_send);
        peer.oursink->detach_source(endpoint, id);
    }
}

int32_t SonobusAudioProcessor::handleSourceEvents(const aoo_event** events, int32_t n, int32_t sourceId)
{
    for (int i = 0; i < n; ++i) {
        switch (events[i]->type) {
        case AOO_PING_EVENT: {
            aoo_ping_event* e = (aoo_ping_event*)events[i];
            double diff1 = aoo_osctime_duration(e->tt1, e->tt2) * 1000.0;
            double diff2 = aoo_osctime_duration(e->tt2, e->tt3) * 1000.0;
            double rtt = aoo_osctime_duration(e->tt1, e->tt3) * 1000.0;

            EndpointState* es = (EndpointState*)e->endpoint;

            RemotePeer* peer = findRemotePeer(es, sourceId);
            if (peer && !peer->gotNewStylePing) {
                const ScopedReadLock sl(mCoreLock);

                // smooth it
                peer->pingTime = rtt; // * 0.5;
                if (rtt < 600.0) {
                    peer->smoothPingTime.Z *= 0.5f;
                    peer->smoothPingTime.push(peer->pingTime);
                }

                DBG("ping to source " << sourceId << " recvd from " << es->ipaddr << ":" << es->port << " -- " << diff1
                                      << " " << diff2 << " " << rtt << " smooth: " << peer->smoothPingTime.xbar
                                      << " stdev: " << peer->smoothPingTime.s2xx);

                if (!peer->hasRealLatency) {
                    peer->totalEstLatency = peer->smoothPingTime.xbar + 2 * peer->buffertimeMs +
                                            (1e3 * currSamplesPerBlock / getSampleRate());
                }
            }
            break;
        }
        case AOO_INVITE_EVENT: {
            aoo_sink_event* e = (aoo_sink_event*)events[i];

            // accepts invites
            if (true) {
                EndpointState* es = (EndpointState*)e->endpoint;
                // handle dummy source specially

                int32_t dummyid;

                if (mAooDummySource->get_id(dummyid) && dummyid == sourceId) {
                    // dummy source is special, and creates a remote peer

                    RemotePeer* peer = findRemotePeerByRemoteSinkId(es, e->id);
                    if (peer) {
                        // we already have a peer for this, interesting
                        DBG("Already had remote peer for " << es->ipaddr << ":" << es->port
                                                           << "  ourId: " << peer->ourId);
                    } else if (!mIsConnectedToServer && !isRetryingServerConnection()) {
                        peer = doAddRemotePeerIfNecessary(es);
                    } else {
                        // connected to server, don't just respond to anyone
                        peer = findRemotePeer(es, -1);
                        if (!peer) {
                            DBG("Not reacting to invite from a peer not known in the group");
                            break;
                        }

                        DBG("Got invite from peer in the group");
                    }

                    const ScopedReadLock sl(mCoreLock);

                    setRemoteSendSink(*peer, es, e->id, e->flags);

                    if (peer->sendAllow) {
                        peer->oursource->start();
                        peer->sendActive = true;
                    } else {
                        peer->oursource->stop();
                        peer->sendActive = false;
                    }

                    DBG("Was invited by remote peer " << es->ipaddr << ":" << es->port << " sourceId: "
                                                      << peer->remoteSinkId << "  ourId: " << peer->ourId);

                    // now try to invite them back at their port , with the same ID, they
                    // should have a source waiting for us with the same id

                    DBG("Inviting them back to our sink");
                    if (peer->remoteSourceId != AOO_ID_NONE && peer->remoteSourceId != e->id)
                        detachRemoteReceiveSource(*peer, es, peer->remoteSourceId);
                    peer->remoteSourceId = peer->remoteSinkId;
                    peer->oursink->invite_source(es, peer->remoteSourceId, endpoint_send);

                    // now remove dummy handshake one
                    mAooDummySource->remove_sink(es, dummyid);

                } else {
                    // invited
                    DBG("Invite received to our source: " << sourceId << " from " << es->ipaddr << ":" << es->port
                                                          << "  " << e->id);

                    RemotePeer* peer = findRemotePeer(es, sourceId);
                    if (peer) {

                        setRemoteSendSink(*peer, es, e->id, e->flags);

                        if (peer->sendAllow) {
                            peer->oursource->start();

                            peer->sendActive = true;
                            DBG("Starting to send, we allow it");
                        } else {
                            peer->sendActive = false;
                            peer->oursource->stop();
                        }

                        peer->connected = true;

                        updateRemotePeerUserFormat(-1, peer);
                        sendRemotePeerInfoUpdate(-1, peer);

                        DBG("Finishing peer connection for " << es->ipaddr << ":" << es->port << "  "
                                                             << peer->remoteSinkId);

                    } else {
                        // find by echo id
                        if (auto* echopeer = findRemotePeerByEchoId(es, sourceId)) {
                            echopeer->echosource->add_sink(es, e->id, endpoint_send);
                            echopeer->echosource->start();
                            DBG("Invite to echo source adding sink " << e->id);
                        } else if (auto* latpeer = findRemotePeerByLatencyId(es, sourceId)) {
                            echopeer->latencysource->add_sink(es, e->id, endpoint_send);
                            echopeer->latencysource->start();
                            DBG("Invite to our latency source adding sink " << e->id);
                        } else {
                            // not one of our sources
                            DBG("No source " << sourceId << " invited, how is this possible?");
                        }
                    }
                }

            } else {
                DBG("Invite received");
            }

            break;
        }
        case AOO_UNINVITE_EVENT: {
            aoo_sink_event* e = (aoo_sink_event*)events[i];

            // accepts uninvites
            if (true) {
                EndpointState* es = (EndpointState*)e->endpoint;
                RemotePeer* peer = findRemotePeer(es, sourceId);

                if (peer && peer->remoteSinkId == e->id) {
                    {
                        const ScopedReadLock sl(mCoreLock);
                        peer->oursource->remove_sink(es, e->id);
                        peer->sharedReverbSinkReady = false;
                        markSharedReverbDestinationsDirty();
                        peer->sendActive = false;
                        peer->dataPacketsSent = 0;

                        if (!peer->recvActive) {
                            peer->connected = false;
                        }
                    }

                    DBG("Uninvited, removed remote peer " << es->ipaddr << ":" << es->port);

                } else if (auto* echopeer = findRemotePeerByEchoId(es, sourceId)) {
                    echopeer->echosource->remove_sink(es, e->id);
                    echopeer->echosource->stop();
                    DBG("UnInvite to echo source adding sink " << e->id);
                } else if (auto* latpeer = findRemotePeerByLatencyId(es, sourceId)) {
                    echopeer->latencysource->remove_sink(es, e->id);
                    echopeer->latencysource->stop();
                    DBG("UnInvite to latency source adding sink " << e->id);
                }

                else {
                    DBG("Uninvite received to unknown");
                }

            } else {
                DBG("Uninvite received");
            }

            break;
        }
        case AOO_CHANGECODEC_EVENT: {
            aoo_source_event* e = (aoo_source_event*)events[i];
            DBG("Change codec received from sink " << e->id);

            EndpointState* es = (EndpointState*)e->endpoint;
            RemotePeer* peer = findRemotePeerByRemoteSinkId(es, e->id);

            if (peer && !automaticSafeCodec.get()) {
                // now we need to set our latency and echo source to match our main source's format
                aoo_format_storage fmt;
                if (peer->oursource->get_format(fmt) > 0) {
                    peer->latencysource->set_format(fmt.header);
                    peer->echosource->set_format(fmt.header);

                    AudioCodecFormatCodec codec = String(fmt.header.codec) == AOO_CODEC_OPUS ? CodecOpus : CodecPCM;
                    if (codec == CodecOpus) {
                        aoo_format_opus* ofmt = (aoo_format_opus*)&fmt;
                        int retindex = findFormatIndex(codec, ofmt->bitrate / ofmt->header.nchannels, 0);
                        if (retindex >= 0) {
                            peer->formatIndex = retindex; // new sending format index
                        }
                    } else if (codec == CodecPCM) {
                        aoo_format_pcm* pfmt = (aoo_format_pcm*)&fmt;
                        int bdepth = pfmt->bitdepth == AOO_PCM_FLOAT32   ? 4
                                     : pfmt->bitdepth == AOO_PCM_INT24   ? 3
                                     : pfmt->bitdepth == AOO_PCM_FLOAT64 ? 8
                                                                         : 2;
                        int retindex = findFormatIndex(codec, 0, bdepth);
                        if (retindex >= 0) {
                            peer->formatIndex = retindex; // new sending format index
                        }
                    }
                }
            }
        }
        default:
            break;
        }
    }
    return 1;
}

// Applies a peer's incoming audio format to its sink state. Called from the
// AOO format event handler and from the periodic receive-insert resync
// watchdog. Expects mCoreLock to be at least read-held by the caller.
void SonobusAudioProcessor::applySourceSinkFormat(RemotePeer* peer, void* sourceEndpoint, int32_t sourceId,
                                                  aoo_format_storage& f)
{
    const ScopedWriteLock sinkLock(peer->sinkLock);
    peer->recvMeterSource.resize(jmin(MAX_PANNERS, f.header.nchannels), meterRmsWindow);

    // check for layout
    bool gotuserformat = false;
    char userfmtdata[1024];
    int32_t retsize =
        peer->oursink->get_sourceoption(sourceEndpoint, sourceId, aoo_opt_userformat, userfmtdata, sizeof(userfmtdata));
    if (retsize > 0) {
        ValueTree tree = ValueTree::readFromData(userfmtdata, retsize);

        if (tree.isValid()) {
            applyLayoutFormatToPeer(peer, tree);
            gotuserformat = true;
        } else {
            DBG("Error parsing userformat");
        }
    } else {
        DBG("No userformat: " << retsize);
    }

    const int newRecvChannels = std::min(MAX_PANNERS, f.header.nchannels);
    if (peer->recvChannels != newRecvChannels) {

        {
            peer->recvChannels = newRecvChannels;
            peer->workBufferReady.store(false, std::memory_order_relaxed);
            peer->receiveInsert->setReceiveChannels(peer->recvChannels);

            // set up this sink with new channel count

            int sinkchan = std::max(getMainBusNumOutputChannels(), peer->recvChannels);

            const int blockSize = currSamplesPerBlock;
            peer->prepareWorkBuffer(sinkchan, blockSize);
            peer->oursink->setup(getSampleRate(), blockSize, sinkchan);
        }

        // for now if > 2, all on own changroup (by default)

        if (!gotuserformat && !peer->recvdChanLayout) {
            if (peer->recvChannels > 2) {
                if (!peer->modifiedChanGroups) {
                    for (int cgi = 0; cgi < peer->recvChannels; ++cgi) {
                        peer->chanGroups[cgi].params.chanStartIndex = cgi;
                        peer->chanGroups[cgi].params.numChannels = 1;
                    }
                    peer->numChanGroups = peer->recvChannels;
                }
            } else {
                peer->chanGroups[0].params.numChannels = peer->recvChannels;
                peer->numChanGroups = 1;

                if (peer->recvChannels == 1) {
                    peer->viewExpanded = false;
                }
            }
        }

        if (peer->recvChannels == 1) {
            peer->viewExpanded = false;
        }
    } else {
        // channel count unchanged, but the insert may have missed the earlier
        // event (or been rebuilt) - keep it in sync regardless.
        if (peer->receiveInsert->getReceiveChannels() != peer->recvChannels)
            peer->receiveInsert->setReceiveChannels(peer->recvChannels);
    }

    AudioCodecFormatCodec codec = String(f.header.codec) == AOO_CODEC_OPUS ? CodecOpus : CodecPCM;
    if (codec == CodecOpus) {
        aoo_format_opus* fmt = (aoo_format_opus*)&f;
        peer->recvFormat =
            AudioCodecFormatInfo(fmt->bitrate / fmt->header.nchannels, fmt->complexity, fmt->signal_type);
        // peer->recvFormatIndex = findFormatIndex(codec, fmt->bitrate / fmt->header.nchannels, 0);
    } else {
        aoo_format_pcm* fmt = (aoo_format_pcm*)&f;
        int bitdepth = fmt->bitdepth == AOO_PCM_INT16     ? 2
                       : fmt->bitdepth == AOO_PCM_INT24   ? 3
                       : fmt->bitdepth == AOO_PCM_FLOAT32 ? 4
                       : fmt->bitdepth == AOO_PCM_FLOAT64 ? 8
                                                          : 2;
        peer->recvFormat = AudioCodecFormatInfo(bitdepth);
        // peer->recvFormatIndex = findFormatIndex(codec, 0, fmt->bitdepth);
    }

    clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerChangedState, this, "format");
}

// Periodic receive-insert resync watchdog, run on the event thread (never the
// audio thread). Recovers the cases where the insert chain stays unusable:
//  - playback state missing/stale (device restart, peer connected before the
//    device was configured, release() racing a reconnect)
//  - format event lost for a peer that never streams (muted) or whose initial
//    format answer UDP packet was dropped: the sink re-requests format only
//    once, so without this it would wait forever. Pulls the format directly,
//    and if the sink never got one, resets the invite handshake (throttled)
//    so a fresh format request goes out.
void SonobusAudioProcessor::resyncReceiveInserts()
{
    const double rate = getSampleRate();
    const int blockSize = currSamplesPerBlock;
    const double nowMs = Time::getMillisecondCounterHiRes();
    for (auto* peer : mRemotePeers) {
        if (!peer->oursink || !peer->receiveInsert)
            continue;

        // 1. playback state repair. Only when rate/blockSize actually
        // diverge - otherwise a stopped device would make this fight with
        // releaseResources() and re-prepare plugins forever.
        if (rate > 0 && blockSize > 0) {
            const auto playback = peer->receiveInsert->getPlayback();
            if (playback.rate != rate || playback.blockSize != blockSize)
                peer->receiveInsert->prepare(rate, blockSize);
        }

        if (peer->remoteSourceId == AOO_ID_NONE)
            continue;

        // 2. channel count desync (shouldn't normally happen, cheap to check)
        if (peer->recvChannels > 0 && peer->receiveInsert->getReceiveChannels() != peer->recvChannels)
            peer->receiveInsert->setReceiveChannels(peer->recvChannels);

        // 3. format never arrived: try pulling it, else re-handshake throttled
        if (peer->recvChannels == 0 && peer->recvAllow) {
            aoo_format_storage f;
            if (peer->oursink->get_source_format(peer->endpoint, peer->remoteSourceId, f) > 0) {
                DBG("Resync: pulling missed source format from "
                    << peer->endpoint->ipaddr << ":" << peer->endpoint->port << " channels: " << f.header.nchannels);
                applySourceSinkFormat(peer, peer->endpoint, peer->remoteSourceId, f);
            } else if (nowMs - peer->lastFormatRetryMs > 3000.0) {
                peer->lastFormatRetryMs = nowMs;
                DBG("Resync: re-inviting source for missing format from " << peer->endpoint->ipaddr << ":"
                                                                          << peer->endpoint->port);
                peer->oursink->uninvite_source(peer->endpoint, peer->remoteSourceId, endpoint_send);
                peer->oursink->invite_source(peer->endpoint, peer->remoteSourceId, endpoint_send);
            }
        }
    }

    // Master insert chains share the same device-format repair as peer chains.
    if (masterInsert && masterInsert->getReceiveChannels() != 2)
        masterInsert->setReceiveChannels(2);
    if (masterPostInsert && masterPostInsert->getReceiveChannels() != 2)
        masterPostInsert->setReceiveChannels(2);
    if (rate > 0 && blockSize > 0) {
        if (masterInsert && masterInsert->isDeviceActive()) {
            const auto playback = masterInsert->getPlayback();
            if (playback.rate != rate || playback.blockSize != blockSize)
                masterInsert->prepare(rate, blockSize);
        }
        if (masterPostInsert && masterPostInsert->isDeviceActive()) {
            const auto playback = masterPostInsert->getPlayback();
            if (playback.rate != rate || playback.blockSize != blockSize)
                masterPostInsert->prepare(rate, blockSize);
        }
    }
}

int32_t SonobusAudioProcessor::handleSinkEvents(const aoo_event** events, int32_t n, int32_t sinkId)
{
    for (int i = 0; i < n; ++i) {
        switch (events[i]->type) {
        case AOO_SOURCE_ADD_EVENT: {
            aoo_source_event* e = (aoo_source_event*)events[i];
            EndpointState* es = (EndpointState*)e->endpoint;

            RemotePeer* peer = findRemotePeer(es, sinkId);
            if (peer) {
                // someone has added us, thus accepting our invitation
                int32_t dummyid;

                if (mAooDummySource->get_id(dummyid) && dummyid == e->id) {
                    // ignoring dummy add
                    DBG("Got dummy handshake add from " << es->ipaddr << ":" << es->port);
                } else {
                    DBG("Added source " << es->ipaddr << ":" << es->port << "  " << e->id << " to our " << sinkId);
                    if (peer->remoteSourceId != AOO_ID_NONE && peer->remoteSourceId != e->id)
                        detachRemoteReceiveSource(*peer, es, peer->remoteSourceId);
                    peer->remoteSourceId = e->id;

                    detachRemoteReceiveSource(*peer, es, 0); // get rid of existing bogus one

                    if (peer->recvAllow) {
                        peer->oursink->invite_source(es, peer->remoteSourceId, endpoint_send);
                        // peer->recvActive = true;
                    } else {
                        DBG("we aren't accepting recv right now, politely decline it");
                        peer->oursink->uninvite_source(es, peer->remoteSourceId, endpoint_send);
                        peer->recvActive = false;
                    }

                    peer->connected = true;
                }

                // do invite here?
            } else {
                DBG("Added source to unknown " << e->id);
            }
            // add remote source
            // doAddRemoteSourceIfNecessary(es, e->id);

            break;
        }
        case AOO_SOURCE_FORMAT_EVENT: {
            aoo_source_event* e = (aoo_source_event*)events[i];
            EndpointState* es = (EndpointState*)e->endpoint;

            const ScopedReadLock sl(mCoreLock);

            RemotePeer* peer = findRemotePeer(es, sinkId);
            if (peer) {
                aoo_format_storage f;
                if (peer->oursink->get_source_format(e->endpoint, e->id, f) > 0) {
                    DBG("Got source format event from " << es->ipaddr << ":" << es->port << "  " << e->id
                                                        << "  channels: " << f.header.nchannels);
                    applySourceSinkFormat(peer, e->endpoint, e->id, f);
                }
            } else {
                DBG("format event to unknown " << e->id);
            }

            break;
        }
        case AOO_SOURCE_STATE_EVENT: {
            aoo_source_state_event* e = (aoo_source_state_event*)events[i];
            EndpointState* es = (EndpointState*)e->endpoint;

            DBG("Got source state event from " << es->ipaddr << ":" << es->port << " -- " << e->state);

            const ScopedReadLock sl(mCoreLock);

            RemotePeer* peer = findRemotePeer(es, sinkId);
            if (peer) {
                peer->recvActive = peer->recvAllow && e->state > 0;
                if (!peer->recvActive && !peer->sendActive) {
                    peer->connected = false;
                } else {
                    peer->connected = true;
                }
            }

            // clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerChangedState, this, "state");

            break;
        }
        case AOO_BLOCK_LOST_EVENT: {
            aoo_block_lost_event* e = (aoo_block_lost_event*)events[i];

            EndpointState* es = (EndpointState*)e->endpoint;

            DBG("Got source block lost event from " << es->ipaddr << ":" << es->port << "   " << e->id << " -- "
                                                    << e->count);

            const ScopedReadLock sl(mCoreLock);
            RemotePeer* peer = findRemotePeer(es, sinkId);
            if (peer) {
                peer->dataPacketsDropped += e->count;

                if (peer->autosizeBufferMode != AutoNetBufferModeOff) {
                    // see if our drop rate exceeds threshold, and increase buffersize if so
                    double nowtime = Time::getMillisecondCounterHiRes();
                    const float dropratethresh =
                        peer->autosizeBufferMode == AutoNetBufferModeInitAuto ? 1.0f : mAutoresizeDropRateThresh;
                    const float adjustlimit = 0.5f; // don't adjust more often than once every 0.5 seconds

                    peer->lastDroptime = nowtime;
                    if (peer->lastDropRateSampleTime > 0) {
                        double deltatime = (nowtime - peer->lastDropRateSampleTime) * 1e-3;
                        if (deltatime > adjustlimit) {
                            const float droprate = (peer->dataPacketsDropped - peer->lastDropCount) / deltatime;
                            const auto sessionProfile = RoomSessionMode::profileFor(getSessionMode());
                            const float adjms = 1000.0f * currSamplesPerBlock / getSampleRate();
                            const float floor =
                                peer->autosizeBufferMode == AutoNetBufferModeAutoFull
                                    ? RoomJitterTuning::jitterFloor(getMinimumRemotePeerBufferTime(),
                                                                    peer->smoothPingTime.s2xx, peer->fillRatio.xbar,
                                                                    sessionProfile.jitterFloorMaxAllowanceMs)
                                    : getMinimumRemotePeerBufferTime();
                            const auto desired =
                                peer->autosizeBufferMode == AutoNetBufferModeAutoFull
                                    ? RoomJitterTuning::afterLoss(peer->buffertimeMs, adjms, floor, deltatime, droprate,
                                                                  dropratethresh, sessionProfile.jitterMaxAutoMs)
                                    : (1.0f / deltatime > dropratethresh ? peer->buffertimeMs + adjms
                                                                         : peer->buffertimeMs);
                            if (desired > peer->buffertimeMs) {
                                peer->buffertimeMs = desired;
                                peer->totalEstLatency = peer->smoothPingTime.xbar + 2 * peer->buffertimeMs +
                                                        (1e3 * currSamplesPerBlock / getSampleRate());
                                peer->oursink->set_buffersize(peer->buffertimeMs);
                                peer->echosink->set_buffersize(peer->buffertimeMs);
                                peer->latencysink->set_buffersize(peer->buffertimeMs);
                                peer->latencyDirty = true;
                                peer->fillRatioSlow.reset();
                                peer->fillRatio.reset();

                                DBG("AUTO-Increasing buffer time by " << adjms << " ms to " << (int)peer->buffertimeMs
                                                                      << " droprate: " << droprate);

                                if (peer->hasRealLatency) {
                                    peer->totalEstLatency =
                                        peer->totalLatency + (peer->buffertimeMs - peer->bufferTimeAtRealLatency);
                                }

                                if (peer->autosizeBufferMode == AutoNetBufferModeAutoFull) {

                                    const float timesincedecrthresh = 2.0;
                                    if (peer->lastNetBufDecrTime > 0 &&
                                        (nowtime - peer->lastNetBufDecrTime) * 1e-3 < timesincedecrthresh) {
                                        peer->netBufProbeCooldown = jmin(120.0, 2.0 * peer->netBufProbeCooldown);
                                    }
                                }

                                sendRemotePeerInfoUpdate(-1, peer); // send to this peer
                            }

                            peer->fastDropRate.push(droprate);

                            peer->lastDropRateSampleTime = nowtime;
                            peer->lastDropCount = peer->dataPacketsDropped;
                        }
                    } else {
                        peer->lastDropRateSampleTime = nowtime;
                        peer->lastDropCount = peer->dataPacketsDropped;
                    }

                    // peer->lastNetBufDecrTime = 0; // reset auto-decr
                }
            }

            break;
        }
        case AOO_BLOCK_REORDERED_EVENT: {
            aoo_block_reordered_event* e = (aoo_block_reordered_event*)events[i];

            EndpointState* es = (EndpointState*)e->endpoint;

            DBG("Got source block reordered event from " << es->ipaddr << ":" << es->port << "  " << e->id << " -- "
                                                         << e->count);

            break;
        }
        case AOO_BLOCK_RESENT_EVENT: {
            aoo_block_resent_event* e = (aoo_block_resent_event*)events[i];
            EndpointState* es = (EndpointState*)e->endpoint;

            DBG("Got source block resent event from " << es->ipaddr << ":" << es->port << "  " << e->id << " -- "
                                                      << e->count);
            const ScopedReadLock sl(mCoreLock);
            RemotePeer* peer = findRemotePeer(es, sinkId);
            if (peer) {
                peer->dataPacketsResent += e->count;
            }

            break;
        }
        case AOO_BLOCK_GAP_EVENT: {
            aoo_block_gap_event* e = (aoo_block_gap_event*)events[i];

            EndpointState* es = (EndpointState*)e->endpoint;

            DBG("Got source block gap event from " << es->ipaddr << ":" << es->port << "  " << e->id << " -- "
                                                   << e->count);

            break;
        }
        case AOO_PING_EVENT: {
            aoo_ping_event* e = (aoo_ping_event*)events[i];
            EndpointState* es = (EndpointState*)e->endpoint;

            double diff = aoo_osctime_duration(e->tt1, e->tt2) * 1000.0;
            DBG("Got source block ping event from " << es->ipaddr << ":" << es->port << "  " << e->id << " -- "
                                                    << diff);

            RemotePeer* peer = findRemotePeer(es, sinkId);
            if (peer) {
                const ScopedReadLock sl(mCoreLock);

                double nowtime = Time::getMillisecondCounterHiRes();

                double deltadroptime = peer->lastDroptime > 0 ? (nowtime - peer->lastDroptime) * 1e-3
                                                              : (nowtime - peer->resetDroptime) * 1e-3;

                if (peer->autosizeBufferMode != AutoNetBufferModeOff) {
                    if (!peer->autoNetbufInitCompleted) {
                        const float nodropsthresh = 7.0;

                        if (deltadroptime > nodropsthresh) {
                            peer->autoNetbufInitCompleted = true;
                            peer->resetSafetyMuted = false;
                            DBG("Netbuf Initial auto time is done after no drops in " << nodropsthresh);

                            // clear drop count
                            peer->dataPacketsResent = 0;
                            peer->dataPacketsDropped = 0;
                            peer->lastDropCount = 0;
                            peer->resetDroptime = nowtime;
                            peer->fastDropRate.resetInitVal(0.0f);
                            // peer->lastDroptime = 0;
                        }
                    }

                } else {
                    // manual mode
                    peer->resetSafetyMuted = false;
                }

                const auto sessionProfile = RoomSessionMode::profileFor(getSessionMode());
                const bool chatMode = sessionProfile.mode == RoomSessionMode::Mode::Chat;

                if (peer->autosizeBufferMode == AutoNetBufferModeAutoFull && !peer->latencyMatched) {
                    const float adjms = 1000.0f * currSamplesPerBlock / getSampleRate();
                    const auto floor = RoomJitterTuning::jitterFloor(
                        jmax(peer->netBufAutoBaseline, getMinimumRemotePeerBufferTime()), peer->smoothPingTime.s2xx,
                        peer->fillRatio.xbar, sessionProfile.jitterFloorMaxAllowanceMs);
                    const auto desired = RoomJitterTuning::probe(
                        peer->buffertimeMs, adjms, floor, deltadroptime, (nowtime - peer->lastNetBufDecrTime) * 1e-3,
                        peer->netBufProbeCooldown, sessionProfile.enableAutoProbeDown);
                    if (desired != peer->buffertimeMs) {
                        if (desired < peer->buffertimeMs)
                            peer->lastNetBufDecrTime = nowtime;
                        peer->buffertimeMs = desired;
                        peer->totalEstLatency = peer->smoothPingTime.xbar + 2 * peer->buffertimeMs + adjms;
                        peer->oursink->set_buffersize(peer->buffertimeMs);
                        peer->echosink->set_buffersize(peer->buffertimeMs);
                        peer->latencysink->set_buffersize(peer->buffertimeMs);
                        peer->latencyDirty = true;
                        peer->fillRatioSlow.reset();
                        peer->fillRatio.reset();
                        if (peer->hasRealLatency)
                            peer->totalEstLatency =
                                peer->totalLatency + (peer->buffertimeMs - peer->bufferTimeAtRealLatency);
                        sendRemotePeerInfoUpdate(-1, peer);
                    } else if (peer->lastNetBufDecrTime <= 0) {
                        peer->lastNetBufDecrTime = nowtime;
                    }
                }

                // SonoRoom: per-peer adaptive codec policy (auto PCM 16-bit on clean fast links, safe Opus 128/96
                // fallback)
                if (automaticSafeCodec.get()) {
                    const int rawFmt =
                        getSafeCodecFormat(peer->formatIndex < 0 ? mDefaultAudioFormatIndex : peer->formatIndex);
                    const int currentFmt =
                        chatMode
                            ? ((rawFmt == RoomCodecPolicy::kOpus96Index || rawFmt == RoomCodecPolicy::kOpus128Index)
                                   ? rawFmt
                                   : RoomCodecPolicy::kOpus128Index)
                            : rawFmt;
                    const double sinceFmtChange = peer->lastCodecChangeTime > 0.0
                                                      ? (nowtime - peer->lastCodecChangeTime) * 1e-3
                                                      : (nowtime - peer->resetDroptime) * 1e-3;
                    RoomCodecPolicy::Metrics metrics;
                    metrics.currentFormatIndex = currentFmt;
                    metrics.activePeerCount = mRemotePeers.size();
                    metrics.secondsSinceLastDrop = deltadroptime;
                    metrics.secondsSinceFormatChange = sinceFmtChange;
                    metrics.dropRatePerSec = peer->fastDropRate.xbar;
                    metrics.rttMs = peer->smoothPingTime.xbar;
                    metrics.rttStdDevMs = std::sqrt(std::max(0.0f, peer->smoothPingTime.s2xx));
                    metrics.automaticEnabled = true;
                    metrics.allowPcmUpgrade = sessionProfile.allowPcmUpgrade;
                    const int nextFmt = RoomCodecPolicy::recommendedFormat(metrics);
                    const bool acceptableInChat = !chatMode || nextFmt == RoomCodecPolicy::kOpus96Index ||
                                                  nextFmt == RoomCodecPolicy::kOpus128Index;
                    if (nextFmt != currentFmt && acceptableInChat &&
                        isPositiveAndBelow(nextFmt, mAudioFormats.size())) {
                        peer->formatIndex = nextFmt;
                        peer->lastCodecChangeTime = nowtime;
                        applyPeerSourceFormat(peer);
                        sendRemotePeerInfoUpdate(-1, peer);
                    }
                }
            }

            break;
        }
        default:
            break;
        }
    }
    return 1;
}

bool SonobusAudioProcessor::getPatchMatrixValue(int srcindex, int destindex) const
{
    if (srcindex < MAX_PEERS && destindex < MAX_PEERS) {
        return mRemoteSendMatrix[srcindex][destindex];
    }
    return false;
}

void SonobusAudioProcessor::setPatchMatrixValue(int srcindex, int destindex, bool value)
{

    if (srcindex < MAX_PEERS && destindex < MAX_PEERS) {
        mRemoteSendMatrix[srcindex][destindex] = value;

        const ScopedReadLock sl(mCoreLock);
        if (destindex < mRemotePeers.size() && destindex >= 0) {
            auto* peer = mRemotePeers.getUnchecked(destindex);

            updateRemotePeerSendChannels(destindex, peer);
        }
    }
}

void SonobusAudioProcessor::adjustRemoteSendMatrix(int index, bool removed)
{
    if (removed) {
        // adjust mRemoteSendMatrix
        // shift rows
        for (int i = index + 1; i < mRemotePeers.size(); ++i) {
            // shift values up 1 from index+1 on
            for (int j = 0; j < mRemotePeers.size(); ++j) {
                mRemoteSendMatrix[i - 1][j] = mRemoteSendMatrix[i][j];
            }
        }
        // shift cols (one less row
        for (int i = 0; i < mRemotePeers.size() - 1; ++i) {
            // shift values back 1 from index+1 on
            for (int j = index + 1; j < mRemotePeers.size(); ++j) {
                mRemoteSendMatrix[i][j - 1] = mRemoteSendMatrix[i][j];
            }
        }
    } else {
        // adjust mRemoteSendMatrix to insert a new row
        // shift rows
        for (int i = mRemotePeers.size(); i > index; --i) {
            // shift values down 1 from index on
            for (int j = 0; j < mRemotePeers.size(); ++j) {
                mRemoteSendMatrix[i][j] = mRemoteSendMatrix[i - 1][j];
            }
        }
        // shift cols (one more row)
        for (int i = 0; i < mRemotePeers.size() + 1; ++i) {
            // shift values forward 1 from index+1 on
            for (int j = mRemotePeers.size(); j > index; --j) {
                mRemoteSendMatrix[i][j] = mRemoteSendMatrix[i][j - 1];
            }
        }
        // now put in default crossroutings
        for (int i = 0; i < mRemotePeers.size() + 1; ++i) {
            mRemoteSendMatrix[i][index] = false;
            mRemoteSendMatrix[index][i] = false;
        }
    }
}

bool SonobusAudioProcessor::removeAllRemotePeers()
{
    OwnedArray<RemotePeer> removed;
    const ScopedWriteLock sl(mCoreLock);

    for (int index = 0; index < mRemotePeers.size(); ++index) {
        auto remote = mRemotePeers.getUnchecked(index);

        commitCacheForPeer(remote);

        unregisterPeerRecorderStem(remote->recorderId);

        if (remote->connected) {
            disconnectRemotePeer(index);
        }

        removed.add(remote);
    }

    mRemotePeers.clearQuick(false);
    markSharedReverbDestinationsDirty();
    mSendDisabledRoomPeers.clear();
    mAnythingSoloed = mMainMonitorSolo.get();

    // reset matrix
    for (int i = 0; i < MAX_PEERS; ++i) {
        for (int j = 0; j < MAX_PEERS; ++j) {
            mRemoteSendMatrix[i][j] = false;
        }
    }

    // they will be cleaned up when removed list goes out of scope

    return true;
}

bool SonobusAudioProcessor::removeRemotePeer(int index, bool sendblock)
{
    std::unique_ptr<RemotePeer> removed;
    bool ret = false;
    {
        const ScopedWriteLock sl(mCoreLock);

        if (index < mRemotePeers.size()) {
            auto* remote = mRemotePeers.getUnchecked(index);

            commitCacheForPeer(remote);

            unregisterPeerRecorderStem(remote->recorderId);

            if (remote->connected) {
                disconnectRemotePeer(index);
            }

            if (sendblock) {
                sendBlockedInfoMessage(remote->endpoint, true);
            }

            adjustRemoteSendMatrix(index, true);

            removed.reset(mRemotePeers.removeAndReturn(index));
            markSharedReverbDestinationsDirty();
            mAnythingSoloed = hasActiveSolo();
        }
    }

    return ret;
}

bool SonobusAudioProcessor::reconnectRemotePeer(int index)
{
    aoo::isink::pointer oldSink;
    aoo::isource::pointer oldSource;
    aoo::isink::pointer oldLatSink;
    aoo::isource::pointer oldLatSource;
    aoo::isink::pointer oldEchoSink;
    aoo::isource::pointer oldEchoSource;
    aoo::isink::pointer oldSharedWetSink;

    {
        const ScopedWriteLock sl(mCoreLock);

        if (!isPositiveAndBelow(index, mRemotePeers.size()))
            return false;

        RemotePeer* peer = mRemotePeers.getUnchecked(index);
        if (!peer || !peer->endpoint)
            return false;

        const int32_t newId =
            RoomReconnectState::allocateFreshPeerId(mNextPeerId, peer->ourId, [this](int32_t candidate) {
                for (auto* s : mRemotePeers) {
                    if (s && s->ourId == candidate)
                        return true;
                }
                return false;
            });
        if (newId == RoomReconnectState::kInvalidPeerId)
            return false;

        // graceful teardown of the old streams before replacing them
        if (peer->oursink) {
            peer->oursink->uninvite_all();
            peer->oursink->send();
            peer->oursink->detach_all();
        }
        if (peer->oursource) {
            peer->oursource->stop();
            peer->oursource->send();
            peer->oursource->remove_all();
        }
        if (peer->echosink) {
            peer->echosink->uninvite_all();
            peer->echosink->send();
            peer->echosink->detach_all();
        }
        if (peer->echosource) {
            peer->echosource->stop();
            peer->echosource->remove_all();
        }
        if (peer->latencysink) {
            peer->latencysink->uninvite_all();
            peer->latencysink->send();
            peer->latencysink->detach_all();
        }
        if (peer->latencysource) {
            peer->latencysource->stop();
            peer->latencysource->remove_all();
        }
        if (peer->sharedWetSink) {
            peer->sharedWetSink->uninvite_all();
            peer->sharedWetSink->send();
            peer->sharedWetSink->detach_all();
            peer->sharedWetSink->reset();
        }

        oldSink = std::move(peer->oursink);
        oldSource = std::move(peer->oursource);
        oldLatSink = std::move(peer->latencysink);
        oldLatSource = std::move(peer->latencysource);
        oldEchoSink = std::move(peer->echosink);
        oldEchoSource = std::move(peer->echosource);
        oldSharedWetSink = std::move(peer->sharedWetSink);

        peer->ourId = newId;
        peer->oursink.reset(aoo::isink::create(newId));
        peer->oursource.reset(aoo::isource::create(newId));
        peer->latencysink.reset(aoo::isink::create(newId + LATENCY_ID_OFFSET));
        peer->latencysource.reset(aoo::isource::create(newId + LATENCY_ID_OFFSET));
        peer->echosink.reset(aoo::isink::create(newId + ECHO_ID_OFFSET));
        peer->echosource.reset(aoo::isource::create(newId + ECHO_ID_OFFSET));
        peer->sharedWetSink.reset(aoo::isink::create(newId + sharedWetSinkOffset));

        const double nowMs = Time::getMillisecondCounterHiRes();

        peer->netBufAutoBaseline = getMinimumRemotePeerBufferTime();
        peer->buffertimeMs = RoomReconnectState::bufferTimeAfterRebuild(
            peer->netBufAutoBaseline, peer->autosizeBufferMode == AutoNetBufferModeOff, peer->buffertimeMs);
        peer->netBufProbeCooldown = 10.0;
        peer->autoNetbufInitCompleted = false;
        peer->latencyMatched = false;
        peer->resetSafetyMuted = peer->buffertimeMs < 3.0f;
        peer->smoothPingTime.reset();
        peer->fillRatio.reset();
        peer->fillRatioSlow.reset();
        peer->fastDropRate.resetInitVal(0.0f);
        peer->pingTime = 0.0f;
        peer->gotNewStylePing = false;
        peer->totalEstLatency = 0.0f;
        peer->totalLatency = 0.0f;
        peer->bufferTimeAtRealLatency = 0.0f;
        peer->hasRealLatency = false;
        peer->latencyDirty = true;
        peer->dataPacketsDropped = 0;
        peer->dataPacketsResent = 0;
        peer->lastDropCount = 0;
        peer->lastDroptime = 0.0;
        peer->lastDropRateSampleTime = 0.0;
        peer->resetDroptime = nowMs;
        peer->lastNetBufDecrTime = 0.0;
        peer->lastCodecChangeTime = 0.0;
        peer->remoteSourceId = AOO_ID_NONE;
        peer->remoteSinkId = AOO_ID_NONE;
        peer->sharedReverbSinkReady = false;
        markSharedReverbDestinationsDirty();
        peer->haveSentFirstPeerInfo = false;
        peer->lastFormatRetryMs = -3000.0;
        peer->recvChannels = 0;
        peer->connected = false;
        peer->recvActive = false;
        peer->sendActive = false;
        peer->lastPingAckMs.store(0.0);
        peer->lastSendPingTimeMs = -1.0;
        peer->nextPeerRetryMs = 0.0;
        peer->peerRetryDelayMs = 1000.0;

        configurePeerAooStreams(*peer);
        updateSharedReverbDestinations();

        peer->oursink->invite_source(peer->endpoint, 0, endpoint_send);
        if (peer->sendAllow && !mMainSendMute.get())
            peer->oursource->start();
        sendBlockedInfoMessage(peer->endpoint, false);
    }

    oldSink.reset();
    oldSource.reset();
    oldLatSink.reset();
    oldLatSource.reset();
    oldEchoSink.reset();
    oldEchoSource.reset();
    oldSharedWetSink.reset();

    notifySendThread();
    clientListeners.call(&SonobusAudioProcessor::ClientListener::aooClientPeerChangedState, this, "reconnect");
    return true;
}

SonobusAudioProcessor::RemotePeer* SonobusAudioProcessor::findRemotePeer(EndpointState* endpoint, int32_t ourId)
{
    const ScopedReadLock sl(mCoreLock);

    RemotePeer* retpeer = 0;

    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint && (ourId < 0 || s->ourId == ourId)) {
            retpeer = s;
            break;
        }
    }

    return retpeer;
}

SonobusAudioProcessor::RemotePeer* SonobusAudioProcessor::findRemotePeerByRemoteSourceId(EndpointState* endpoint,
                                                                                         int32_t sourceId)
{
    const ScopedReadLock sl(mCoreLock);

    RemotePeer* retpeer = 0;

    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint && s->remoteSourceId == sourceId) {
            retpeer = s;
            break;
        }
    }

    return retpeer;
}

SonobusAudioProcessor::RemotePeer* SonobusAudioProcessor::findRemotePeerByRemoteSinkId(EndpointState* endpoint,
                                                                                       int32_t sinkId)
{
    const ScopedReadLock sl(mCoreLock);

    RemotePeer* retpeer = 0;

    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint && s->remoteSinkId == sinkId) {
            retpeer = s;
            break;
        }
    }

    return retpeer;
}

SonobusAudioProcessor::RemotePeer* SonobusAudioProcessor::findRemotePeerByEchoId(EndpointState* endpoint,
                                                                                 int32_t echoId)
{
    const ScopedReadLock sl(mCoreLock);

    RemotePeer* retpeer = 0;

    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint && s->ourId + ECHO_ID_OFFSET == echoId) {
            retpeer = s;
            break;
        }
    }

    return retpeer;
}

SonobusAudioProcessor::RemotePeer* SonobusAudioProcessor::findRemotePeerByLatencyId(EndpointState* endpoint,
                                                                                    int32_t latId)
{
    const ScopedReadLock sl(mCoreLock);

    RemotePeer* retpeer = 0;

    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint && s->ourId + LATENCY_ID_OFFSET == latId) {
            retpeer = s;
            break;
        }
    }

    return retpeer;
}

void SonobusAudioProcessor::configurePeerAooStreams(RemotePeer& peer)
{
    int32_t playoutConcealment = 1;
    peer.oursink->set_option(aoo_opt_playout_concealment, AOO_ARG(playoutConcealment));
    peer.updatePlayoutDrain();
    peer.sharedWetSinkBlockSize = currSamplesPerBlock;
    peer.oursink->setup(getSampleRate(), peer.sharedWetSinkBlockSize, getMainBusNumOutputChannels());
    peer.sharedWetSink->setup(getSampleRate(), peer.sharedWetSinkBlockSize, 2);
    peer.sharedWetSink->set_buffersize(jmax(20, (int)peer.buffertimeMs));
    peer.oursink->set_buffersize(peer.buffertimeMs);

    int32_t flags = AOO_PROTOCOL_FLAG_COMPACT_DATA;
    peer.oursink->set_option(aoo_opt_protocol_flags, &flags, sizeof(int32_t));

    peer.sendChannels = jmax(1, peer.sendChannels);

    setupSourceFormat(&peer, peer.oursource.get());
    float sendbufsize = jmax(10.0, SENDBUFSIZE_SCALAR * 1000.0f * currSamplesPerBlock / getSampleRate());
    peer.oursource->setup(getSampleRate(), currSamplesPerBlock, peer.sendChannels);
    peer.oursource->set_buffersize(sendbufsize);
    peer.oursource->set_packetsize(peer.packetsize);

    setupSourceFormat(&peer, peer.latencysource.get(), true);
    peer.latencysource->setup(getSampleRate(), currSamplesPerBlock, 1);
    peer.latencysource->set_packetsize(peer.packetsize);
    setupSourceFormat(&peer, peer.echosource.get(), true);
    peer.echosource->setup(getSampleRate(), currSamplesPerBlock, 1);
    peer.echosource->set_buffersize(1000.0f * currSamplesPerBlock / getSampleRate());
    peer.echosource->set_packetsize(peer.packetsize);

    peer.latencysink->setup(getSampleRate(), currSamplesPerBlock, 1);
    peer.echosink->setup(getSampleRate(), currSamplesPerBlock, 1);

    peer.latencysink->set_option(aoo_opt_protocol_flags, &flags, sizeof(int32_t));
    peer.echosink->set_option(aoo_opt_protocol_flags, &flags, sizeof(int32_t));

    peer.latencysink->set_buffersize(peer.buffertimeMs);
    peer.echosink->set_buffersize(peer.buffertimeMs);

    // never dynamic resampling the latency and echo ones
    peer.latencysink->set_dynamic_resampling(0);
    peer.echosink->set_dynamic_resampling(0);
    peer.latencysource->set_dynamic_resampling(0);
    peer.echosource->set_dynamic_resampling(0);

    peer.oursource->set_ping_interval(2000);
    peer.latencysource->set_ping_interval(2000);
    peer.echosource->set_ping_interval(2000);

    peer.oursource->set_respect_codec_change_requests(!automaticSafeCodec.get());
    peer.latencysource->set_respect_codec_change_requests(!automaticSafeCodec.get());
    peer.echosource->set_respect_codec_change_requests(!automaticSafeCodec.get());

    peer.oursink->set_dynamic_resampling(mDynamicResampling.get() ? 1 : 0);
    peer.oursource->set_dynamic_resampling(mDynamicResampling.get() ? 1 : 0);
}

SonobusAudioProcessor::RemotePeer* SonobusAudioProcessor::doAddRemotePeerIfNecessary(EndpointState* endpoint,
                                                                                     int32_t ourId,
                                                                                     const String& username,
                                                                                     const String& groupname)
{
    RemotePeer* retpeer = nullptr;
    uint64_t pendingRecId = 0;
    String pendingRecName;
    int pendingRecChans = 2;

    {
        const ScopedWriteLock sl(mCoreLock);

        bool doadd = true;

        for (auto s : mRemotePeers) {
            if (s->endpoint == endpoint && (username.isEmpty() || s->userName.isEmpty() ||
                                            (s->userName == username && s->groupName == groupname))) {
                doadd = false;
                retpeer = s;
                break;
            }
        }

        if (doadd) {
            // find fresh id
            const int32_t newid =
                RoomReconnectState::allocateFreshPeerId(mNextPeerId, AOO_ID_NONE, [this](int32_t candidate) {
                    for (auto* s : mRemotePeers) {
                        if (s && s->ourId == candidate)
                            return true;
                    }
                    return false;
                });

            adjustRemoteSendMatrix(mRemotePeers.size(), false);

            retpeer = new RemotePeer(endpoint, newid);
            retpeer->recorderId = mNextPeerRecorderId.fetch_add(1, std::memory_order_relaxed);

            retpeer->userName = username;
            retpeer->groupName = groupname;

            retpeer->buffertimeMs = mBufferTime.get() * 1000.0f;
            retpeer->formatIndex = mDefaultAudioFormatIndex;
            retpeer->autosizeBufferMode = (AutoNetBufferMode)defaultAutoNetbufMode;

            retpeer->resetDroptime = Time::getMillisecondCounterHiRes();
            retpeer->fastDropRate.resetInitVal(0.0f);

            // default
            retpeer->numChanGroups = 1;
            retpeer->chanGroups[0].params.numChannels = 0;
            retpeer->chanGroups[0].params.gain = 1.0f;

            retpeer->gain = mDefUserLevel.get();

            retpeer->sendAllow = !mMainSendMute.get();
            auto preserved = mPreservedPeerRebuildStates.take(groupname.toStdString(), username.toStdString());
            if (preserved && preserved->receiveInsert)
                retpeer->receiveInsert = std::move(preserved->receiveInsert);
            findAndLoadCacheForPeer(retpeer);
            if (preserved) {
                retpeer->soloed = preserved->soloed;
                retpeer->sharedReverbTapMode.store(preserved->sharedReverbTapMode, std::memory_order_relaxed);
                retpeer->sharedAux2SendGain.store(roomsharedaux::clampSendGain(preserved->sharedAux2SendGain),
                                                  std::memory_order_relaxed);
                retpeer->autosizeBufferMode = static_cast<AutoNetBufferMode>(preserved->autosizeBufferMode);
            }

            retpeer->netBufAutoBaseline = getMinimumRemotePeerBufferTime();
            if (preserved) {
                retpeer->buffertimeMs = RoomReconnectState::bufferTimeAfterRebuild(
                    retpeer->netBufAutoBaseline, retpeer->autosizeBufferMode == AutoNetBufferModeOff,
                    preserved->fixedBufferTimeMs);
            } else {
                retpeer->buffertimeMs = (retpeer->autosizeBufferMode == AutoNetBufferModeInitAuto ||
                                         retpeer->autosizeBufferMode == AutoNetBufferModeAutoFull)
                                            ? retpeer->netBufAutoBaseline
                                            : jmax(retpeer->buffertimeMs, retpeer->netBufAutoBaseline);
            }

            retpeer->resetSafetyMuted = retpeer->buffertimeMs < 3.0f;
            retpeer->blockedUs = false;

            retpeer->nominalSendChannels = mSendChannels.get();
            retpeer->sendChannels =
                mSendChannels.get() <= 0 ? getActiveSendChannelCount() : mSendChannels.get() + (mSendMet.get() ? 1 : 0);

            configurePeerAooStreams(*retpeer);

            // retpeer->latencyProcessor.reset(new MTDM(getSampleRate()));
            retpeer->latencyMeasurer.reset(new LatencyMeasurer());

            retpeer->prepareWorkBuffer(getMainBusNumOutputChannels(), currSamplesPerBlock);
            retpeer->receiveInsert->prepare(getSampleRate(), currSamplesPerBlock);

            int outchannels = getMainBusNumOutputChannels();

            retpeer->recvMeterSource.resize(outchannels, meterRmsWindow);
            retpeer->sendMeterSource.resize(retpeer->sendChannels, meterRmsWindow);
            const double meterSampleRate = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
            retpeer->mixerLoudnessMeter.prepare(
                meterSampleRate,
                roomloudness::IntegratedLoudnessMeter::staggeredHopOffset(meterSampleRate, 5 + mRemotePeers.size()));

            retpeer->recvAllow = preserved ? preserved->recvAllow : !mMainRecvMute.get();
            retpeer->recvAllowCache = true;

            retpeer->lastSendPingTimeMs = Time::getMillisecondCounterHiRes() -
                                          PEER_PING_INTERVAL_MS / 2; // so that first ping doesn't happen immediately
            retpeer->haveSentFirstPeerInfo = false;

            // SonoRoom: apply active session profile (Chat raises jitter baseline, disables reserve drain).
            applySessionModeProfileToPeer(retpeer, RoomSessionMode::profileFor(getSessionMode()),
                                          getSessionMode() == RoomSessionMode::Mode::Chat, false, false);

            // retpeer->chanGroups[0].init(getSampleRate());
            for (auto chgrpi = 0; /*chgrpi < s->numChanGroups && */ chgrpi < MAX_CHANGROUPS; ++chgrpi) {
                retpeer->chanGroups[chgrpi].init(getSampleRate());
            };

            // now add it, once initialized
            mRemotePeers.add(retpeer);
            markSharedReverbDestinationsDirty();

            pendingRecId = retpeer->recorderId;
            pendingRecName = retpeer->userName;
            pendingRecChans = retpeer->recvChannels > 0 ? retpeer->recvChannels : 2;

            if (preserved) {
                mAnythingSoloed = hasActiveSolo();
            }

            // updateRemotePeerUserFormat(mRemotePeers.size()-1);

        } else if (retpeer) {
            DBG("Remote peer already exists, setting name and group");
            if (username.isNotEmpty() && retpeer->userName.isEmpty()) {
                // but set it's name and group
                retpeer->userName = username;
                retpeer->groupName = groupname;
                markSharedReverbDestinationsDirty();

                if (findAndLoadCacheForPeer(retpeer)) {
                    retpeer->updatePlayoutDrain();

                    setupSourceFormat(retpeer, retpeer->oursource.get());
                    setupSourceFormat(retpeer, retpeer->latencysource.get(), true);
                    setupSourceFormat(retpeer, retpeer->echosource.get(), true);

                    retpeer->oursink->set_buffersize(retpeer->buffertimeMs);
                    retpeer->latencysink->set_buffersize(retpeer->buffertimeMs);
                    retpeer->echosink->set_buffersize(retpeer->buffertimeMs);

                    applySessionModeProfileToPeer(retpeer, RoomSessionMode::profileFor(getSessionMode()),
                                                  getSessionMode() == RoomSessionMode::Mode::Chat, false, false);

                    for (auto i = 0; i < retpeer->numChanGroups && i < MAX_CHANGROUPS; ++i) {
                        retpeer->chanGroups[i].commitCompressorParams();
                        retpeer->chanGroups[i].commitExpanderParams();
                        retpeer->chanGroups[i].commitEqParams();
                    }
                }
            }
        }

    } // release mCoreLock before any recorder file creation

    if (pendingRecId != 0 && isRecordingToFile()) {
        registerPeerRecorderStem(pendingRecId, pendingRecName, pendingRecChans);
    }

    return retpeer;
}

void SonobusAudioProcessor::commitCacheForPeer(RemotePeer* retpeer)
{
    if (retpeer->userName.isEmpty()) {
        DBG("username empty, can't commit");
        return;
    }

    PeerStateCache newcache;
    newcache.netbuf = retpeer->buffertimeMs;
    newcache.netbufauto = retpeer->autosizeBufferMode;
    newcache.name = retpeer->userName;
    newcache.sendFormat = retpeer->formatIndex;
    if (retpeer->groupName.isNotEmpty()) {
        if (retpeer->sendAllowCache)
            mSendDisabledRoomPeers.erase(getRoomPeerKey(*retpeer));
        else
            mSendDisabledRoomPeers.insert(getRoomPeerKey(*retpeer));
    }
    newcache.numChanGroups = retpeer->numChanGroups;
    newcache.mainGain = retpeer->gain;
    newcache.numMultiChanGroups = retpeer->lastMultiNumChanGroups;
    newcache.modifiedChanGroups = retpeer->modifiedMultiChanGroups;
    newcache.orderPriority = retpeer->orderPriority;

    for (int i = 0; i < retpeer->numChanGroups && i < MAX_CHANGROUPS; ++i) {
        newcache.channelGroupParams[i] = retpeer->chanGroups[i].params;
    }
    for (int i = 0; i < retpeer->lastMultiNumChanGroups && i < MAX_CHANGROUPS; ++i) {
        newcache.channelGroupMultiParams[i] = retpeer->lastMultiChanParams[i];
    }

    newcache.sharedReverbTapMode = (int)retpeer->sharedReverbTapMode.load(std::memory_order_relaxed);
    newcache.sharedAux2SendGain = retpeer->sharedAux2SendGain.load(std::memory_order_relaxed);
    newcache.vcaGroup = (int)retpeer->vcaGroup.load(std::memory_order_relaxed);
    newcache.lastUsedTimeMs = Time::currentTimeMillis();
    if (auto* mm = MessageManager::getInstanceWithoutCreating(); mm && mm->isThisTheMessageThread())
        captureReceiveInsertSnapshot(retpeer);
    newcache.receiveInsertSlots = getPeerReceiveInsertSnapshot(retpeer);

    {
        const ScopedLock cacheLock(mPeerStateCacheLock);
        PeerStateCacheMap::iterator found = mPeerStateCacheMap.find(retpeer->userName);
        if (found != mPeerStateCacheMap.end()) {
            found->second = newcache;
        } else {
            mPeerStateCacheMap.insert(PeerStateCacheMap::value_type(retpeer->userName, newcache));
            roomeffectpresets::evictLeastRecentlyUsed(
                mPeerStateCacheMap, 64,
                [](const PeerStateCacheMap::value_type& entry) { return entry.second.lastUsedTimeMs; });
        }
    }
    markPersistentStateDirty();
}

bool SonobusAudioProcessor::findAndLoadCacheForPeer(RemotePeer* retpeer)
{
    if (retpeer->userName.isEmpty()) {
        DBG("username empty, can't match");
        return false;
    }

    if (retpeer->groupName.isNotEmpty() && mSendDisabledRoomPeers.count(getRoomPeerKey(*retpeer)) != 0) {
        retpeer->sendAllowCache = false;
        markSharedReverbDestinationsDirty();
        retpeer->sendAllow = false;
        retpeer->sendActive = false;
        retpeer->oursource->stop();
    }

    // look for current peer by user name in peer cache and apply settings
    PeerStateCache cache;
    bool foundCache = false;
    {
        const ScopedLock cacheLock(mPeerStateCacheLock);
        PeerStateCacheMap::iterator found = mPeerStateCacheMap.find(retpeer->userName);
        if (found == mPeerStateCacheMap.end()) {
            // no exact match, look for ones starting with the same beginning
            String namebase = retpeer->userName;
            StringArray nametoks = StringArray::fromTokens(retpeer->userName, false);
            if (nametoks.size() > 1) {
                nametoks.remove(nametoks.size() - 1);
                namebase = nametoks.joinIntoString(" ").trim();
            }

            for (PeerStateCacheMap::iterator iter = mPeerStateCacheMap.begin(); iter != mPeerStateCacheMap.end();
                 ++iter) {
                if (iter->first.startsWith(namebase)) {
                    // close match
                    DBG("Found close peer match: " << namebase << "  with cachename: " << iter->first);
                    found = iter;
                    break;
                }
            }
        } else {
            DBG("Found exact peer match: " << retpeer->userName);
        }

        if (found != mPeerStateCacheMap.end()) {
            found->second.lastUsedTimeMs = Time::currentTimeMillis();
            cache = found->second;
            foundCache = true;
        }
    }

    if (foundCache) {
        retpeer->autosizeBufferMode = (AutoNetBufferMode)cache.netbufauto;
        retpeer->buffertimeMs = cache.netbuf;
        retpeer->formatIndex = cache.sendFormat;
        retpeer->numChanGroups = cache.numChanGroups; // restore this?
        retpeer->gain = cache.mainGain;
        retpeer->lastMultiNumChanGroups = cache.numMultiChanGroups;
        retpeer->modifiedChanGroups = retpeer->modifiedMultiChanGroups = cache.modifiedChanGroups;
        retpeer->orderPriority = cache.orderPriority;
        retpeer->sharedReverbTapMode.store((uint8_t)jlimit(0, 2, cache.sharedReverbTapMode), std::memory_order_relaxed);
        retpeer->sharedAux2SendGain.store(roomsharedaux::clampSendGain(cache.sharedAux2SendGain),
                                          std::memory_order_relaxed);
        retpeer->vcaGroup.store((int8_t)roomvca::clampGroupIndex(cache.vcaGroup), std::memory_order_relaxed);

        for (int i = 0; i < retpeer->numChanGroups && i < MAX_CHANGROUPS; ++i) {
            retpeer->chanGroups[i].params = cache.channelGroupParams[i];
        }

        for (int i = 0; i < retpeer->lastMultiNumChanGroups && i < MAX_CHANGROUPS; ++i) {
            retpeer->lastMultiChanParams[i] = cache.channelGroupMultiParams[i];
        }

        if (!cache.receiveInsertSlots.empty() && retpeer->receiveInsert &&
            retpeer->receiveInsert->occupiedCount() == 0) {
            auto slots = cache.receiveInsertSlots;
            {
                std::lock_guard<std::mutex> guard(retpeer->receiveInsertSnapshotMutex);
                retpeer->receiveInsertSnapshot = slots;
            }
            retpeer->receiveInsertGeneration->fetch_add(1);
            restoreInsertChainAsync(retpeer->receiveInsert, std::move(slots), retpeer->receiveInsertAlive,
                                    retpeer->receiveInsertGeneration, nullptr);
        }

        sendRemotePeerInfoUpdate(-1, retpeer); // send to this peer

        markPersistentStateDirty();
        return true;
    }
    return false;
}

SonobusAudioProcessor::RoomPeerKey SonobusAudioProcessor::getRoomPeerKey(const RemotePeer& peer) const
{
    return {mServerEndpoint->ipaddr, mServerEndpoint->port, peer.groupName, peer.userName};
}

bool SonobusAudioProcessor::doRemoveRemotePeerIfNecessary(EndpointState* endpoint, int32_t ourId)
{
    const ScopedReadLock sl(mCoreLock);

    bool didremove = false;
    OwnedArray<RemotePeer> removed;

    int i = 0;
    for (auto s : mRemotePeers) {
        if (s->endpoint == endpoint && s->ourId == ourId) {
            didremove = true;
            commitCacheForPeer(s);
            unregisterPeerRecorderStem(s->recorderId);

            {
                const ScopedWriteLock slw(mCoreLock);
                removed.add(mRemotePeers.removeAndReturn(i));
                markSharedReverbDestinationsDirty();
            }
            break;
        }
        ++i;
    }

    return didremove;
}

bool SonobusAudioProcessor::isAnythingRoutedToPeer(int index) const
{
    bool ret = false;

    for (int i = 0; i < mRemotePeers.size(); ++i) {
        if (mRemoteSendMatrix[i][index]) {
            ret = true;
            break;
        }
    }

    return ret;
}

////

bool SonobusAudioProcessor::formatInfoToAooFormat(const AudioCodecFormatInfo& info, int channels,
                                                  aoo_format_storage& retformat)
{
    const auto sessionProfile = RoomSessionMode::profileFor(getSessionMode());
    const bool chatMode = sessionProfile.mode == RoomSessionMode::Mode::Chat;

    if (info.codec == CodecPCM && !chatMode) {
        aoo_format_pcm* fmt = (aoo_format_pcm*)&retformat;
        fmt->header.codec = AOO_CODEC_PCM;
        fmt->header.blocksize = jmax<std::int32_t>(currSamplesPerBlock, info.min_preferred_blocksize);
        fmt->header.samplerate = getSampleRate();
        fmt->header.nchannels = channels;
        fmt->bitdepth = info.bitdepth == 2   ? AOO_PCM_INT16
                        : info.bitdepth == 3 ? AOO_PCM_INT24
                        : info.bitdepth == 4 ? AOO_PCM_FLOAT32
                        : info.bitdepth == 8 ? AOO_PCM_FLOAT64
                                             : AOO_PCM_INT16;

        return true;
    }

    // Chat mode: never send PCM, stay within Opus 96-128 kbps, and use 20 ms frames.
    const AudioCodecFormatInfo* selected = &info;
    AudioCodecFormatInfo chatFallback(128000, 10, 0, 960);
    if (chatMode) {
        const bool keepOpus = info.codec == CodecOpus && info.bitrate >= 96000 && info.bitrate <= 128000;
        if (!keepOpus) {
            if (isPositiveAndBelow(RoomCodecPolicy::kOpus128Index, mAudioFormats.size()))
                selected = &mAudioFormats.getReference(RoomCodecPolicy::kOpus128Index);
            else
                selected = &chatFallback;
        }
    }

    if (selected->codec == CodecOpus) {
        aoo_format_opus* fmt = (aoo_format_opus*)&retformat;
        fmt->header.codec = AOO_CODEC_OPUS;
        int blocksize = jmax<int>(currSamplesPerBlock, selected->min_preferred_blocksize);
        if (chatMode) {
            const int chatBlock =
                jmax(sessionProfile.opusMinPreferredBlockSize, static_cast<int>(std::lround(getSampleRate() / 50.0)));
            blocksize = jmax(blocksize, chatBlock);
        }
        fmt->header.blocksize = blocksize;
        fmt->header.samplerate = getSampleRate();
        fmt->header.nchannels = channels;
        fmt->bitrate = selected->bitrate * fmt->header.nchannels;
        fmt->complexity = selected->complexity;
        fmt->signal_type = selected->signal_type;
        fmt->application_type = (chatMode && sessionProfile.opusApplicationType == 1)
                                    ? OPUS_APPLICATION_AUDIO
                                    : OPUS_APPLICATION_RESTRICTED_LOWDELAY;
        // Chat mode: enable Opus 1.5+ DRED/Deep PLC speech recovery. Music/
        // low-latency mode keeps the original codec path with all fields off.
        if (chatMode && sessionProfile.opusDredEnabled) {
            fmt->dred_duration = sessionProfile.opusDredDuration;
            fmt->packet_loss_perc = sessionProfile.opusPacketLossPerc;
            fmt->inband_fec = sessionProfile.opusInbandFec;
            fmt->decoder_complexity = sessionProfile.opusDecoderComplexity;
        } else {
            fmt->dred_duration = 0;
            fmt->packet_loss_perc = 0;
            fmt->inband_fec = 0;
            fmt->decoder_complexity = 0;
        }
        // fmt->application_type = OPUS_APPLICATION_AUDIO;

        return true;
    }

    return false;
}

void SonobusAudioProcessor::setupSourceFormat(SonobusAudioProcessor::RemotePeer* peer, aoo::isource* source,
                                              bool latencymode)
{
    // have choice and parameters
    const int formatIndex =
        getSafeCodecFormat((!peer || peer->formatIndex < 0) ? mDefaultAudioFormatIndex : peer->formatIndex);
    const AudioCodecFormatInfo& info = mAudioFormats.getReference(formatIndex);

    aoo_format_storage f;
    int channels = latencymode ? 1 : peer ? peer->sendChannels : getMainBusNumInputChannels();

    if (formatInfoToAooFormat(info, channels, f)) {
        source->set_format(f.header);
    }
}

ValueTree SonobusAudioProcessor::getSendUserFormatLayoutTree()
{
    // get userformat from send info
    ValueTree fmttree(channelLayoutsKey);

    if (mSendChannels.get() == 1 || mSendChannels.get() == 2) {
        // not multichannel, this is a mixdown (plus dedicated metronome channel if enabled)
        ChannelGroupParams tmpgrp;
        tmpgrp.chanStartIndex = 0;
        tmpgrp.numChannels = mSendChannels.get();
        fmttree.appendChild(tmpgrp.getChannelLayoutValueTree(), nullptr);
        if (mSendMet.get()) {
            ChannelGroupParams metgrp = mMetChannelGroup.params;
            metgrp.chanStartIndex = mSendChannels.get();
            metgrp.numChannels = 1;
            metgrp.isMetronome = true;
            fmttree.appendChild(metgrp.getChannelLayoutValueTree(), nullptr);
        }
    } else {
        int chstart = 0;
        for (int i = 0; i < mInputChannelGroupCount; ++i) {
            ChannelGroupParams tmpgrp = mInputChannelGroups[i].params;
            tmpgrp.chanStartIndex = chstart;
            fmttree.appendChild(tmpgrp.getChannelLayoutValueTree(), nullptr);

            chstart += tmpgrp.numChannels;
        }
        // add met and file playback and soundboard if necessary
        if (mSendMet.get()) {
            ChannelGroupParams tmpgrp = mMetChannelGroup.params;
            tmpgrp.chanStartIndex = chstart;
            fmttree.appendChild(tmpgrp.getChannelLayoutValueTree(), nullptr);
            chstart += tmpgrp.numChannels;
        }
        if (mSendPlaybackAudio.get()) {
            ChannelGroupParams tmpgrp = mFilePlaybackChannelGroup.params;
            tmpgrp.chanStartIndex = chstart;
            fmttree.appendChild(tmpgrp.getChannelLayoutValueTree(), nullptr);
            chstart += tmpgrp.numChannels;
        }
        if (mSendSoundboardAudio.get()) {
            ChannelGroupParams tmpgrp = soundboardChannelProcessor->getChannelGroupParams();
            tmpgrp.chanStartIndex = chstart;
            fmttree.appendChild(tmpgrp.getChannelLayoutValueTree(), nullptr);
            chstart += tmpgrp.numChannels;
        }
    }

    return fmttree;
}

void SonobusAudioProcessor::setupSourceUserFormat(RemotePeer* peer, aoo::isource* source)
{
    // get userformat from send info
    ValueTree fmttree = getSendUserFormatLayoutTree();

    MemoryBlock destData;
    MemoryOutputStream stream(destData, false);

    DBG("setup source user format data: " << fmttree.toXmlString());

    fmttree.writeToStream(stream);

    source->set_userformat(destData.getData(), (int32_t)destData.getSize());
}

void SonobusAudioProcessor::updateRemotePeerUserFormat(int index, RemotePeer* onlypeer)
{
    // get userformat from send info
    ValueTree fmttree = getSendUserFormatLayoutTree();

    MemoryBlock destData;
    MemoryOutputStream stream(destData, false);

    DBG("format data: " << fmttree.toXmlString());

    fmttree.writeToStream(stream);

    char buf[AOO_MAXPACKETSIZE];

    if (destData.getSize() > AOO_MAXPACKETSIZE - 100) {
        DBG("Info too big for packet!");
        return;
    }

    const ScopedReadLock sl(mCoreLock);
    for (int i = 0; i < mRemotePeers.size(); ++i) {
        auto* peer = mRemotePeers.getUnchecked(i);
        if (index >= 0 && index != i)
            continue;
        if (onlypeer && onlypeer != peer)
            continue;

        osc::OutboundPacketStream msg(buf, sizeof(buf));

        try {
            msg << osc::BeginMessage(SONOBUS_FULLMSG_LAYOUTINFO) << peer->remoteSinkId
                << osc::Blob(destData.getData(), (int)destData.getSize()) << osc::EndMessage;
        } catch (const osc::Exception& e) {
            DBG("exception in osc LAYOUTINFO: " << e.what());
            continue;
        }

        DBG("Sending channellayout message to " << i);
        this->sendPeerMessage(peer, msg.Data(), (int32_t)msg.Size());

        if (onlypeer && onlypeer == peer)
            break;
        if (index >= 0 && index == i)
            break;
    }
}

void SonobusAudioProcessor::restoreLayoutFormatForPeer(RemotePeer* remote, bool resetmulti)
{
    DBG("Restoring layout userformat for peer");
    remote->numChanGroups = remote->origNumChanGroups;

    for (int i = 0; i < MAX_CHANGROUPS && i < remote->numChanGroups; ++i) {
        remote->chanGroups[i].params = remote->origChanParams[i];

        // possibly reset monitoring pan
        if (remote->chanGroups[i].params.numChannels > remote->chanGroups[i].params.panDestChannels) {
            // set the monDestChannel count to be equal (but not more than total output channels)
            remote->chanGroups[i].params.panDestChannels =
                jmin(remote->chanGroups[i].params.numChannels, getTotalNumOutputChannels());
            remote->chanGroups[i].params.panDestStartIndex =
                jmax(0, jmin(remote->chanGroups[i].params.panDestStartIndex,
                             getTotalNumOutputChannels() - remote->chanGroups[i].params.panDestChannels));
        }

        remote->chanGroups[i].commitAllParams();
    }

    remote->modifiedChanGroups = false;
    if (resetmulti) {
        remote->modifiedMultiChanGroups = false;
    }
}

void SonobusAudioProcessor::applyLayoutFormatToPeer(RemotePeer* remote, const ValueTree& valtree)
{
    DBG("Got layout userformat for peer: " << valtree.toXmlString());

    // apply this valtree to the channelgroups for this peer
    for (int i = 0; i < valtree.getNumChildren(); ++i) {
        const auto& child = valtree.getChild(i);
        if (i < MAX_CHANGROUPS) {
            // first copy from our active
            remote->origChanParams[i] = remote->chanGroups[i].params;
            // then override with stuff from value tree
            remote->origChanParams[i].setFromChannelLayoutValueTree(child);
        }
    }

    remote->origNumChanGroups = jmin(valtree.getNumChildren(), MAX_CHANGROUPS);

    // check conditions for applying these changes
    bool doapply = !remote->modifiedChanGroups;

    int origchans = 0;
    for (int i = 0; i < remote->origNumChanGroups; ++i) {
        origchans += remote->origChanParams[i].numChannels;
    }

    int modchans = 0;
    for (int i = 0; i < remote->numChanGroups; ++i) {
        modchans += remote->chanGroups[i].params.numChannels;
    }

    // if the total number of channels changed do apply
    if (modchans != origchans) {
        doapply = true;
    }

    // if the new source (origchans) is now <= 2 and previously it was more
    // save our old one to multichan state for possible later restore
    if (origchans <= 2 && modchans > 2 && remote->modifiedMultiChanGroups) {
        DBG("Saving last multchan");
        for (int i = 0; i < remote->numChanGroups; ++i) {
            remote->lastMultiChanParams[i] = remote->chanGroups[i].params;
        }
        remote->lastMultiNumChanGroups = remote->numChanGroups;
    } else if (origchans > 2 && modchans <= 2 && remote->lastMultiNumChanGroups > 0 &&
               remote->modifiedMultiChanGroups) {
        // if it's now switched from mono/stereo to multichannel, possibly restore last multichanparams
        int multchans = 0;
        for (int i = 0; i < remote->lastMultiNumChanGroups; ++i) {
            multchans += remote->lastMultiChanParams[i].numChannels;
        }

        if (multchans == origchans) {
            DBG("Restoring last saved multichannel");
            for (int i = 0; i < remote->numChanGroups; ++i) {
                remote->chanGroups[i].params = remote->lastMultiChanParams[i];
                remote->chanGroups[i].commitAllParams();
            }
            remote->numChanGroups = remote->lastMultiNumChanGroups;
            remote->modifiedChanGroups = true;
            doapply = false;
        }
    }

    if (doapply) {
        restoreLayoutFormatForPeer(remote);
    }
}
