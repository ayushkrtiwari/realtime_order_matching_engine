#pragma once

#include "ome/matching_engine.hpp"
#include "ome/spsc_ring_buffer.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <immintrin.h>
#endif

namespace ome {

inline void cpu_relax() noexcept {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    _mm_pause();
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#endif
}

/// Command kind sent from gateway thread to matching thread.
enum class CommandType : std::uint8_t {
    SubmitOrder = 0,
    CancelOrder = 1,
    ModifyOrder = 2,
    Shutdown = 3
};

/// Fixed-size cache-friendly inbound command queued through the SPSC ring buffer.
struct EngineCommand {
    CommandType kind{CommandType::SubmitOrder};
    OrderRequest order{};
    OrderId target_id{0};
    Price new_price{0};
    Quantity new_qty{0};

    static EngineCommand submit(const OrderRequest& req) noexcept {
        EngineCommand cmd;
        cmd.kind = CommandType::SubmitOrder;
        cmd.order = req;
        return cmd;
    }

    static EngineCommand cancel(OrderId id) noexcept {
        EngineCommand cmd;
        cmd.kind = CommandType::CancelOrder;
        cmd.target_id = id;
        return cmd;
    }

    static EngineCommand modify(OrderId id, Price price, Quantity qty) noexcept {
        EngineCommand cmd;
        cmd.kind = CommandType::ModifyOrder;
        cmd.target_id = id;
        cmd.new_price = price;
        cmd.new_qty = qty;
        return cmd;
    }

    static EngineCommand shutdown() noexcept {
        EngineCommand cmd;
        cmd.kind = CommandType::Shutdown;
        return cmd;
    }
};

/// Event emitted from the matching thread back to the gateway/downstream consumer.
enum class EventType : std::uint8_t {
    OrderAck = 0,
    CancelAck = 1,
    ModifyAck = 2,
    TradeExecution = 3
};

struct EngineEvent {
    EventType kind{EventType::OrderAck};
    bool cancel_success{false};
    OrderId cancel_id{0};
    union {
        OrderResult order_result{};
        ModifyResult modify_result;
        Trade trade;
    };
};

/// Asynchronous matching pipeline bridging a gateway producer thread and a dedicated
/// matching consumer thread via lock-free SPSC ring buffers.
template <std::size_t QueueCapacity = 65536>
class ThreadedMatchingEngine {
public:
    explicit ThreadedMatchingEngine(BookStrategy strategy = BookStrategy::FlatArray,
                                    const OrderBookConfig& config = OrderBookConfig{})
        : engine_(strategy, config) {}

    ~ThreadedMatchingEngine() {
        stop();
    }

    ThreadedMatchingEngine(const ThreadedMatchingEngine&) = delete;
    ThreadedMatchingEngine& operator=(const ThreadedMatchingEngine&) = delete;

    void start() {
        if (running_.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        stop_requested_.store(false, std::memory_order_release);
        worker_ = std::thread(&ThreadedMatchingEngine::run_loop, this);
    }

    /// Gracefully drains pending commands and stops the matching thread.
    void stop() {
        if (!running_.exchange(false, std::memory_order_acq_rel)) {
            return;
        }
        while (!inbound_.try_push(EngineCommand::shutdown())) {
            std::this_thread::yield();
        }
        if (worker_.joinable()) {
            worker_.join();
        }
    }

    /// Non-blocking submission from the single gateway thread.
    bool try_submit(const EngineCommand& cmd) noexcept {
        return inbound_.try_push(cmd);
    }

    /// Blocking/spinning submission from the single gateway thread.
    void submit(const EngineCommand& cmd) noexcept {
        unsigned spins = 0;
        while (!inbound_.try_push(cmd)) {
            if (++spins < 64u) {
                cpu_relax();
            } else {
                spins = 0;
                std::this_thread::yield();
            }
        }
    }

    /// Non-blocking poll of outbound execution events from a single reader thread.
    bool try_poll_event(EngineEvent& out) noexcept {
        return outbound_.try_pop(out);
    }

    [[nodiscard]] std::uint64_t processed_commands() const noexcept {
        return processed_commands_.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool is_running() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

    /// Safe to inspect after stop() has joined the matching thread.
    [[nodiscard]] const MatchingEngine& engine() const noexcept { return engine_; }

private:
    void push_outbound(const EngineEvent& ev) noexcept {
        unsigned spins = 0;
        while (!outbound_.try_push(ev)) {
            if (stop_requested_.load(std::memory_order_acquire)) {
                return;
            }
            if (++spins < 64u) {
                cpu_relax();
            } else {
                spins = 0;
                std::this_thread::yield();
            }
        }
    }

    void run_loop() {
        std::vector<Trade> trades;
        trades.reserve(64);
        EngineCommand cmd;
        unsigned idle_spins = 0;

        for (;;) {
            if (!inbound_.try_pop(cmd)) {
                if (++idle_spins < 64u) {
                    cpu_relax();
                } else {
                    idle_spins = 0;
                    std::this_thread::yield();
                }
                continue;
            }
            idle_spins = 0;

            if (cmd.kind == CommandType::Shutdown) {
                break;
            }

            trades.clear();
            switch (cmd.kind) {
                case CommandType::SubmitOrder: {
                    const OrderResult res = engine_.submit_order(cmd.order, trades);
                    for (const auto& t : trades) {
                        EngineEvent tev{};
                        tev.kind = EventType::TradeExecution;
                        tev.trade = t;
                        push_outbound(tev);
                    }
                    EngineEvent aev{};
                    aev.kind = EventType::OrderAck;
                    aev.order_result = res;
                    push_outbound(aev);
                    break;
                }
                case CommandType::CancelOrder: {
                    const bool ok = engine_.cancel_order(cmd.target_id);
                    EngineEvent cev{};
                    cev.kind = EventType::CancelAck;
                    cev.cancel_id = cmd.target_id;
                    cev.cancel_success = ok;
                    push_outbound(cev);
                    break;
                }
                case CommandType::ModifyOrder: {
                    const ModifyResult res = engine_.modify_order(
                        cmd.target_id, cmd.new_price, cmd.new_qty, trades);
                    for (const auto& t : trades) {
                        EngineEvent tev{};
                        tev.kind = EventType::TradeExecution;
                        tev.trade = t;
                        push_outbound(tev);
                    }
                    EngineEvent mev{};
                    mev.kind = EventType::ModifyAck;
                    mev.modify_result = res;
                    push_outbound(mev);
                    break;
                }
                case CommandType::Shutdown:
                    break;
            }

            processed_commands_.fetch_add(1, std::memory_order_release);
        }
    }

    MatchingEngine engine_;
    SpscRingBuffer<EngineCommand, QueueCapacity> inbound_;
    SpscRingBuffer<EngineEvent, QueueCapacity> outbound_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<std::uint64_t> processed_commands_{0};
    std::thread worker_;
};

}  // namespace ome
