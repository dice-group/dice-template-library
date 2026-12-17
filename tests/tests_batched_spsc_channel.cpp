#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <dice/template-library/batched_spsc_channel.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <future>
#include <memory>
#include <ranges>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

TEST_SUITE("batched_spsc_channel") {
    namespace dtl = dice::template_library;

    template<typename E>
    concept can_push = requires (E &e) { e.push(1); };

    using state = dtl::detail_batched_spsc_channel::bspsc_state<int>;
    using sender = dtl::bspsc_sender<int>;
    using receiver = dtl::bspsc_receiver<int>;

    static_assert(std::same_as<decltype(dtl::make_batched_spsc_channel<int>()), std::pair<sender, receiver>>);
    static_assert(std::same_as<decltype(std::declval<sender &>().close()), bool>);
    static_assert(std::same_as<decltype(std::declval<receiver &>().close()), void>);

    static_assert(!std::constructible_from<sender, std::shared_ptr<state>>);
    static_assert(!std::constructible_from<receiver, std::shared_ptr<state>>);
    static_assert(sizeof(sender) == sizeof(std::shared_ptr<state>));
    static_assert(sizeof(receiver) == sizeof(std::shared_ptr<state>));
    static_assert(std::movable<sender> && !std::copy_constructible<sender>);
    static_assert(std::movable<receiver> && !std::copy_constructible<receiver>);
    static_assert(!std::is_copy_assignable_v<sender> && !std::is_copy_assignable_v<receiver>);
    static_assert(can_push<sender>);
    static_assert(!can_push<receiver>);
    static_assert(!std::ranges::range<sender>);
    static_assert(std::ranges::input_range<receiver>);
    static_assert(noexcept(std::declval<sender &>().emplace(1)));
    static_assert(!noexcept(std::declval<dtl::bspsc_sender<std::string> &>().emplace("text")));

    TEST_CASE("the sender can flush and close the channel explicitly") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(4);
        CHECK_FALSE(tx.closed());
        CHECK_FALSE(rx.closed());

        int const first = 1;
        CHECK(tx.push(first));
        CHECK(tx.emplace(2));
        CHECK(tx.flush());
        auto it = rx.begin();
        REQUIRE(it != rx.end());
        CHECK_EQ(*it, 1);
        CHECK(tx.push(3));
        CHECK(tx.close());
        CHECK(tx.closed());
        REQUIRE(rx.closed());
        auto consumer = std::move(rx);
        ++it;
        REQUIRE(it != consumer.end());
        CHECK_EQ(*it, 2);
        CHECK(std::ranges::equal(consumer, std::array{3}));
    }

    TEST_CASE("the sender transfers full batches and a partial batch to the receiver") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<std::unique_ptr<int>>(3);
        std::jthread const producer{[tx = std::move(tx)]() mutable {
            for (int ix = 0; ix < 10; ++ix) {
                CHECK(tx.push(std::make_unique<int>(ix)));
            }
        }};

        int expected = 0;
        for (auto const &value : rx) {
            CHECK_EQ(*value, expected++);
        }
        CHECK_EQ(expected, 10);
    }

    TEST_CASE("the sender destructor wakes a consumer that waits for the first batch") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(2);
        REQUIRE(tx.push(1));
        std::atomic<bool> ready = false;
        auto consumer = std::async(std::launch::async, [&] {
            ready = true;
            ready.notify_one();
            return std::ranges::equal(rx, std::array{1});
        });

        ready.wait(false);
        CHECK(consumer.wait_for(std::chrono::milliseconds{50}) == std::future_status::timeout);
        { auto source = std::move(tx); }
        if (consumer.wait_for(std::chrono::seconds{5}) == std::future_status::timeout) {
            rx.close(); // Wake the consumer so that the test can report the failure.
            FAIL("The sender destructor did not wake the consumer.");
        }
        CHECK(consumer.get());
    }

    TEST_CASE("the sender destructor preserves the order of both batches at the end of the channel") {
        size_t errors = 0;
        for (int trial = 0; trial < 1000; ++trial) {
            // The receiver can take the previous batch while the destructor publishes the last batch.
            auto [tx, rx] = dtl::make_batched_spsc_channel<int>(2);
            std::jthread const producer{[tx = std::move(tx)]() mutable {
                for (int ix = 0; ix < 21; ++ix) {
                    tx.push(ix);
                }
            }};
            int received = 0;
            for (int const value : rx) {
                errors += value != received++;
            }
            errors += received != 21;
        }
        CHECK_EQ(errors, 0U);
    }

    TEST_CASE("the sender destructor cannot publish a partial batch after the receiver closes the channel") {
        size_t errors = 0;
        for (int trial = 0; trial < 1000; ++trial) {
            // The producer waits for the receiver to close the channel before it destroys the sender.
            auto [tx, rx] = dtl::make_batched_spsc_channel<int>(4);
            std::jthread producer{[tx = std::move(tx)]() mutable {
                for (int ix = 0; ix < 5; ++ix) {
                    tx.push(ix);
                }
                while (!tx.closed()) {
                    std::this_thread::yield();
                }
            }};
            int received = 0;
            for (int const value : rx) {
                errors += value != received;
                if (received++ == trial % 4) {
                    rx.close();
                }
            }
            producer.join();
            errors += rx.begin() != rx.end();
            errors += received != 4;
        }
        CHECK_EQ(errors, 0U);
    }

    TEST_CASE("the receiver outlives an empty sender") {
        auto rx = dtl::make_batched_spsc_channel<int>().second;
        REQUIRE(rx.closed());
        CHECK(rx.begin() == rx.end());
    }

    TEST_CASE("the sender can release all three buffers before the consumer resumes") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(2);
        {
            auto producer = std::move(tx);
            CHECK(producer.push(1));
            CHECK(producer.push(2));
            auto it = rx.begin();
            REQUIRE(it != rx.end());
            REQUIRE_EQ(*it, 1);
            CHECK(producer.push(3));
            CHECK(producer.push(4));
            CHECK(producer.push(5));
            // The slot holds the second batch. The destructor must not wait for the consumer.
        }
        REQUIRE(rx.closed());
        CHECK(std::ranges::equal(rx, std::array{2, 3, 4, 5}));
        CHECK(rx.begin() == rx.end());
    }

    TEST_CASE("the sender destructor drops the last partial batch if the receiver closed first") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<std::shared_ptr<int>>(2);
        auto const first = std::make_shared<int>(1);
        auto const last = std::make_shared<int>(2);
        {
            auto producer = std::move(tx);
            CHECK(producer.push(first));
            CHECK(producer.flush());
            CHECK(producer.push(last));
            rx.close();
        }
        CHECK_EQ(last.use_count(), 1);
        CHECK(std::ranges::equal(rx, std::array{first}));
    }

    TEST_CASE("sender move assignment closes the old channel and publishes its partial batch") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(2);
        auto [other_tx, other_rx] = dtl::make_batched_spsc_channel<int>();
        REQUIRE(tx.push(1));
        REQUIRE(tx.push(2));
        REQUIRE(tx.push(3));

        // The slot holds the first batch. The assignment must not wait for the consumer.
        auto assignment = std::async(std::launch::async, [&] { tx = std::move(other_tx); });
        if (assignment.wait_for(std::chrono::seconds{5}) == std::future_status::timeout) {
            rx.close(); // Release the sender if the assignment waits for the slot.
            FAIL("Sender move assignment did not finish with a full slot.");
        }
        assignment.get();

        // Check for closure before iteration. The old receiver still owns the state.
        REQUIRE(rx.closed());
        CHECK(std::ranges::equal(rx, std::array{1, 2, 3}));
        REQUIRE(tx.push(2));
        REQUIRE(tx.close());
        REQUIRE(other_rx.closed());
        CHECK(std::ranges::equal(other_rx, std::array{2}));
    }

    TEST_CASE("receiver move assignment closes the old channel while its sender is alive") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(2);
        auto [other_tx, other_rx] = dtl::make_batched_spsc_channel<int>();
        REQUIRE(tx.push(1));

        rx = std::move(other_rx);

        // The old sender still owns the state. A shared pointer assignment alone leaves the channel open.
        REQUIRE(tx.closed());
        CHECK_FALSE(tx.flush());
        REQUIRE(other_tx.push(2));
        REQUIRE(other_tx.close());
        REQUIRE(rx.closed());
        CHECK(std::ranges::equal(rx, std::array{2}));
    }

    TEST_CASE("the receiver destructor releases a producer that needs the slot") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(1);
        REQUIRE(tx.push(1));
        std::atomic<bool> ready = false;
        std::jthread const producer{[tx = std::move(tx), &ready]() mutable {
            ready = true;
            ready.notify_one();
            CHECK_FALSE(tx.push(2));
            CHECK(tx.closed());
        }};
        ready.wait(false);
        std::this_thread::sleep_for(std::chrono::milliseconds{50}); // Let the producer block in `flush()`.
        auto consumer = std::move(rx);
    }

    TEST_CASE("the receiver keeps the last batch alive after the sender destructor runs") {
        auto const value = std::make_shared<int>(1);
        {
            auto [tx, rx] = dtl::make_batched_spsc_channel<std::shared_ptr<int>>(2);
            {
                auto source = std::move(tx);
                REQUIRE(source.push(value));
            }
            CHECK_EQ(value.use_count(), 2);
        }
        CHECK_EQ(value.use_count(), 1);
    }

    TEST_CASE("the last endpoint frees the elements after concurrent destruction") {
        auto const value = std::make_shared<int>(1);
        for (int trial = 0; trial < 100; ++trial) {
            auto [tx, rx] = dtl::make_batched_spsc_channel<std::shared_ptr<int>>(2);
            CHECK(tx.push(value));
            std::jthread const producer{[tx = std::move(tx)] {}};
            auto consumer = std::move(rx);
        }
        CHECK_EQ(value.use_count(), 1);
    }

    TEST_CASE("fifo across batches") {
        // The last batch contains fewer than seven elements. The call to `tx.close()` must flush it.
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(7);
        std::jthread const producer{[&tx] {
            for (int ix = 0; ix < 1000; ++ix) {
                CHECK(tx.push(ix));
            }
            tx.close();
        }};

        int expected = 0;
        for (int const value : rx) {
            CHECK_EQ(value, expected++);
        }
        CHECK_EQ(expected, 1000);
    }

    TEST_CASE("empty") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>();
        CHECK_FALSE(tx.closed());
        tx.close();
        CHECK(tx.closed());
        CHECK(rx.begin() == rx.end());
    }

    TEST_CASE("a flush of an empty batch keeps the channel open") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>();
        REQUIRE(tx.flush());
        CHECK_FALSE(rx.closed());
        REQUIRE(tx.push(1));
        REQUIRE(tx.flush());
        REQUIRE(tx.close());
        REQUIRE(rx.closed());
        CHECK(std::ranges::equal(rx, std::array{1}));
    }

    TEST_CASE("the receiver can close the channel to release the producer") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(2);
        std::atomic<bool> ready = false;
        std::jthread producer{[tx = std::move(tx), &ready]() mutable {
            for (int ix = 0; ix < 3; ++ix) {
                CHECK(tx.push(ix));
            }
            ready = true;
            ready.notify_one();

            // The second flush blocks until the consumer calls `close()`.
            CHECK_FALSE(tx.push(3));
            CHECK_FALSE(tx.flush());
        }};

        ready.wait(false);
        std::this_thread::sleep_for(std::chrono::milliseconds{50}); // Let the producer block in `flush()`.
        rx.close();
        producer.join(); // Join before the read so that only `close()` can wake the producer.

        // The consumer can still read the first batch.
        CHECK(std::ranges::equal(rx, std::array{0, 1}));
    }

    TEST_CASE("the receiver can close the channel without loss of a successful push") {
        // Each call to `push()` flushes a batch and can coincide with `rx.close()`.
        size_t lost_trials = 0;
        for (int trial = 0; trial < 5000; ++trial) {
            auto [tx, rx] = dtl::make_batched_spsc_channel<int>(1);
            size_t pushed = 0;
            std::jthread producer{[&] {
                while (tx.push(0)) {
                    ++pushed;
                }
            }};

            size_t received = 0;
            for (int const value : rx) {
                (void) value;
                if (++received == 16) {
                    rx.close();
                }
            }
            producer.join();
            lost_trials += pushed != received;
        }
        CHECK_EQ(lost_trials, 0U);
    }

    TEST_CASE("bool compiles") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<bool>();
        tx.push(true);
        tx.push(false);
        tx.close();

        CHECK(std::ranges::equal(rx, std::vector{true, false}));
    }

    TEST_CASE("bool keeps the batch size") {
        // `std::vector<bool>` can reserve more elements than `batch_size`.
        auto [tx, rx] = dtl::make_batched_spsc_channel<bool>(1);
        CHECK(tx.push(true));
        rx.close();
        CHECK_FALSE(tx.push(false)); // the flush fails
        CHECK(std::ranges::equal(rx, std::vector{true}));
    }

    TEST_CASE("move-only elements") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<std::pair<int, std::unique_ptr<int>>>(2);
        CHECK(tx.push(std::pair{1, std::make_unique<int>(2)}));
        CHECK(tx.emplace(3, std::make_unique<int>(4)));
        tx.close();

        int sum = 0;
        for (auto const &[num, ptr] : rx) {
            sum += num + *ptr;
        }
        CHECK_EQ(sum, 10);
    }

    TEST_CASE("a closed flush destroys the dropped batch") {
        auto const value = std::make_shared<int>(1);
        auto [tx, rx] = dtl::make_batched_spsc_channel<std::shared_ptr<int>>(2);
        rx.close();
        CHECK(tx.push(value));
        CHECK_FALSE(tx.push(value)); // the flush in `push()` drops the full batch
        CHECK_EQ(value.use_count(), 1);
        CHECK(rx.begin() == rx.end());
    }

    TEST_CASE("push stays false after a failed flush") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(2);
        tx.push(0);
        tx.push(1); // the slot is free, thus the flush succeeds
        rx.close();
        tx.push(2); // The sender detects a closed channel only at a flush.
        CHECK_FALSE(tx.push(3)); // the flush fails
        CHECK_FALSE(tx.push(4));

        auto [fresh_tx, fresh_rx] = dtl::make_batched_spsc_channel<int>(4);
        fresh_rx.close();
        CHECK_FALSE(fresh_tx.flush());
        CHECK_FALSE(fresh_tx.push(1));
    }

    TEST_CASE("close reports a dropped partial batch") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(4);
        for (int ix = 0; ix < 4; ++ix) {
            CHECK(tx.push(ix));
        }
        auto it = rx.begin(); // the consumer takes the first batch
        rx.close();
        CHECK(tx.push(4)); // The sender detects a closed channel at the next flush.
        CHECK_FALSE(tx.close());

        int received = 0;
        for (; it != rx.end(); ++it) {
            CHECK_EQ(*it, received++);
        }
        CHECK_EQ(received, 4);
    }

    TEST_CASE("close reports a delivered partial batch") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(4);
        CHECK(tx.push(0));
        CHECK(tx.close());
        CHECK_FALSE(tx.close()); // the channel is already closed
    }

    TEST_CASE("begin after a break starts at the next element") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<std::string>(4);
        for (int ix = 0; ix < 4; ++ix) {
            CHECK(tx.push(std::to_string(ix)));
        }
        std::vector<std::string> seen;
        auto take_until = [&](std::string const &stop) {
            for (std::string &value : rx) {
                seen.push_back(std::move(value));
                if (seen.back() == stop) {
                    break;
                }
            }
        };
        take_until("1"); // an element in the middle of the batch
        take_until("3"); // the last element of the batch
        CHECK(tx.push("4"));
        CHECK(tx.close());
        for (std::string &value : rx) {
            seen.push_back(std::move(value));
        }
        CHECK(seen == std::vector<std::string>{"0", "1", "2", "3", "4"});
    }

    TEST_CASE("the iterator constructor after a break starts at the next element") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<std::string>(4);
        CHECK(tx.push("0"));
        CHECK(tx.push("1"));
        CHECK(tx.close());
        for (std::string &value : rx) {
            std::string const taken = std::move(value);
            CHECK_EQ(taken, "0");
            break;
        }
        dtl::bspsc_receiver<std::string>::iterator it{rx};
        REQUIRE(it != rx.end());
        CHECK_EQ(*it, "1");
    }

    TEST_CASE("begin in the loop body at the last element") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(4);
        CHECK(tx.push(7));
        CHECK(tx.close());
        int received = 0;
        for (int const value : rx) {
            CHECK_EQ(value, 7);
            CHECK(rx.begin() == rx.end()); // steps over 7, and the channel is closed
            if (++received > 1) {
                break;
            }
        }
        CHECK_EQ(received, 1);
    }

    TEST_CASE("an element type that is complete only after the channel member") {
        struct actor {
            struct message;
            std::pair<dtl::bspsc_sender<message>, dtl::bspsc_receiver<message>> inbox = dtl::make_batched_spsc_channel<message>(4);
            struct message {
                int x;
            };
        };

        actor act;
        CHECK(act.inbox.first.push(actor::message{5}));
        CHECK(act.inbox.first.close());

        int sum = 0;
        for (auto const &msg : act.inbox.second) {
            sum += msg.x;
        }
        CHECK_EQ(sum, 5);
    }
}
