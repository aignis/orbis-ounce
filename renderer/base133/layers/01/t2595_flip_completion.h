// FIFO closures may be skipped after an earlier failure. Their last owner must
// still cancel the descriptor, outside the FIFO mutex, without publishing success.
#pragma once
#include "lift_videocore_abi.h"
namespace T2595 {
struct FlipCompletion {
    LiftVcFlip flip{};
    LiftVcFlipDone done{};
    uint64_t ticket{}, wait_ns{};
    FlipCompletion(const LiftVcFlip* descriptor,LiftVcFlipDone callback)
        : flip(descriptor?*descriptor:LiftVcFlip{}),done(callback) {}
    ~FlipCompletion(){Complete(false);}
    void Complete(bool success) noexcept {
        const auto callback=done; done=nullptr;
        if(callback)callback(&flip,success,ticket,wait_ns);
    }
};
}
