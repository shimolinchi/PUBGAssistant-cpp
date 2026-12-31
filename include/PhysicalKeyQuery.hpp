#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace pubg {
// The query is published independently of module locks: action cleanup may run
// while the host holds its state lock and waits for the action to stop.
class PhysicalKeyQuery final {
public:
    using Function = std::function<bool(int)>;
    explicit PhysicalKeyQuery(Function query = {}) {
        set(std::move(query));
    }
    void set(Function query) {
        query_.store(
            query ? std::make_shared<const Function>(std::move(query)) : nullptr,
            std::memory_order_release);
    }
    [[nodiscard]] std::optional<bool> state(int key) const {
        const auto query = query_.load(std::memory_order_acquire);
        return query ? std::optional<bool>((*query)(key)) : std::nullopt;
    }
    [[nodiscard]] bool down(int key) const {
        return state(key).value_or(false);
    }

private:
    std::atomic<std::shared_ptr<const Function>> query_;
};
} // namespace pubg
