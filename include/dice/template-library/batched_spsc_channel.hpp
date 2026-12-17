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
    struct Sender;

    template<typename T>
    struct Receiver;

    /**
     * Create a channel that transfers elements in batches from one producer to one consumer in FIFO order.
     * The endpoints share three buffers. They exchange buffer indices once per batch.
     * You can move each endpoint to a thread. You cannot copy an endpoint.
     *
     * @param batch_size Number of elements per batch. Use a value greater than zero.
     * @return The sender and the receiver that own the channel.
     */
    template<typename T>
    [[nodiscard]] std::pair<Sender<T>, Receiver<T>> make_batched_spsc_channel(size_t batch_size = 1024);

    namespace detail {

        template<typename T>
        struct BatchedSpscState {
            static constexpr uint32_t index_mask = 0b11;
            static constexpr uint32_t full_flag = 0b100;
            static constexpr uint32_t closed_flag = 0b1000;
            static constexpr uint32_t final_flag = 0b10000;

            // Keep each buffer and the data for each endpoint on separate cache lines.
            static constexpr size_t cache_line = 128;
            struct alignas(cache_line) buffer : std::vector<T> {};
            std::array<buffer, 3> buffers;

            // Only the sender uses this buffer until it sets `final_flag`.
            alignas(cache_line) uint32_t push_buf = 0;
            bool push_closed = false;

            // All iterators of the receiver share one position, even after a move of the receiver.
            alignas(cache_line) uint32_t pop_buf = 1;
            typename buffer::iterator pop_cur{};
            typename buffer::iterator pop_end{};

            alignas(cache_line) std::atomic<uint32_t> slot = 2; ///< Index of the buffer in transit, plus flags.
        };

        template<typename T>
        [[nodiscard]] uint32_t wait_for_slot(BatchedSpscState<T> const &state, uint32_t blocked) noexcept {
            auto slot = state.slot.load(std::memory_order_acquire);
            while ((slot & ~BatchedSpscState<T>::index_mask) == blocked) {
                state.slot.wait(slot, std::memory_order_acquire);
                slot = state.slot.load(std::memory_order_acquire);
            }
            return slot;
        }

        template<typename T>
        void close_slot(BatchedSpscState<T> &state) noexcept {
            state.slot.fetch_or(BatchedSpscState<T>::closed_flag, std::memory_order_release);
            state.slot.notify_one();
        }

    } // namespace detail

    /// The producer collects elements in a batch and sends each full batch to the receiver.
    template<typename T>
    struct Sender {
        using value_type = T;

    private:
        friend std::pair<Sender<T>, Receiver<T>> make_batched_spsc_channel<T>(size_t);

        using state_type = detail::BatchedSpscState<T>;
        std::shared_ptr<state_type> state_;

        explicit Sender(std::shared_ptr<state_type> state) noexcept : state_{std::move(state)} {}

    public:
        Sender(Sender const &) = delete;
        Sender(Sender &&) noexcept = default;
        Sender &operator=(Sender const &) = delete;

        Sender &operator=(Sender &&other) noexcept {
            Sender next{std::move(other)};
            state_.swap(next.state_);
            return *this;
        }

        /// Publish the last batch in place. The slot can still contain the previous batch.
        ~Sender() noexcept {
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
            return (state_->slot.load(std::memory_order_acquire) & state_type::closed_flag) != 0;
        }

        /**
         * Send the current batch. If the batch contains elements, wait until the receiver takes the previous batch or closes the channel.
         * @return False if the channel is closed. In this case the sender drops the batch.
         */
        bool flush() noexcept {
            auto &state = *state_;
            auto &buf = state.buffers[state.push_buf];
            if (buf.empty()) {
                state.push_closed = closed();
                return !state.push_closed;
            }

            auto slot = detail::wait_for_slot(state, state_type::full_flag);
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
            detail::close_slot(*state_);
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
            return buf.size() < buf.capacity() || flush();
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
    struct Receiver {
    private:
        friend std::pair<Sender<T>, Receiver<T>> make_batched_spsc_channel<T>(size_t);

        using state_type = detail::BatchedSpscState<T>;
        std::shared_ptr<state_type> state_;

        explicit Receiver(std::shared_ptr<state_type> state) noexcept : state_{std::move(state)} {}

        static void fill(state_type &state) noexcept {
            state.buffers[state.pop_buf].clear();
            auto const slot = detail::wait_for_slot(state, 0);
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

            auto &buf = state.buffers[state.pop_buf];
            state.pop_cur = buf.begin();
            state.pop_end = buf.end();
        }

    public:
        using value_type = T;
        using sentinel = std::default_sentinel_t;

        Receiver(Receiver const &) = delete;
        Receiver(Receiver &&) noexcept = default;
        Receiver &operator=(Receiver const &) = delete;

        Receiver &operator=(Receiver &&other) noexcept {
            Receiver next{std::move(other)};
            state_.swap(next.state_);
            return *this;
        }

        ~Receiver() noexcept {
            if (state_) {
                close();
            }
        }

        [[nodiscard]] bool closed() const noexcept {
            return (state_->slot.load(std::memory_order_acquire) & state_type::closed_flag) != 0;
        }

        /// Close the channel without a flush and wake the sender. The receiver can still read all batches that the sender sent.
        void close() noexcept {
            detail::close_slot(*state_);
        }

        struct iterator {
            using value_type = T;
            using difference_type = std::ptrdiff_t;
            using reference = typename state_type::buffer::reference;
            using pointer = typename state_type::buffer::pointer;
            using iterator_category = std::input_iterator_tag;

        private:
            state_type *state_;

            void advance() noexcept {
                if (state_->pop_cur != state_->pop_end) {
                    ++state_->pop_cur;
                }
                if (state_->pop_cur == state_->pop_end) {
                    fill(*state_);
                }
            }

        public:
            explicit iterator(Receiver &receiver) noexcept : state_{receiver.state_.get()} {
                advance();
            }

            reference operator*() const noexcept {
                assert(state_->pop_cur != state_->pop_end);
                return *state_->pop_cur;
            }

            pointer operator->() const noexcept {
                return &**this;
            }

            iterator &operator++() noexcept {
                advance();
                return *this;
            }

            void operator++(int) noexcept {
                ++*this;
            }

            bool operator==(sentinel) const noexcept {
                return state_->pop_cur == state_->pop_end;
            }
        };

        /**
         * Wait for the next element or the end of the channel. All iterators share one position.
         * Each call to `begin()` or the iterator constructor advances past the current element.
         * After a `break`, the next call to `begin()` starts at the next element.
         * A reference to an element stays valid until the consumer advances or destroys the receiver.
         */
        [[nodiscard]] iterator begin() noexcept {
            return iterator{*this};
        }

        [[nodiscard]] sentinel end() const noexcept {
            return std::default_sentinel;
        }
    };

    template<typename T>
    [[nodiscard]] std::pair<Sender<T>, Receiver<T>> make_batched_spsc_channel(size_t batch_size) {
        static_assert(std::is_move_constructible_v<T> || std::is_copy_constructible_v<T>);
        assert(batch_size > 0);
        auto state = std::make_shared<detail::BatchedSpscState<T>>();
        for (auto &buf : state->buffers) {
            buf.reserve(batch_size);
        }
        return {Sender<T>{state}, Receiver<T>{std::move(state)}};
    }

} // namespace dice::template_library

#endif // DICE_TEMPLATELIBRARY_BATCHEDSPSCCHANNEL_HPP
