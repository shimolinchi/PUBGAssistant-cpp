#include "KeyOutput.hpp"
#include <stdexcept>

namespace pubg {
namespace {
unsigned bit(KeySource source) { return 1u << static_cast<unsigned>(source); }
bool valid(int key) { return key > 0 && key < 256; }
}
KeyOutput::KeyOutput(KeyActions device) : device_(std::move(device)) {
    if (!device_.is_down || !device_.send || !device_.physical_down)
        throw std::invalid_argument("Incomplete key output backend");
}

KeyResult KeyOutput::hold(KeySource source, int key, bool exclusive) {
    if (!valid(key)) return KeyResult::Invalid;
    retryReleases();
    std::lock_guard lock(mutex_);
    auto& k = keys_[key];
    if (!k.owners && k.sent) return KeyResult::Failed;
    const unsigned owner = bit(source);
    if ((k.exclusive && k.exclusive != owner) || (exclusive && (k.owners & ~owner)))
        return KeyResult::Busy;
    if (exclusive && (device_.physical_down(key) || (!k.owners && device_.is_down(key)))) return KeyResult::Busy;
    if (!k.sent && !device_.is_down(key)) {
        if (!device_.send(key, true)) return KeyResult::Failed;
        k.sent = true;
    }
    k.owners |= owner;
    k.exclusive = exclusive ? owner : 0;
    k.pulse = {};
    return KeyResult::Ok;
}

KeyResult KeyOutput::repeat(KeySource source, int key, double now) {
    if (!valid(key)) return KeyResult::Invalid;
    retryReleases();
    std::lock_guard lock(mutex_);
    auto& k = keys_[key];
    if (!k.owners && k.sent) return KeyResult::Failed;
    const unsigned owner = bit(source);
    if ((k.owners & ~owner) || device_.physical_down(key)) return KeyResult::Busy;
    AutoFirePulse next = k.pulse;
    if (const auto edge = next.update(true, now); edge && k.sent != *edge) {
        if (!device_.send(key, *edge)) return KeyResult::Failed;
        k.sent = *edge;
    }
    k.owners = k.exclusive = owner;
    k.pulse = next;
    return KeyResult::Ok;
}

KeyResult KeyOutput::release(KeySource source, int key, bool existing) {
    if (!valid(key)) return KeyResult::Invalid;
    std::lock_guard lock(mutex_);
    auto& k = keys_[key];
    const unsigned owner = bit(source);
    if (existing && (k.owners & ~owner)) return KeyResult::Busy;
    if (!(k.owners & owner) && !existing) return KeyResult::Ok;
    k.owners &= ~owner;
    if (k.owners) return KeyResult::Ok;
    k.exclusive = 0;
    k.pulse = {};
    if (existing || (k.sent && !device_.physical_down(key))) {
        if (!device_.send(key, false)) {
            k.sent = true;
            retry_needed_ = true;
            return KeyResult::Failed;
        }
    }
    k = {};
    return KeyResult::Ok;
}

void KeyOutput::retryReleases() {
    if (!retry_needed_.load(std::memory_order_acquire) || !retry_needed_.exchange(false)) return;
    std::lock_guard lock(mutex_);
    for (int key = 1; key < 256; ++key) {
        auto& k = keys_[key];
        if (!k.owners && k.sent) {
            if (device_.physical_down(key) || device_.send(key, false)) k = {};
            else retry_needed_ = true;
        }
    }
}

KeyActions KeyOutput::actions(std::shared_ptr<KeyOutput> output, KeySource source) {
    KeyActions actions;
    actions.is_down = output->device_.is_down;
    actions.physical_down = output->device_.physical_down;
    actions.send = [output, source](int key, bool down) {
        return (down ? output->hold(source, key) : output->release(source, key)) == KeyResult::Ok;
    };
    actions.release_existing = [output, source](int key) { return output->release(source, key, true) == KeyResult::Ok; };
    return actions;
}
}
