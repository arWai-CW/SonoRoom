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

#include <arpa/inet.h>
#include <errno.h>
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

} // namespace

int main()
{
    bool ok = true;
    ok &= test_connection_limit();
    ok &= test_unauthenticated_timeout();
    ok &= test_authenticated_clients_survive_timeout();
    ok &= test_high_connection_default_limit_and_fast_quit();
    if (!ok) {
        std::cerr << "AOO SERVER LIMITS TESTS FAILED\n";
        return 1;
    }
    std::cout << "ALL AOO SERVER LIMITS TESTS PASSED\n";
    return 0;
}
