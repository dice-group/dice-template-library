#ifndef DICE_TEMPLATELIBRARY_BATCHEDSPSCCHANNEL_HPP
#define DICE_TEMPLATELIBRARY_BATCHEDSPSCCHANNEL_HPP

#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace dice::template_library {

    /**
     * A single producer, single consumer channel that transfers the elements in batches.
     * The consumer receives the elements in FIFO order, there is one synchronization per batch.
     * Three buffers rotate between producer and consumer, thus there are no allocations after construction.
     *
     * @note the consumer only sees a batch when it is full, or after `flush()` or `close()`. This channel is optimized for throughput, NOT latency.
     * @warning `close()` and `cancel()` notify the other thread after they set the closed state, thus the other thread can see
     *      the closed state before they return. Do not destroy the channel before they return (e.g. join the other thread first).
     */
    template<typename T>
    struct batched_spsc_channel {
        using value_type = T;
        using size_type = size_t;
        using difference_type = std::ptrdiff_t;

    private:
        static constexpr uint32_t index_mask = 0b11;
        static constexpr uint32_t full_flag = 0b100;   ///< the buffer in slot_ is a batch for the consumer
        static constexpr uint32_t closed_flag = 0b1000;///< the channel is closed

        // The data of the producer and of the consumer are on different cache lines.
        // The value is a constant, because `std::hardware_destructive_interference_size` changes with the compiler and its flags.
        static constexpr size_t cache_line = 128;

        struct alignas(cache_line) buffer : std::vector<T> {};

    public:
        using reference = buffer::reference;
        using pointer = buffer::pointer;

    private:
        // only one thread uses a buffer at a time.
        std::array<buffer, 3> bufs_;

        // producer only
        alignas(cache_line) uint32_t push_buf_ = 0;         ///< buffer of the producer
        bool push_closed_ = false;                          ///< a flush returned false

        bool split_ = false; ///< Only `split()` uses this flag, before the threads start.

        // consumer only
        alignas(cache_line) uint32_t pop_buf_ = 1;          ///< buffer of the consumer
        typename buffer::iterator pop_cur_{};               ///< next element in the buffer of the consumer
        typename buffer::iterator pop_end_{};               ///< end of the buffer of the consumer

        // communication between producer and consumer
        alignas(cache_line) std::atomic<uint32_t> slot_ = 2;///< index of the buffer in transit, plus flags

        /// wait while the flags of slot_ are equal to blocked
        uint32_t wait_while(uint32_t blocked) const noexcept {
            auto slot = slot_.load(std::memory_order_acquire);
            while ((slot & ~index_mask) == blocked) {
                slot_.wait(slot, std::memory_order_acquire);
                slot = slot_.load(std::memory_order_acquire);
            }
            return slot;
        }

        /// consumer: exchange the buffer `own` with the full buffer in `slot_`, and clear `full_flag`
        /// @param slot value of `slot_`, with `full_flag` set. In this state, the producer does not change the index or `full_flag`.
        ///     Thus, one xor is sufficient, and a concurrent `closed_flag` stays intact.
        void exchange(uint32_t &own, uint32_t slot) noexcept {
            slot_.fetch_xor(((slot ^ own) & index_mask) | full_flag, std::memory_order_acq_rel);
            own = slot & index_mask;
            slot_.notify_one();
        }

        /// consumer: if the buffer is exhausted, exchange it for the next batch (stays empty if closed)
        void fill() noexcept {
            if (pop_cur_ != pop_end_) {
                return;
            }

            bufs_[pop_buf_].clear();
            if (auto const slot = wait_while(0); slot & full_flag) {
                exchange(pop_buf_, slot);
            }

            auto &buf = bufs_[pop_buf_];
            pop_cur_ = buf.begin();
            pop_end_ = buf.end();
        }

    public:
        /// construct a channel with a batch size of 1024
        batched_spsc_channel() : batched_spsc_channel(1024) {}

        /**
         * @param batch_size number of elements that the producer collects before the consumer receives them
         */
        explicit batched_spsc_channel(size_t batch_size) {
            static_assert(std::is_move_constructible_v<T> || std::is_copy_constructible_v<T>,
                          "T must be move constructible or copy constructible");
            assert(batch_size > 0);
            for (auto &buf : bufs_) {
                buf.reserve(batch_size);
            }
        }

        // there is no way to safely implement these with concurrent access
        batched_spsc_channel(batched_spsc_channel const &other) = delete;
        batched_spsc_channel(batched_spsc_channel &&other) = delete;
        batched_spsc_channel &operator=(batched_spsc_channel const &other) = delete;
        batched_spsc_channel &operator=(batched_spsc_channel &&other) = delete;

        ~batched_spsc_channel() noexcept = default;

        /**
         * Producer: flush, then close the channel.
         * If the batch is not empty, this call blocks while the consumer did not yet take the previous batch, like `flush()`.
         * The consumer can still receive the elements that are already flushed.
         * A consumer that stops early calls `cancel()` instead.
         *
         * @return false if the channel was already closed. In that case, the producer drops the elements of the last batch.
         */
        bool close() noexcept {
            bool const flushed = flush();
            cancel();
            return flushed;
        }

        /**
         * Consumer (or producer): close the channel without a flush.
         * After this, the producer drops its elements and flush() returns false.
         */
        void cancel() noexcept {
            slot_.fetch_or(closed_flag, std::memory_order_release);
            slot_.notify_one();
        }

        /**
         * @return true if this channel is closed
         */
        [[nodiscard]] bool closed() const noexcept {
            return (slot_.load(std::memory_order_acquire) & closed_flag) != 0;
        }

        /**
         * Producer: give the current batch to the consumer.
         * Blocks while the consumer did not yet take the previous batch.
         *
         * @return false if the channel is closed, the elements of the batch are then dropped
         */
        bool flush() noexcept {
            auto &buf = bufs_[push_buf_];
            if (buf.empty()) {
                push_closed_ = closed();
                return !push_closed_;
            }

            auto slot = wait_while(full_flag);
            // CAS, because the consumer can set `closed_flag` after `wait_while()`
            if ((slot & closed_flag) || !slot_.compare_exchange_strong(slot, push_buf_ | full_flag,
                                                                      std::memory_order_acq_rel, std::memory_order_acquire)) {
                buf.clear();
                push_closed_ = true;
                return false;
            }

            push_buf_ = slot & index_mask;
            slot_.notify_one();
            return true;
        }

        /**
         * Producer: emplace an element into the current batch, flushes if the batch is full.
         * If the batch is full, this call blocks like `flush()`.
         * `push(value_type &&)` can move from its argument, also if it returns false.
         *
         * @return false if this or an earlier flush failed because the channel is closed. The producer then drops the batch and this element.
         * @note a close is only detected at a flush
         */
        template<typename ...Args>
        bool emplace(Args &&...args) noexcept(std::is_nothrow_constructible_v<value_type, decltype(std::forward<Args>(args))...>) {
            if (push_closed_) [[unlikely]] {
                return false;
            }
            auto &buf = bufs_[push_buf_];
            buf.emplace_back(std::forward<Args>(args)...);
            return buf.size() < buf.capacity() || flush();
        }

        /// @see emplace
        bool push(value_type const &value) noexcept(std::is_nothrow_copy_constructible_v<value_type>) {
            return emplace(value);
        }

        /// @see emplace
        bool push(value_type &&value) noexcept(std::is_nothrow_move_constructible_v<value_type>) {
            return emplace(std::move(value));
        }

        using sentinel = std::default_sentinel_t;

        struct iterator {
            using value_type = T;
            using difference_type = std::ptrdiff_t;
            using reference = buffer::reference;
            using pointer = buffer::pointer;
            using iterator_category = std::input_iterator_tag;

        private:
            batched_spsc_channel *chan_;

        public:
            explicit iterator(batched_spsc_channel *chan) noexcept : chan_{chan} {
                if (chan_->pop_cur_ != chan_->pop_end_) {
                    ++chan_->pop_cur_;// an earlier iterator shows this element
                }
                chan_->fill();
            }

            reference operator*() const noexcept {
                assert(chan_->pop_cur_ != chan_->pop_end_);
                return *chan_->pop_cur_;
            }

            pointer operator->() const noexcept {
                return &**this;
            }

            iterator &operator++() noexcept {
                // a new iterator in the loop body, or an inner loop, can move the position to the end
                if (chan_->pop_cur_ == chan_->pop_end_ || ++chan_->pop_cur_ == chan_->pop_end_) {
                    chan_->fill();
                }
                return *this;
            }

            void operator++(int) noexcept {
                ++*this;
            }

            bool operator==(sentinel) const noexcept {
                return chan_->pop_cur_ == chan_->pop_end_;
            }
        };

        /**
         * Consumer: an iterator over all present and future elements of this channel
         * @note iterator == end() is true once the channel is closed and all flushed elements are consumed
         * @note all iterators show the element at the position of the consumer. Like `begin()` of `channel`, `begin()`
         *     and the constructor of `iterator` step over the element that an earlier iterator shows. Thus, after a
         *     `break`, the next `begin()` starts at the next element. A check `begin() != end()` consumes the element
         *     that it finds, and a loop over `std::views::take(n)` consumes up to `n + 1` elements.
         * @note a reference to an element is valid until the consumer calls `++`, `begin()` or the constructor of
         *     `iterator` again.
         */
        [[nodiscard]] iterator begin() noexcept {
            return iterator{this};
        }

        [[nodiscard]] sentinel end() const noexcept {
            return std::default_sentinel;
        }

    private:
        class endpoint {
            friend struct batched_spsc_channel;

            batched_spsc_channel *chan_;

            explicit endpoint(batched_spsc_channel &chan) noexcept : chan_{&chan} {}

        protected:
            endpoint(endpoint &&other) noexcept : chan_{std::exchange(other.chan_, nullptr)} {}

            endpoint &operator=(endpoint &&other) noexcept {
                chan_ = std::exchange(other.chan_, nullptr);
                return *this;
            }

            batched_spsc_channel &channel() const noexcept {
                assert(chan_ != nullptr);
                return *chan_;
            }

            [[nodiscard]] bool closed() const noexcept {
                return channel().closed();
            }
        };

    public:
        /// The producer uses this endpoint to send batches to the consumer.
        class sender : private endpoint {
            using endpoint::endpoint;

        public:
            using value_type = T;
            using endpoint::closed;

            template<typename... Args>
            bool emplace(Args &&...args) noexcept(std::is_nothrow_constructible_v<T, Args &&...>) {
                return this->channel().emplace(std::forward<Args>(args)...);
            }

            bool push(T const &value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
                return this->channel().push(value);
            }

            bool push(T &&value) noexcept(std::is_nothrow_move_constructible_v<T>) {
                return this->channel().push(std::move(value));
            }

            bool flush() noexcept {
                return this->channel().flush();
            }

            bool close() noexcept {
                return this->channel().close();
            }
        };

        /// The consumer uses this endpoint as an input range.
        class receiver : private endpoint {
            using endpoint::endpoint;

        public:
            using value_type = T;
            using iterator = batched_spsc_channel::iterator;
            using sentinel = batched_spsc_channel::sentinel;
            using endpoint::closed;

            void cancel() noexcept {
                this->channel().cancel();
            }

            [[nodiscard]] iterator begin() noexcept {
                return this->channel().begin();
            }

            [[nodiscard]] sentinel end() const noexcept {
                return this->channel().end();
            }
        };

        /**
         * Call `split()` once before you start the threads. Use only the endpoints after the split.
         * Keep the channel alive until both threads finish. After a move, use only the destination endpoint.
         *
         * The endpoint destructors do not close the channel. Call `sender::close()` to flush the last batch.
         * If the consumer stops early, call `receiver::cancel()` to release the producer.
         *
         * @return A sender and a receiver that each hold a pointer to this channel.
         * @throws std::logic_error if you call `split()` more than once.
         */
        [[nodiscard]] std::pair<sender, receiver> split() & {
            if (std::exchange(split_, true)) {
                throw std::logic_error{"batched_spsc_channel::split: cannot split a channel twice"};
            }
            return {sender{*this}, receiver{*this}};
        }
    };

}// namespace dice::template_library

#endif// DICE_TEMPLATELIBRARY_BATCHEDSPSCCHANNEL_HPP
