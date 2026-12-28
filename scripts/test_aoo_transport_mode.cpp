// Standalone integration test for manual Direct/Relay/Auto peer transport mode
// and mid-session hot-switch in the AOO client.
//
// Build (from repo root):
//   clang++ -std=c++17 -O1 -DAOO_STATIC -DUSE_CODEC_OPUS=0 -DAOO_TIMEFILTER_CHECK=0 \
//     -Ideps/aoo/lib -Ideps/aoo/deps \
//     scripts/test_aoo_transport_mode.cpp \
//     deps/aoo/lib/src/client.cpp deps/aoo/lib/src/server.cpp \
//     deps/aoo/lib/src/net_utils.cpp deps/aoo/lib/src/time.cpp \
//     deps/aoo/lib/src/common.cpp deps/aoo/lib/src/sync.cpp \
//     deps/aoo/lib/src/codec_pcm.cpp \
//     deps/aoo/deps/oscpack/osc/OscOutboundPacketStream.cpp \
//     deps/aoo/deps/oscpack/osc/OscReceivedElements.cpp \
//     deps/aoo/deps/oscpack/osc/OscTypes.cpp \
//     deps/aoo/deps/oscpack/osc/OscPrintReceivedElements.cpp \
//     deps/aoo/deps/md5/md5.c \
//     -lpthread -o /tmp/test_aoo_transport_mode

#include "aoo/aoo_net.hpp"
#include "aoo/aoo_net.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using clock_type = std::chrono::steady_clock;

double seconds_since(clock_type::time_point start) {
    return std::chrono::duration<double>(clock_type::now() - start).count();
}

struct Node {
    int fd = -1;
    int port = 0;
    aoo::net::iclient *client = nullptr;
    std::thread thread;
    std::thread run_thread;
    std::atomic<bool> running{false};
    std::atomic<bool> drop_peer_packets{false};

    std::mutex mutex;
    std::condition_variable cv;
    bool connected = false;
    bool group_joined = false;
    int prejoin_count = 0;
    int join_count = 0;
    int joinfail_count = 0;
    int64_t last_join_relay_id = -1;
    std::vector<std::pair<std::string, int64_t>> join_history;
    std::vector<std::pair<int64_t, std::string>> relay_payloads;

    static int32_t send_fn(void *e, const char *data, int32_t size, void *raddr) {
        auto *self = static_cast<Node *>(e);
        if (self->drop_peer_packets.load()
            && size >= 10 && !memcmp(data, "/aoo/peer/", 10)) {
            return size; // pretend sent: direct UDP is blocked
        }
        return (int32_t)::sendto(self->fd, data, (size_t)size, 0,
                                 static_cast<const sockaddr *>(raddr),
                                 sizeof(sockaddr_in));
    }

    static int32_t event_cb(void *user, const aoo_event **events, int32_t n) {
        auto *self = static_cast<Node *>(user);
        {
            std::lock_guard<std::mutex> lock(self->mutex);
            for (int32_t i = 0; i < n; ++i) {
                const auto *ev = events[i];
                switch (ev->type) {
                case AOONET_CLIENT_CONNECT_EVENT: {
                    const auto *e = reinterpret_cast<const aoonet_client_event *>(ev);
                    self->connected = e->result > 0;
                    break;
                }
                case AOONET_CLIENT_GROUP_JOIN_EVENT: {
                    const auto *e = reinterpret_cast<const aoonet_client_group_event *>(ev);
                    self->group_joined = e->result > 0;
                    break;
                }
                case AOONET_CLIENT_PEER_PREJOIN_EVENT:
                    self->prejoin_count++;
                    break;
                case AOONET_CLIENT_PEER_JOIN_EVENT: {
                    const auto *e = reinterpret_cast<const aoonet_client_peer_event *>(ev);
                    self->join_count++;
                    self->last_join_relay_id = e->relay_id;
                    self->join_history.emplace_back(e->user ? e->user : "", e->relay_id);
                    break;
                }
                case AOONET_CLIENT_PEER_JOINFAIL_EVENT:
                    self->joinfail_count++;
                    break;
                default:
                    break;
                }
            }
        }
        self->cv.notify_all();
        return n;
    }

    bool start(const char *name, int server_port) {
        fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) return false;
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sa.sin_port = 0;
        if (::bind(fd, reinterpret_cast<sockaddr *>(&sa), sizeof(sa)) < 0) return false;
        socklen_t len = sizeof(sa);
        if (::getsockname(fd, reinterpret_cast<sockaddr *>(&sa), &len) < 0) return false;
        port = ntohs(sa.sin_port);

        client = aoo::net::iclient::create(this, &Node::send_fn, port);
        if (!client) return false;

        running.store(true);
        run_thread = std::thread([this] { client->run(); });
        thread = std::thread([this] { run_loop(); });

        client->connect("127.0.0.1", server_port, name, "");
        if (!wait_for([this] { return connected; }, 5.0)) {
            std::cerr << "connect timeout for " << name << "\n";
            return false;
        }
        return true;
    }

    void run_loop() {
        char buf[4096];
        while (running.load()) {
            pollfd pfd{};
            pfd.fd = fd;
            pfd.events = POLLIN;
            int r = ::poll(&pfd, 1, 10);
            if (r > 0 && (pfd.revents & POLLIN)) {
                while (true) {
                    sockaddr_in from{};
                    socklen_t fromlen = sizeof(from);
                    int n = (int)::recvfrom(fd, buf, sizeof(buf), MSG_DONTWAIT,
                                            reinterpret_cast<sockaddr *>(&from), &fromlen);
                    if (n <= 0) break;
                    constexpr char relayPrefix[] = "/aoo/client/relay/";
                    if (n >= (int)sizeof(relayPrefix) - 1
                        && !memcmp(buf, relayPrefix, sizeof(relayPrefix) - 1)) {
                        int32_t payloadSize = n;
                        int64_t id = client->unwrap_relay(buf, payloadSize, &from);
                        if (id > 0 && payloadSize > 0) {
                            std::lock_guard<std::mutex> lock(mutex);
                            relay_payloads.emplace_back(
                                id, std::string(buf, (size_t)payloadSize));
                            cv.notify_all();
                        }
                        continue;
                    }
                    if (drop_peer_packets.load()
                        && n >= 10 && !memcmp(buf, "/aoo/peer/", 10)) {
                        continue; // drop direct pings from peer
                    }
                    client->handle_message(buf, n, &from);
                }
            }
            client->send();
            client->handle_events(&Node::event_cb, this);
        }
    }

    template <typename Pred>
    bool wait_for(Pred pred, double timeout) {
        std::unique_lock<std::mutex> lock(mutex);
        return cv.wait_for(lock, std::chrono::duration<double>(timeout), pred);
    }

    bool join_group(const std::string &group) {
        if (!client->group_join(group.c_str(), "", false)) return false;
        return wait_for([this] { return group_joined; }, 5.0);
    }

    bool wait_join_count(int count, double timeout) {
        return wait_for([this, count] { return join_count >= count; }, timeout);
    }

    bool wait_relay_available(const char *group, const char *user, double timeout) {
        auto start = clock_type::now();
        while (seconds_since(start) < timeout) {
            if (client->is_peer_relay_available(group, user)) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    }

    bool wait_relay_payload(const std::string &payload, double timeout) {
        return wait_for([this, &payload] {
            for (const auto &entry : relay_payloads) {
                if (entry.second == payload) return true;
            }
            return false;
        }, timeout);
    }

    void stop() {
        running.store(false);
        if (client) {
            client->quit();
        }
        if (thread.joinable()) thread.join();
        if (run_thread.joinable()) run_thread.join();
        if (client) {
            aoo::net::iclient::destroy(client);
            client = nullptr;
        }
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }

    ~Node() { stop(); }
};

int find_free_port() {
    int s = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = 0;
    ::bind(s, reinterpret_cast<sockaddr *>(&sa), sizeof(sa));
    socklen_t len = sizeof(sa);
    ::getsockname(s, reinterpret_cast<sockaddr *>(&sa), &len);
    int port = ntohs(sa.sin_port);
    ::close(s);
    return port;
}

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::cerr << "FAIL: " << msg << " (" << __FILE__ << ":" << __LINE__ \
                      << ")\n";                                                \
            return 1;                                                          \
        }                                                                      \
    } while (0)

} // namespace

int main() {
    int server_port = find_free_port();
    int32_t err = 0;
    auto server = aoo::net::iserver::pointer(
        aoo::net::iserver::create(server_port, &err));
    if (!server) {
        std::cerr << "could not create AOO server (err " << err << ")\n";
        return 1;
    }
    std::thread server_thread([&] { server->run(); });

    const std::string group = "transport-test-room";

    // ---------------------------------------------------------------
    // 1. AUTO connects directly on localhost (relay_id == 0)
    // ---------------------------------------------------------------
    Node a, b;
    CHECK(a.start("Alice", server_port), "Alice start/connect");
    CHECK(b.start("Bob", server_port), "Bob start/connect");
    CHECK(a.join_group(group), "Alice join");
    CHECK(b.join_group(group), "Bob join");
    CHECK(a.wait_join_count(1, 3.0), "Alice direct join event");
    CHECK(b.wait_join_count(1, 3.0), "Bob direct join event");
    CHECK(a.last_join_relay_id == 0, "Alice direct relay_id == 0");
    CHECK(b.last_join_relay_id == 0, "Bob direct relay_id == 0");
    CHECK(a.client->get_peer_transport_mode(group.c_str(), "Bob")
              == aoo::net::PEER_TRANSPORT_AUTO, "Alice default AUTO");
    CHECK(a.wait_relay_available(group.c_str(), "Bob", 3.0),
          "Alice relay available on server");
    CHECK(b.wait_relay_available(group.c_str(), "Alice", 3.0),
          "Bob relay available on server");
    std::cout << "PASS 1: AUTO direct connection (relay_id == 0)\n";

    // ---------------------------------------------------------------
    // 2. Mid-session Direct -> Relay hot-switch
    // ---------------------------------------------------------------
    int a_before = a.join_count;
    int b_before = b.join_count;
    auto t0 = clock_type::now();
    CHECK(a.client->set_peer_transport_mode(group.c_str(), "Bob",
                                            aoo::net::PEER_TRANSPORT_RELAY) == 1,
          "set RELAY mode returns 1");
    CHECK(a.wait_for([&] {
              return a.join_count > a_before && a.last_join_relay_id != 0;
          }, 1.0), "Alice got relay JOIN_EVENT within 1s");
    CHECK(b.wait_for([&] {
              return b.join_count > b_before && b.last_join_relay_id != 0;
          }, 1.0), "Bob got relay JOIN_EVENT within 1s");
    double switch_to_relay = seconds_since(t0);
    CHECK(a.last_join_relay_id != 0 && b.last_join_relay_id != 0,
          "both relay ids non-zero");
    CHECK(a.client->get_peer_transport_mode(group.c_str(), "Bob")
              == aoo::net::PEER_TRANSPORT_RELAY, "Alice mode RELAY");
    CHECK(b.client->get_peer_transport_mode(group.c_str(), "Alice")
              == aoo::net::PEER_TRANSPORT_RELAY, "Bob mode RELAY");

    int64_t b_relay_id = a.last_join_relay_id;
    const std::string payload = "relay-payload-check";
    CHECK(a.client->send_relay(b_relay_id, payload.data(),
                               (int32_t)payload.size()) > 0,
          "send_relay returns payload size");
    CHECK(b.wait_relay_payload(payload, 1.0),
          "relayed payload arrived at Bob via unwrap_relay");
    std::cout << "PASS 2: Direct -> RELAY hot-switch in "
              << switch_to_relay << "s + relayed payload OK\n";

    // ---------------------------------------------------------------
    // 3. Mid-session Relay -> Direct hot-switch
    // ---------------------------------------------------------------
    a_before = a.join_count;
    b_before = b.join_count;
    t0 = clock_type::now();
    CHECK(a.client->set_peer_transport_mode(group.c_str(), "Bob",
                                            aoo::net::PEER_TRANSPORT_DIRECT) == 1,
          "set DIRECT mode returns 1");
    CHECK(a.wait_for([&] {
              return a.join_count > a_before && a.last_join_relay_id == 0;
          }, 1.0), "Alice got direct JOIN_EVENT within 1s");
    CHECK(b.wait_for([&] {
              return b.join_count > b_before && b.last_join_relay_id == 0;
          }, 1.0), "Bob got direct JOIN_EVENT within 1s");
    double switch_to_direct = seconds_since(t0);
    CHECK(a.last_join_relay_id == 0 && b.last_join_relay_id == 0,
          "both direct relay_id == 0");
    CHECK(a.client->get_peer_transport_mode(group.c_str(), "Bob")
              == aoo::net::PEER_TRANSPORT_DIRECT, "Alice mode DIRECT");
    CHECK(b.client->get_peer_transport_mode(group.c_str(), "Alice")
              == aoo::net::PEER_TRANSPORT_DIRECT, "Bob mode DIRECT");
    std::cout << "PASS 3: RELAY -> DIRECT hot-switch in "
              << switch_to_direct << "s\n";

    a.stop();
    b.stop();

    // ---------------------------------------------------------------
    // 4. Forced DIRECT with direct UDP blocked -> JOINFAIL, no relay fallback
    // ---------------------------------------------------------------
    Node c, d;
    c.drop_peer_packets.store(true);
    d.drop_peer_packets.store(true);
    CHECK(c.start("Carol", server_port), "Carol start/connect");
    CHECK(d.start("Dave", server_port), "Dave start/connect");
    CHECK(c.join_group(group), "Carol join");
    CHECK(d.join_group(group), "Dave join");
    CHECK(c.wait_for([&] { return c.prejoin_count >= 1; }, 3.0),
          "Carol prejoin event");
    CHECK(d.wait_for([&] { return d.prejoin_count >= 1; }, 3.0),
          "Dave prejoin event");
    CHECK(c.client->set_peer_transport_mode(group.c_str(), "Dave",
                                            aoo::net::PEER_TRANSPORT_DIRECT) == 1,
          "set DIRECT mode on blocked pair");
    CHECK(c.wait_for([&] { return c.joinfail_count >= 1; }, 7.0),
          "Carol JOINFAIL after forced DIRECT timeout");
    CHECK(d.wait_for([&] { return d.joinfail_count >= 1; }, 7.0),
          "Dave JOINFAIL after forced DIRECT timeout");
    CHECK(c.join_count == 0 && d.join_count == 0,
          "no PEER_JOIN event (no relay fallback)");
    std::cout << "PASS 4: forced DIRECT blocked -> JOINFAIL, no relay fallback\n";

    c.stop();
    d.stop();

    // ---------------------------------------------------------------
    // 5. Forced RELAY from start with direct blocked -> fast (<1s)
    // ---------------------------------------------------------------
    Node e, f;
    e.drop_peer_packets.store(true);
    f.drop_peer_packets.store(true);
    CHECK(e.start("Eve", server_port), "Eve start/connect");
    CHECK(f.start("Frank", server_port), "Frank start/connect");
    CHECK(e.join_group(group), "Eve join");
    CHECK(f.join_group(group), "Frank join");
    CHECK(e.wait_for([&] { return e.prejoin_count >= 1; }, 3.0),
          "Eve prejoin event");
    CHECK(f.wait_for([&] { return f.prejoin_count >= 1; }, 3.0),
          "Frank prejoin event");
    CHECK(e.wait_relay_available(group.c_str(), "Frank", 3.0),
          "Eve relay available");
    CHECK(f.wait_relay_available(group.c_str(), "Eve", 3.0),
          "Frank relay available");
    t0 = clock_type::now();
    CHECK(e.client->set_peer_transport_mode(group.c_str(), "Frank",
                                            aoo::net::PEER_TRANSPORT_RELAY) == 1,
          "set RELAY mode from start");
    CHECK(e.wait_for([&] {
              return e.join_count >= 1 && e.last_join_relay_id != 0;
          }, 1.0), "Eve relay JOIN_EVENT within 1s");
    CHECK(f.wait_for([&] {
              return f.join_count >= 1 && f.last_join_relay_id != 0;
          }, 1.0), "Frank relay JOIN_EVENT within 1s");
    double forced_relay = seconds_since(t0);
    CHECK(e.last_join_relay_id != 0 && f.last_join_relay_id != 0,
          "forced relay ids non-zero");
    std::cout << "PASS 5: forced RELAY from start in " << forced_relay << "s\n";

    e.stop();
    f.stop();

    // ---------------------------------------------------------------
    // 6. RELAY -> DIRECT (blocked/timeout) -> AUTO recovery
    // ---------------------------------------------------------------
    Node g, h;
    g.drop_peer_packets.store(true);
    h.drop_peer_packets.store(true);
    CHECK(g.start("Grace", server_port), "Grace start/connect");
    CHECK(h.start("Henry", server_port), "Henry start/connect");
    CHECK(g.join_group(group), "Grace join");
    CHECK(h.join_group(group), "Henry join");
    CHECK(g.wait_for([&] { return g.prejoin_count >= 1; }, 3.0),
          "Grace prejoin event");
    CHECK(h.wait_for([&] { return h.prejoin_count >= 1; }, 3.0),
          "Henry prejoin event");
    CHECK(g.wait_relay_available(group.c_str(), "Henry", 3.0),
          "Grace relay available");
    CHECK(h.wait_relay_available(group.c_str(), "Grace", 3.0),
          "Henry relay available");
    CHECK(g.client->set_peer_transport_mode(group.c_str(), "Henry",
                                            aoo::net::PEER_TRANSPORT_RELAY) == 1,
          "Grace set RELAY");
    CHECK(g.wait_for([&] {
              return g.join_count >= 1 && g.last_join_relay_id != 0;
          }, 1.0), "Grace relayed before switch");
    CHECK(h.wait_for([&] {
              return h.join_count >= 1 && h.last_join_relay_id != 0;
          }, 1.0), "Henry relayed before switch");

    // Force DIRECT while direct UDP is blocked -> both time out.
    CHECK(g.client->set_peer_transport_mode(group.c_str(), "Henry",
                                            aoo::net::PEER_TRANSPORT_DIRECT) == 1,
          "Grace set DIRECT (blocked)");
    CHECK(g.wait_for([&] { return g.joinfail_count >= 1; }, 7.0),
          "Grace JOINFAIL after direct switch");
    CHECK(h.wait_for([&] { return h.joinfail_count >= 1; }, 7.0),
          "Henry JOINFAIL after direct switch");

    // Peer A switches back to AUTO; peer B must be unblocked via value 7/8
    // and both must recover through the legacy relay fallback.
    int g_before = g.join_count;
    int h_before = h.join_count;
    t0 = clock_type::now();
    CHECK(g.client->set_peer_transport_mode(group.c_str(), "Henry",
                                            aoo::net::PEER_TRANSPORT_AUTO) == 1,
          "Grace set AUTO after timeout");
    CHECK(g.wait_for([&] {
              return g.join_count > g_before && g.last_join_relay_id != 0;
          }, 8.0), "Grace recovered via RELAY after AUTO");
    CHECK(h.wait_for([&] {
              return h.join_count > h_before && h.last_join_relay_id != 0;
          }, 8.0), "Henry recovered via RELAY after AUTO");
    double auto_recovery = seconds_since(t0);
    CHECK(g.last_join_relay_id != 0 && h.last_join_relay_id != 0,
          "recovered relay ids non-zero");
    CHECK(g.client->get_peer_transport_mode(group.c_str(), "Henry")
              == aoo::net::PEER_TRANSPORT_AUTO, "Grace mode AUTO after recovery");
    CHECK(h.client->get_peer_transport_mode(group.c_str(), "Grace")
              == aoo::net::PEER_TRANSPORT_AUTO, "Henry mode AUTO after recovery");
    std::cout << "PASS 6: RELAY -> DIRECT(timeout) -> AUTO recovered via RELAY in "
              << auto_recovery << "s\n";

    g.stop();
    h.stop();

    server->quit();
    server_thread.join();

    std::cout << "ALL TRANSPORT MODE TESTS PASSED\n";
    return 0;
}
