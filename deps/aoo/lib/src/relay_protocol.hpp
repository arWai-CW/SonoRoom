#pragma once

namespace aoo {
namespace net {
namespace relay {

constexpr auto version = 1;
constexpr auto hello = "/relay/hello";
constexpr auto confirm = "/relay/confirm";
constexpr auto data = "/relay/data";
constexpr auto server_hello = "/aoo/server/relay/hello";
constexpr auto server_confirm = "/aoo/server/relay/confirm";
constexpr auto server_data = "/aoo/server/relay/data";
constexpr auto client_challenge = "/aoo/client/relay/challenge";
constexpr auto client_ready = "/aoo/client/relay/ready";
constexpr auto client_data = "/aoo/client/relay/data";
constexpr auto max_payload = 1200;

}
}
}
