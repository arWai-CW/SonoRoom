#pragma once

#include <cstdint>

namespace sonoroom_playout {
    inline bool can_wait_for_resend(int32_t ready_blocks, int32_t frames_per_block, int32_t callback_frames) {
        return ready_blocks > 0 && static_cast<int64_t>(ready_blocks) * frames_per_block >= callback_frames;
    }
}
