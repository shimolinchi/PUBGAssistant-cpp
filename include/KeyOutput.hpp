#pragma once
#include "AutoFirePulse.hpp"
#include "InputSequence.hpp"
#include <array>
#include <memory>

namespace pubg {
enum class KeySource { Recoil, Shotgun, Map, Throwable, Mortar };
enum class KeyResult { Ok, Busy, Failed, Invalid };

// All changes to the ownership of a key and its native output are serialized.
// No sleeps, callbacks into business modules or timed waits under this mutex.
class KeyOutput {
public:
    explicit KeyOutput(KeyActions device);
    KeyResult hold(KeySource source, int key, bool exclusive = false);
    KeyResult repeat(KeySource source, int key, double now);
    KeyResult release(KeySource source, int key, bool existing = false);
    void retryReleases();
    static KeyActions actions(std::shared_ptr<KeyOutput> output, KeySource source);
private:
    struct Key {
        unsigned owners = 0, exclusive = 0;
        bool sent = false;
        AutoFirePulse pulse;
    };
    KeyActions device_;
    std::array<Key, 256> keys_{};
    std::mutex mutex_;
    std::atomic_bool retry_needed_{false};
};
}
