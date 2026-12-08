// Test for RoomNetQos.h — DSCP EF QoS helper.
// Compile: clang++ -std=c++17 -Wall -Wextra -Werror test_room_net_qos.cpp -o test_room_net_qos

#include "../Source/RoomNetQos.h"

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace {

int failures = 0;

void check(bool cond, const char* what) {
    if (cond) {
        std::printf("PASS: %s\n", what);
    } else {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

} // namespace

int main() {
    using namespace sonoroom;

    // 1. Constant value checks: 46 << 2 == 184 == 0xB8
    check(kDscpEf == 46, "kDscpEf == 46");
    check(kTosDscpEf == 0xB8, "kTosDscpEf == 0xB8");
    check(kTosDscpEf == 184, "kTosDscpEf == 184");

    // 2. Invalid fd must return false without touching setsockopt
    check(!applyLowLatencyDscp(-1), "applyLowLatencyDscp(-1) returns false");

    // 3. Real local UDP socket: applying DSCP EF must succeed on POSIX/macOS
#if !defined(_WIN32) && !defined(_WIN64)
    const int fd = static_cast<int>(socket(AF_INET, SOCK_DGRAM, 0));
    check(fd >= 0, "socket(AF_INET, SOCK_DGRAM, 0) created");
    if (fd >= 0) {
        check(applyLowLatencyDscp(fd), "applyLowLatencyDscp(fd) succeeds on UDP socket");

        // read back the TOS value to confirm it was written
        int tos = 0;
        socklen_t len = sizeof(tos);
        if (getsockopt(fd, IPPROTO_IP, IP_TOS, &tos, &len) == 0) {
            // macOS and Linux store the full byte; verify DSCP EF is present
            check((tos & 0xFC) == kTosDscpEf, "getsockopt IP_TOS reads back DSCP EF");
        } else {
            std::printf("INFO: getsockopt IP_TOS failed: %s\n", std::strerror(errno));
        }
        close(fd);
    }
#else
    std::printf("INFO: skipping live-socket test on Windows\n");
#endif

    if (failures == 0) {
        std::printf("ALL TESTS PASSED\n");
        return 0;
    }
    std::printf("%d TEST(S) FAILED\n", failures);
    return 1;
}
