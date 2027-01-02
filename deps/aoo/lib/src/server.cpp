/* Copyright (c) 2010-Now Christof Ressi, Winfried Ritsch and others.
 * For information on usage and redistribution, and for a DISCLAIMER OF ALL
 * WARRANTIES, see the file, "LICENSE.txt," in this distribution.  */

#include "server.hpp"
#include "relay_protocol.hpp"

#include <functional>
#include <algorithm>
#include <chrono>
#include <random>

#define AOONET_MSG_CLIENT_PING \
    AOO_MSG_DOMAIN AOONET_MSG_CLIENT AOONET_MSG_PING

#define AOONET_MSG_CLIENT_LOGIN \
    AOO_MSG_DOMAIN AOONET_MSG_CLIENT AOONET_MSG_LOGIN

#define AOONET_MSG_CLIENT_REPLY \
    AOO_MSG_DOMAIN AOONET_MSG_CLIENT AOONET_MSG_REPLY

#define AOONET_MSG_CLIENT_GROUP_PUBLIC \
    AOO_MSG_DOMAIN AOONET_MSG_CLIENT AOONET_MSG_GROUP AOONET_MSG_PUBLIC

#define AOONET_MSG_CLIENT_GROUP_PUBLIC_ADD \
    AOO_MSG_DOMAIN AOONET_MSG_CLIENT AOONET_MSG_GROUP AOONET_MSG_PUBLIC AOONET_MSG_ADD

#define AOONET_MSG_CLIENT_GROUP_PUBLIC_DEL \
    AOO_MSG_DOMAIN AOONET_MSG_CLIENT AOONET_MSG_GROUP AOONET_MSG_PUBLIC AOONET_MSG_DEL


#define AOONET_MSG_CLIENT_GROUP_JOIN \
    AOO_MSG_DOMAIN AOONET_MSG_CLIENT AOONET_MSG_GROUP AOONET_MSG_JOIN

#define AOONET_MSG_CLIENT_GROUP_LEAVE \
    AOO_MSG_DOMAIN AOONET_MSG_CLIENT AOONET_MSG_GROUP AOONET_MSG_LEAVE

#define AOONET_MSG_CLIENT_PEER_JOIN \
    AOO_MSG_DOMAIN AOONET_MSG_CLIENT AOONET_MSG_PEER AOONET_MSG_JOIN

#define AOONET_MSG_CLIENT_PEER_LEAVE \
    AOO_MSG_DOMAIN AOONET_MSG_CLIENT AOONET_MSG_PEER AOONET_MSG_LEAVE

#define AOONET_MSG_GROUP_JOIN \
    AOONET_MSG_GROUP AOONET_MSG_JOIN

#define AOONET_MSG_GROUP_LEAVE \
    AOONET_MSG_GROUP AOONET_MSG_LEAVE

#define AOONET_MSG_GROUP_PUBLIC \
    AOONET_MSG_GROUP AOONET_MSG_PUBLIC


namespace aoo {
namespace net {

char * copy_string(const char * s);

static int64_t relay_nonce(){
    static thread_local std::random_device random;
    return std::uniform_int_distribution<int64_t>(1)(random);
}

} // net
} // aoo

/*//////////////////// AoO server /////////////////////*/

aoonet_server * aoonet_server_new(int port, int32_t *err) {
    int val = 0;

    // make 'any' address
    sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = INADDR_ANY;
    sa.sin_port = htons(port);

    // create and bind UDP socket
    int udpsocket = socket(AF_INET, SOCK_DGRAM, 0);
    if (udpsocket < 0){
        *err = aoo::net::socket_errno();
        LOG_ERROR("aoo_server: couldn't create UDP socket (" << *err << ")");
        return nullptr;
    }

    // set non-blocking
    // (this is not necessary on Windows, because WSAEventSelect will do it automatically)
#ifndef _WIN32
    val = 1;
    if (ioctl(udpsocket, FIONBIO, (char *)&val) < 0){
        *err = aoo::net::socket_errno();
        LOG_ERROR("aoo_server: couldn't set socket to non-blocking (" << *err << ")");
        aoo::net::socket_close(udpsocket);
        return nullptr;
    }
#endif

    if (bind(udpsocket, (sockaddr *)&sa, sizeof(sa)) < 0){
        *err = aoo::net::socket_errno();
        LOG_ERROR("aoo_server: couldn't bind UDP socket (" << *err << ")");
        aoo::net::socket_close(udpsocket);
        return nullptr;
    }

    // create TCP socket
    int tcpsocket = socket(AF_INET, SOCK_STREAM, 0);
    if (tcpsocket < 0){
        *err = aoo::net::socket_errno();
        LOG_ERROR("aoo_server: couldn't create TCP socket (" << *err << ")");
        aoo::net::socket_close(udpsocket);
        return nullptr;
    }

    // set SO_REUSEADDR
    val = 1;
    if (setsockopt(tcpsocket, SOL_SOCKET, SO_REUSEADDR,
                      (char *)&val, sizeof(val)) < 0)
    {
        *err = aoo::net::socket_errno();
        LOG_ERROR("aoo_server: couldn't set SO_REUSEADDR (" << *err << ")");
        aoo::net::socket_close(tcpsocket);
        aoo::net::socket_close(udpsocket);
        return nullptr;
    }

    // set TCP_NODELAY
    val = 1;
    if (setsockopt(tcpsocket, IPPROTO_TCP, TCP_NODELAY, (char *)&val, sizeof(val)) < 0){
        LOG_WARNING("aoo_server: couldn't set TCP_NODELAY");
        // ignore
    }

    // set non-blocking
    // (this is not necessary on Windows, because WSAEventSelect will do it automatically)
#ifndef _WIN32
    val = 1;
    if (ioctl(tcpsocket, FIONBIO, (char *)&val) < 0){
        *err = aoo::net::socket_errno();
        LOG_ERROR("aoo_server: couldn't set socket to non-blocking (" << *err << ")");
        aoo::net::socket_close(tcpsocket);
        aoo::net::socket_close(udpsocket);
        return nullptr;
    }
#endif

    // bind TCP socket
    if (bind(tcpsocket, (sockaddr *)&sa, sizeof(sa)) < 0){
        *err = aoo::net::socket_errno();
        LOG_ERROR("aoo_server: couldn't bind TCP socket (" << *err << ")");
        aoo::net::socket_close(tcpsocket);
        aoo::net::socket_close(udpsocket);
        return nullptr;
    }

    // listen
    if (listen(tcpsocket, 32) < 0){
        *err = aoo::net::socket_errno();
        LOG_ERROR("aoo_server: listen() failed (" << *err << ")");
        aoo::net::socket_close(tcpsocket);
        aoo::net::socket_close(udpsocket);
        return nullptr;
    }

    return new aoo::net::server(tcpsocket, udpsocket);
}

aoo::net::server::server(int tcpsocket, int udpsocket)
    : tcpsocket_(tcpsocket), udpsocket_(udpsocket)
{
#ifdef _WIN32
    waitevent_ = CreateEvent(NULL, FALSE, FALSE, NULL);
    tcpevent_ = WSACreateEvent();
    udpevent_ = WSACreateEvent();
    WSAEventSelect(tcpsocket_, tcpevent_, FD_ACCEPT);
    WSAEventSelect(udpsocket_, udpevent_, FD_READ | FD_WRITE);
#else
    if (pipe(waitpipe_) != 0){
        // TODO handle error
    }
#endif
    commands_.resize(256, 1);
    events_.resize(256, 1);
}

void aoonet_server_free(aoonet_server *server){
    // cast to correct type because base class
    // has no virtual destructor!
    delete static_cast<aoo::net::server *>(server);
}

aoo::net::server::~server() {
#ifdef _WIN32
    CloseHandle(waitevent_);
    WSACloseEvent(tcpevent_);
    WSACloseEvent(udpevent_);
#else
    close(waitpipe_[0]);
    close(waitpipe_[1]);
#endif

    socket_close(tcpsocket_);
    socket_close(udpsocket_);
}

int32_t aoonet_server_run(aoonet_server *server){
    return server->run();
}

int32_t aoo::net::server::run(){
    while (!quit_.load()){
        // wait for networking or other events
        try {
            wait_for_event();
        } catch (const std::exception& e){
            LOG_ERROR("aoo_server: exception in wait_for_event: " << e.what());
        }

        if (quit_.load()) {
            break;
        }

        // handle commands
        while (commands_.read_available()){
            std::unique_ptr<icommand> cmd;
            commands_.read(cmd);
            cmd->perform(*this);
        }
    }

    // need to close all the clients sockets without
    // having them send anything out, so that active communication
    // between connected peers can continue if the server goes down for maintainence
    for (size_t i = 0; i < clients_.size(); ++i){
        clients_[i]->close(false);
    }
    clients_.clear();
    client_count_.store(0, std::memory_order_release);
    
    return 1;
}

void aoo::net::server::set_max_clients(size_t max_clients){
    if (max_clients < 1){
        max_clients = 1;
    }
#ifdef _WIN32
    if (max_clients > max_supported_clients){
        max_clients = max_supported_clients;
    }
#endif
    max_clients_.store(max_clients, std::memory_order_release);
}

void aoo::net::server::set_login_timeout_ms(int32_t timeout_ms){
    if (timeout_ms < 0){
        timeout_ms = 0;
    }
    login_timeout_ms_.store(timeout_ms, std::memory_order_release);
}

int32_t aoonet_server_quit(aoonet_server *server){
    return server->quit();
}

int32_t aoo::net::server::quit(){
    quit_.store(true);
    signal();
    return 0;
}

int32_t aoonet_server_events_available(aoonet_server *server){
    return server->events_available();
}

int32_t aoo::net::server::events_available(){
    return 0;
}

int32_t aoonet_server_handle_events(aoonet_server *server, aoo_eventhandler fn, void *user){
    return server->handle_events(fn, user);
}

int32_t aoo::net::server::handle_events(aoo_eventhandler fn, void *user){
    // always thread-safe
    auto n = events_.read_available();
    if (n > 0){
        // copy events
        std::vector<ievent *> events(n);
        std::vector<const aoo_event *> vec(n); // adjusted pointers
        for (int i = 0; i < n; ++i){
            std::unique_ptr<ievent> ptr;
            events_.read(ptr);
            events[i] = ptr.release(); // get raw pointer
            vec[i] = &events[i]->event_; // adjust pointer
        }
        // send events
        fn(user, vec.data(), n);
        // manually free events
        for (int i = 0; i < n; ++i){
            delete events[i];
        }
    }
    return n;
}

namespace aoo {
namespace net {

std::string server::error_to_string(error e){
    switch (e){
    case server::error::access_denied:
        return "access denied";
    case server::error::permission_denied:
        return "permission denied";
    case server::error::wrong_password:
        return "wrong password";
    case server::error::name_too_long:
        return "name too long";
    case server::error::password_too_long:
        return "password too long";
    default:
        return "unknown error";
    }
}

std::shared_ptr<user> server::get_user(const std::string& name,
                                       const std::string& pwd, error& e)
{
    if (name.size() > max_name_length){
        e = error::name_too_long;
        return nullptr;
    }
    if (pwd.size() > max_password_length){
        e = error::password_too_long;
        return nullptr;
    }
    auto usr = find_user(name);
    if (usr){
        // check if someone is already logged in
        if (usr->endpoint){
            e = error::access_denied;
            return nullptr;
        }
        // check password for existing user
        if (usr->password == pwd){
            e = error::none;
            return usr;
        } else {
            e = error::wrong_password;
            return nullptr;
        }
    } else {
        // create new user (LATER add option to disallow this)
        if (true){
            usr = std::make_shared<user>(name, pwd);
            users_.push_back(usr);
            e = error::none;
            return usr;
        } else {
            e = error::permission_denied;
            return nullptr;
        }
    }
}

std::shared_ptr<user> server::find_user(const std::string& name)
{
    for (auto& usr : users_){
        if (usr->name == name){
            return usr;
        }
    }
    return nullptr;
}

std::shared_ptr<group> server::get_group(const std::string& name,
                                         const std::string& pwd,
                                         bool is_public,
                                         error& e)
{
    if (name.size() > max_name_length){
        e = error::name_too_long;
        return nullptr;
    }
    if (pwd.size() > max_password_length){
        e = error::password_too_long;
        return nullptr;
    }
    auto grp = find_group(name);
    if (grp){
        // check password for existing group
        if (grp->is_public != is_public) {
            e = error::permission_denied;
            return nullptr;
        }
        else if (grp->password == pwd){
            e = error::none;
            return grp;
        } else {
            e = error::wrong_password;
            return nullptr;
        }
    } else {
        // create new group (LATER add option to disallow this)
        if (true){
            grp = std::make_shared<group>(name, pwd, is_public);
            groups_.push_back(grp);
            e = error::none;
            return grp;
        } else {
            e = error::permission_denied;
            return nullptr;
        }
    }
}

std::shared_ptr<group> server::find_group(const std::string& name)
{
    for (auto& grp : groups_){
        if (grp->name == name){
            return grp;
        }
    }
    return nullptr;
}

int32_t server::get_group_count() const
{
    return (int32_t) groups_.size();
}

int32_t server::get_user_count() const
{
    return (int32_t) users_.size();    
}

void server::on_user_joined(user &usr){
    auto e = std::make_unique<user_event>(AOONET_SERVER_USER_JOIN_EVENT,
                                          usr.name.c_str());
    push_event(std::move(e));
}

void server::on_user_left(user &usr){
    auto e = std::make_unique<user_event>(AOONET_SERVER_USER_LEAVE_EVENT,
                                          usr.name.c_str());
    push_event(std::move(e));
}

void server::on_user_joined_group(user& usr, group& grp){
    // 1) send the new member to existing group members
    // 2) send existing group members to the new member
    for (auto& peer : grp.users()){
        if (peer.get() != &usr){
            if (!peer->is_active() || !usr.is_active()){
                // peer disconnected in this poll cycle, before server::update()
                continue;
            }

            try {
                char buf[AOO_MAXPACKETSIZE];

                auto notify = [&](client_endpoint* dest, user& u){
                    auto e = u.endpoint;
                    if (!dest || !dest->is_active() || !e || !e->is_active()){
                        return;
                    }

                    osc::OutboundPacketStream msg(buf, sizeof(buf));
                    msg << osc::BeginMessage(AOONET_MSG_CLIENT_PEER_JOIN)
                        << grp.name.c_str() << u.name.c_str()
                        << e->public_address.name().c_str() << e->public_address.port()
                        << e->local_address.name().c_str() << e->local_address.port()
                        << e->token;
                    if (dest->relay_id_ && e->relay_id_){
                        msg << e->relay_id_;
                    }
                    msg << osc::EndMessage;

                    dest->send_message(msg.Data(), (int32_t) msg.Size());
                };

                // notify new member
                notify(usr.endpoint, *peer);

                // notify existing member
                notify(peer->endpoint, usr);
            } catch (const osc::Exception& e){
                LOG_ERROR("aoo_server: exception in on_user_joined_group: " << e.what());
            }
        }
    }

    if (grp.is_public) {
        on_public_group_modified(grp);
    }

    auto e = std::make_unique<group_event>(AOONET_SERVER_GROUP_JOIN_EVENT,
                                          grp.name.c_str(), usr.name.c_str());
    push_event(std::move(e));
}

void server::on_user_left_group(user& usr, group& grp){
    try {
        if (grp.reverb_host == usr.name){
            grp.reverb_host.clear();
            send_group_reverb(grp);
        }
        // notify group members
        for (auto& peer : grp.users()){
            if (peer.get() != &usr && peer->is_active()){
                char buf[AOO_MAXPACKETSIZE];
                osc::OutboundPacketStream msg(buf, sizeof(buf));
                msg << osc::BeginMessage(AOONET_MSG_CLIENT_PEER_LEAVE)
                      << grp.name.c_str() << usr.name.c_str()
                      << osc::EndMessage;

                peer->endpoint->send_message(msg.Data(), (int32_t) msg.Size());
            }
        }
    } catch (const osc::Exception& e){
        LOG_ERROR("aoo_server: exception in on_user_left_group: " << e.what());
    }

    if (grp.is_public) {
        on_public_group_modified(grp);

        // possibly prune empty, but defer to the end of the poll cycle:
        // calling update() here erases from clients_/users_/groups_ while the
        // poll loop is still iterating over them with stale indices.
        update_pending_ = true;
    }

    auto e = std::make_unique<group_event>(AOONET_SERVER_GROUP_LEAVE_EVENT,
                                           grp.name.c_str(), usr.name.c_str());
    push_event(std::move(e));
}

void server::send_group_reverb(group& grp, user* recipient){
    try {
        char buf[AOO_MAXPACKETSIZE];
        osc::OutboundPacketStream msg(buf, sizeof(buf));
        msg << osc::BeginMessage("/aoo/client/group/reverb")
            << grp.name.c_str() << grp.reverb_host.c_str() << osc::EndMessage;
        for (auto& peer : grp.users()){
            if (peer->watch_reverb && peer->is_active() && (!recipient || peer.get() == recipient))
                peer->endpoint->send_message(msg.Data(), (int32_t)msg.Size());
        }
    } catch (const osc::Exception& e){
        LOG_ERROR("aoo_server: exception in send_group_reverb: " << e.what());
    }
}

void server::on_user_wants_public_groups(user& usr){
    if (!usr.is_active()){
        return;
    }
    // 1) send all existing public groups to the user
    for (auto& grp : groups_){
        if (!grp->is_public) continue;

        try {
            char buf[AOO_MAXPACKETSIZE];

            osc::OutboundPacketStream msg(buf, sizeof(buf));
            msg << osc::BeginMessage(AOONET_MSG_CLIENT_GROUP_PUBLIC_ADD)
            << grp->name.c_str()
            << (int32_t) grp->users().size()
            << osc::EndMessage;

            usr.endpoint->send_message(msg.Data(), (int32_t) msg.Size());
        } catch (const osc::Exception& e){
            LOG_ERROR("aoo_server: exception in on_user_wants_public_groups: " << e.what());
        }
    }
}

void server::on_public_group_modified(group& grp)
{
    try {
        char buf[AOO_MAXPACKETSIZE];

        osc::OutboundPacketStream msg(buf, sizeof(buf));
        msg << osc::BeginMessage(AOONET_MSG_CLIENT_GROUP_PUBLIC_ADD)
        << grp.name.c_str()
        << (int32_t) grp.users().size()
        << osc::EndMessage;

        // notify all users who care; skip users whose endpoint was already
        // closed in this poll cycle but not yet purged by server::update()
        for (auto & peer : users_) {
            if (peer->watch_public_groups && peer->is_active()) {
                peer->endpoint->send_message(msg.Data(), (int32_t) msg.Size());
            }
        }
    } catch (const osc::Exception& e){
        LOG_ERROR("aoo_server: exception in on_public_group_modified: " << e.what());
    }
}

void server::on_public_group_removed(group& grp)
{
    // notify all users who care
    try {
        char buf[AOO_MAXPACKETSIZE];

        osc::OutboundPacketStream msg(buf, sizeof(buf));
        msg << osc::BeginMessage(AOONET_MSG_CLIENT_GROUP_PUBLIC_DEL)
        << grp.name.c_str()
        << osc::EndMessage;

        // notify all users who care; skip users whose endpoint was already
        // closed in this poll cycle but not yet purged by server::update()
        for (auto & peer : users_) {
            if (peer->watch_public_groups && peer->is_active()) {
                peer->endpoint->send_message(msg.Data(), (int32_t) msg.Size());
            }
        }
    } catch (const osc::Exception& e){
        LOG_ERROR("aoo_server: exception in on_public_group_removed: " << e.what());
    }
}


void server::wait_for_event(){
    bool didclose = false;
    const size_t max_clients = max_clients_.load(std::memory_order_acquire);
    const int32_t login_timeout_ms = login_timeout_ms_.load(std::memory_order_acquire);
    const int32_t poll_timeout_ms = (login_timeout_ms > 0)
        ? (std::min)(default_poll_timeout_ms, (std::max)(50, login_timeout_ms / 2))
        : default_poll_timeout_ms;
#ifdef _WIN32
    // allocate three extra slots for master TCP socket, UDP socket and wait event
    const size_t numclients_sz = (std::min)(clients_.size(), max_supported_clients);
    const int numclients = (int)numclients_sz;
    const int numevents = numclients + 3;
    wait_events_.resize((size_t)numevents);
    for (int i = 0; i < numclients; ++i){
        wait_events_[i] = clients_[i]->event;
    }
    int tcpindex = numclients;
    int udpindex = numclients + 1;
    int waitindex = numclients + 2;
    wait_events_[tcpindex] = tcpevent_;
    wait_events_[udpindex] = udpevent_;
    wait_events_[waitindex] = waitevent_;

    DWORD result = WaitForMultipleObjects((DWORD)numevents, wait_events_.data(), FALSE, (DWORD)poll_timeout_ms);
    if (result == WAIT_FAILED){
        DWORD err = GetLastError();
        LOG_ERROR("aoo_server: WaitForMultipleObjects failed (" << err << ")");
        if (!quit_.load()){
            Sleep(10);
            if (expire_unauthenticated_clients()){
                update();
            }
        }
        return;
    }

    if (quit_.load()){
        return;
    }

    if (result != WAIT_TIMEOUT){
        WSANETWORKEVENTS ne;
        memset(&ne, 0, sizeof(ne));

        int index = (int)(result - WAIT_OBJECT_0);
        if (index == waitindex){
            // woken up by signal()
        } else if (index == tcpindex){
            WSAEnumNetworkEvents(tcpsocket_, tcpevent_, &ne);

            if (ne.lNetworkEvents & FD_ACCEPT){
                // accept new clients
                while (true){
                    ip_address addr;
                    auto sock = accept(tcpsocket_, (struct sockaddr *)&addr.address, &addr.length);
                    if (sock != INVALID_SOCKET){
                        if (clients_.size() >= max_clients){
                            LOG_WARNING("aoo_server: max client limit (" << max_clients
                                        << ") reached, rejecting connection from "
                                        << addr.name() << ":" << addr.port());
                            socket_close((int)sock);
                            continue;
                        }
                        clients_.push_back(std::make_unique<client_endpoint>(*this, (int)sock, addr));
                        client_count_.store((int32_t)clients_.size(), std::memory_order_release);
                        LOG_VERBOSE("aoo_server: accepted client (IP: "
                                    << addr.name() << ", port: " << addr.port() << ")");
                    } else {
                        int err = socket_errno();
                        if (err != WSAEWOULDBLOCK){
                            LOG_ERROR("aoo_server: couldn't accept client (" << err << ")");
                        }
                        break;
                    }
                }
            }
        } else if (index == udpindex){
            WSAEnumNetworkEvents(udpsocket_, udpevent_, &ne);

            if (ne.lNetworkEvents & FD_READ){
                receive_udp();
            }
        } else if (index >= 0 && index < numclients){
            // iterate over all clients, starting at index (= the first item which caused an event)
            for (int i = index; i < numclients; ++i){
                result = WaitForMultipleObjects(1, &wait_events_[i], TRUE, 0);
                if (result == WAIT_FAILED || result == WAIT_TIMEOUT){
                    continue;
                }
                WSAEnumNetworkEvents(clients_[i]->socket, clients_[i]->event, &ne);

                try {
                    if (ne.lNetworkEvents & FD_READ){
                        // receive data from client
                        if (!clients_[i]->receive_data()){
                            clients_[i]->close();
                            didclose = true;
                        }
                    } else if (ne.lNetworkEvents & FD_CLOSE){
                        // connection was closed
                        int err = ne.iErrorCode[FD_CLOSE_BIT];
                        LOG_VERBOSE("aoo_server: client connection was closed (" << err << ")");

                        clients_[i]->close();
                        didclose = true;
                    } else {
                        // ignore FD_WRITE
                    }
                } catch (const std::exception& e){
                    LOG_ERROR("aoo_server: exception while handling client: " << e.what());
                    didclose = true;
                }
            }
        }
    }
#else
    // allocate three extra slots for master TCP socket, UDP socket and wait pipe
    const int numclients = (int)clients_.size();
    const int numfds = numclients + 3;
    poll_fds_.resize((size_t)numfds);
    for (int i = 0; i < numfds; ++i){
        poll_fds_[i].events = POLLIN;
        poll_fds_[i].revents = 0;
    }
    for (int i = 0; i < numclients; ++i){
        poll_fds_[i].fd = clients_[i]->socket;
    }
    int tcpindex = numclients;
    int udpindex = numclients + 1;
    int waitindex = numclients + 2;
    poll_fds_[tcpindex].fd = tcpsocket_;
    poll_fds_[udpindex].fd = udpsocket_;
    poll_fds_[waitindex].fd = waitpipe_[0];

    int result = poll(poll_fds_.data(), (nfds_t)numfds, poll_timeout_ms);
    if (result < 0){
        int err = errno;
        if (err == EINTR){
            // interrupted by signal
        } else {
            LOG_ERROR("aoo_server: poll failed (" << err << ")");
        }
        return;
    }

    if (poll_fds_[waitindex].revents & POLLIN){
        // clear pipe
        char c;
        (void)read(waitpipe_[0], &c, 1);
    }

    if (quit_.load()) {
        return;
    }
    
    if (result > 0){
        if (poll_fds_[tcpindex].revents & POLLIN){
            // accept new clients
            while (true){
                ip_address addr;
                int sock = accept(tcpsocket_, (struct sockaddr *)&addr.address, &addr.length);
                if (sock >= 0){
                    if (clients_.size() >= max_clients){
                        LOG_WARNING("aoo_server: max client limit (" << max_clients
                                    << ") reached, rejecting connection from "
                                    << addr.name() << ":" << addr.port());
                        socket_close(sock);
                        continue;
                    }
                    clients_.push_back(std::make_unique<client_endpoint>(*this, sock, addr));
                    client_count_.store((int32_t)clients_.size(), std::memory_order_release);
                    LOG_VERBOSE("aoo_server: accepted client (IP: "
                                << addr.name() << ", port: " << addr.port() << ")");
                } else {
                    int err = socket_errno();
                    if (err != EWOULDBLOCK){
                        LOG_ERROR("aoo_server: couldn't accept client (" << err << ")");
                    }
                    break;
                }
            }
        }

        if (poll_fds_[udpindex].revents & POLLIN){
            receive_udp();
        }

        for (int i = 0; i < numclients; ++i){
            try {
                if (poll_fds_[i].revents & (POLLIN | POLLHUP | POLLERR)){
                    // receive data from client
                    if (!clients_[i]->receive_data()){
                        clients_[i]->close();
                        didclose = true;
                    }
                } else if (poll_fds_[i].revents & POLLNVAL){
                    clients_[i]->close();
                    didclose = true;
                }
            } catch (const std::exception& e){
                LOG_ERROR("aoo_server: exception while handling client: " << e.what());
                didclose = true;
            }
        }
    }
#endif

    try {
        if (expire_unauthenticated_clients()){
            didclose = true;
        }

        if (didclose || update_pending_){
            update_pending_ = false;
            update();
        }
    } catch (const std::exception& e){
        update_pending_ = false;
        LOG_ERROR("aoo_server: exception while updating server state: " << e.what());
    }
}

bool server::expire_unauthenticated_clients(){
    const int32_t timeout_ms = login_timeout_ms_.load(std::memory_order_acquire);
    if (timeout_ms <= 0){
        return false;
    }
    const auto now = std::chrono::steady_clock::now();
    bool closed_any = false;
    for (auto& client : clients_){
        if (client->is_active() && !client->is_authenticated()){
            const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - client->created_at()).count();
            if (elapsed_ms >= timeout_ms){
                LOG_WARNING("aoo_server: closing unauthenticated client after "
                            << elapsed_ms << " ms (IP: " << client->addr_.name()
                            << ", port: " << client->addr_.port() << ")");
                client->close(false);
                closed_any = true;
            }
        }
    }
    return closed_any;
}

void server::update(){
    // remove closed clients
    auto result = std::remove_if(clients_.begin(), clients_.end(),
                                 [](auto& c){ return !c->is_active(); });
    clients_.erase(result, clients_.end());
    client_count_.store((int32_t)clients_.size(), std::memory_order_release);
    // automatically purge stale users
    // LATER add an option so that users will persist
    for (auto it = users_.begin(); it != users_.end(); ){
        if (!(*it)->is_active()){
            it = users_.erase(it);
        } else {
            ++it;
        }
    }
    // automatically purge empty groups
    // LATER add an option so that groups will persist
    for (auto it = groups_.begin(); it != groups_.end(); ){
        if ((*it)->num_users() == 0){
            if ((*it)->is_public) {
                on_public_group_removed(*(*it));
            }

            it = groups_.erase(it);
        } else {
            ++it;
        }
    }
}

void server::receive_udp(){
    if (udpsocket_ < 0){
        return;
    }
    // read as much data as possible until recv() would block
    while (true){
        char buf[AOO_MAXPACKETSIZE];
        ip_address addr;
        int32_t result = recvfrom(udpsocket_, buf, sizeof(buf), 0,
                               (struct sockaddr *)&addr.address, &addr.length);
        if (result > 0){
            try {
                osc::ReceivedPacket packet(buf, result);
                osc::ReceivedMessage msg(packet);

                int32_t type;
                auto onset = aoonet_parse_pattern(buf, result, &type);
                if (!onset){
                    LOG_WARNING("aoo_server: not an AOO NET message!");
                    return;
                }

                if (type != AOO_TYPE_SERVER){
                    LOG_WARNING("aoo_server: not a client message!");
                    return;
                }

                handle_udp_message(msg, onset, addr);
            } catch (const osc::Exception& e){
                LOG_ERROR("aoo_server: exception in receive_udp: " << e.what());
            }
        } else if (result < 0){
            int err = socket_errno();
        #ifdef _WIN32
            if (err == WSAEWOULDBLOCK)
        #else
            if (err == EWOULDBLOCK)
        #endif
            {
            #if 0
                LOG_VERBOSE("aoo_server: recv() would block");
            #endif
            }
            else
            {
                // TODO handle error
                LOG_ERROR("aoo_server: recv() failed (" << err << ")");
            }
            return;
        }
    }
}

void server::send_udp_message(const char *msg, int32_t size,
                              const ip_address &addr)
{
    auto result = ::sendto(udpsocket_, msg, size, 0,
                          (struct sockaddr *)&addr.address, addr.length);
    if (result < 0){
        int err = socket_errno();
    #ifdef _WIN32
        if (err != WSAEWOULDBLOCK)
    #else
        if (err != EWOULDBLOCK)
    #endif
        {
            // TODO handle error
            LOG_ERROR("aoo_server: send() failed (" << err << ")");
        } else {
            LOG_VERBOSE("aoo_server: send() would block");
        }
    }
}

void server::handle_udp_message(const osc::ReceivedMessage &msg, int onset,
                                const ip_address& addr)
{
    auto pattern = msg.AddressPattern() + onset;
    LOG_DEBUG("aoo_server: handle client UDP message " << pattern);

    try {
        if (!strcmp(pattern, AOONET_MSG_PING)){
            // reply with /ping message
            char buf[512];
            osc::OutboundPacketStream reply(buf, sizeof(buf));
            reply << osc::BeginMessage(AOONET_MSG_CLIENT_PING)
                  << osc::EndMessage;

            send_udp_message(reply.Data(), (int32_t) reply.Size(), addr);
        } else if (!strcmp(pattern, AOONET_MSG_REQUEST)){
            // reply with /reply message
            char buf[512];
            osc::OutboundPacketStream reply(buf, sizeof(buf));
            reply << osc::BeginMessage(AOONET_MSG_CLIENT_REPLY)
                  << addr.name().c_str() << addr.port() << osc::EndMessage;

            send_udp_message(reply.Data(), (int32_t) reply.Size(), addr);
        } else if (!strcmp(pattern, relay::hello) || !strcmp(pattern, relay::confirm)
                   || !strcmp(pattern, relay::data)){
            handle_relay_message(msg, pattern, addr);
        } else {
            LOG_ERROR("aoo_server: unknown message " << pattern);
        }
    } catch (const osc::Exception& e){
        LOG_ERROR("aoo_server: exception on handling " << pattern
                  << " message: " << e.what());
    }
}

bool client_endpoint::consume_relay_budget(int32_t size){
    constexpr double bytes_per_second = 2 * 1024 * 1024;
    constexpr double burst_bytes = 128 * 1024;
    const double now = std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const double refill = (now - relay_budget_time_) * bytes_per_second;
    relay_budget_time_ = now;
    relay_input_budget_ = (std::min)(burst_bytes, relay_input_budget_ + refill);
    if (relay_input_budget_ < size){
        return false;
    }
    relay_input_budget_ -= size;
    return true;
}

void server::handle_relay_message(const osc::ReceivedMessage& msg, const char *pattern,
                                  const ip_address& addr){
    if (msg.ArgumentCount() < 3){
        return;
    }
    auto it = msg.ArgumentsBegin();
    const auto id = (it++)->AsInt64();
    const auto key1 = (it++)->AsInt64();
    const auto key2 = (it++)->AsInt64();
    if (!id){
        return;
    }
    auto find_client = [&](int64_t relay_id) -> client_endpoint * {
        for (auto& client : clients_){
            if (client->relay_id_ == relay_id && client->is_active()){
                return client.get();
            }
        }
        return nullptr;
    };
    auto *sender = find_client(id);
    if (!sender || sender->relay_key_1_ != key1 || sender->relay_key_2_ != key2){
        return;
    }
    auto send_control = [&](const char *tag, int64_t nonce){
        char buffer[128];
        osc::OutboundPacketStream reply(buffer, sizeof(buffer));
        reply << osc::BeginMessage(tag) << key1 << key2 << nonce << osc::EndMessage;
        send_udp_message(reply.Data(), (int32_t)reply.Size(), addr);
    };

    if (!strcmp(pattern, relay::hello) && msg.ArgumentCount() == 3){
        if (!sender->consume_relay_budget(128)){
            return;
        }
        if (!sender->relay_registered_ || !(sender->relay_address_ == addr)){
            if (sender->relay_challenge_ == 0 || !(sender->relay_candidate_ == addr)){
                sender->relay_candidate_ = addr;
                sender->relay_challenge_ = relay_nonce();
            }
            send_control(relay::client_challenge, sender->relay_challenge_);
        } else {
            send_control(relay::client_ready, 0);
        }
        return;
    }
    if (!strcmp(pattern, relay::confirm) && msg.ArgumentCount() == 4){
        if (sender->relay_challenge_ && sender->relay_candidate_ == addr
            && (it++)->AsInt64() == sender->relay_challenge_
            && sender->consume_relay_budget(128)){
            sender->relay_address_ = addr;
            sender->relay_registered_ = true;
            sender->relay_challenge_ = 0;
            send_control(relay::client_ready, 0);
        }
        return;
    }
    if (strcmp(pattern, relay::data) || msg.ArgumentCount() != 5
        || !sender->relay_registered_ || !(sender->relay_address_ == addr)){
        return;
    }

    const auto destination = (it++)->AsInt64();
    const void *payload;
    osc::osc_bundle_element_size_t size;
    (it++)->AsBlob(payload, size);
    if (size <= 0 || size > relay::max_payload
        || !sender->consume_relay_budget((int32_t)size + 112)){
        return;
    }
    auto *recipient = destination ? find_client(destination) : nullptr;
    if (!recipient || recipient == sender || !recipient->relay_registered_){
        return;
    }
    const auto& groups = sender->user_->groups();
    const auto& recipient_groups = recipient->user_->groups();
    const auto same_room = std::any_of(groups.begin(), groups.end(), [&](const auto& room){
        return std::find(recipient_groups.begin(), recipient_groups.end(), room)
            != recipient_groups.end();
    });
    if (!same_room){
        return;
    }
    char buffer[relay::max_payload + 128];
    osc::OutboundPacketStream reply(buffer, sizeof(buffer));
    reply << osc::BeginMessage(relay::client_data)
          << recipient->relay_key_1_ << recipient->relay_key_2_ << id
          << osc::Blob(payload, size) << osc::EndMessage;
    send_udp_message(reply.Data(), (int32_t)reply.Size(), recipient->relay_address_);
}

void server::signal(){
#ifdef _WIN32
    SetEvent(waitevent_);
#else
    write(waitpipe_[1], "\0", 1);
#endif
}

/*////////////////////////// user ///////////////////////////*/

void user::on_close(server& s){
    // stop delivering notifications to a dead endpoint (defense in depth for
    // broadcasts that happen before server::update() purges this user)
    watch_public_groups = false;
    watch_reverb = false;

    // disconnect user from groups
    for (auto& grp : groups_){
        grp->remove_user(*this);
        s.on_user_left_group(*this, *grp);
    }

    s.on_user_left(*this);

    groups_.clear();
    // clear endpoint so the server knows it can remove the user
    endpoint = nullptr;
}

bool user::add_group(std::shared_ptr<group> grp){
    auto it = std::find(groups_.begin(), groups_.end(), grp);
    if (it == groups_.end()){
        groups_.push_back(grp);
        return true;
    } else {
        return false;
    }
}

bool user::remove_group(const group& grp){
    // find by address
    auto it = std::find_if(groups_.begin(), groups_.end(),
                           [&](auto& g){ return g.get() == &grp; });
    if (it != groups_.end()){
        groups_.erase(it);
        return true;
    } else {
        return false;
    }
}

/*////////////////////////// group /////////////////////////*/

bool group::add_user(std::shared_ptr<user> grp){
    auto it = std::find(users_.begin(), users_.end(), grp);
    if (it == users_.end()){
        users_.push_back(grp);
        return true;
    } else {
        LOG_ERROR("group::add_user: bug");
        return false;
    }
}

bool group::remove_user(const user& usr){
    // find by address
    auto it = std::find_if(users_.begin(), users_.end(),
                           [&](auto& u){ return u.get() == &usr; });
    if (it != users_.end()){
        users_.erase(it);
        return true;
    } else {
        LOG_ERROR("group::remove_user: bug");
        return false;
    }
}

/*///////////////////////// client_endpoint /////////////////////////////*/

client_endpoint::client_endpoint(server &s, int sock, const ip_address &addr)
    : server_(&s), socket(sock), addr_(addr), created_at_(std::chrono::steady_clock::now())
{
    int val = 0;
    // NOTE: on POSIX systems, the socket returned by accept() does *not*
    // inherit file status flags and it might not inherit socket options, either.
#ifdef _WIN32
    event = WSACreateEvent();
    WSAEventSelect(socket, event, FD_READ | FD_WRITE | FD_CLOSE);
#else
    // set non-blocking
    // (this is not necessary on Windows, because WSAEventSelect will do it automatically)
    val = 1;
    if (ioctl(socket, FIONBIO, (char *)&val) < 0){
        int err = aoo::net::socket_errno();
        LOG_ERROR("client_endpoint: couldn't set socket to non-blocking (" << err << ")");
        close();
    }
#if defined(SO_NOSIGPIPE) && !defined(MSG_NOSIGNAL)
    if (setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &val, sizeof(val)) < 0){
        LOG_WARNING("client_endpoint: couldn't disable SIGPIPE (" << socket_errno() << ")");
    }
#endif
#endif

    // set TCP_NODELAY
    val = 1;
    if (setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, (char *)&val, sizeof(val)) < 0){
        LOG_WARNING("client_endpoint: couldn't set TCP_NODELAY");
        // ignore
    }

    // keepalive and user timeout
    int keepidle = 10;
    int keepinterval = 10;
    int keepcnt = 2;

    val = 1;
    if (setsockopt (socket, SOL_SOCKET, SO_KEEPALIVE, (char*) &val, sizeof (val)) < 0){
        LOG_WARNING("client_endpoint: couldn't set SO_KEEPALIVE");
        // ignore
    }
#ifdef TCP_KEEPIDLE
    if (setsockopt (socket, IPPROTO_TCP, TCP_KEEPIDLE, (char*) &keepidle, sizeof (keepidle)) < 0){
        LOG_WARNING("client_endpoint: couldn't set SO_KEEPIDLE");
        // ignore
    }
#elif defined(TCP_KEEPALIVE)
    if (setsockopt (socket, IPPROTO_TCP, TCP_KEEPALIVE, (char*) &keepidle, sizeof (keepidle)) < 0){
        LOG_WARNING("client_endpoint: couldn't set SO_KEEPALIVE");
        // ignore
    }
#endif

#ifdef TCP_KEEPINTVL
    if (setsockopt (socket, IPPROTO_TCP, TCP_KEEPINTVL, (char*) &keepinterval, sizeof (keepinterval)) < 0){
        LOG_WARNING("client_endpoint: couldn't set SO_KEEPINTVL");
        // ignore
    }
#endif

#ifdef TCP_KEEPCNT
    if (setsockopt (socket, IPPROTO_TCP, TCP_KEEPCNT, (char*) &keepcnt, sizeof (keepcnt)) < 0){
        LOG_WARNING("client_endpoint: couldn't set SO_KEEPCNT");
        // ignore
    }
#endif

#ifdef TCP_USER_TIMEOUT
    int utimeout = (keepidle + keepinterval * keepcnt - 1) * 1000;
    // attempt to set TCP_USER_TIMEOUT option
    if (setsockopt (socket, IPPROTO_TCP, TCP_USER_TIMEOUT, (char*) &utimeout, sizeof (utimeout)) < 0){
        LOG_WARNING("client_endpoint: couldn't set TCP_USER_TIMEOUT");
        // ignore
    }
#endif

    // Defer allocating the 64 KiB SLIP send/receive buffers until first use
    // so idle unauthenticated connections do not consume 128 KiB immediately.

    // generate random token
    //std::random_device randdev;
    //std::default_random_engine reng(randdev());
    //std::uniform_int_distribution<int64_t> uniform_dist(1); // minimum of 1, max of maxint
    //token = uniform_dist(reng);
}

void client_endpoint::ensure_send_buffer(){
    if (!sendbuffer_ready_){
        sendbuffer_.setup(65536);
        sendbuffer_ready_ = true;
    }
}

void client_endpoint::ensure_recv_buffer(){
    if (!recvbuffer_ready_){
        recvbuffer_.setup(65536);
        recvbuffer_ready_ = true;
    }
}

client_endpoint::~client_endpoint(){
#ifdef _WIN32
    WSACloseEvent(event);
#endif
    close();
}

void client_endpoint::close(bool notify){
    if (socket >= 0){
        LOG_VERBOSE("aoo_server: close client endpoint");
        socket_close(socket);
        socket = -1;

        if (user_ && notify){
            user_->on_close(*server_);
        }
    }
}

void client_endpoint::send_message(const char *msg, int32_t size){
    if (socket < 0){
        // endpoint was already closed
        return;
    }
    ensure_send_buffer();
    if (sendbuffer_.write_packet((const uint8_t *)msg, size)){
        while (true){
            uint8_t buf[1024];
            int32_t total = 0;
            // first try to send pending data
            if (!pending_send_data_.empty()){
                 std::copy(pending_send_data_.begin(), pending_send_data_.end(), buf);
                 total = (int32_t) pending_send_data_.size();
                 pending_send_data_.clear();
            } else if (sendbuffer_.read_available()){
                 total = sendbuffer_.read_bytes(buf, sizeof(buf));
            } else {
                break;
            }

            int32_t nbytes = 0;
            while (nbytes < total){
#ifdef MSG_NOSIGNAL
                constexpr int flags = MSG_NOSIGNAL;
#else
                constexpr int flags = 0;
#endif
                auto res = ::send(socket, (char *)buf + nbytes, total - nbytes, flags);
                if (res >= 0){
                    nbytes += res;
                #if 0
                    LOG_VERBOSE("aoo_server: sent " << res << " bytes");
                #endif
                } else {
                    auto err = socket_errno();
                #ifdef _WIN32
                    if (err != WSAEWOULDBLOCK)
                #else
                    if (err != EWOULDBLOCK)
                #endif
                    {
                        // TODO handle error
                        LOG_ERROR("aoo_server: send() failed (" << err << ")");
                    } else {
                        // store in pending buffer
                        pending_send_data_.assign(buf + nbytes, buf + total);
                        LOG_VERBOSE("aoo_server: send() would block");
                    }
                    return;
                }
            }
        }
        LOG_DEBUG("aoo_server: sent " << msg << " to client");
    } else {
        LOG_ERROR("aoo_server: couldn't send " << msg << " to client");
    }
}

bool client_endpoint::receive_data(){
    // read as much data as possible until recv() would block
    while (true){
        char buffer[AOO_MAXPACKETSIZE];
        auto result = recv(socket, buffer, sizeof(buffer), 0);
        if (result == 0){
            LOG_WARNING("client_endpoint: connection was closed");
            return false;
        }
        if (result < 0){
            int err = socket_errno();
        #ifdef _WIN32
            if (err == WSAEWOULDBLOCK)
        #else
            if (err == EWOULDBLOCK)
        #endif
            {
            #if 0
                LOG_VERBOSE("client_endpoint: recv() would block");
            #endif
                return true;
            }
            else
            {
                // TODO handle error
                LOG_ERROR("client_endpoint: recv() failed (" << err << ")");
                return false;
            }
        }

        ensure_recv_buffer();
        recvbuffer_.write_bytes((uint8_t *)buffer, (int32_t)result);

        // handle packets
        uint8_t buf[AOO_MAXPACKETSIZE];
        while (true){
            auto size = recvbuffer_.read_packet(buf, sizeof(buf));
            if (size > 0){
                try {
                    osc::ReceivedPacket packet((char *)buf, size);

                    std::function<void(const osc::ReceivedBundle&)> dispatchBundle
                            = [&](const osc::ReceivedBundle& bundle){
                        auto it = bundle.ElementsBegin();
                        while (it != bundle.ElementsEnd()){
                            if (it->IsMessage()){
                                osc::ReceivedMessage msg(*it);
                                handle_message(msg);
                            } else if (it->IsBundle()){
                                osc::ReceivedBundle bundle2(*it);
                                dispatchBundle(bundle2);
                            } else {
                                // ignore
                            }
                            ++it;
                        }
                    };

                    if (packet.IsMessage()){
                        osc::ReceivedMessage msg(packet);
                        handle_message(msg);
                    } else if (packet.IsBundle()){
                        osc::ReceivedBundle bundle(packet);
                        dispatchBundle(bundle);
                    } else {
                        // ignore
                    }
                } catch (const osc::Exception& e){
                    LOG_ERROR("aoo_server: exception in client_endpoint::receive_data: " << e.what());
                }
            } else {
                break;
            }
        }
    }
}

void client_endpoint::handle_message(const osc::ReceivedMessage &msg){
    // first check main pattern
    int32_t len = (int32_t) strlen(msg.AddressPattern());
    int32_t onset = AOO_MSG_DOMAIN_LEN + AOONET_MSG_SERVER_LEN;

    if ((len < onset) ||
        memcmp(msg.AddressPattern(), AOO_MSG_DOMAIN AOONET_MSG_SERVER, onset))
    {
        LOG_ERROR("aoo_server: received bad message " << msg.AddressPattern()
                  << " from client");
        return;
    }

    // now compare subpattern
    auto pattern = msg.AddressPattern() + onset;
    LOG_DEBUG("aoo_server: got message " << pattern);

    try {
        if (!strcmp(pattern, AOONET_MSG_PING)){
            handle_ping(msg);
        } else if (!strcmp(pattern, AOONET_MSG_LOGIN)){
            handle_login(msg);
        } else if (!strcmp(pattern, AOONET_MSG_GROUP_JOIN)){
            handle_group_join(msg);
        } else if (!strcmp(pattern, AOONET_MSG_GROUP_LEAVE)){
            handle_group_leave(msg);
        } else if (!strcmp(pattern, "/group/reverb")){
            handle_group_reverb(msg);
        } else if (!strcmp(pattern, AOONET_MSG_GROUP_PUBLIC)){
            handle_group_public(msg);
        } else {
            LOG_ERROR("aoo_server: unknown message " << msg.AddressPattern());
        }
    } catch (const osc::Exception& e){
        LOG_ERROR("aoo_server: exception on handling " << msg.AddressPattern()
                  << " message: " << e.what());
    }
}

void client_endpoint::handle_ping(const osc::ReceivedMessage& msg){
    // send reply
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream reply(buf, sizeof(buf));
    reply << osc::BeginMessage(AOONET_MSG_CLIENT_PING) << osc::EndMessage;

    send_message(reply.Data(), (int32_t)reply.Size());
}

void client_endpoint::handle_login(const osc::ReceivedMessage& msg)
{
    int32_t result = 0;
    std::string errmsg;

    auto it = msg.ArgumentsBegin();
    std::string username = (it++)->AsString();
    std::string password = (it++)->AsString();
    std::string public_ip = (it++)->AsString();
    int32_t public_port = (it++)->AsInt32();
    std::string local_ip = (it++)->AsString();
    int32_t local_port = (it++)->AsInt32();
    int64_t ctoken = msg.ArgumentCount() > 6 ? (it++)->AsInt64() : 0;
    const bool wants_relay = msg.ArgumentCount() > 7 && it->IsInt32()
                             && (it++)->AsInt32() == relay::version;
    
    if (ctoken) {
        token = ctoken;
    }
    
    server::error err;
    if (!user_){
        if (username.size() > server::max_name_length){
            errmsg = server::error_to_string(server::error::name_too_long);
        } else if (password.size() > server::max_password_length){
            errmsg = server::error_to_string(server::error::password_too_long);
        } else if (public_ip.size() > server::max_host_length
                   || local_ip.size() > server::max_host_length){
            errmsg = "invalid address";
        } else {
            user_ = server_->get_user(username, password, err);
            if (user_){
                // success
                public_address = ip_address(public_ip, public_port);
                local_address = ip_address(local_ip, local_port);
                user_->endpoint = this;
                if (wants_relay){
                    relay_id_ = relay_nonce();
                    relay_key_1_ = relay_nonce();
                    relay_key_2_ = relay_nonce();
                }

                LOG_VERBOSE("aoo_server: login: "
                            << "username: " << username << ", password: " << password
                            << ", public IP: " << public_ip << ", public port: " << public_port
                            << ", local IP: " << local_ip << ", local port: " << local_port << ", token: " << token);

                result = 1;

                server_->on_user_joined(*user_);
            } else {
                errmsg = server::error_to_string(err);
            }
        }
    } else {
        errmsg = "already logged in"; // shouldn't happen
    }

    // send reply
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream reply(buf, sizeof(buf));
    reply << osc::BeginMessage(AOONET_MSG_CLIENT_LOGIN)
          << result << errmsg.c_str();
    if (result > 0 && wants_relay){
        reply << relay::version << relay_id_ << relay_key_1_ << relay_key_2_;
    }
    reply << osc::EndMessage;

    send_message(reply.Data(), (int32_t)reply.Size());
}

void client_endpoint::handle_group_join(const osc::ReceivedMessage& msg)
{
    int result = 0;
    std::string errmsg;

    auto it = msg.ArgumentsBegin();
    std::string name = (it++)->AsString();
    std::string password = (it++)->AsString();

    bool is_public = false;
    if (msg.ArgumentCount() > 2) {
        is_public = (it++)->AsBool();
    }

    server::error err;
    if (user_){
        auto grp = server_->get_group(name, password, is_public, err);
        if (grp){
            if (user_->add_group(grp)){
                grp->add_user(user_);
                server_->on_user_joined_group(*user_, *grp);
                result = 1;
            } else {
                errmsg = "already a group member";
            }
        } else {
            errmsg = server::error_to_string(err);
        }
    } else {
        errmsg = "not logged in";
    }

    // send reply; never echo a client-supplied name long enough to overflow
    // the outbound packet buffer
    const std::string reply_name =
        name.size() > server::max_name_length ? name.substr(0, server::max_name_length) : name;
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream reply(buf, sizeof(buf));
    reply << osc::BeginMessage(AOONET_MSG_CLIENT_GROUP_JOIN)
          << reply_name.c_str() << result << errmsg.c_str() << osc::EndMessage;

    send_message(reply.Data(), (int32_t)reply.Size());
}

void client_endpoint::handle_group_leave(const osc::ReceivedMessage& msg){
    int result = 0;
    std::string errmsg;

    auto it = msg.ArgumentsBegin();
    std::string name = (it++)->AsString();

    if (name.size() > server::max_name_length){
        errmsg = server::error_to_string(server::error::name_too_long);
    } else if (user_){
        auto grp = server_->find_group(name);
        if (grp){
            if (user_->remove_group(*grp)){
                grp->remove_user(*user_);
                server_->on_user_left_group(*user_, *grp);
                result = 1;
            } else {
                errmsg = "not a group member";
            }
        } else {
            errmsg = "couldn't find group";
        }
    } else {
        errmsg = "not logged in";
    }

    // send reply; never echo a client-supplied name long enough to overflow
    // the outbound packet buffer
    const std::string reply_name =
        name.size() > server::max_name_length ? name.substr(0, server::max_name_length) : name;
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream reply(buf, sizeof(buf));
    reply << osc::BeginMessage(AOONET_MSG_CLIENT_GROUP_LEAVE)
          << reply_name.c_str() << result << errmsg.c_str() << osc::EndMessage;

    send_message(reply.Data(), (int32_t)reply.Size());
}

void client_endpoint::handle_group_reverb(const osc::ReceivedMessage& msg){
    auto it = msg.ArgumentsBegin();
    const std::string name = (it++)->AsString();
    const auto operation = (it++)->AsInt32();
    if (!user_ || name.size() > server::max_name_length)
        return;
    auto grp = server_->find_group(name);
    if (!grp || std::find(user_->groups().begin(), user_->groups().end(), grp) == user_->groups().end())
        return;

    user_->watch_reverb = true;
    if (operation == 1 && grp->reverb_host.empty()){
        grp->reverb_host = user_->name;
        server_->send_group_reverb(*grp);
    } else if (operation == 2 && grp->reverb_host == user_->name){
        grp->reverb_host.clear();
        server_->send_group_reverb(*grp);
    } else {
        server_->send_group_reverb(*grp, user_.get());
    }
}

void client_endpoint::handle_group_public(const osc::ReceivedMessage& msg)
{
    int result = 0;
    std::string errmsg;

    auto it = msg.ArgumentsBegin();
    bool shouldWatch = (it++)->AsBool();

    server::error err;
    if (user_){
        // register interest in seeing public groups
        user_->watch_public_groups = shouldWatch;

        if (shouldWatch) {
            // send current batch
            server_->on_user_wants_public_groups(*user_);
        }
    } else {
        errmsg = "not logged in";
    }

    // send reply
    char buf[AOO_MAXPACKETSIZE];
    osc::OutboundPacketStream reply(buf, sizeof(buf));
    reply << osc::BeginMessage(AOONET_MSG_CLIENT_GROUP_PUBLIC)
          << shouldWatch << result << errmsg.c_str() << osc::EndMessage;

    send_message(reply.Data(), (int32_t)reply.Size());
}

/*///////////////////// events ////////////////////////*/

server::event::event(int32_t type, int32_t result,
                     const char * errmsg)
{
    server_event_.type = type;
    server_event_.result = result;
    server_event_.errormsg = copy_string(errmsg);
}

server::event::~event()
{
    delete server_event_.errormsg;
}

server::user_event::user_event(int32_t type, const char *name)
{
    user_event_.type = type;
    user_event_.name = copy_string(name);
}

server::user_event::~user_event()
{
    delete user_event_.name;
}

server::group_event::group_event(int32_t type,
                         const char *group, const char *user)
{
    group_event_.type = type;
    group_event_.group = copy_string(group);
    group_event_.user = copy_string(user);
}

server::group_event::~group_event()
{
    delete group_event_.group;
    delete group_event_.user;
}

} // net
} // aoo
