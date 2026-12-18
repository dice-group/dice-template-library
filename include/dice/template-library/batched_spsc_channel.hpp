#ifndef DICE_TEMPLATELIBRARY_BATCHEDSPSCCHANNEL_HPP
#define DICE_TEMPLATELIBRARY_BATCHEDSPSCCHANNEL_HPP

#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace dice::template_library {

    template<typename T>
    struct bspsc_sender;

    template<typename T>
    struct bspsc_receiver;

    namespace detail_batched_spsc_channel {

        template<typename T>
        struct bspsc_state {
            static constexpr uint32_t index_mask = 0b11;
            static constexpr uint32_t full_flag = 0b100;
            static constexpr uint32_t closed_flag = 0b1000;
            static constexpr uint32_t final_flag = 0b10000;

            // Keep each buffer and the data for each endpoint on separate cache lines.
            static constexpr size_t cache_line = 64;
            struct alignas(cache_line) buffer : std::vector<T> {};
            std::array<buffer, 3> buffers;

            // Only the sender uses this buffer until it sets `final_flag`.
            alignas(cache_line) uint32_t push_buf = 0;
            bool push_closed = false;
            size_t batch_size = 0;

            // All iterators of the receiver share one position, even after a move of the receiver.
            alignas(cache_line) uint32_t pop_buf = 1;
            size_t pop_pos = 0;

            alignas(cache_line) std::atomic<uint32_t> slot = 2; ///< Index of the buffer in transit, plus flags.

            [[nodiscard]] bool closed() const noexcept {
                return (slot.load(std::memory_order_acquire) & closed_flag) != 0;
            }

            [[nodiscard]] uint32_t wait_for_slot(uint32_t blocked) const noexcept {
                auto value = slot.load(std::memory_order_acquire);
                while ((value & ~index_mask) == blocked) {
                    slot.wait(value, std::memory_order_acquire);
                    value = slot.load(std::memory_order_acquire);
                }
                return value;
            }

            void close_slot() noexcept {
                slot.fetch_or(closed_flag, std::memory_order_release);
                slot.notify_one();
            }
        };

    } // namespace detail_batched_spsc_channel

    /**
     * Create a channel that transfers elements in batches from one producer to one consumer in FIFO order.
     * The endpoints share three buffers. They exchange buffer indices once per batch.
     * You can move each endpoint to a thread. You cannot copy an endpoint.
     * After you move an endpoint, you can only destroy the source or assign another endpoint to it.
     *
     * @warning If the consumer exits early, this declaration order can cause a deadlock.
     * @code
     * auto [tx, rx] = dtl::make_batched_spsc_channel<int>(64);
     * std::jthread const producer{produce, std::move(tx)};
     * @endcode
     * At scope exit, the destructor of `producer` joins the thread before the destructor of `rx` closes the channel.
     * The stop request alone does not wake a producer that waits in `flush()`.
     *
     * Declare `producer` first so that `rx` closes the channel before the join, even on an exception.
     * @code
     * std::jthread producer;
     * auto [tx, rx] = dtl::make_batched_spsc_channel<int>(64);
     * producer = std::jthread{produce, std::move(tx)};
     * @endcode
     * In `produce`, return when `push()` returns `false`.
     * If you call `producer.join()` after an early exit from the loop, call `rx.close()` first.
     *
     * @param batch_size Number of elements per batch. Use a value greater than zero.
     * @return The sender and the receiver that own the channel.
     */
    template<typename T>
    [[nodiscard]] std::pair<bspsc_sender<T>, bspsc_receiver<T>> make_batched_spsc_channel(size_t batch_size = 1024) {
        static_assert(
            std::is_move_constructible_v<T> || std::is_copy_constructible_v<T>,
            "T must be move constructible or copy constructible"
        );
        assert(batch_size > 0);
        auto state = std::make_shared<detail_batched_spsc_channel::bspsc_state<T>>();
        state->batch_size = batch_size;
        for (auto &buf : state->buffers) {
            buf.reserve(batch_size);
        }
        return {bspsc_sender<T>{state}, bspsc_receiver<T>{std::move(state)}};
    }

    /// The sender collects elements in a batch and sends each full batch to the receiver.
    template<typename T>
    struct bspsc_sender {
        using value_type = T;

    private:
        friend std::pair<bspsc_sender<T>, bspsc_receiver<T>> make_batched_spsc_channel<T>(size_t);

        using state_type = detail_batched_spsc_channel::bspsc_state<T>;
        std::shared_ptr<state_type> state_;

        explicit bspsc_sender(std::shared_ptr<state_type> state) noexcept : state_{std::move(state)} {}

    public:
        bspsc_sender(bspsc_sender const &) = delete;
        bspsc_sender(bspsc_sender &&) noexcept = default;
        bspsc_sender &operator=(bspsc_sender const &) = delete;

        bspsc_sender &operator=(bspsc_sender &&other) noexcept {
            // The destructor of `next` publishes the last batch of the old channel.
            bspsc_sender next{std::move(other)};
            state_.swap(next.state_);
            return *this;
        }

        /// Publish the last batch in place. The slot can still contain the previous batch.
        ~bspsc_sender() noexcept {
            if (!state_) {
                return;
            }

            auto slot = state_->slot.load(std::memory_order_relaxed);
            while (!(slot & state_type::closed_flag)) {
                // Retry if the receiver took the previous batch. Stop if it closed the channel.
                if (state_->slot.compare_exchange_weak(
                        slot,
                        slot | state_type::closed_flag | state_type::final_flag,
                        std::memory_order_release,
                        std::memory_order_relaxed
                    )) {
                    state_->slot.notify_one();
                    return;
                }
            }
            state_->buffers[state_->push_buf].clear();
        }

        [[nodiscard]] bool closed() const noexcept {
            return state_->closed();
        }

        /**
         * Send the current batch. If the batch contains elements, wait until the receiver takes the previous batch or closes the channel.
         * @return False if the channel is closed. In this case the sender drops the batch.
         */
        bool flush() noexcept {
            auto &state = *state_;
            auto &buf = state.buffers[state.push_buf];
            if (buf.empty()) {
                state.push_closed = state.closed();
                return !state.push_closed;
            }

            auto slot = state.wait_for_slot(state_type::full_flag);
            // The receiver can close the channel between the wait and the exchange.
            if ((slot & state_type::closed_flag)
                || !state.slot.compare_exchange_strong(
                    slot,
                    state.push_buf | state_type::full_flag,
                    std::memory_order_acq_rel,
                    std::memory_order_acquire
                )) {
                buf.clear();
                state.push_closed = true;
                return false;
            }

            state.push_buf = slot & state_type::index_mask;
            state.slot.notify_one();
            return true;
        }

        /**
         * Flush the last batch and close the channel. This call can block like `flush()`.
         * @return False if the channel was already closed at the flush.
         */
        bool close() noexcept {
            bool const flushed = flush();
            state_->close_slot();
            return flushed;
        }

        /**
         * Construct an element in the current batch. A full batch triggers a call to `flush()`, which can block.
         * @return False if this flush or an earlier flush failed. The sender detects a closed channel only at a flush.
         */
        template<typename... Args>
        bool emplace(Args &&...args) noexcept(std::is_nothrow_constructible_v<T, Args &&...>) {
            auto &state = *state_;
            if (state.push_closed) [[unlikely]] {
                return false;
            }
            auto &buf = state.buffers[state.push_buf];
            buf.emplace_back(std::forward<Args>(args)...);
            return buf.size() < state.batch_size || flush();
        }

        /// Copy an element into the batch. See `emplace()` for the return value.
        bool push(T const &value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            return emplace(value);
        }

        /// This call can move from `value` even if it returns false.
        bool push(T &&value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            return emplace(std::move(value));
        }
    };

    /// The consumer reads the batches as one input range.
    template<typename T>
    struct bspsc_receiver {
    private:
        friend std::pair<bspsc_sender<T>, bspsc_receiver<T>> make_batched_spsc_channel<T>(size_t);

        using state_type = detail_batched_spsc_channel::bspsc_state<T>;
        std::shared_ptr<state_type> state_;

        explicit bspsc_receiver(std::shared_ptr<state_type> state) noexcept : state_{std::move(state)} {}

        static void fill(state_type &state) noexcept {
            auto &buf = state.buffers[state.pop_buf];
            if (state.pop_pos < buf.size()) {
                return;
            }

            buf.clear();
            state.pop_pos = 0;
            auto const slot = state.wait_for_slot(0);
            if (slot & state_type::full_flag) {
                // Exchange the indices and clear only `full_flag`. The sender can set the other flags at the same time.
                auto const mask = ((slot ^ state.pop_buf) & state_type::index_mask) | state_type::full_flag;
                state.slot.fetch_xor(mask, std::memory_order_acq_rel);
                state.pop_buf = slot & state_type::index_mask;
                state.slot.notify_one();
            } else if (slot & state_type::final_flag) {
                // Take the last batch only after the batch in the slot.
                state.pop_buf = state.push_buf;
            }
        }

    public:
        using value_type = T;
        using sentinel = std::default_sentinel_t;

        bspsc_receiver(bspsc_receiver const &) = delete;
        bspsc_receiver(bspsc_receiver &&) noexcept = default;
        bspsc_receiver &operator=(bspsc_receiver const &) = delete;

        bspsc_receiver &operator=(bspsc_receiver &&other) noexcept {
            // The destructor of `next` closes the old channel and wakes its sender.
            bspsc_receiver next{std::move(other)};
            state_.swap(next.state_);
            return *this;
        }

        ~bspsc_receiver() noexcept {
            if (state_) {
                close();
            }
        }

        [[nodiscard]] bool closed() const noexcept {
            return state_->closed();
        }

        /// Close the channel without a flush and wake the sender. The receiver can still read all batches that the sender sent.
        void close() noexcept {
            state_->close_slot();
        }

        /// Like `std::istream_iterator`, this iterator reads an element on construction from its source and on each increment.
        /// `operator*()` returns the current element. All iterators of a receiver share one position.
        struct iterator {
            using value_type = T;
            using difference_type = std::ptrdiff_t;
            using reference = typename state_type::buffer::reference;
            using pointer = typename state_type::buffer::pointer;
            using iterator_category = std::input_iterator_tag;

        private:
            state_type *state_;

        public:
            explicit iterator(bspsc_receiver &receiver) noexcept : state_{receiver.state_.get()} {
                if (state_->pop_pos < state_->buffers[state_->pop_buf].size()) {
                    ++state_->pop_pos;
                }
                fill(*state_);
            }

            reference operator*() const noexcept {
                return state_->buffers[state_->pop_buf][state_->pop_pos];
            }

            pointer operator->() const noexcept {
                return &**this;
            }

            iterator &operator++() noexcept {
                ++state_->pop_pos;
                fill(*state_);
                return *this;
            }

            void operator++(int) noexcept {
                ++*this;
            }

            bool operator==(sentinel) const noexcept {
                return state_->pop_pos == state_->buffers[state_->pop_buf].size();
            }
        };

        /**
         * Wait for the next element or the end of the channel.
         * Both `rx.begin()` and direct construction of an iterator from `rx` advance past the current element.
         * After a `break`, the next call to `begin()` starts at the next element.
         * A check such as `begin() != end()` consumes the element that it finds.
         * A reference to an element stays valid until the consumer advances, assigns to the receiver or destroys the receiver.
         * An iterator stays valid until the consumer assigns to the receiver or destroys the receiver.
         *
         * @warning Range adaptors can block after the last element that you request.
         * A loop over `rx | std::views::take(n)` or `std::views::counted(rx.begin(), n)` can consume up to `n + 1` elements.
         * The algorithm `std::ranges::copy_n` can also read one extra element.
         * If element `n` ends a batch, the last increment can wait for element `n + 1` or the end of the channel.
         * If the producer waits for a reply before it sends the next batch, both threads can deadlock.
         *
         * To stop after `n` elements, use a counter and `break` in a loop over `rx`.
         * If `n` is zero, skip the loop because `begin()` can block.
         */
        [[nodiscard]] iterator begin() noexcept {
            return iterator{*this};
        }

        [[nodiscard]] sentinel end() const noexcept {
            return std::default_sentinel;
        }
    };

} // namespace dice::template_library

#endif // DICE_TEMPLATELIBRARY_BATCHEDSPSCCHANNEL_HPP
