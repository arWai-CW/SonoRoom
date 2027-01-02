/* Copyright (c) 2010-Now Christof Ressi, Winfried Ritsch and others.
 * For information on usage and redistribution, and for a DISCLAIMER OF ALL
 * WARRANTIES, see the file, "LICENSE.txt," in this distribution.  */

#pragma once

#include "aoo/aoo_net.hpp"
#include "aoo/aoo_utils.hpp"

#include "lockfree.hpp"
#include "net_utils.hpp"
#include "SLIP.hpp"

#include "oscpack/osc/OscOutboundPacketStream.h"
#include "oscpack/osc/OscReceivedElements.h"

#include <atomic>
#include <chrono>
#include <memory.h>
#include <unordered_map>
#include <vector>
#include <random>

namespace aoo {
namespace net {

class server;

struct user;
using user_list = std::vector<std::shared_ptr<user>>;

struct group;
using group_list = std::vector<std::shared_ptr<group>>;


class client_endpoint {
    server *server_;
    friend class server;
public:
    client_endpoint(server &s, int sock, const ip_address& addr);
    ~client_endpoint();

    void close(bool notify=true);

    bool is_active() const { return socket >= 0; }

    bool is_authenticated() const { return user_ != nullptr; }

    std::chrono::steady_clock::time_point created_at() const { return created_at_; }

    void send_message(const char *msg, int32_t);

    bool receive_data();

    int socket = -1;
#ifdef _WIN32
    HANDLE event;
#endif
    ip_address public_address;
    ip_address local_address;
    int64_t token;
private:
    std::shared_ptr<user> user_;
    ip_address addr_;
    int64_t relay_id_ = 0;
    int64_t relay_key_1_ = 0;
    int64_t relay_key_2_ = 0;
    int64_t relay_challenge_ = 0;
    ip_address relay_candidate_;
    ip_address relay_address_;
    bool relay_registered_ = false;
    double relay_input_budget_ = 0;
    double relay_budget_time_ = 0;

    bool consume_relay_budget(int32_t size);

    void ensure_send_buffer();
    void ensure_recv_buffer();

    std::chrono::steady_clock::time_point created_at_;
    SLIP sendbuffer_;
    SLIP recvbuffer_;
    bool sendbuffer_ready_ = false;
    bool recvbuffer_ready_ = false;
    std::vector<uint8_t> pending_send_data_;

    void handle_message(const osc::ReceivedMessage& msg);

    void handle_ping(const osc::ReceivedMessage& msg);

    void handle_login(const osc::ReceivedMessage& msg);

    void handle_group_join(const osc::ReceivedMessage& msg);

    void handle_group_leave(const osc::ReceivedMessage& msg);
    void handle_group_reverb(const osc::ReceivedMessage& msg);

    void handle_group_public(const osc::ReceivedMessage& msg);
};

struct user {
    user(const std::string& _name, const std::string& _pwd)
        : name(_name), password(_pwd){}
    ~user() { LOG_VERBOSE("removed user " << name); }

    const std::string name;
    const std::string password;
    client_endpoint *endpoint = nullptr;
    bool watch_public_groups = false;
    bool watch_reverb = false;
    
    bool is_active() const { return endpoint != nullptr; }

    void on_close(server& s);

    bool add_group(std::shared_ptr<group> grp);

    bool remove_group(const group& grp);

    int32_t num_groups() const { return (int32_t) groups_.size(); }

    const group_list& groups() { return groups_; }
private:
    group_list groups_;
};

struct group {
    group(const std::string& _name, const std::string& _pwd, bool _ispublic=false)
        : name(_name), password(_pwd), is_public(_ispublic) {}
    ~group() { LOG_VERBOSE("removed group " << name); }

    const std::string name;
    const std::string password;
    const bool is_public;
    std::string reverb_host;

    bool add_user(std::shared_ptr<user> usr);

    bool remove_user(const user& usr);

    int32_t num_users() const { return (int32_t)users_.size(); }

    const user_list& users() { return users_; }
private:
    user_list users_;
};

class server final : public iserver {
public:
    enum class error {
        none,
        wrong_password,
        permission_denied,
        access_denied,
        name_too_long,
        password_too_long
    };

    static std::string error_to_string(error e);

    struct icommand {
        virtual ~icommand(){}
        virtual void perform(server&) = 0;
    };

    struct ievent {
        virtual ~ievent(){}

        union {
            aoo_event event_;
            aoonet_server_event server_event_;
            aoonet_server_user_event user_event_;
            aoonet_server_group_event group_event_;
        };
    };

    server(int tcpsocket, int udpsocket);
    ~server();

#ifdef _WIN32
    static constexpr size_t max_supported_clients = MAXIMUM_WAIT_OBJECTS - 3;
    static constexpr size_t default_max_clients = max_supported_clients;
#else
    static constexpr size_t default_max_clients = 64;
#endif
    static constexpr int32_t default_login_timeout_ms = 10000;
    static constexpr int32_t default_poll_timeout_ms = 1000;

    // Hard upper limits for client-supplied strings. They are far below
    // AOO_MAXPACKETSIZE so that outbound OSC notifications (which echo user,
    // group and address strings) always fit into the 4096 byte packet buffers.
    static constexpr size_t max_name_length = 256;
    static constexpr size_t max_password_length = 256;
    static constexpr size_t max_host_length = 64;

    void set_max_clients(size_t max_clients);
    size_t get_max_clients() const { return max_clients_.load(std::memory_order_acquire); }

    void set_login_timeout_ms(int32_t timeout_ms);
    int32_t get_login_timeout_ms() const { return login_timeout_ms_.load(std::memory_order_acquire); }

    int32_t get_client_count() const { return client_count_.load(std::memory_order_acquire); }

    int32_t run() override;

    int32_t quit() override;

    int32_t events_available() override;

    int32_t handle_events(aoo_eventhandler fn, void *user) override;

    std::shared_ptr<user> get_user(const std::string& name,
                                   const std::string& pwd, error& e);

    std::shared_ptr<user> find_user(const std::string& name);

    std::shared_ptr<group> get_group(const std::string& name,
                                     const std::string& pwd, bool is_public, error& e);

    std::shared_ptr<group> find_group(const std::string& name);

    int32_t get_group_count() const override;
    int32_t get_user_count() const override;

    
    void on_user_joined(user& usr);

    void on_user_left(user& usr);

    void on_user_joined_group(user& usr, group& grp);

    void on_user_left_group(user& usr, group& grp);
    void send_group_reverb(group& grp, user* recipient = nullptr);

    void on_user_wants_public_groups(user& usr);

    void on_public_group_modified(group& grp);
    void on_public_group_removed(group& grp);


private:
    int tcpsocket_;
    int udpsocket_;
#ifdef _WIN32
    HANDLE tcpevent_;
    HANDLE udpevent_;
    std::vector<HANDLE> wait_events_;
#else
    std::vector<struct pollfd> poll_fds_;
#endif
    std::atomic<size_t> max_clients_{default_max_clients};
    std::atomic<int32_t> login_timeout_ms_{default_login_timeout_ms};
    std::atomic<int32_t> client_count_{0};
    std::vector<std::unique_ptr<client_endpoint>> clients_;
    user_list users_;
    group_list groups_;
    // queues
    lockfree::queue<std::unique_ptr<icommand>> commands_;
    lockfree::queue<std::unique_ptr<ievent>> events_;
    void push_event(std::unique_ptr<ievent> e){
        if (events_.write_available()){
            events_.write(std::move(e));
        }
    }
    // deferred server::update() request (set from handlers that can prune
    // empty public groups while clients_/users_/groups_ are being iterated)
    bool update_pending_{false};

    // signal
    std::atomic<bool> quit_{false};
#ifdef _WIN32
    HANDLE waitevent_ = 0;
#else
    int waitpipe_[2];
#endif

    void wait_for_event();

    bool expire_unauthenticated_clients();

    void update();

    void receive_udp();

    void send_udp_message(const char *msg, int32_t size,
                          const ip_address& addr);

    void handle_udp_message(const osc::ReceivedMessage& msg, int onset,
                            const ip_address& addr);

    void handle_relay_message(const osc::ReceivedMessage& msg, const char *pattern,
                              const ip_address& addr);

    void signal();

    /*/////////////////// events //////////////////////*/

    struct event : ievent
    {
        event(int32_t type, int32_t result,
                     const char * errmsg = 0);
        ~event();
    };

    struct user_event : ievent
    {
        user_event(int32_t type, const char *name);
        ~user_event();
    };

    struct group_event : ievent
    {
        group_event(int32_t type,
                    const char *group, const char *user);
        ~group_event();
    };
};

} // net
} // aoo
