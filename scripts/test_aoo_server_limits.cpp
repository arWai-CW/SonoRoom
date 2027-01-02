// Standalone regression test for AOO server connection limits, unauthenticated
// client timeout cleanup, vector-based event polling (no alloca), and fast quit().
//
// Build (from repo root):
//   clang++ -std=c++17 -O1 -DAOO_STATIC -DUSE_CODEC_OPUS=0 -DAOO_TIMEFILTER_CHECK=0 \
//     -Ideps/aoo/lib -Ideps/aoo/lib/src -Ideps/aoo/deps \
//     scripts/test_aoo_server_limits.cpp \
//     deps/aoo/lib/src/client.cpp deps/aoo/lib/src/server.cpp \
//     deps/aoo/lib/src/net_utils.cpp deps/aoo/lib/src/time.cpp \
//     deps/aoo/lib/src/common.cpp deps/aoo/lib/src/sync.cpp \
//     deps/aoo/lib/src/codec_pcm.cpp \
//     deps/aoo/deps/oscpack/osc/OscOutboundPacketStream.cpp \
//     deps/aoo/deps/oscpack/osc/OscReceivedElements.cpp \
//     deps/aoo/deps/oscpack/osc/OscTypes.cpp \
//     deps/aoo/deps/oscpack/osc/OscPrintReceivedElements.cpp \
//     deps/aoo/deps/md5/md5.c \
//     -lpthread -o /tmp/test_aoo_server_limits

#include "aoo/aoo_net.h"
#include "aoo/aoo_net.hpp"
#include "server.hpp"

#include "oscpack/osc/OscOutboundPacketStream.h"
#include "oscpack/osc/OscReceivedElements.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{

using clock_type = std::chrono::steady_clock;

int pick_free_port()
{
    for (int attempt = 0; attempt < 32; ++attempt) {
        int tcp_fd = ::socket(AF_INET, SOCK_STREAM, 0);
        int udp_fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (tcp_fd < 0 || udp_fd < 0) {
            if (tcp_fd >= 0)
                ::close(tcp_fd);
            if (udp_fd >= 0)
                ::close(udp_fd);
            return -1;
        }
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sa.sin_port = 0;
        if (::bind(tcp_fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) == 0) {
            socklen_t len = sizeof(sa);
            if (::getsockname(tcp_fd, reinterpret_cast<sockaddr*>(&sa), &len) == 0) {
                int port = ntohs(sa.sin_port);
                if (::bind(udp_fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) == 0) {
                    ::close(tcp_fd);
                    ::close(udp_fd);
                    return port;
                }
            }
        }
        ::close(tcp_fd);
        ::close(udp_fd);
    }
    return -1;
}

int connect_tcp_loopback(int port)
{
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons(static_cast<uint16_t>(port));
    if (::connect(fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

bool wait_for_peer_close(int fd, int timeout_ms)
{
    const auto deadline = clock_type::now() + std::chrono::milliseconds(timeout_ms);
    while (clock_type::now() < deadline) {
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock_type::now()).count();
        struct pollfd pfd {
        };
        pfd.fd = fd;
        pfd.events = POLLIN;
        int r = ::poll(&pfd, 1, static_cast<int>(remaining > 0 ? remaining : 1));
        if (r > 0) {
            char buf[64];
            ssize_t n = ::recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
            if (n == 0)
                return true;
            if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
                return true;
        }
    }
    return false;
}

template <typename Pred> bool wait_until(Pred&& pred, int timeout_ms)
{
    const auto deadline = clock_type::now() + std::chrono::milliseconds(timeout_ms);
    while (clock_type::now() < deadline) {
        if (pred())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return pred();
}

// ---- Raw SLIP/OSC helpers for hostile-client regression tests ----

using ByteBuffer = std::vector<uint8_t>;

ByteBuffer slip_frame(const char* data, size_t size)
{
    constexpr uint8_t kEnd = 0xC0;
    constexpr uint8_t kEsc = 0xDB;
    constexpr uint8_t kEscEnd = 0xDC;
    constexpr uint8_t kEscEsc = 0xDD;
    ByteBuffer out;
    out.reserve(size + 2);
    out.push_back(kEnd);
    for (size_t i = 0; i < size; ++i) {
        const uint8_t c = static_cast<uint8_t>(data[i]);
        if (c == kEnd) {
            out.push_back(kEsc);
            out.push_back(kEscEnd);
        } else if (c == kEsc) {
            out.push_back(kEsc);
            out.push_back(kEscEsc);
        } else {
            out.push_back(c);
        }
    }
    out.push_back(kEnd);
    return out;
}

template <typename Build> ByteBuffer osc_packet(Build&& build)
{
    // larger than AOO_MAXPACKETSIZE so tests can craft hostile packets
    char buf[8192];
    osc::OutboundPacketStream msg(buf, sizeof(buf));
    build(msg);
    msg << osc::EndMessage;
    return slip_frame(msg.Data(), static_cast<size_t>(msg.Size()));
}

ByteBuffer make_ping()
{
    return osc_packet([](osc::OutboundPacketStream& msg) { msg << osc::BeginMessage("/aoo/server/ping"); });
}

ByteBuffer make_login(const std::string& user, const std::string& pwd, const std::string& public_ip,
                      int32_t public_port, const std::string& local_ip, int32_t local_port)
{
    return osc_packet([&](osc::OutboundPacketStream& msg) {
        msg << osc::BeginMessage("/aoo/server/login") << user.c_str() << pwd.c_str() << public_ip.c_str() << public_port
            << local_ip.c_str() << local_port;
    });
}

ByteBuffer make_group_join(const std::string& name, const std::string& pwd, bool is_public)
{
    return osc_packet([&](osc::OutboundPacketStream& msg) {
        msg << osc::BeginMessage("/aoo/server/group/join") << name.c_str() << pwd.c_str() << is_public;
    });
}

ByteBuffer make_group_leave(const std::string& name)
{
    return osc_packet(
        [&](osc::OutboundPacketStream& msg) { msg << osc::BeginMessage("/aoo/server/group/leave") << name.c_str(); });
}

ByteBuffer make_group_public(bool watch)
{
    return osc_packet(
        [&](osc::OutboundPacketStream& msg) { msg << osc::BeginMessage("/aoo/server/group/public") << watch; });
}

ByteBuffer make_group_reverb(const std::string& name, int32_t operation)
{
    return osc_packet([&](osc::OutboundPacketStream& msg) {
        msg << osc::BeginMessage("/aoo/server/group/reverb") << name.c_str() << operation;
    });
}

struct RawReply {
    std::string pattern;
    std::vector<std::string> strings;
    int32_t result = 0;
};

bool decode_reply(const ByteBuffer& packet, RawReply& out)
{
    try {
        osc::ReceivedPacket parsed(reinterpret_cast<const char*>(packet.data()),
                                   static_cast<osc::osc_bundle_element_size_t>(packet.size()));
        osc::ReceivedMessage msg(parsed);
        out.pattern = msg.AddressPattern();
        out.strings.clear();
        out.result = 0;
        for (auto it = msg.ArgumentsBegin(); it != msg.ArgumentsEnd(); ++it) {
            if (it->IsString()) {
                out.strings.push_back(it->AsString());
            } else if (it->IsInt32()) {
                out.result = it->AsInt32();
            }
        }
        return true;
    } catch (const osc::Exception&) {
        return false;
    }
}

// Minimal SLIP-framed TCP connection for talking to the AOO server directly.
struct RawConn {
    int fd = -1;
    ByteBuffer rx;

    ~RawConn() { close(); }

    bool connect(int port)
    {
        fd = connect_tcp_loopback(port);
        return fd >= 0;
    }

    void close()
    {
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }

    bool send(const ByteBuffer& bytes)
    {
        size_t sent = 0;
        while (sent < bytes.size()) {
            const ssize_t n = ::send(fd, reinterpret_cast<const char*>(bytes.data()) + sent, bytes.size() - sent, 0);
            if (n > 0) {
                sent += static_cast<size_t>(n);
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                return false;
            }
        }
        return true;
    }

    bool pump(int timeout_ms)
    {
        if (fd < 0)
            return false;
        struct pollfd pfd {
        };
        pfd.fd = fd;
        pfd.events = POLLIN;
        if (::poll(&pfd, 1, timeout_ms) <= 0)
            return false;
        char buf[4096];
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0)
            return false;
        rx.insert(rx.end(), buf, buf + n);
        return true;
    }

    bool next_packet(ByteBuffer& packet)
    {
        packet.clear();
        size_t pos = 0;
        while (pos < rx.size() && rx[pos] == 0xC0)
            ++pos;
        bool escape = false;
        bool found = false;
        size_t consumed = 0;
        for (size_t i = pos; i < rx.size(); ++i) {
            const uint8_t c = rx[i];
            if (escape) {
                if (c == 0xDC) {
                    packet.push_back(0xC0);
                } else if (c == 0xDD) {
                    packet.push_back(0xDB);
                } else {
                    packet.push_back(c);
                }
                escape = false;
            } else if (c == 0xDB) {
                escape = true;
            } else if (c == 0xC0) {
                consumed = i + 1;
                found = true;
                break;
            } else {
                packet.push_back(c);
            }
        }
        if (!found)
            return false;
        rx.erase(rx.begin(), rx.begin() + static_cast<std::ptrdiff_t>(consumed));
        return true;
    }

    bool wait_for_reply(const std::string& pattern, RawReply& out, int timeout_ms)
    {
        const auto deadline = clock_type::now() + std::chrono::milliseconds(timeout_ms);
        for (;;) {
            ByteBuffer packet;
            while (next_packet(packet)) {
                RawReply reply;
                if (decode_reply(packet, reply) && reply.pattern == pattern) {
                    out = reply;
                    return true;
                }
            }
            const auto remaining =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock_type::now()).count();
            if (remaining <= 0 || !pump(static_cast<int>(remaining)))
                return false;
        }
    }
};

struct ServerGuard {
    aoo::net::iserver::pointer isrv;
    aoo::net::server* srv = nullptr;
    std::thread thread;
    int port = -1;

    bool start()
    {
        port = pick_free_port();
        if (port <= 0)
            return false;
        int32_t err = 0;
        isrv.reset(aoo::net::iserver::create(port, &err));
        if (!isrv)
            return false;
        srv = static_cast<aoo::net::server*>(isrv.get());
        thread = std::thread([this] { srv->run(); });
        return true;
    }

    double stop_and_measure_ms()
    {
        const auto t0 = clock_type::now();
        if (srv)
            srv->quit();
        if (thread.joinable())
            thread.join();
        const auto elapsed = std::chrono::duration<double, std::milli>(clock_type::now() - t0).count();
        isrv.reset();
        srv = nullptr;
        return elapsed;
    }

    ~ServerGuard()
    {
        if (srv)
            srv->quit();
        if (thread.joinable())
            thread.join();
    }
};

struct TestClient {
    int udp_fd = -1;
    int udp_port = 0;
    aoo::net::iclient::pointer client;
    std::thread run_thread;
    std::thread io_thread;
    std::atomic<bool> running{false};

    std::mutex mu;
    std::condition_variable cv;
    bool connected = false;
    bool joined = false;

    static int32_t send_fn(void* e, const char* data, int32_t size, void* raddr)
    {
        auto* self = static_cast<TestClient*>(e);
        return static_cast<int32_t>(::sendto(self->udp_fd, data, static_cast<size_t>(size), 0,
                                             static_cast<const sockaddr*>(raddr), sizeof(sockaddr_in)));
    }

    static int32_t event_cb(void* user, const aoo_event** events, int32_t n)
    {
        auto* self = static_cast<TestClient*>(user);
        {
            std::lock_guard<std::mutex> lock(self->mu);
            for (int32_t i = 0; i < n; ++i) {
                if (events[i]->type == AOONET_CLIENT_CONNECT_EVENT) {
                    const auto* ev = reinterpret_cast<const aoonet_client_event*>(events[i]);
                    self->connected = ev->result > 0;
                } else if (events[i]->type == AOONET_CLIENT_GROUP_JOIN_EVENT) {
                    const auto* ev = reinterpret_cast<const aoonet_client_group_event*>(events[i]);
                    self->joined = ev->result > 0;
                }
            }
        }
        self->cv.notify_all();
        return 1;
    }

    bool start()
    {
        udp_fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (udp_fd < 0)
            return false;
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sa.sin_port = 0;
        if (::bind(udp_fd, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) < 0)
            return false;
        socklen_t len = sizeof(sa);
        if (::getsockname(udp_fd, reinterpret_cast<sockaddr*>(&sa), &len) < 0)
            return false;
        udp_port = ntohs(sa.sin_port);

        client.reset(aoo::net::iclient::create(this, &TestClient::send_fn, udp_port));
        if (!client)
            return false;

        running.store(true);
        run_thread = std::thread([this] { client->run(); });
        io_thread = std::thread([this] {
            char buf[4096];
            while (running.load()) {
                struct pollfd pfd {
                };
                pfd.fd = udp_fd;
                pfd.events = POLLIN;
                if (::poll(&pfd, 1, 20) > 0 && (pfd.revents & POLLIN)) {
                    sockaddr_in src{};
                    socklen_t slen = sizeof(src);
                    ssize_t n = ::recvfrom(udp_fd, buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&src), &slen);
                    if (n > 0)
                        client->handle_message(buf, static_cast<int32_t>(n), &src);
                }
                client->send();
                client->handle_events(&TestClient::event_cb, this);
            }
        });
        return true;
    }

    bool login_and_join(int server_port, const char* user, const char* group)
    {
        client->connect("127.0.0.1", server_port, user, "");
        {
            std::unique_lock<std::mutex> lock(mu);
            if (!cv.wait_for(lock, std::chrono::seconds(3), [this] { return connected; }))
                return false;
        }
        client->group_join(group, "", false);
        {
            std::unique_lock<std::mutex> lock(mu);
            if (!cv.wait_for(lock, std::chrono::seconds(3), [this] { return joined; }))
                return false;
        }
        return true;
    }

    void stop()
    {
        running.store(false);
        if (io_thread.joinable())
            io_thread.join();
        if (client) {
            client->disconnect();
            client->quit();
        }
        if (run_thread.joinable())
            run_thread.join();
        client.reset();
        if (udp_fd >= 0) {
            ::close(udp_fd);
            udp_fd = -1;
        }
    }

    ~TestClient() { stop(); }
};

bool test_connection_limit()
{
    ServerGuard sg;
    if (!sg.start()) {
        std::cerr << "FAIL 1: could not start server\n";
        return false;
    }
    constexpr size_t kLimit = 8;
    sg.srv->set_max_clients(kLimit);
    sg.srv->set_login_timeout_ms(10000);

    std::vector<int> accepted;
    for (size_t i = 0; i < kLimit; ++i) {
        int fd = connect_tcp_loopback(sg.port);
        if (fd < 0) {
            std::cerr << "FAIL 1: connect failed at slot " << i << "\n";
            return false;
        }
        accepted.push_back(fd);
    }

    if (!wait_until([&] { return sg.srv->get_client_count() == static_cast<int32_t>(kLimit); }, 1000)) {
        std::cerr << "FAIL 1: expected " << kLimit << " clients, got " << sg.srv->get_client_count() << "\n";
        for (int fd : accepted)
            ::close(fd);
        return false;
    }

    std::vector<int> excess;
    for (int i = 0; i < 10; ++i) {
        int fd = connect_tcp_loopback(sg.port);
        if (fd >= 0)
            excess.push_back(fd);
    }

    for (size_t i = 0; i < excess.size(); ++i) {
        if (!wait_for_peer_close(excess[i], 1000)) {
            std::cerr << "FAIL 1: excess connection " << i << " was not immediately closed by server\n";
            for (int fd : excess)
                ::close(fd);
            for (int fd : accepted)
                ::close(fd);
            return false;
        }
        ::close(excess[i]);
    }

    if (sg.srv->get_client_count() > static_cast<int32_t>(kLimit)) {
        std::cerr << "FAIL 1: client_count exceeded limit: " << sg.srv->get_client_count() << "\n";
        for (int fd : accepted)
            ::close(fd);
        return false;
    }

    // Closing one accepted client frees a slot for a new connection.
    ::close(accepted.back());
    accepted.pop_back();
    if (!wait_until([&] { return sg.srv->get_client_count() == static_cast<int32_t>(kLimit - 1); }, 1000)) {
        std::cerr << "FAIL 1: server did not reap closed client\n";
        for (int fd : accepted)
            ::close(fd);
        return false;
    }

    int replacement = connect_tcp_loopback(sg.port);
    if (replacement < 0) {
        std::cerr << "FAIL 1: replacement connect failed\n";
        for (int fd : accepted)
            ::close(fd);
        return false;
    }
    if (!wait_until([&] { return sg.srv->get_client_count() == static_cast<int32_t>(kLimit); }, 1000)) {
        std::cerr << "FAIL 1: replacement client was not accepted\n";
        ::close(replacement);
        for (int fd : accepted)
            ::close(fd);
        return false;
    }

    ::close(replacement);
    for (int fd : accepted)
        ::close(fd);
    sg.stop_and_measure_ms();
    std::cout << "PASS 1: connection limit enforced and excess sockets rejected immediately\n";
    return true;
}

bool test_unauthenticated_timeout()
{
    ServerGuard sg;
    if (!sg.start()) {
        std::cerr << "FAIL 2: could not start server\n";
        return false;
    }
    sg.srv->set_login_timeout_ms(250);

    std::vector<int> idle;
    for (int i = 0; i < 6; ++i) {
        int fd = connect_tcp_loopback(sg.port);
        if (fd < 0) {
            std::cerr << "FAIL 2: connect failed\n";
            for (int f : idle)
                ::close(f);
            return false;
        }
        idle.push_back(fd);
    }

    if (!wait_until([&] { return sg.srv->get_client_count() == 6; }, 1000)) {
        std::cerr << "FAIL 2: idle clients not accepted\n";
        for (int f : idle)
            ::close(f);
        return false;
    }

    for (size_t i = 0; i < idle.size(); ++i) {
        if (!wait_for_peer_close(idle[i], 2000)) {
            std::cerr << "FAIL 2: unauthenticated idle client " << i << " was not timed out\n";
            for (int f : idle)
                ::close(f);
            return false;
        }
        ::close(idle[i]);
    }

    if (!wait_until([&] { return sg.srv->get_client_count() == 0; }, 1000)) {
        std::cerr << "FAIL 2: client_count did not return to 0 after timeout (got " << sg.srv->get_client_count()
                  << ")\n";
        return false;
    }

    sg.stop_and_measure_ms();
    std::cout << "PASS 2: unauthenticated idle connections reaped after login timeout\n";
    return true;
}

bool test_authenticated_clients_survive_timeout()
{
    ServerGuard sg;
    if (!sg.start()) {
        std::cerr << "FAIL 3: could not start server\n";
        return false;
    }
    sg.srv->set_login_timeout_ms(300);

    TestClient alice;
    TestClient bob;
    if (!alice.start() || !bob.start()) {
        std::cerr << "FAIL 3: failed to start test clients\n";
        return false;
    }
    if (!alice.login_and_join(sg.port, "Alice", "limits-room") || !bob.login_and_join(sg.port, "Bob", "limits-room")) {
        std::cerr << "FAIL 3: authenticated login/join failed\n";
        return false;
    }

    // Open unauthenticated idle sockets alongside authenticated clients.
    std::vector<int> idle;
    for (int i = 0; i < 4; ++i) {
        int fd = connect_tcp_loopback(sg.port);
        if (fd >= 0)
            idle.push_back(fd);
    }

    // Wait longer than login_timeout_ms; unauthenticated sockets must close while Alice & Bob stay.
    for (int fd : idle) {
        if (!wait_for_peer_close(fd, 2000)) {
            std::cerr << "FAIL 3: idle socket was not reaped\n";
            for (int f : idle)
                ::close(f);
            return false;
        }
        ::close(fd);
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    if (sg.srv->get_client_count() != 2 || sg.srv->get_user_count() != 2 || sg.srv->get_group_count() != 1) {
        std::cerr << "FAIL 3: authenticated clients affected (clients=" << sg.srv->get_client_count()
                  << ", users=" << sg.srv->get_user_count() << ", groups=" << sg.srv->get_group_count() << ")\n";
        return false;
    }

    alice.stop();
    bob.stop();
    sg.stop_and_measure_ms();
    std::cout << "PASS 3: authenticated clients remain active while unauthenticated sockets expire\n";
    return true;
}

bool test_high_connection_default_limit_and_fast_quit()
{
    ServerGuard sg;
    if (!sg.start()) {
        std::cerr << "FAIL 4: could not start server\n";
        return false;
    }
    const size_t default_limit = sg.srv->get_max_clients();
    if (default_limit != aoo::net::server::default_max_clients) {
        std::cerr << "FAIL 4: unexpected default_max_clients\n";
        return false;
    }

    std::vector<int> fds;
    fds.reserve(default_limit);
    for (size_t i = 0; i < default_limit; ++i) {
        int fd = connect_tcp_loopback(sg.port);
        if (fd < 0) {
            std::cerr << "FAIL 4: connect failed at " << i << "\n";
            for (int f : fds)
                ::close(f);
            return false;
        }
        fds.push_back(fd);
    }

    if (!wait_until([&] { return sg.srv->get_client_count() == static_cast<int32_t>(default_limit); }, 2000)) {
        std::cerr << "FAIL 4: expected " << default_limit << " active clients, got " << sg.srv->get_client_count()
                  << "\n";
        for (int f : fds)
            ::close(f);
        return false;
    }

    // Burst 16 excess connections and ensure all are rejected promptly without crashing/spinning.
    for (int i = 0; i < 16; ++i) {
        int fd = connect_tcp_loopback(sg.port);
        if (fd >= 0) {
            if (!wait_for_peer_close(fd, 1000)) {
                std::cerr << "FAIL 4: excess burst connection " << i << " not closed\n";
                ::close(fd);
                for (int f : fds)
                    ::close(f);
                return false;
            }
            ::close(fd);
        }
    }

    if (sg.srv->get_client_count() != static_cast<int32_t>(default_limit)) {
        std::cerr << "FAIL 4: client_count drifted to " << sg.srv->get_client_count() << "\n";
        for (int f : fds)
            ::close(f);
        return false;
    }

    const double quit_ms = sg.stop_and_measure_ms();
    for (int f : fds)
        ::close(f);

    if (quit_ms > 500.0) {
        std::cerr << "FAIL 4: server::quit() took too long (" << quit_ms << " ms)\n";
        return false;
    }

    std::cout << "PASS 4: default limit (" << default_limit << ") stable under burst and quit() woke in " << quit_ms
              << " ms\n";
    return true;
}

// Regression (sono-06): a watcher disconnects while a public room is created in
// the same poll() cycle. user::on_close() nulls endpoint, but the user stays in
// users_ until server::update() runs; on_public_group_modified() used to
// dereference the null endpoint and crash the server.
bool test_public_group_broadcast_after_watcher_disconnects()
{
    ServerGuard sg;
    if (!sg.start()) {
        std::cerr << "FAIL 5: could not start server\n";
        return false;
    }
    sg.srv->set_login_timeout_ms(10000);

    constexpr int kIterations = 24;
    for (int iter = 0; iter < kIterations; ++iter) {
        const std::string watcher = "watcher_" + std::to_string(iter);
        const std::string joiner = "joiner_" + std::to_string(iter);
        const std::string room = "pub_room_" + std::to_string(iter);
        const int32_t port_base = 20000 + iter;

        RawConn cA;
        RawConn cB;
        RawConn spammer;
        if (!cA.connect(sg.port) || !cB.connect(sg.port) || !spammer.connect(sg.port)) {
            std::cerr << "FAIL 5: connect failed at iteration " << iter << "\n";
            return false;
        }

        RawReply reply;
        // cA logs in and subscribes to the public group list.
        if (!cA.send(make_login(watcher, "", "127.0.0.1", port_base, "127.0.0.1", port_base)) ||
            !cA.wait_for_reply("/aoo/client/login", reply, 3000) || reply.result != 1 ||
            !cA.send(make_group_public(true)) || !cA.wait_for_reply("/aoo/client/group/public", reply, 3000)) {
            std::cerr << "FAIL 5: watcher setup failed at iteration " << iter << "\n";
            return false;
        }

        // cB logs in; it will create and join a public room below.
        if (!cB.send(make_login(joiner, "", "127.0.0.1", port_base + 1, "127.0.0.1", port_base + 1)) ||
            !cB.wait_for_reply("/aoo/client/login", reply, 3000) || reply.result != 1) {
            std::cerr << "FAIL 5: joiner login failed at iteration " << iter << "\n";
            return false;
        }

        // Keep the server busy draining a ping burst from the highest-index
        // client so that cA's EOF and cB's public group join are both pending
        // on the next poll(): cA (lower fd index) is processed first, its
        // endpoint becomes null in user::on_close, then cB's join broadcasts
        // the public group add to users_ while cA is still listed there.
        ByteBuffer burst;
        const ByteBuffer ping = make_ping();
        burst.reserve(ping.size() * 1024);
        for (int i = 0; i < 1024; ++i)
            burst.insert(burst.end(), ping.begin(), ping.end());
        if (!spammer.send(burst)) {
            std::cerr << "FAIL 5: spammer burst failed at iteration " << iter << "\n";
            return false;
        }
        cA.close();
        if (!cB.send(make_group_join(room, "", true))) {
            std::cerr << "FAIL 5: joiner request failed at iteration " << iter << "\n";
            return false;
        }

        reply = RawReply();
        if (!cB.wait_for_reply("/aoo/client/group/join", reply, 5000)) {
            std::cerr << "FAIL 5: server did not answer group/join at iteration " << iter << " (server crashed?)\n";
            return false;
        }
        if (reply.result != 1) {
            std::cerr << "FAIL 5: group/join rejected at iteration " << iter << "\n";
            return false;
        }

        cB.close();
        spammer.close();
        if (!wait_until([&] { return sg.srv->get_client_count() == 0; }, 3000)) {
            std::cerr << "FAIL 5: server did not reap clients after iteration " << iter << "\n";
            return false;
        }
    }

    sg.stop_and_measure_ms();
    std::cout << "PASS 5: public group broadcasts skip endpoints closed in the same poll cycle\n";
    return true;
}

// Regression (sono-07): overlong names/passwords/addresses used to overflow the
// outbound OSC packet buffer (osc::OutOfBufferMemoryException escaping into
// wait_for_event and aborting the server) or get echoed back untruncated.
bool test_overlong_names_are_rejected()
{
    ServerGuard sg;
    if (!sg.start()) {
        std::cerr << "FAIL 6: could not start server\n";
        return false;
    }
    sg.srv->set_login_timeout_ms(10000);

    auto fail = [](const char* what) {
        std::cerr << "FAIL 6: " << what << "\n";
        return false;
    };

    // Overlong user name: rejected, no user created.
    {
        RawConn c;
        RawReply reply;
        if (!c.connect(sg.port) ||
            !c.send(make_login(std::string(300, 'u'), "", "127.0.0.1", 31000, "127.0.0.1", 31000)))
            return fail("connect/send failed (long username)");
        if (!c.wait_for_reply("/aoo/client/login", reply, 3000))
            return fail("no login reply for overlong username");
        if (reply.result != 0 || reply.strings.empty() || reply.strings[0] != "name too long")
            return fail("overlong username was not rejected with 'name too long'");
        if (sg.srv->get_user_count() != 0)
            return fail("overlong username created a user");
        c.close();
    }

    // Overlong password: rejected.
    {
        RawConn c;
        RawReply reply;
        if (!c.connect(sg.port) ||
            !c.send(make_login("pwd_user", std::string(300, 'p'), "127.0.0.1", 31001, "127.0.0.1", 31001)))
            return fail("connect/send failed (long password)");
        if (!c.wait_for_reply("/aoo/client/login", reply, 3000))
            return fail("no login reply for overlong password");
        if (reply.result != 0 || reply.strings.empty() || reply.strings[0] != "password too long")
            return fail("overlong password was not rejected with 'password too long'");
        c.close();
    }

    // Overlong address string: rejected.
    {
        RawConn c;
        RawReply reply;
        if (!c.connect(sg.port) || !c.send(make_login("ip_user", "", std::string(300, '7'), 31002, "127.0.0.1", 31002)))
            return fail("connect/send failed (long address)");
        if (!c.wait_for_reply("/aoo/client/login", reply, 3000))
            return fail("no login reply for overlong address");
        if (reply.result != 0 || reply.strings.empty() || reply.strings[0] != "invalid address")
            return fail("overlong address was not rejected with 'invalid address'");
        c.close();
    }

    // A 4056 byte group name makes the outbound public group notification
    // exceed AOO_MAXPACKETSIZE. Before the length cap the serializer threw and
    // the exception escaped the disconnect handler, aborting the server.
    {
        RawConn c;
        RawReply reply;
        if (!c.connect(sg.port) || !c.send(make_login("alice_long", "", "127.0.0.1", 31003, "127.0.0.1", 31003)) ||
            !c.wait_for_reply("/aoo/client/login", reply, 3000) || reply.result != 1)
            return fail("long-name client could not log in");

        const ByteBuffer join_public = make_group_join(std::string(4056, 'a'), "", true);
        if (!c.send(join_public) || !c.wait_for_reply("/aoo/client/group/join", reply, 3000))
            return fail("no reply to overlong public group join");
        if (reply.result != 0 || reply.strings.size() < 2 || reply.strings[1] != "name too long")
            return fail("overlong public group name was not rejected with 'name too long'");
        if (reply.strings.empty() || reply.strings[0].size() > aoo::net::server::max_name_length)
            return fail("overlong group name was echoed back untruncated");
        if (sg.srv->get_group_count() != 0)
            return fail("overlong group name created a group");

        reply = RawReply();
        if (!c.send(make_group_join(std::string(4056, 'b'), "", false)) ||
            !c.wait_for_reply("/aoo/client/group/join", reply, 3000))
            return fail("no reply to overlong private group join");
        if (reply.result != 0 || reply.strings.size() < 2 || reply.strings[1] != "name too long")
            return fail("overlong private group name was not rejected with 'name too long'");

        reply = RawReply();
        if (!c.send(make_group_leave(std::string(4056, 'c'))) ||
            !c.wait_for_reply("/aoo/client/group/leave", reply, 3000))
            return fail("no reply to overlong group leave");
        if (reply.result != 0 || reply.strings.size() < 2 || reply.strings[1] != "name too long")
            return fail("overlong group leave name was not rejected with 'name too long'");
        if (reply.strings.empty() || reply.strings[0].size() > aoo::net::server::max_name_length)
            return fail("overlong leave name was echoed back untruncated");

        // Overlong reverb request (no reply expected) must be ignored safely.
        if (!c.send(make_group_reverb(std::string(4056, 'd'), 1)))
            return fail("could not send overlong reverb request");

        // Disconnect: previously this aborted the server process.
        c.close();
    }

    // The server must still be alive and answer a fresh client.
    {
        RawConn c;
        RawReply reply;
        if (!c.connect(sg.port) || !c.send(make_ping()))
            return fail("server died after hostile input (could not connect/ping)");
        if (!c.wait_for_reply("/aoo/client/ping", reply, 3000))
            return fail("server died after hostile input (no ping reply)");
        c.close();
    }

    // A group name exactly at max_name_length is still accepted.
    {
        RawConn c;
        RawReply reply;
        const std::string max_name(aoo::net::server::max_name_length, 'z');
        if (!c.connect(sg.port) || !c.send(make_login("boundary_user", "", "127.0.0.1", 31004, "127.0.0.1", 31004)) ||
            !c.wait_for_reply("/aoo/client/login", reply, 3000) || reply.result != 1 ||
            !c.send(make_group_join(max_name, "", false)) || !c.wait_for_reply("/aoo/client/group/join", reply, 3000))
            return fail("boundary-length group join failed");
        if (reply.result != 1)
            return fail("group name at max_name_length was rejected");
        reply = RawReply();
        if (!c.send(make_group_leave(max_name)) || !c.wait_for_reply("/aoo/client/group/leave", reply, 3000) ||
            reply.result != 1)
            return fail("boundary-length group leave failed");
        c.close();
    }

    if (!wait_until(
            [&] {
                return sg.srv->get_client_count() == 0 && sg.srv->get_user_count() == 0 &&
                       sg.srv->get_group_count() == 0;
            },
            3000))
        return fail("server state did not drain after clients disconnected");

    sg.stop_and_measure_ms();
    std::cout << "PASS 6: overlong names/passwords/addresses rejected, notifications exception-safe\n";
    return true;
}

} // namespace

int main()
{
    bool ok = true;
    ok &= test_connection_limit();
    ok &= test_unauthenticated_timeout();
    ok &= test_authenticated_clients_survive_timeout();
    ok &= test_high_connection_default_limit_and_fast_quit();
    ok &= test_public_group_broadcast_after_watcher_disconnects();
    ok &= test_overlong_names_are_rejected();
    if (!ok) {
        std::cerr << "AOO SERVER LIMITS TESTS FAILED\n";
        return 1;
    }
    std::cout << "ALL AOO SERVER LIMITS TESTS PASSED\n";
    return 0;
}
