#pragma once

#include "qh_overlay.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace nax::qh {

// Optional runtime-detected adapter for Crimson Mod Menu (CMM, mod 4701).
// Uses GetModuleHandleW + GetProcAddress exclusively with zero static dependency or bundling.
class CmmBridge {
public:
    CmmBridge() = default;
    ~CmmBridge();

    CmmBridge(const CmmBridge&) = delete;
    CmmBridge& operator=(const CmmBridge&) = delete;

    // Attempt to detect CrimsonModMenu.asi and register Nax-QuestHelper via CMM C ABI v1.
    // Safe to call repeatedly from bootstrap_thread until registered or stopped.
    bool try_register(QuestOverlay* overlay) noexcept;

    // Unregister cleanly if connected.
    void unregister() noexcept;

    bool is_registered() const noexcept { return registered_.load(std::memory_order_acquire); }

private:
    std::atomic<bool> registered_{false};
    QuestOverlay* overlay_ = nullptr;
    void* unregister_fn_ = nullptr;
    void* refresh_fn_ = nullptr;
};

} // namespace nax::qh
