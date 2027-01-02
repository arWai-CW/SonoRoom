/* Copyright (c) 2010-Now Christof Ressi, Winfried Ritsch and others. 
 * For information on usage and redistribution, and for a DISCLAIMER OF ALL
 * WARRANTIES, see the file, "LICENSE.txt," in this distribution.  */

#include "sink.hpp"
#include "aoo/aoo_utils.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <limits>
#if USE_CODEC_OPUS
#include "aoo/aoo_opus.h"
#endif

namespace {

// Allow at least this many source channels even for small sinks.
constexpr int32_t AOO_MIN_SINK_SOURCE_CHANNELS = 16;
// Hard cap for pre-allocated interleaved source buffers (16M samples = 64 MiB).
constexpr int64_t AOO_MAX_SOURCE_BUFFER_SAMPLES = 16LL * 1024LL * 1024LL;

int32_t max_source_channels(const aoo::sink& s){
    return std::max<int32_t>(s.nchannels(), AOO_MIN_SINK_SOURCE_CHANNELS);
}

// Computes the playout buffer layout with 64-bit overflow checking.
bool source_buffer_layout(const aoo::sink& s, int32_t samplerate, int32_t blocksize, int32_t nchannels,
                          int32_t& nbuffers_out, int32_t& nsamples_out){
    if (samplerate <= 0 || blocksize <= 0 || nchannels <= 0 || nchannels > max_source_channels(s)){
        return false;
    }
    const int64_t nsamples = static_cast<int64_t>(nchannels) * static_cast<int64_t>(blocksize);
    if (nsamples <= 0 || nsamples > AOO_MAX_SOURCE_BUFFER_SAMPLES
        || nsamples > std::numeric_limits<int32_t>::max()){
        return false;
    }
    const double frames = std::max(
        static_cast<double>(s.buffersize()) * static_cast<double>(samplerate) * 0.001,
        static_cast<double>(s.blocksize()));
    if (!std::isfinite(frames) || frames <= 0.0){
        return false;
    }
    const double blocks = std::ceil(frames / static_cast<double>(blocksize));
    const double max_blocks = static_cast<double>(std::numeric_limits<int32_t>::max());
    if (!std::isfinite(blocks) || blocks < 1.0 || blocks > max_blocks){
        return false;
    }
    const int64_t nbuffers = static_cast<int64_t>(blocks);
    if (nbuffers > std::numeric_limits<int32_t>::max()
        || nbuffers * nsamples > AOO_MAX_SOURCE_BUFFER_SAMPLES){
        return false;
    }
    nbuffers_out = static_cast<int32_t>(nbuffers);
    nsamples_out = static_cast<int32_t>(nsamples);
    return true;
}

// Computes the per-callback interleaved buffer size with 64-bit overflow checking.
bool source_process_buffer_size(const aoo::sink& s, int32_t nchannels, size_t& size_out){
    if (s.blocksize() <= 0 || nchannels <= 0 || nchannels > max_source_channels(s)){
        return false;
    }
    const int64_t samples = static_cast<int64_t>(s.blocksize()) * static_cast<int64_t>(nchannels);
    if (samples <= 0 || samples > AOO_MAX_SOURCE_BUFFER_SAMPLES
        || samples > std::numeric_limits<int32_t>::max()){
        return false;
    }
    size_out = static_cast<size_t>(samples);
    return true;
}

} // namespace

/*//////////////////// aoo_sink /////////////////////*/

aoo_sink * aoo_sink_new(int32_t id) {
    return new aoo::sink(id);
}

void aoo_sink_free(aoo_sink *sink) {
    // cast to correct type because base class
    // has no virtual destructor!
    delete static_cast<aoo::sink *>(sink);
}

int32_t aoo_sink_setup(aoo_sink *sink, int32_t samplerate,
                       int32_t blocksize, int32_t nchannels) {
    return sink->setup(samplerate, blocksize, nchannels);
}

int32_t aoo::sink::setup(int32_t samplerate,
                         int32_t blocksize, int32_t nchannels){
    if (samplerate > 0 && blocksize > 0 && nchannels > 0)
    {
        nchannels_ = nchannels;
        samplerate_ = samplerate;
        blocksize_ = blocksize;

        buffer_.resize(blocksize_ * nchannels_);

        // reset timer + time DLL filter
        timer_.setup(samplerate_, blocksize_);

        // don't need to lock
        update_sources();

        return 1;
    }
    return 0;
}

int32_t aoo_sink_invite_source(aoo_sink *sink, void *endpoint,
                              int32_t id, aoo_replyfn fn)
{
    return sink->invite_source(endpoint, id, fn);
}

int32_t aoo::sink::invite_source(void *endpoint, int32_t id, aoo_replyfn fn){
    std::unique_lock<std::mutex> alloc_lock(source_alloc_mutex_);
    // try to find existing source (including detached nodes)
    auto src = find_source_any(endpoint, id);
    if (!src){
        // add new source node (or reuse a detached slot at capacity) and invite!
        src = acquire_source_slot_locked(endpoint, fn, id, 0, false, AOO_MSG_INVITE);
        if (!src){
            return 0;
        }
    } else if (src->is_detached()){
        src->reattach(false);
        src->set_protocol_flags(protocol_flags_.load(std::memory_order_acquire));
    }
    src->request_invite();

    return 1;
}

int32_t aoo_sink_uninvite_source(aoo_sink *sink, void *endpoint,
                                int32_t id, aoo_replyfn fn)
{
    return sink->uninvite_source(endpoint, id, fn);
}

int32_t aoo::sink::uninvite_source(void *endpoint, int32_t id, aoo_replyfn fn){
    // try to find existing source
    auto src = find_source(endpoint, id);
    if (src){
        src->request_uninvite();
        return 1;
    } else {
        return 0;
    }
}

int32_t aoo_sink_uninvite_all(aoo_sink *sink){
    return sink->uninvite_all();
}

int32_t aoo::sink::uninvite_all(){
    for (auto& src : sources_){
        if (!src.is_detached()){
            src.request_uninvite();
        }
    }
    return 1;
}

int32_t aoo_sink_detach_source(aoo_sink *sink, void *endpoint, int32_t id){
    return sink->detach_source(endpoint, id);
}

int32_t aoo::sink::detach_source(void *endpoint, int32_t id){
    auto src = find_source(endpoint, id);
    if (src && src->detach()){
        return 1;
    }
    return 0;
}

int32_t aoo_sink_detach_all(aoo_sink *sink){
    return sink->detach_all();
}

int32_t aoo::sink::detach_all(){
    for (auto& src : sources_){
        if (!src.is_detached()){
            src.detach();
        }
    }
    return 1;
}

int32_t aoo::sink::request_source_codec_change(void *endpoint, int32_t id, aoo_format & f)
{
    auto src = find_source(endpoint, id);
    if (src){
        src->request_codec_change(f);
        return 1;
    } else {
        return 0;
    }
}


namespace aoo {

template<typename T>
T& as(void *p){
    return *reinterpret_cast<T *>(p);
}

} // aoo

#define CHECKARG(type) assert(size == sizeof(type))

int32_t aoo_sink_set_option(aoo_sink *sink, int32_t opt, void *p, int32_t size)
{
    return sink->set_option(opt, p, size);
}

int32_t aoo::sink::set_option(int32_t opt, void *ptr, int32_t size)
{
    switch (opt){
    // id
    case aoo_opt_id:
    {
        CHECKARG(int32_t);
        auto newid = as<int32_t>(ptr);
        if (id_.exchange(newid) != newid){
            // LATER think of a way to safely clear source list
            update_sources();
            timer_.reset();
        }
        break;
    }
    // reset
    case aoo_opt_reset:
        update_sources();
        // reset time DLL
        timer_.reset();
        break;
    // buffer size
    case aoo_opt_buffersize:
    case aoo_opt_buffersize_rebuffer:
    {
        CHECKARG(int32_t);
        auto bufsize = std::max<int32_t>(0, as<int32_t>(ptr));
        if (bufsize != buffersize_){
            buffersize_ = bufsize;
            for (auto& src : sources_){
                if (src.is_detached()){
                    continue;
                }
                if (opt == aoo_opt_buffersize_rebuffer){
                    src.update(*this);
                } else {
                    src.update_buffer_size(*this);
                }
            }
        }
        break;
    }
    // dynamic resampling
    case aoo_opt_dynamic_resampling:
        CHECKARG(int32_t);
        dynamic_resampling_ = std::max<int32_t>(0, as<int32_t>(ptr));
        break;
    case aoo_opt_playout_concealment:
        CHECKARG(int32_t);
        playout_concealment_ = as<int32_t>(ptr) != 0;
        break;
    case aoo_opt_drain_playout_reserve:
        CHECKARG(int32_t);
        drain_playout_reserve_ = as<int32_t>(ptr) != 0;
        break;
    // timefilter bandwidth
    case aoo_opt_timefilter_bandwidth:
        CHECKARG(float);
        bandwidth_ = std::max<double>(0, std::min<double>(1, as<float>(ptr)));
        timer_.reset(); // will update time DLL and reset timer
        break;
    // packetsize
    case aoo_opt_packetsize:
    {
        CHECKARG(int32_t);
        const int32_t minpacketsize = 64;
        auto packetsize = as<int32_t>(ptr);
        if (packetsize < minpacketsize){
            LOG_WARNING("packet size too small! setting to " << minpacketsize);
            packetsize_ = minpacketsize;
        } else if (packetsize > AOO_MAXPACKETSIZE){
            LOG_WARNING("packet size too large! setting to " << AOO_MAXPACKETSIZE);
            packetsize_ = AOO_MAXPACKETSIZE;
        } else {
            packetsize_ = packetsize;
        }
        break;
    }
    // resend limit
    case aoo_opt_resend_limit:
        CHECKARG(int32_t);
        resend_limit_ = std::max<int32_t>(0, as<int32_t>(ptr));
        break;
    // resend interval
    case aoo_opt_resend_interval:
        CHECKARG(int32_t);
        resend_interval_ = std::max<int32_t>(0, as<int32_t>(ptr)) * 0.001;
        break;
    // resend maxnumframes
    case aoo_opt_resend_maxnumframes:
        CHECKARG(int32_t);
        resend_maxnumframes_ = std::max<int32_t>(1, as<int32_t>(ptr));
        break;
    // buffer size
    case aoo_opt_protocol_flags:
        CHECKARG(int32_t);
        protocol_flags_ = as<int32_t>(ptr) & 0xff;
        break;
    // max sources
    case aoo_opt_max_sources:
        CHECKARG(int32_t);
        max_sources_.store(std::max<int32_t>(1, as<int32_t>(ptr)), std::memory_order_release);
        break;
    // unknown
    default:
        LOG_WARNING("aoo_sink: unsupported option " << opt);
        return 0;
    }
    return 1;
}

int32_t aoo_sink_get_option(aoo_sink *sink, int32_t opt, void *p, int32_t size)
{
    return sink->get_option(opt, p, size);
}

int32_t aoo::sink::get_option(int32_t opt, void *ptr, int32_t size)
{
    switch (opt){
    case aoo_opt_playout_concealment:
        CHECKARG(int32_t);
        as<int32_t>(ptr) = playout_concealment_;
        break;
    case aoo_opt_drain_playout_reserve:
        CHECKARG(int32_t);
        as<int32_t>(ptr) = drain_playout_reserve_;
        break;
    // id
    case aoo_opt_id:
        as<int32_t>(ptr) = id();
        break;
    // buffer size
    case aoo_opt_buffersize:
        CHECKARG(int32_t);
        as<int32_t>(ptr) = buffersize_;
        break;
    // timefilter bandwidth
    case aoo_opt_timefilter_bandwidth:
        CHECKARG(float);
        as<float>(ptr) = bandwidth_;
        break;
    // resend packetsize
    case aoo_opt_packetsize:
        CHECKARG(int32_t);
        as<int32_t>(ptr) = packetsize_;
        break;
    // resend limit
    case aoo_opt_resend_limit:
        CHECKARG(int32_t);
        as<int32_t>(ptr) = resend_limit_;
        break;
    // resend interval
    case aoo_opt_resend_interval:
        CHECKARG(int32_t);
        as<int32_t>(ptr) = resend_interval_ * 1000;
        break;
    // resend maxnumframes
    case aoo_opt_resend_maxnumframes:
        CHECKARG(int32_t);
        as<int32_t>(ptr) = resend_maxnumframes_;
        break;
    case aoo_opt_protocol_flags:
        CHECKARG(int32_t);
        as<int32_t>(ptr) = protocol_flags_;
        break;
    case aoo_opt_max_sources:
        CHECKARG(int32_t);
        as<int32_t>(ptr) = max_sources_.load(std::memory_order_acquire);
        break;
    case aoo_opt_source_count:
        CHECKARG(int32_t);
        as<int32_t>(ptr) = source_count_.load(std::memory_order_acquire);
        break;
    // unknown
    default:
        LOG_WARNING("aoo_sink: unsupported option " << opt);
        return 0;
    }
    return 1;
}

int32_t aoo_sink_set_sourceoption(aoo_sink *sink, void *endpoint, int32_t id,
                              int32_t opt, void *p, int32_t size)
{
    return sink->set_sourceoption(endpoint, id, opt, p, size);
}

int32_t aoo::sink::set_sourceoption(void *endpoint, int32_t id,
                                   int32_t opt, void *ptr, int32_t size)
{
    auto src = find_source(endpoint, id);
    if (src){
        switch (opt){
        // reset
        case aoo_opt_reset:
            src->update(*this);
            break;
        // unsupported
        default:
            LOG_WARNING("aoo_sink: unsupported source option " << opt);
            return 0;
        }
        return 1;
    } else {
        return 0;
    }
}

int32_t aoo_sink_get_sourceoption(aoo_sink *sink, void *endpoint, int32_t id,
                              int32_t opt, void *p, int32_t size)
{
    return sink->get_sourceoption(endpoint, id, opt, p, size);
}

int32_t aoo::sink::get_sourceoption(void *endpoint, int32_t id,
                              int32_t opt, void *p, int32_t size)
{
    auto src = find_source(endpoint, id);
    if (src){
        switch (opt){
        // format
        case aoo_opt_format:
            CHECKARG(aoo_format_storage);
            return src->get_format(as<aoo_format_storage>(p));
        case aoo_opt_buffer_fill_ratio:
            CHECKARG(float);
            return src->get_buffer_fill_ratio(as<float>(p));
        case aoo_opt_userformat:
            return src->get_userformat(static_cast<char*>(p), size);
        // unsupported
        default:
            LOG_WARNING("aoo_sink: unsupported source option " << opt);
            return 0;
        }
        return 1;
    } else {
        return 0;
    }
}

int32_t aoo_sink_handle_message(aoo_sink *sink, const char *data, int32_t n,
                                void *src, aoo_replyfn fn) {
    return sink->handle_message(data, n, src, fn);
}

int32_t aoo::sink::handle_message(const char *data, int32_t n,
                                  void *endpoint, aoo_replyfn fn) {
    try {
        osc::ReceivedPacket packet(data, n);
        osc::ReceivedMessage msg(packet);

        if (samplerate_ == 0){
            return 0; // not setup yet
        }

        int32_t type, sinkid;
        auto onset = aoo_parse_pattern(data, n, &type, &sinkid);
        if (!onset){
            LOG_WARNING("not an AoO message!");
            return 0;
        }
        
        if (type != AOO_TYPE_SINK){
            LOG_WARNING("not a sink message!");
            return 0;
        }
        if (sinkid == AOO_ID_NONE) {
            // special case, this is a be a compact data message
            // use the salt to see if it matches the current salt for us
            // using salt as unique token instead of dealing with a long OSC message and arguments
            auto it = msg.ArgumentsBegin();
            //auto id = (it++)->AsInt32();
            auto salt = (it++)->AsInt32();
            auto src = find_source_by_salt(endpoint, salt);
            if (src){
                return handle_compact_data_message(endpoint, fn, msg);
            }
            else {
                //LOG_WARNING("compact data doesn't match!");
                return 0;
            }
        }
        if (sinkid != id() && sinkid != AOO_ID_WILDCARD){
            LOG_WARNING("wrong sink ID!");
            return 0;
        }

        auto pattern = msg.AddressPattern() + onset;
        if (!strcmp(pattern, AOO_MSG_FORMAT)){
            return handle_format_message(endpoint, fn, msg);
        } else if (!strcmp(pattern, AOO_MSG_DATA)){
            return handle_data_message(endpoint, fn, msg);
        } else if (!strcmp(pattern, AOO_MSG_PING)){
            return handle_ping_message(endpoint, fn, msg);
        } else {
            LOG_WARNING("unknown message " << pattern);
        }
    } catch (const osc::Exception& e){
        LOG_ERROR("aoo_sink: exception in handle_message: " << e.what());
    } catch (const std::exception& e){
        LOG_ERROR("aoo_sink: std::exception in handle_message: " << e.what());
    }
    return 0;
}

int32_t aoo_sink_send(aoo_sink *sink){
    return sink->send();
}

int32_t aoo::sink::send(){
    bool didsomething = false;
    for (auto& s: sources_){
        if (s.send(*this)){
            didsomething = true;
        }
    }
    return didsomething;
}

int32_t aoo::sink::needs_send(){
    for (auto& s : sources_){
        if (s.needs_send()){
            return 1;
        }
    }
    return 0;
}

int32_t aoo_sink_process(aoo_sink *sink, aoo_sample **data,
                         int32_t nsamples, uint64_t t) {
    return sink->process(data, nsamples, t);
}

#define AOO_MAXNUMEVENTS 256

int32_t aoo::sink::process(aoo_sample **data, int32_t nsampframes, uint64_t t){
    if (nsampframes <= 0 || blocksize_ <= 0){
        return 0;
    }

    bool didsomething = false;

    // update time DLL filter
    // TODO deal with when we are called with less than the blocksize for this
    double error;
    auto state = timer_.update(t, error);
    
   
    if (state == timer::state::reset){
        LOG_DEBUG("setup time DLL filter for sink");
        dll_.setup(samplerate_, blocksize_, bandwidth_, 0);
    } else if (state == timer::state::error){
        // recover sources
        for (auto& s : sources_){
            if (!s.is_detached()){
                s.request_recover();
            }
        }
        timer_.reset();
    } else {
        auto elapsed = timer_.get_elapsed();
        dll_.update(elapsed);
    #if AOO_DEBUG_DLL
        DO_LOG("time elapsed: " << elapsed << ", period: " << dll_.period()
               << ", samplerate: " << dll_.samplerate());
    #endif
    }

    // if the DLL samplerate is any more than +/- 10% of our nominal, we'll ignore it
    // some shenanigans are going on
    bool ignoredll = !dynamic_resampling_.load();
    if (!ignoredll && fabs(dll_.samplerate() - ((double)samplerate_)) > 0.1*samplerate_) {
        ignoredll = true;
    }
    ignore_dll_ = ignoredll;
    
    // the mutex is uncontended most of the time, but LATER we might replace
    // this with a lockless and/or waitfree solution
    // Keep one clock update per host callback, but reuse the configured scratch
    // block when the host temporarily supplies more samples than expected.
    for (int32_t offset = 0; offset < nsampframes;){
        const auto frames = std::min(blocksize_, nsampframes - offset);
        std::fill(buffer_.begin(), buffer_.end(), 0);
        bool chunk_has_audio = false;
        for (auto& src : sources_){
            if (src.process(*this, buffer_.data(), blocksize_, frames)){
                chunk_has_audio = true;
            }
        }

        if (chunk_has_audio || didsomething){
            for (int32_t i = 0; i < nchannels_; ++i){
                if (!didsomething && offset > 0){
                    std::fill_n(data[i], offset, 0);
                }
                auto buf = &buffer_[i * blocksize_];
            #if AOO_CLIP_OUTPUT
                for (int32_t j = 0; j < frames; ++j){
                    buf[j] = std::clamp<aoo_sample>(buf[j], -1, 1);
                }
            #endif
                std::copy_n(buf, frames, data[i] + offset);
            }
            didsomething = true;
        }
        offset += frames;
    }
    return didsomething;
}
int32_t aoo_sink_events_available(aoo_sink *sink){
    return sink->events_available();
}

int32_t aoo::sink::events_available(){
    for (auto& src : sources_){
        if (src.has_events()){
            return true;
        }
    }
    return false;
}

int32_t aoo_sink_handle_events(aoo_sink *sink,
                              aoo_eventhandler fn, void *user){
    return sink->handle_events(fn, user);
}

#define EVENT_THROTTLE 1000

int32_t aoo::sink::handle_events(aoo_eventhandler fn, void *user){
    if (!fn){
        return 0;
    }
    int total = 0;
    // handle_events() and the source list itself are both lock-free!
    // NOTE: the source descs are never freed, so they are always valid
    for (auto& src : sources_){
        total += src.handle_events(fn, user);
        if (total > EVENT_THROTTLE){
            break;
        }
    }
    return total;
}

namespace aoo {

namespace {

constexpr int32_t kMaxBlockSize = AOO_MAXPACKETSIZE * block::MAX_FRAMES;

bool is_valid_data_packet(const data_packet& d) {
    if (d.totalsize <= 0 || d.totalsize > kMaxBlockSize) {
        return false;
    }
    if (d.nframes <= 0 || d.nframes > block::MAX_FRAMES) {
        return false;
    }
    if (d.framenum < 0 || d.framenum >= d.nframes) {
        return false;
    }
    if (!d.data || d.size <= 0 || d.size > d.totalsize) {
        return false;
    }
    if (d.nframes == 1) {
        return d.size == d.totalsize;
    }
    const uint64_t total = static_cast<uint64_t>(d.totalsize);
    const uint64_t frame = static_cast<uint64_t>(d.size);
    if (d.framenum == d.nframes - 1) {
        return total - frame >= static_cast<uint64_t>(d.nframes - 1);
    }
    return static_cast<uint64_t>(d.nframes - 1) * frame < total;
}

} // namespace

aoo::source_desc * sink::find_source(void *endpoint, int32_t id){
    for (auto& src : sources_){
        if (!src.is_detached() && (src.endpoint() == endpoint) && (src.id() == id)){
            return &src;
        }
    }
    return nullptr;
}

aoo::source_desc * sink::find_source_any(void *endpoint, int32_t id){
    for (auto& src : sources_){
        if ((src.endpoint() == endpoint) && (src.id() == id)){
            return &src;
        }
    }
    return nullptr;
}

aoo::source_desc * sink::find_source_by_salt(void *endpoint, int32_t salt){
    if (salt == 0){
        return nullptr;
    }
    for (auto& src : sources_){
        if (!src.is_detached() && (src.endpoint() == endpoint) && (src.get_current_salt() == salt)){
            return &src;
        }
    }
    return nullptr;
}

aoo::source_desc * sink::acquire_source_slot_locked(void *endpoint, aoo_replyfn fn, int32_t id,
                                                    int32_t salt, bool push_add_event, const char *reason){
    const int32_t limit = max_sources_.load(std::memory_order_acquire);
    const int32_t flags = protocol_flags_.load(std::memory_order_acquire);
    if (source_count_.load(std::memory_order_relaxed) < limit){
        sources_.emplace_front(endpoint, fn, id, salt);
        source_count_.fetch_add(1, std::memory_order_release);
        auto *src = &sources_.front();
        src->set_protocol_flags(flags);
        return src;
    }
    for (auto& src : sources_){
        if (src.is_detached() && src.try_rebind(endpoint, fn, id, salt, push_add_event, flags)){
            return &src;
        }
    }
    const uint64_t dropped = dropped_source_count_.fetch_add(1, std::memory_order_relaxed) + 1;
    if (dropped == 1 || (dropped % 1024) == 0){
        LOG_WARNING("aoo_sink: source limit (" << limit << ") reached on " << reason
                    << "; dropped " << dropped << " source(s)");
    }
    return nullptr;
}

void sink::update_sources(){
    for (auto& src : sources_){
        if (!src.is_detached()){
            src.update(*this);
        }
    }
}

int32_t sink::handle_format_message(void *endpoint, aoo_replyfn fn,
                                    const osc::ReceivedMessage& msg)
{
    auto it = msg.ArgumentsBegin();

    int32_t id = (it++)->AsInt32();
    int32_t version = (it++)->AsInt32();

    // LATER handle this in the source_desc (e.g. ignoring further messages)
    if (!check_version(version)){
        LOG_ERROR("aoo_sink: source version not supported");
        return 0;
    }

    int32_t salt = (it++)->AsInt32();
    // get format from arguments
    aoo_format f;
    f.nchannels = (it++)->AsInt32();
    f.samplerate = (it++)->AsInt32();
    f.blocksize = (it++)->AsInt32();
    f.codec = (it++)->AsString();
    const void *settings;
    osc::osc_bundle_element_size_t size;
    (it++)->AsBlob(settings, size);

    const void *userfmt = nullptr;
    osc::osc_bundle_element_size_t ufsize = 0;

    if (msg.ArgumentCount() > 8) {
        (it++)->AsBlob(userfmt, ufsize);
    }

    if (id < 0){
        LOG_WARNING("bad ID for " << AOO_MSG_FORMAT << " message");
        return 0;
    }
    // try to find existing source (including detached nodes)
    source_desc *src = nullptr;
    {
        std::unique_lock<std::mutex> alloc_lock(source_alloc_mutex_);
        src = find_source_any(endpoint, id);
        if (!src){
            src = acquire_source_slot_locked(endpoint, fn, id, salt, true, AOO_MSG_FORMAT);
            if (!src){
                return 0;
            }
        }
    }

    return src->handle_format(*this, salt, f, (const char *)settings, size, version, (const char *) userfmt, ufsize);
}

int32_t sink::handle_data_message(void *endpoint, aoo_replyfn fn,
                                  const osc::ReceivedMessage& msg)
{
    auto it = msg.ArgumentsBegin();

    auto id = (it++)->AsInt32();
    auto salt = (it++)->AsInt32();
    aoo::data_packet d;
    d.sequence = (it++)->AsInt32();
    d.samplerate = (it++)->AsDouble();
    d.channel = (it++)->AsInt32();
    d.totalsize = (it++)->AsInt32();
    d.nframes = (it++)->AsInt32();
    d.framenum = (it++)->AsInt32();
    const void *blobdata;
    osc::osc_bundle_element_size_t blobsize;
    (it++)->AsBlob(blobdata, blobsize);
    d.data = (const char *)blobdata;
    d.size = blobsize;

    if (id < 0){
        LOG_WARNING("bad ID for " << AOO_MSG_DATA << " message");
        return 0;
    }
    if (d.channel >= 0 && d.channel >= nchannels_){
        LOG_WARNING("bad channel onset " << d.channel << " for " << AOO_MSG_DATA << " message");
        return 0;
    }
    // fast path: active existing source (no allocation lock)
    if (auto *src = find_source(endpoint, id)){
        return src->handle_data(*this, salt, d);
    }

    source_desc *active_src = nullptr;
    {
        std::unique_lock<std::mutex> alloc_lock(source_alloc_mutex_);
        // try to find existing source (including detached nodes)
        auto *src = find_source_any(endpoint, id);
        if (src){
            if (src->is_detached()){
                return 0;
            }
            active_src = src;
        } else {
            // discard data message, add source (if under limit or detached slot available) and request format!
            src = acquire_source_slot_locked(endpoint, fn, id, salt, true, AOO_MSG_DATA);
            if (src){
                src->request_format();
            }
            return 0;
        }
    }
    return active_src->handle_data(*this, salt, d);
}

int32_t sink::handle_compact_data_message(void *endpoint, aoo_replyfn fn,
                                          const osc::ReceivedMessage& msg)
{
    // /d <i:salt> <i:seq> <b:data>
    // /d <i:salt> <i:seq> <f:srate> <b:data>
    auto it = msg.ArgumentsBegin();

    aoo::data_packet d;

    auto salt = (it++)->AsInt32();
    d.sequence = (it++)->AsInt32();
    if (msg.ArgumentCount() == 4) {
        d.samplerate = (it++)->AsDouble();
    }
    else {
        d.samplerate = 0; // marker to use last
    }
    const void *blobdata;
    osc::osc_bundle_element_size_t blobsize;
    (it++)->AsBlob(blobdata, blobsize);
    // reconstruct the rest from prior format
    d.channel = 0 ;
    d.nframes = 1;
    d.framenum = 0;
    d.data = (const char *)blobdata;
    d.size = blobsize;
    d.totalsize = d.size;

    // try to find existing source by salt
    auto src = find_source_by_salt(endpoint, salt);
    if (src){
        return src->handle_data(*this, salt, d);
    } else {
        // discard data message
        return 0;
    }
}

int32_t sink::handle_ping_message(void *endpoint, aoo_replyfn fn,
                                  const osc::ReceivedMessage& msg)
{
    auto it = msg.ArgumentsBegin();

    auto id = (it++)->AsInt32();
    time_tag tt = (it++)->AsTimeTag();

    if (id < 0){
        LOG_WARNING("bad ID for " << AOO_MSG_PING << " message");
        return 0;
    }
    // try to find existing source
    auto src = find_source(endpoint, id);
    if (src){
        return src->handle_ping(*this, tt);
    } else {
        LOG_WARNING("couldn't find source " << id << " for " << AOO_MSG_PING << " message");
        return 0;
    }
}

/*////////////////////////// source_desc /////////////////////////////*/

source_desc::source_desc(void *endpoint, aoo_replyfn fn, int32_t id, int32_t salt)
    : endpoint_(endpoint), fn_(fn), id_(id), salt_(salt)
{
    eventqueue_.resize(AOO_EVENTQUEUESIZE, 1);
    // push "add" event
    event e;
    e.ping.type = AOO_SOURCE_ADD_EVENT;
    e.ping.endpoint = endpoint;
    e.ping.id = id;
    eventqueue_.write(e); // no need to lock
    LOG_DEBUG("add new source with id " << id);
    resendqueue_.resize(256, 1);
}

bool source_desc::detach(){
    unique_lock lock(mutex_);
    if (detached_.load(std::memory_order_relaxed)){
        return false;
    }
    const int32_t old_salt = salt_.exchange(0, std::memory_order_acq_rel);
    if (old_salt != 0){
        detached_salt_ = old_salt;
    }
    detached_.store(true, std::memory_order_release);

    decoder_.reset();
#if USE_CODEC_OPUS
    {
        scoped_lock<spinlock> dl(decoder_lock_);
        playout_decoder_.reset();
        plc_active_ = false;
    }
    playout_resampler_.clear();
    plc_block_.clear();
    plc_output_.clear();
#endif
    userformat_.clear();
    blockqueue_.clear();
    ack_list_.clear();
    audioqueue_.reset();
    infoqueue_.reset();
    target_buffer_blocks_ = 0;
    arrival_jitter_ = {};
    reserve_drain_ = {};
    jitter_us_.store(-1, std::memory_order_relaxed);
    last_contiguous_sequence_.store(-1, std::memory_order_relaxed);
    newest_ = 0;
    next_ = -1;
    nextneedsfadein_ = -1;
    channel_ = 0;
    samplerate_ = 0;
    splice_.clear();
    resampler_.clear();
    playout_.reset();
    {
        scoped_lock<spinlock> l(resendqueuelock_);
        data_request req;
        while (resendqueue_.read_available() > 0){
            resendqueue_.read(req);
        }
    }
    {
        scoped_lock<spinlock> l(eventqueuelock_);
        eventqueue_.reset();
    }
    streamstate_.reset_for_detach();
    return true;
}

void source_desc::reattach(bool push_add_event){
    unique_lock lock(mutex_);
    reattach_locked(push_add_event);
}

void source_desc::reattach_locked(bool push_add_event){
    detached_salt_ = 0;
    detached_.store(false, std::memory_order_release);
    if (push_add_event){
        event e;
        e.type = AOO_SOURCE_ADD_EVENT;
        e.source.endpoint = endpoint();
        e.source.id = id();
        push_event(e);
    }
}

bool source_desc::try_rebind(void *endpoint, aoo_replyfn fn, int32_t id, int32_t salt,
                             bool push_add_event, int32_t protocol_flags){
    unique_lock lock(mutex_);
    if (!detached_.load(std::memory_order_relaxed)){
        return false;
    }
    if (streamstate_.has_pending_send(true)){
        return false;
    }
    endpoint_.store(endpoint, std::memory_order_relaxed);
    fn_.store(fn, std::memory_order_relaxed);
    id_.store(id, std::memory_order_relaxed);
    salt_.store(salt, std::memory_order_relaxed);
    protocol_flags_.store(protocol_flags, std::memory_order_relaxed);
    detached_salt_ = 0;
    streamstate_.reset();
    {
        scoped_lock<spinlock> el(eventqueuelock_);
        eventqueue_.reset();
        detached_.store(false, std::memory_order_release);
        if (push_add_event && eventqueue_.write_available()){
            event e;
            e.type = AOO_SOURCE_ADD_EVENT;
            e.source.endpoint = endpoint;
            e.source.id = id;
            eventqueue_.write(e);
        }
    }
    LOG_DEBUG("reused detached source slot for id " << id);
    return true;
}

int32_t source_desc::get_format(aoo_format_storage &format){
    // synchronize with handle_format() and update()!
    shared_lock lock(mutex_);
    if (!is_detached() && decoder_){
        return decoder_->get_format(format);
    } else {
        return 0;
    }
}

void source_desc::request_codec_change(aoo_format & f)
{    
    auto c = aoo::find_codec(f.codec);
    if (c){
        char buf[256];
        int32_t optsize = c->serialize_format(f, buf, sizeof(buf));
        streamstate_.request_codec_change(f, buf, optsize);     
    } else {
        LOG_ERROR("codec '" << f.codec << "' not supported!");
        return;
    }
}

int32_t source_desc::get_buffer_fill_ratio(float &ratio){
    shared_lock lock(mutex_);
    if (is_detached()){
        ratio = 0.0f;
        return 0;
    }
    ratio = target_buffer_blocks_ > 0
        ? audioqueue_.read_available() / static_cast<float>(target_buffer_blocks_) : 0.0f;
    return 1;
}

int32_t source_desc::get_userformat(char *buf, int32_t size){
    shared_lock lock(mutex_);
    if (is_detached() || userformat_.empty()) return 0;

    if (size < userformat_.size()) {
        // return how much space is needed in buffer (negative)
        return -(int32_t)userformat_.size();
    }
    std::copy(userformat_.begin(), userformat_.end(), buf);
    return (int32_t)userformat_.size();
}


void source_desc::update(const sink &s){
    // take writer lock!
    unique_lock lock(mutex_);
    if (is_detached()){
        return;
    }
    do_update(s);
}

void source_desc::update_buffer_size(const sink& s){
    unique_lock lock(mutex_);
    if (is_detached()){
        return;
    }
    if (target_buffer_blocks_ > 0 && decoder_ && decoder_->nchannels() > 0 && decoder_->blocksize() > 0 && decoder_->samplerate() > 0){
        int32_t nbuffers = 0;
        int32_t nsamples = 0;
        if (decoder_->blocksize() > AOO_MAX_BLOCKSIZE
            || !source_buffer_layout(s, decoder_->samplerate(), decoder_->blocksize(), decoder_->nchannels(),
                                     nbuffers, nsamples)){
            LOG_WARNING("aoo source " << id() << ": ignoring invalid playout buffer layout");
            return;
        }
        target_buffer_blocks_ = nbuffers;
        audioqueue_.resize_preserving(nbuffers * nsamples);
        infoqueue_.resize_preserving(target_buffer_blocks_);
        const auto packet_capacity = target_buffer_blocks_ + 8;
        const auto queued = blockqueue_.size();
        const auto keep = packet_capacity < blockqueue_.capacity()
            ? sonoroom_playout::packets_retained_on_shrink(queued, packet_capacity) : queued;
        if (queued > keep){
            next_ = blockqueue_[queued - keep - 1].sequence + 1;
            ack_list_.remove_before(next_);
        }
        blockqueue_.resize_preserving(packet_capacity, keep);
        last_contiguous_sequence_ = -1;
    }
}

void source_desc::do_update(const sink &s, bool format_change){
    // resize audio ring buffer
    if (decoder_ && decoder_->nchannels() > 0 && decoder_->blocksize() > 0 && decoder_->samplerate() > 0){
        int32_t nbuffers = 0;
        int32_t nsamples = 0;
        size_t process_samples = 0;
        if (decoder_->blocksize() > AOO_MAX_BLOCKSIZE
            || !source_buffer_layout(s, decoder_->samplerate(), decoder_->blocksize(), decoder_->nchannels(),
                                     nbuffers, nsamples)
            || !source_process_buffer_size(s, decoder_->nchannels(), process_samples)){
            LOG_ERROR("aoo source " << id() << ": refusing invalid buffer layout (channels="
                      << decoder_->nchannels() << ", blocksize=" << decoder_->blocksize()
                      << ", samplerate=" << decoder_->samplerate() << ")");
            return;
        }
        target_buffer_blocks_ = nbuffers;
        const bool bridge_format_change = playout_.setup(
            s.playout_concealment() ? s.blocksize() : 0, decoder_->nchannels(), s.samplerate(),
            format_change && s.playout_concealment() && streamstate_.get_state() == AOO_SOURCE_STATE_PLAY);
        // resize audio buffer and prefill with zeros only when not bridging.
        arrival_jitter_ = {};
        reserve_drain_ = {};
        jitter_us_ = -1;
        last_contiguous_sequence_ = -1;
        splice_.resize(s.playout_concealment() ? nsamples : 0);
        process_buf_.resize(process_samples);
        audioqueue_.resize(nbuffers * nsamples, nsamples);
        infoqueue_.resize(nbuffers, 1);
        int count = 0;
        while (!bridge_format_change && audioqueue_.write_available() && infoqueue_.write_available()){
            audioqueue_.write_commit();
            // push nominal samplerate + default channel (0)
            block_info i;
            i.sr = decoder_->samplerate();
            i.channel = 0;
            infoqueue_.write(i);
            count++;
        };
        LOG_VERBOSE("reset source queues to " << nbuffers << " buffers");
    #if 0
        // don't touch the event queue once constructed
        eventqueue_.reset();
    #endif
        // setup resampler
        resampler_.setup(decoder_->blocksize(), s.blocksize(),
                            decoder_->samplerate(), s.samplerate(), decoder_->nchannels());
#if USE_CODEC_OPUS
        playout_decoder_.reset();
        plc_active_ = false;
        if (s.playout_concealment() && !strcmp(decoder_->name(), AOO_CODEC_OPUS)){
            aoo_format_storage format;
            if (decoder_->get_format(format)){
                auto fallback = aoo::find_codec(AOO_CODEC_OPUS)->create_decoder();
                if (fallback && fallback->set_format(format.header)){
                    playout_decoder_ = std::move(fallback);
                    playout_resampler_.setup(decoder_->blocksize(), s.blocksize(),
                                            decoder_->samplerate(), s.samplerate(), decoder_->nchannels());
                    plc_block_.resize(nsamples);
                    plc_output_.resize(process_samples);
                }
            }
        }
#endif
        // resize block queue
        blockqueue_.resize(nbuffers + 8); // (32) extra capacity for network jitter (allows lower buffersizes) (should be option?)
        newest_ = 0;
        next_ = -1;
        nextneedsfadein_ = 0;
        channel_ = 0;
        samplerate_ = decoder_->samplerate();
        streamstate_.reset();
        ack_list_.set_limit(s.resend_limit());
        ack_list_.clear();

        if (bridge_format_change){
            streamstate_.update_state(AOO_SOURCE_STATE_PLAY);
        } else {
            // start in a need recovery state so the buffer is re-filled when we get the first data
            streamstate_.request_recover();
        }

        LOG_DEBUG("update source " << id() << ": sr = " << decoder_->samplerate()
                    << ", blocksize = " << decoder_->blocksize() << ", nchannels = "
                    << decoder_->nchannels() << ", bufsize = " << nbuffers * nsamples);
    }
}

// /aoo/sink/<id>/format <src> <salt> <numchannels> <samplerate> <blocksize> <codec> <settings...>

int32_t source_desc::handle_format(const sink& s, int32_t salt, const aoo_format& f,
                                   const char *settings, int32_t size, int32_t version,
                                   const char *userformat, int32_t ufsize){
    // take writer lock!
    unique_lock lock(mutex_);

    const bool was_detached = detached_.load(std::memory_order_relaxed);
    if (was_detached){
        if (salt == 0 || salt == detached_salt_){
            return 0;
        }
    }

    if (!f.codec){
        LOG_ERROR("missing codec name in format message!");
        return 0;
    }

    // Defensive remote format bounds checked before touching any decoder state.
    const int32_t max_channels = max_source_channels(s);
    if (f.nchannels <= 0 || f.nchannels > max_channels){
        LOG_WARNING("aoo: refusing source channel count " << f.nchannels
                    << " (max " << max_channels << ")");
        return 0;
    }
    if (f.samplerate <= 0){
        LOG_WARNING("aoo: refusing source samplerate " << f.samplerate);
        return 0;
    }
    if (f.blocksize <= 0 || f.blocksize > AOO_MAX_BLOCKSIZE){
        LOG_WARNING("aoo: refusing source blocksize " << f.blocksize);
        return 0;
    }

    const bool same_codec = decoder_ && !strcmp(decoder_->name(), f.codec);
    const auto previous_layout = same_codec
        ? sonoroom_playout::source_layout{decoder_->nchannels(), decoder_->samplerate(), decoder_->blocksize()}
        : sonoroom_playout::source_layout{};

    // create/change decoder if needed, keeping any existing decoder intact until read_format succeeds
    std::unique_ptr<decoder> new_decoder;
    decoder *target_decoder = decoder_.get();
    if (!same_codec){
        auto c = aoo::find_codec(f.codec);
        if (c){
            new_decoder = c->create_decoder();
        } else {
            LOG_ERROR("codec '" << f.codec << "' not supported!");
            return 0;
        }
        if (!new_decoder){
            LOG_ERROR("couldn't create decoder!");
            return 0;
        }
        target_decoder = new_decoder.get();
    }

    // read format before mutating source state
    const auto format_result = target_decoder->read_format(f, settings, size);
    if (format_result < 0){
        LOG_ERROR("couldn't read format for codec '" << f.codec << "'!");
        return 0;
    }

    // Validate the decoder-reported format and derived buffer sizes before mutating state.
    int32_t layout_blocks = 0;
    int32_t layout_samples = 0;
    size_t process_samples = 0;
    if (target_decoder->blocksize() > AOO_MAX_BLOCKSIZE
        || !source_buffer_layout(s, target_decoder->samplerate(), target_decoder->blocksize(),
                                target_decoder->nchannels(), layout_blocks, layout_samples)
        || !source_process_buffer_size(s, target_decoder->nchannels(), process_samples)){
        LOG_WARNING("aoo: refusing invalid source buffer layout for codec '" << f.codec << "'");
        return 0;
    }
    (void)layout_blocks;
    (void)layout_samples;
    (void)process_samples;

    if (was_detached){
        reattach_locked(true);
    }

    if (new_decoder){
        decoder_ = std::move(new_decoder);
    }

    salt_.store(salt, std::memory_order_release);

    // see what protocol flags are in the LSB of the version
    protocol_flags_.store(0xFF & version, std::memory_order_release);

    // user format
    if (userformat) {
        userformat_.assign(userformat, userformat+ufsize);
    }

    const sonoroom_playout::source_layout new_layout{
        decoder_->nchannels(), decoder_->samplerate(), decoder_->blocksize()};
    do_update(s, same_codec && previous_layout.matches(new_layout));

    // push event
    event e;
    e.type = AOO_SOURCE_FORMAT_EVENT;
    e.source.endpoint = endpoint();
    e.source.id = id();
    push_event(e);

    return 1;
}

// /aoo/sink/<id>/data <src> <salt> <seq> <sr> <channel_onset> <totalsize> <numpackets> <packetnum> <data>

int32_t source_desc::handle_data(const sink& s, int32_t salt, const aoo::data_packet& d){
    if (is_detached()){
        return 0;
    }
    // synchronize with update()!
    shared_lock lock(mutex_);

    if (is_detached()){
        return 0;
    }

    // the source format might have changed and we haven't noticed,
    // e.g. because of dropped UDP packets.
    if (salt != salt_.load(std::memory_order_acquire)){
        streamstate_.request_format();
        return 0;
    }

#if 1
    if (!decoder_){
        LOG_DEBUG("ignore data message");
        return 0;
    }
#else
    assert(decoder_ != nullptr);
#endif
    LOG_DEBUG("got block: seq = " << d.sequence << ", sr = " << d.samplerate
              << ", chn = " << d.channel << ", totalsize = " << d.totalsize
              << ", nframes = " << d.nframes << ", frame = " << d.framenum << ", size " << d.size);

    if (d.totalsize != 0 && !is_valid_data_packet(d)){
        LOG_WARNING("aoo_sink: invalid data packet (seq=" << d.sequence
                    << ", totalsize=" << d.totalsize << ", nframes=" << d.nframes
                    << ", framenum=" << d.framenum << ", size=" << d.size << ")");
        return 0;
    }

    if (next_ < 0){
        next_ = d.sequence;
        nextneedsfadein_ = next_;
    }

    const bool measure_arrival = s.drain_playout_reserve();

    // check data packet
    if (!check_packet(d)){
        if (!d.totalsize){
            last_contiguous_sequence_.store(-1, std::memory_order_relaxed);
        }
        return 0;
    }

    // add data packet
    const auto block = add_packet(s, d);
    if (!block){
        return 0;
    }
    if (measure_arrival){
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        arrival_jitter_.observe(std::chrono::duration_cast<std::chrono::microseconds>(now).count(),
                                d.sequence, decoder_->blocksize(), decoder_->samplerate(), block->complete());
        jitter_us_.store(arrival_jitter_.p99_us(), std::memory_order_relaxed);
    }

    // process blocks and send audio
    process_blocks(s);

#if 1
    check_outdated_blocks(s);
#endif

    if (measure_arrival){
        auto sequence = next_;
        for (const auto &block : blockqueue_){
            if (block.sequence != sequence || !block.complete()){
                break;
            }
            ++sequence;
        }
        last_contiguous_sequence_.store(sequence - 1, std::memory_order_relaxed);
    }

    // check and resend missing blocks
    check_missing_blocks(s);

#if AOO_DEBUG_BLOCK_BUFFER
    DO_LOG("block buffer: size = " << blockqueue_.size() << " / " << blockqueue_.capacity());
#endif

    return 1;
}

// /aoo/sink/<id>/ping <src> <time>

int32_t source_desc::handle_ping(const sink &s, time_tag tt){
    if (is_detached()){
        return 0;
    }
    shared_lock lock(mutex_);
    if (is_detached()){
        return 0;
    }
#if 1
    if (streamstate_.get_state() != AOO_SOURCE_STATE_PLAY){
        return 0;
    }
#endif

#if 0
    time_tag tt2 = s.absolute_time(); // use last stream time
#else
    time_tag tt2 = aoo_osctime_get(); // use real system time
#endif

    streamstate_.set_ping(tt, tt2);

    // push "ping" event
    event e;
    e.type = AOO_PING_EVENT;
    e.ping.endpoint = endpoint();
    e.ping.id = id();
    e.ping.tt1 = tt.to_uint64();
    e.ping.tt2 = tt2.to_uint64();
    e.ping.tt3 = 0;
    push_event(e);

    return 1;
}

bool source_desc::send(const sink& s){
    if (is_detached()){
        void *ep = nullptr;
        aoo_replyfn fn = nullptr;
        int32_t src_id = -1;
        bool pending_uninvite = false;
        {
            shared_lock lock(mutex_);
            if (is_detached()){
                pending_uninvite = streamstate_.take_uninvite();
                if (pending_uninvite){
                    ep = endpoint_.load(std::memory_order_relaxed);
                    fn = fn_.load(std::memory_order_relaxed);
                    src_id = id_.load(std::memory_order_relaxed);
                }
            }
        }
        return pending_uninvite ? send_uninvite(s, ep, fn, src_id) : false;
    }

    bool didsomething = false;

    if (send_format_request(s)){
        didsomething = true;
    }
    if (send_codec_change_request(s)){
        didsomething = true;
    }
    if (send_data_request(s)){
        didsomething = true;
    }
    if (send_notifications(s)){
        didsomething = true;
    }
    return didsomething;
}

bool source_desc::process(const sink& s, aoo_sample *buffer, int32_t stride, int32_t numsampleframes){
    if (is_detached()){
        return false;
    }
    // synchronize with handle_format() and update()!
    // the mutex should be uncontended most of the time.
    // NOTE: We could use try_lock() and skip the block if we couldn't aquire the lock.
    shared_lock lock(mutex_);

    if (is_detached() || !decoder_){
        return false;
    }

    // record stream state
    int32_t lost = streamstate_.get_lost();
    int32_t reordered = streamstate_.get_reordered();
    int32_t resent = streamstate_.get_resent();
    int32_t gap = streamstate_.get_gap();

    event e;
    e.source.endpoint = endpoint();
    e.source.id = id();
    if (lost > 0){
        // push packet loss event
        e.type = AOO_BLOCK_LOST_EVENT;
        e.block_loss.count = lost;
        push_event(e);
    }
    if (reordered > 0){
        // push packet reorder event
        e.type = AOO_BLOCK_REORDERED_EVENT;
        e.block_reorder.count = reordered;
        push_event(e);
    }
    if (resent > 0){
        // push packet resend event
        e.type = AOO_BLOCK_RESENT_EVENT;
        e.block_resend.count = resent;
        push_event(e);
    }
    if (gap > 0){
        // push packet gap event
        e.type = AOO_BLOCK_GAP_EVENT;
        e.block_gap.count = gap;
        push_event(e);
    }

    // don't process anything until the first few blocks are recv'd into the blockqueue
    // after a reset to keep the jitter buffer as full as possible at the start
    //if (streamstate_.get_blocks_recvd() <  std::min(infoqueue_.capacity()/2, 10)) {
    //    LOG_VERBOSE("waiting for some blocks: " << streamstate_.get_blocks_recvd());
    //    return false;
    //}
    
    int32_t nsamples = audioqueue_.blocksize();

    // read samples from resampler
    const auto nchannels = decoder_->nchannels();
    // we need to respect the sample frame size passed in this method
    // because it may be less than the sink blocksize
    const int64_t readsamples64 = static_cast<int64_t>(numsampleframes) * static_cast<int64_t>(nchannels);
    if (nchannels <= 0 || readsamples64 <= 0
        || readsamples64 > std::numeric_limits<int32_t>::max()
        || static_cast<size_t>(readsamples64) > process_buf_.size()){
        LOG_WARNING("aoo source " << id() << ": invalid process buffer size");
        return false;
    }
    const auto readsamples = static_cast<int32_t>(readsamples64);
    const auto packet_frames = decoder_->blocksize();
    const auto packet_rate = decoder_->samplerate();
    const auto callback_rate = s.samplerate();
    const auto pcm_frames = resampler_.read_available() / nchannels;
    const auto decoded = std::min(audioqueue_.read_available(), infoqueue_.read_available());
    bool cut_ready = false;
    int32_t contiguous = 0;
    if (s.drain_playout_reserve() && s.playout_concealment() && !playout_.recovering()
        && decoded > 0 && packet_frames >= 2 && !splice_.empty()
        && streamstate_.get_state() == AOO_SOURCE_STATE_PLAY){
        const auto first = infoqueue_.peek(0);
        while (first->sequence >= 0 && contiguous < decoded){
            auto info = infoqueue_.peek(contiguous);
            if (info->sequence != int64_t(first->sequence) + contiguous || info->channel != first->channel){
                break;
            }
            ++contiguous;
        }
        if (contiguous > 0){
            const auto encoded_end = last_contiguous_sequence_.load(std::memory_order_relaxed);
            const auto reserve = std::max<int64_t>(contiguous, int64_t(encoded_end) - first->sequence + 1);
            const auto sustained = reserve_drain_.advance(static_cast<int32_t>(reserve), pcm_frames,
                                                           packet_frames, packet_rate, numsampleframes,
                                                           callback_rate, jitter_us_.load(std::memory_order_relaxed));
            cut_ready = sustained && contiguous >= 2;
        } else {
            reserve_drain_ = {};
        }
    } else {
        reserve_drain_ = {};
    }

#if 0
    auto capacity = audioqueue_.capacity() / audioqueue_.blocksize();
    DO_LOG("audioqueue: " << audioqueue_.read_available() << " / " << capacity);
#endif

    while (audioqueue_.read_available() && infoqueue_.read_available()
           && readsamples > resampler_.read_available() && resampler_.write_available() >= nsamples){

        auto pcm = audioqueue_.read_data();
        if (cut_ready && sonoroom_playout::splice_covers_callback(contiguous,
                resampler_.input_available() / nchannels, packet_frames, packet_rate,
                numsampleframes, callback_rate)){
            const auto overlap = std::clamp(packet_rate / 1000, 2, packet_frames);
            sonoroom_playout::splice_packet(pcm, audioqueue_.peek(1), splice_.data(), packet_frames,
                                           overlap, nchannels);
            block_info skipped;
            infoqueue_.read(skipped);
            audioqueue_.read_commit();
            pcm = splice_.data();
            reserve_drain_.cut(callback_rate);
            cut_ready = false;
        } else if (cut_ready){
            cut_ready = --contiguous >= 2;
        }

        // get block info and set current channel + samplerate
        block_info info;
        infoqueue_.read(info);
        channel_ = info.channel;
        samplerate_ = info.sr;

        // write audio into resampler
        resampler_.write(pcm, nsamples);

        audioqueue_.read_commit();


    }
    // update resampler (SonoRoom: clamp dynamic resampling rates within +/-1% of nominal to prevent runaway pitch/glitches)
    const double nomSrcSr = decoder_->samplerate() > 0 ? static_cast<double>(decoder_->samplerate()) : 48000.0;
    const double nomSinkSr = s.samplerate() > 0 ? static_cast<double>(s.samplerate()) : 48000.0;
    const double curSrcSr = samplerate_.load(std::memory_order_relaxed);
    const double clampedSrcSr = std::isfinite(curSrcSr) && curSrcSr > 0.0
        ? std::clamp(curSrcSr, nomSrcSr * sonoroom_playout::min_resampler_rate_factor,
                     nomSrcSr * sonoroom_playout::max_resampler_rate_factor)
        : nomSrcSr;
    const double rawSinkSr = s.real_samplerate();
    const double clampedSinkSr = std::isfinite(rawSinkSr) && rawSinkSr > 0.0
        ? std::clamp(rawSinkSr, nomSinkSr * sonoroom_playout::min_resampler_rate_factor,
                     nomSinkSr * sonoroom_playout::max_resampler_rate_factor)
        : nomSinkSr;
    resampler_.update(clampedSrcSr, clampedSinkSr);
    // read samples from resampler
    
    //LOG_VERBOSE("s.blocksize: " << s.blocksize() << "  size: " << numsampleframes << "  stride: " << stride << " readsamp: " << readsamples << " ravail: " << resampler_.read_available() << " wavail: " << resampler_.write_available());
    
    const bool have_audio = resampler_.read_available() >= readsamples;
    const bool conceal = !have_audio && s.playout_concealment() && playout_.can_conceal()
                         && streamstate_.get_state() == AOO_SOURCE_STATE_PLAY;
#if USE_CODEC_OPUS
    if (!conceal){
        plc_active_ = false;
    }
#endif
    if (have_audio || conceal){
        auto buf = process_buf_.data();
        if (have_audio){
            resampler_.read(buf, readsamples);
            if (s.playout_concealment()){
                playout_.remember_and_blend(buf, numsampleframes);
            }
        } else {
            const aoo_sample* plc = nullptr;
#if USE_CODEC_OPUS
            if (playout_.needs_codec(numsampleframes)){
                plc = render_playout_plc(readsamples);
            }
#endif
            playout_.conceal(buf, numsampleframes, plc);
        }

        // sum source into sink (interleaved -> non-interleaved),
        // starting at the desired sink channel offset.
        // out of bound source channels are silently ignored.
        const int32_t sink_channels = s.nchannels();
        const int32_t channel = channel_.load(std::memory_order_relaxed);
        if (channel >= 0 && channel < sink_channels
            && stride > 0 && numsampleframes > 0 && numsampleframes <= stride){
            const int32_t max_channels = std::min(nchannels, sink_channels - channel);
            for (int32_t i = 0; i < max_channels; ++i){
                const int32_t chn = channel + i;
                auto out = buffer + static_cast<size_t>(stride) * static_cast<size_t>(chn);
                for (int32_t j = 0; j < numsampleframes; ++j){
                    out[j] += buf[static_cast<size_t>(j) * static_cast<size_t>(nchannels) + static_cast<size_t>(i)];
                }
            }
        }

        // LOG_DEBUG("read samples from source " << id_);

        if (streamstate_.update_state(AOO_SOURCE_STATE_PLAY)){
            // push "start" event
            event e;
            e.type = AOO_SOURCE_STATE_EVENT;
            e.source_state.endpoint = endpoint();
            e.source_state.id = id();
            e.source_state.state = AOO_SOURCE_STATE_PLAY;
            push_event(e);
        }

        return true;
    } else {
        // buffer ran out -> push "stop" event
        if (streamstate_.update_state(AOO_SOURCE_STATE_STOP)){
            playout_.reset();
            event e;
            e.type = AOO_SOURCE_STATE_EVENT;
            e.source_state.endpoint = endpoint();
            e.source_state.id = id();
            e.source_state.state = AOO_SOURCE_STATE_STOP;
            push_event(e);

            LOG_VERBOSE("UNDERRUN resampler avail " << resampler_.read_available() << "  readsamp: " << readsamples);

            // this doesn't do anything if the stream simply stopped
            streamstate_.set_underrun();
        }

        return false;
    }
}

int32_t source_desc::handle_events(aoo_eventhandler fn, void *user){
    event events[AOO_EVENTQUEUESIZE];
    const aoo_event *vec[AOO_EVENTQUEUESIZE];
    int32_t n = 0;
    {
        scoped_lock<spinlock> l(eventqueuelock_);
        if (is_detached()){
            eventqueue_.reset();
            return 0;
        }
        n = std::min<int32_t>(eventqueue_.read_available(), AOO_EVENTQUEUESIZE);
        for (int32_t i = 0; i < n; ++i){
            eventqueue_.read(events[i]);
            vec[i] = (aoo_event *)&events[i];
        }
    }
    if (n > 0){
        fn(user, vec, n);
    }
    return n;
}

int32_t source_desc::decode_block(const char* data, int32_t size, aoo_sample* output, int32_t samples){
#if USE_CODEC_OPUS
    if (playout_decoder_){
        scoped_lock<spinlock> lock(decoder_lock_);
        return decoder_->decode(data, size, output, samples);
    }
#endif
    return decoder_->decode(data, size, output, samples);
}

#if USE_CODEC_OPUS
int32_t source_desc::decode_dred_block(const char* data, int32_t size, int32_t blocks_back,
                                       aoo_sample* output, int32_t samples){
    if (!decoder_->has_opus_dred()){
        return -1;
    }
    if (playout_decoder_){
        scoped_lock<spinlock> lock(decoder_lock_);
        return decoder_->decode_opus_dred(data, size, blocks_back, output, samples);
    }
    return decoder_->decode_opus_dred(data, size, blocks_back, output, samples);
}
#endif

#if USE_CODEC_OPUS
const aoo_sample* source_desc::render_playout_plc(int32_t samples){
    if (!playout_decoder_ || samples > static_cast<int32_t>(plc_output_.size())){
        return nullptr;
    }
    if (!plc_active_){
        std::unique_lock<spinlock> lock(decoder_lock_, std::try_to_lock);
        if (!lock || !decoder_->copy_opus_state_to(*playout_decoder_)){
            return nullptr;
        }
        playout_resampler_.clear();
        playout_resampler_.update(playout_decoder_->samplerate(), playout_.samplerate());
        plc_active_ = true;
    }
    const int32_t block_samples = plc_block_.size();
    while (playout_resampler_.read_available() < samples){
        if (playout_resampler_.write_available() < block_samples ||
            playout_decoder_->decode(nullptr, 0, plc_block_.data(), block_samples) != playout_decoder_->blocksize()){
            return nullptr;
        }
        playout_resampler_.write(plc_block_.data(), block_samples);
    }
    playout_resampler_.read(plc_output_.data(), samples);
    return plc_output_.data();
}
#endif

bool source_desc::check_packet(const data_packet &d){
    if (d.sequence < next_){
        // block too old, discard!
        LOG_VERBOSE("discarded old block " << d.sequence);
        return false;
    }
    auto diff = d.sequence - newest_;

    // check for large gap between incoming block and most recent block
    // (either network problem or stream has temporarily stopped.)
    bool large_gap = newest_ > 0 && diff > blockqueue_.capacity();

    // check if we need to recover
    bool recover = streamstate_.need_recover();

    // check for empty block (= skipped)
    bool dropped = d.totalsize == 0;

    // check for buffer underrun
    bool underrun = streamstate_.have_underrun();

    // check and update newest sequence number
    if (diff < 0){
        // TODO the following distinction doesn't seem to work reliably.
        if (ack_list_.find(d.sequence)){
            LOG_DEBUG("resent block " << d.sequence);
            streamstate_.add_resent(1);
        } else {
            LOG_VERBOSE("block " << d.sequence << " out of order!");
            streamstate_.add_reordered(1);
        }
    } else {
        if (newest_ > 0 && diff > 1){
            LOG_VERBOSE("skipped " << (diff - 1) << " blocks");
        }
        // update newest sequence number
        newest_ = d.sequence;
    }

    if (large_gap || recover || dropped || underrun){
        // record dropped blocks
        streamstate_.add_lost(blockqueue_.size());
        if (diff > 1){
            // record gap (measured in blocks)
            streamstate_.add_gap(diff - 1);
        }
        // clear the block queue and fill audio buffer with zeros.
        blockqueue_.clear();
        ack_list_.clear();
        next_ = d.sequence;
        // push empty blocks to keep the buffer full, but leave room for one block!
        int count = 0;
        auto nsamples = audioqueue_.blocksize();
        while (audioqueue_.read_available() + 1 < target_buffer_blocks_ && infoqueue_.write_available() > 1){
            auto ptr = audioqueue_.write_data();
            if (!decode_block(nullptr, 0, ptr, nsamples)) {
                LOG_WARNING("decode failed nsamples: " << nsamples << " audioqavail: " << audioqueue_.write_available());
            }
            audioqueue_.write_commit();
            // push nominal samplerate + current channel
            block_info i;
            i.sr = decoder_->samplerate();
            i.channel = channel_;
            infoqueue_.write(i);

            count++;
        }

        if (count > 0){
            auto reason = large_gap ? "transmission gap"
                          : recover ? "sink xrun"
                          : dropped ? "source xrun"
                          : underrun ? "buffer underrun"
                          : "?";
            LOG_VERBOSE("wrote " << count << " empty blocks for " << reason);
            //if (large_gap > 0) {
            nextneedsfadein_ = next_;
            //}
        }

        if (dropped){
            next_++;
            nextneedsfadein_ = next_;
            return false;
        }
    }
    return true;
}

block* source_desc::add_packet(const sink& s, const data_packet& d){
    if (!is_valid_data_packet(d)){
        LOG_WARNING("aoo_sink: rejected invalid data packet in add_packet (seq=" << d.sequence
                    << ", totalsize=" << d.totalsize << ", nframes=" << d.nframes
                    << ", framenum=" << d.framenum << ", size=" << d.size << ")");
        return nullptr;
    }
    const int32_t sink_channels = s.nchannels();
    if (sink_channels <= 0 || d.channel >= sink_channels){
        LOG_WARNING("ignore data packet with out-of-range channel onset " << d.channel
                    << " (sink nchannels = " << sink_channels << ")");
        return nullptr;
    }

    auto block = blockqueue_.find(d.sequence);
    if (!block){
        if (s.playout_concealment() && blockqueue_.full()
            && blockqueue_.front().sequence == next_ && blockqueue_.front().complete()){
            process_blocks(s, d.sequence);
            if (blockqueue_.full()){
                return nullptr;
            }
        }
        if (blockqueue_.full()){
            // if the queue is full, we have to drop a block;
            // in this case we send a block of zeros to the audio buffer.
            auto old = blockqueue_.front().sequence;
            // first we check if the first (complete) block is about to be read next,
            // which means that we have a buffer overflow (the source is too fast)
            if (old == next_ && blockqueue_.front().complete()){
                // SonoRoom: on buffer overrun, drop only the oldest block instead of flushing the entire queue into silence
                blockqueue_.pop_front();
                ack_list_.remove(old);
                streamstate_.add_lost(1);
                next_ = old + 1;
                nextneedsfadein_ = next_;
                LOG_VERBOSE("dropped oldest block " << old << " to handle buffer overrun smoothly");
            } else {
                if (audioqueue_.read_available() < target_buffer_blocks_ && infoqueue_.write_available()){
                    auto ptr = audioqueue_.write_data();
                    auto nsamples = audioqueue_.blocksize();
                    decode_block(nullptr, 0, ptr, nsamples);
                    audioqueue_.write_commit();
                    // push nominal samplerate + current channel
                    block_info i;
                    i.sr = decoder_->samplerate();
                    i.channel = channel_;
                    infoqueue_.write(i);
                }
                // record dropped block
                streamstate_.add_lost(1);
                // remove block from acklist
                ack_list_.remove(old);
                // update 'next'!
                if (next_ <= old){
                    next_ = old + 1;
                }
                nextneedsfadein_ = next_;
                LOG_VERBOSE("dropped block " << old << " (queue full)");
            }
        }
        // add new block
        double srate = d.samplerate > 0 ? d.samplerate : samplerate_.load(std::memory_order_relaxed);
        int32_t chan = d.channel >= 0 ? d.channel : channel_.load(std::memory_order_relaxed);
        if (chan < 0 || chan >= sink_channels){
            chan = 0;
        }
        block = blockqueue_.insert(d.sequence, srate,
                                   chan, d.totalsize, d.nframes);
        if (!block){
            LOG_WARNING("aoo_sink: failed to insert block " << d.sequence);
            return nullptr;
        }
    } else {
        if (d.totalsize != block->size() || d.nframes != block->num_frames()
            || d.framenum < 0 || d.framenum >= block->num_frames())
        {
            LOG_WARNING("aoo_sink: inconsistent frame metadata for block " << d.sequence
                        << " (totalsize=" << d.totalsize << " vs " << block->size()
                        << ", nframes=" << d.nframes << " vs " << block->num_frames()
                        << ", framenum=" << d.framenum << ")");
            return nullptr;
        }
        if (block->has_frame(d.framenum)){
            LOG_VERBOSE("frame " << d.framenum << " of block " << d.sequence << " already received!");
            return nullptr;
        }
    }

    // add frame to block
    if (!block->add_frame(d.framenum, (const char *)d.data, d.size)){
        LOG_WARNING("aoo_sink: failed to add frame " << d.framenum
                    << " (" << d.size << " bytes) to block " << d.sequence);
        return nullptr;
    }

#if 0
    if (block->complete()){
        // remove block from acklist as early as possible
        ack_list_.remove(block->sequence);
    }
#endif
    return block;
}

void source_desc::process_blocks(const sink& s, int32_t before){
    if (blockqueue_.empty()){
        return;
    }

    auto b = blockqueue_.begin();
    int32_t next = next_;
    while (b != blockqueue_.end() && (before < 0 || next < before)
           && audioqueue_.read_available() < target_buffer_blocks_)
    {
        const char *data;
        int32_t size;
        block_info i;
        const block* dred_source = nullptr;
        int32_t dred_blocks_back = 0;
        const bool dofadein = b->sequence == nextneedsfadein_;
        
        if (b->sequence == next && b->complete()){
            // block is ready
            LOG_DEBUG("write samples (" << b->sequence << ")");
            data = b->data();
            size = b->size();
            i.sr = b->samplerate;
            i.channel = b->channel;

            b++;
        } else if (!ack_list_.get(next).remaining()
                   || (s.playout_concealment() && !sonoroom_playout::has_callback_reserve(
                       audioqueue_.read_available(), decoder_->blocksize(), decoder_->samplerate(),
                       s.blocksize(), s.samplerate())
                       && std::any_of(b, blockqueue_.end(), [next](const block& packet){
                           return packet.sequence > next && packet.complete();
                       }))){
            // Don't let retransmits hold up later packets when playout is due.
            data = nullptr;
            size = 0;
            i.sr = decoder_->samplerate();
            i.channel = channel_;

            if (b->sequence == next){
                b++;
            }
#if USE_CODEC_OPUS
            // SonoRoom Chat mode: if a later complete packet is already queued,
            // recover this missing block from its Opus DRED history. Music and
            // low-latency modes have no DRED state, so skip the linear scan.
            if (decoder_->has_opus_dred()){
                for (auto it = b; it != blockqueue_.end(); ++it){
                    if (it->sequence > next && it->complete()){
                        dred_source = &*it;
                        dred_blocks_back = it->sequence - next;
                        break;
                    }
                }
            }
#endif

            LOG_VERBOSE("dropped block " << next);
            ack_list_.remove(next);
            streamstate_.add_lost(1);
        } else {
            // wait for block
            break;
        }

        next++;

        // decode data and push samples
        auto ptr = audioqueue_.write_data();
        auto nsamples = audioqueue_.blocksize();
        // decode audio data
        int32_t dred_result = -1;
#if USE_CODEC_OPUS
        if (data == nullptr && dred_source){
            dred_result = decode_dred_block(dred_source->data(), dred_source->size(),
                                            dred_blocks_back, ptr, nsamples);
        }
#endif
        if (dred_result > 0){
            // SonoRoom: recovered via Opus DRED; fade in the next valid block.
            nextneedsfadein_ = next;
        }
        else if (decode_block(data, size, ptr, nsamples) < 0){
            LOG_WARNING("aoo_sink: couldn't decode block!");
            // decoder failed - fill with zeros and fade in next valid block
            std::fill(ptr, ptr + nsamples, 0);
            nextneedsfadein_ = next;
        }
        else if (data == nullptr) {
            // SonoRoom: ensure smooth fade-in on next valid block after a dropped/PLC block
            nextneedsfadein_ = next;
        }
        else if (dofadein) {
            // fade the samples in
            LOG_VERBOSE("fading in block");
            auto nchannels = decoder_->nchannels();
            if (nchannels > 0 && nsamples >= nchannels){
                const int sframes = nsamples/nchannels;
                for (int i = 0; i < nchannels; ++i){
                    float gain = 0.0f;
                    const float gaindelta = 1.0f / sframes;
                    for (int j = 0; j < sframes; ++j){
                        ptr[j*nchannels+i] *= gain;
                        gain += gaindelta;
                    }
                }
            }                   
            
            nextneedsfadein_ = -1;
        } else {
            i.sequence = next - 1;
        }
        audioqueue_.write_commit();

        // push info
        infoqueue_.write(i);
    }
    next_ = next;
    // pop blocks
    auto count = b - blockqueue_.begin();
    while (count--){
    #if 1
        // remove block from acklist
        ack_list_.remove(blockqueue_.front().sequence);
    #endif
        // pop block
        LOG_DEBUG("pop block " << blockqueue_.front().sequence);
        blockqueue_.pop_front();
    }
    LOG_DEBUG("next: " << next_);
}

void source_desc::check_outdated_blocks(const sink& s){
    if (blockqueue_.empty()){
        return;
    }
    const auto newest = s.playout_concealment() ? blockqueue_.back().sequence : newest_;
    // pop outdated blocks (shouldn't really happen...)
    while (!blockqueue_.empty() &&
           (newest - blockqueue_.front().sequence) >= blockqueue_.capacity())
    {
        auto old = blockqueue_.front().sequence;
        LOG_VERBOSE("pop outdated block " << old);
        // remove block from acklist
        ack_list_.remove(old);
        // pop block
        blockqueue_.pop_front();
        // update 'next'
        if (next_ <= old){
            next_ = old + 1;
        }
        // record dropped block
        streamstate_.add_lost(1);
    }
}

#define AOO_BLOCKQUEUE_CHECK_THRESHOLD 3

// deal with "holes" in block queue
void source_desc::check_missing_blocks(const sink& s){
    if (blockqueue_.empty()){
        if (!ack_list_.empty()){
            LOG_WARNING("bug: acklist not empty");
            ack_list_.clear();
        }
        return;
    }
    // don't check below a certain threshold,
    // because we might just experience packet reordering.
    // TODO find something better
    if (blockqueue_.size() < AOO_BLOCKQUEUE_CHECK_THRESHOLD){
        return;
    }
#if LOGLEVEL >= 4
    std::cerr << queue << std::endl;
#endif
    int32_t numframes = 0;

    // resend incomplete blocks except for the last block
    LOG_DEBUG("resend incomplete blocks");
    {
        scoped_lock<spinlock> ql(resendqueuelock_);
        for (auto it = blockqueue_.begin(); it != (blockqueue_.end() - 1); ++it){
            if (!it->complete() && resendqueue_.write_available()){
                // insert ack (if needed)
                auto& ack = ack_list_.get(it->sequence);
                if (ack.update(s.elapsed_time(), s.resend_interval())){
                    for (int i = 0; i < it->num_frames(); ++i){
                        if (!it->has_frame(i)){
                            if (numframes < s.resend_maxnumframes()){
                                resendqueue_.write(data_request { it->sequence, i });
                                numframes++;
                            } else {
                                goto resend_incomplete_done;
                            }
                        }
                    }
                }
            }
        }
resend_incomplete_done:

        // resend missing blocks before any (half)completed blocks
        LOG_DEBUG("resend missing blocks");
        int32_t next = next_;
        for (auto it = blockqueue_.begin(); it != blockqueue_.end(); ++it){
            auto missing = it->sequence - next;
            if (missing > 0){
                for (int i = 0; i < missing && resendqueue_.write_available(); ++i){
                    // insert ack (if necessary)
                    auto& ack = ack_list_.get(next + i);
                    if (ack.update(s.elapsed_time(), s.resend_interval())){
                        if (numframes + it->num_frames() <= s.resend_maxnumframes()){
                            resendqueue_.write(data_request { next + i, -1 }); // whole block
                            numframes += it->num_frames();
                        } else {
                            goto resend_missing_done;
                        }
                    }
                }
            } else if (missing < 0){
                LOG_VERBOSE("bug: sequence = " << it->sequence << ", next = " << next);
                assert(false);
            }
            next = it->sequence + 1;
        }
resend_missing_done:;
    }

    assert(numframes <= s.resend_maxnumframes());
    if (numframes > 0){
        LOG_DEBUG("requested " << numframes << " frames");
    }

#if 1
    // clean ack list
    auto removed = ack_list_.remove_before(next_);
    if (removed > 0){
        LOG_DEBUG("block_ack_list: removed " << removed << " outdated items");
    }
#endif

#if LOGLEVEL >= 4
    std::cerr << acklist << std::endl;
#endif
}

// /aoo/src/<id>/format <version> <sink>

bool source_desc::send_format_request(const sink& s) {
    void *ep = nullptr;
    aoo_replyfn fn = nullptr;
    int32_t src_id = -1;
    {
        shared_lock lock(mutex_);
        if (is_detached() || !streamstate_.need_format()){
            return false;
        }
        ep = endpoint_.load(std::memory_order_relaxed);
        fn = fn_.load(std::memory_order_relaxed);
        src_id = id_.load(std::memory_order_relaxed);
    }
    LOG_VERBOSE("request format for source " << src_id);
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));

    // make OSC address pattern
    const int32_t max_addr_size = AOO_MSG_DOMAIN_LEN +
            AOO_MSG_SOURCE_LEN + 16 + AOO_MSG_FORMAT_LEN;
    char address[max_addr_size];
    snprintf(address, sizeof(address), "%s%s/%d%s",
             AOO_MSG_DOMAIN, AOO_MSG_SOURCE, src_id, AOO_MSG_FORMAT);

    msg << osc::BeginMessage(address) << s.id() << (int32_t)make_version(s.protocol_flags())
        << osc::EndMessage;

    dosend_to(ep, fn, msg.Data(), (int32_t)msg.Size());

    return true;
}


// /aoo/src/<id>/codecchange <sink> <numchannels> <samplerate> <blocksize> <codec> <options...>

bool source_desc::send_codec_change_request(const sink& s) {
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    void *ep = nullptr;
    aoo_replyfn fn = nullptr;
    int32_t src_id = -1;
    {
        shared_lock lock(mutex_);
        if (is_detached() || !streamstate_.need_codec_change()){
            return false;
        }
        ep = endpoint_.load(std::memory_order_relaxed);
        fn = fn_.load(std::memory_order_relaxed);
        src_id = id_.load(std::memory_order_relaxed);
        int32_t size = 0;
        const aoo_format_storage & f = streamstate_.get_codec_change_format(size);

        // make OSC address pattern
        const int32_t max_addr_size = AOO_MSG_DOMAIN_LEN +
                AOO_MSG_SOURCE_LEN + 16 + AOO_MSG_CODEC_CHANGE_LEN;
        char address[max_addr_size];
        snprintf(address, sizeof(address), "%s%s/%d%s",
                 AOO_MSG_DOMAIN, AOO_MSG_SOURCE, src_id, AOO_MSG_CODEC_CHANGE);

        msg << osc::BeginMessage(address) << s.id() << f.header.nchannels << f.header.samplerate
            << f.header.blocksize << f.header.codec << osc::Blob(f.data, size)
            << osc::EndMessage;
    }
    LOG_VERBOSE("request change of codec for source " << src_id);
    dosend_to(ep, fn, msg.Data(), (int32_t)msg.Size());

    return true;
}

// /aoo/src/<id>/data <sink> <salt> <seq0> <frame0> <seq1> <frame1> ...

int32_t source_desc::send_data_request(const sink &s){
    const int32_t maxaddrsize = AOO_MSG_DOMAIN_LEN +
            AOO_MSG_SOURCE_LEN + 16 + AOO_MSG_DATA_LEN;
    const int32_t maxdatasize = s.packetsize() - maxaddrsize - 16; // id + salt + padding
    const int32_t maxrequests = std::max<int32_t>(1, std::min<int32_t>(maxdatasize / 10, 64)); // 2 * (int32_t + typetag)

    int32_t totalrequests = 0;
    data_request batch[64];
    for (;;){
        int32_t count = 0;
        int32_t salt = 0;
        void *ep = nullptr;
        aoo_replyfn fn = nullptr;
        int32_t src_id = -1;
        {
            shared_lock lock(mutex_);
            if (is_detached()){
                break;
            }
            salt = salt_.load(std::memory_order_acquire);
            ep = endpoint_.load(std::memory_order_relaxed);
            fn = fn_.load(std::memory_order_relaxed);
            src_id = id_.load(std::memory_order_relaxed);
            scoped_lock<spinlock> ql(resendqueuelock_);
            const int32_t avail = resendqueue_.read_available();
            if (avail <= 0){
                break;
            }
            count = std::min(avail, maxrequests);
            for (int32_t i = 0; i < count; ++i){
                resendqueue_.read(batch[i]);
            }
        }
        if (count <= 0){
            break;
        }
        char buf[AOO_MAXPACKETSIZE];
        osc::OutboundPacketStream msg(buf, sizeof(buf));
        char address[maxaddrsize];
        snprintf(address, sizeof(address), "%s%s/%d%s",
                 AOO_MSG_DOMAIN, AOO_MSG_SOURCE, src_id, AOO_MSG_DATA);

        msg << osc::BeginMessage(address) << s.id() << salt;
        for (int32_t i = 0; i < count; ++i){
            msg << batch[i].sequence << batch[i].frame;
        }
        msg << osc::EndMessage;

        dosend_to(ep, fn, msg.Data(), (int32_t)msg.Size());
        totalrequests += count;
    }
    return totalrequests;
}

// AoO/<id>/ping <sink>

bool source_desc::send_uninvite(const sink& s, void *endpoint, aoo_replyfn fn, int32_t id){
    char buffer[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream msg(buffer, sizeof(buffer));

    // make OSC address pattern
    const int32_t max_addr_size = AOO_MSG_DOMAIN_LEN
            + AOO_MSG_SOURCE_LEN + 16 + AOO_MSG_UNINVITE_LEN;
    char address[max_addr_size];
    snprintf(address, sizeof(address), "%s%s/%d%s",
             AOO_MSG_DOMAIN, AOO_MSG_SOURCE, id, AOO_MSG_UNINVITE);

    msg << osc::BeginMessage(address) << s.id() << osc::EndMessage;

    dosend_to(endpoint, fn, msg.Data(), (int32_t)msg.Size());

    LOG_DEBUG("send /uninvite source " << id);

    return true;
}

bool source_desc::send_notifications(const sink& s){
    bool didsomething = false;

    time_tag pingtime1;
    time_tag pingtime2;
    bool do_ping = false;
    int32_t lost_blocks = 0;
    stream_state::invitation_state invitation = stream_state::NONE;
    void *ep = nullptr;
    aoo_replyfn fn = nullptr;
    int32_t src_id = -1;
    int32_t proto_flags = 0;

    {
        shared_lock lock(mutex_);
        if (is_detached()){
            return false;
        }
        ep = endpoint_.load(std::memory_order_relaxed);
        fn = fn_.load(std::memory_order_relaxed);
        src_id = id_.load(std::memory_order_relaxed);
        proto_flags = protocol_flags_.load(std::memory_order_acquire);

        if (streamstate_.need_ping(pingtime1, pingtime2)){
        #if 1
            // only send ping if source is active
            if (streamstate_.get_state() == AOO_SOURCE_STATE_PLAY){
        #else
            {
        #endif
                lost_blocks = streamstate_.get_lost_since_ping();
                do_ping = true;
            }
        }
        invitation = streamstate_.get_invitation_state();
    }

    if (do_ping){
        char buffer[AOO_MAXPACKETSIZE];
        osc::OutboundPacketStream msg(buffer, sizeof(buffer));

        // make OSC address pattern
        const int32_t max_addr_size = AOO_MSG_DOMAIN_LEN
                + AOO_MSG_SOURCE_LEN + 16 + AOO_MSG_PING_LEN;
        char address[max_addr_size];
        snprintf(address, sizeof(address), "%s%s/%d%s",
                 AOO_MSG_DOMAIN, AOO_MSG_SOURCE, src_id, AOO_MSG_PING);

        msg << osc::BeginMessage(address) << s.id()
            << osc::TimeTag(pingtime1.to_uint64())
            << osc::TimeTag(pingtime2.to_uint64())
            << lost_blocks
            << osc::EndMessage;

        dosend_to(ep, fn, msg.Data(), (int32_t)msg.Size());

        LOG_DEBUG("send /ping to source " << src_id);
        didsomething = true;
    }

    if (invitation == stream_state::INVITE){
        char buffer[AOO_MAXPACKETSIZE];
        osc::OutboundPacketStream msg(buffer, sizeof(buffer));

        // make OSC address pattern
        const int32_t max_addr_size = AOO_MSG_DOMAIN_LEN
                + AOO_MSG_SOURCE_LEN + 16 + AOO_MSG_INVITE_LEN;
        char address[max_addr_size];
        snprintf(address, sizeof(address), "%s%s/%d%s",
                 AOO_MSG_DOMAIN, AOO_MSG_SOURCE, src_id, AOO_MSG_INVITE);

        msg << osc::BeginMessage(address) << s.id() << proto_flags << osc::EndMessage;

        dosend_to(ep, fn, msg.Data(), (int32_t)msg.Size());

        LOG_DEBUG("send /invite to source " << src_id << " flags: " << proto_flags);

        didsomething = true;
    } else if (invitation == stream_state::UNINVITE){
        if (send_uninvite(s, ep, fn, src_id)){
            didsomething = true;
        }
    }

    return didsomething;
}

} // aoo
