#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <dice/template-library/batched_spsc_channel.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <memory>
#include <ranges>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

TEST_SUITE("batched_spsc_channel") {
    namespace dtl = dice::template_library;

    static_assert(std::ranges::input_range<dtl::batched_spsc_channel<int>>);

    template<typename E>
    concept CanPush = requires (E &e) { e.push(1); };

    template<typename E>
    concept CanClose = requires (E &e) { e.close(); };

    template<typename E>
    concept CanCancel = requires (E &e) { e.cancel(); };

    using Channel = dtl::batched_spsc_channel<int>;
    using Sender = Channel::sender;
    using Receiver = Channel::receiver;

    static_assert(!std::constructible_from<Sender, std::shared_ptr<Channel>>);
    static_assert(!std::constructible_from<Receiver, std::shared_ptr<Channel>>);
    static_assert(sizeof(Sender) == sizeof(std::shared_ptr<Channel>));
    static_assert(sizeof(Receiver) == sizeof(std::shared_ptr<Channel>));
    static_assert(std::movable<Sender> && !std::copy_constructible<Sender>);
    static_assert(std::movable<Receiver> && !std::copy_constructible<Receiver>);
    static_assert(!std::is_copy_assignable_v<Sender> && !std::is_copy_assignable_v<Receiver>);
    static_assert(CanPush<Sender> && CanClose<Sender> && !CanCancel<Sender>);
    static_assert(!CanPush<Receiver> && !CanClose<Receiver> && CanCancel<Receiver>);
    static_assert(!std::ranges::range<Sender>);
    static_assert(std::ranges::input_range<Receiver>);
    static_assert(noexcept(std::declval<Sender &>().emplace(1)));
    static_assert(!noexcept(std::declval<dtl::batched_spsc_channel<std::string>::sender &>().emplace("text")));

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
        CHECK(rx.closed());
        auto consumer = std::move(rx);
        CHECK(std::ranges::equal(consumer, std::array{2, 3}));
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

    TEST_CASE("the receiver outlives an empty sender") {
        auto rx = dtl::make_batched_spsc_channel<int>().second;
        CHECK(rx.closed());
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
        CHECK(rx.closed());
        CHECK(std::ranges::equal(rx, std::array{2, 3, 4, 5}));
        CHECK(rx.begin() == rx.end());
    }

    TEST_CASE("the sender destructor respects a prior cancellation") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<std::shared_ptr<int>>(2);
        auto const first = std::make_shared<int>(1);
        auto const last = std::make_shared<int>(2);
        {
            auto producer = std::move(tx);
            CHECK(producer.push(first));
            CHECK(producer.flush());
            CHECK(producer.push(last));
            rx.cancel();
        }
        CHECK_EQ(last.use_count(), 1);
        CHECK(std::ranges::equal(rx, std::array{first}));
    }

    TEST_CASE("move assignment releases the old endpoints") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>();
        auto [other_tx, other_rx] = dtl::make_batched_spsc_channel<int>();
        CHECK(tx.push(1));
        tx = std::move(other_tx);
        CHECK(std::ranges::equal(rx, std::array{1}));
        CHECK(tx.push(2));
        other_rx = std::move(rx);
        CHECK(tx.closed());
        CHECK_FALSE(tx.flush());
        CHECK(other_rx.begin() == other_rx.end());
    }

    TEST_CASE("the receiver destructor releases a producer that needs the slot") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(1);
        REQUIRE(tx.push(1));
        std::jthread const producer{[tx = std::move(tx)]() mutable {
            CHECK_FALSE(tx.push(2));
            CHECK(tx.closed());
        }};
        auto consumer = std::move(rx);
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
        // 1000 is not a multiple of the batch size, thus close() must flush a partial batch
        dtl::batched_spsc_channel<int> chan{7};
        std::jthread producer{[&chan] {
            for (int ix = 0; ix < 1000; ++ix) {
                CHECK(chan.push(ix));
            }
            chan.close();
        }};

        int expected = 0;
        for (int const value : chan) {
            CHECK_EQ(value, expected++);
        }
        CHECK_EQ(expected, 1000);
    }

    TEST_CASE("empty") {
        dtl::batched_spsc_channel<int> chan;
        CHECK_FALSE(chan.closed());
        chan.close();
        CHECK(chan.closed());
        CHECK(chan.begin() == chan.end());
    }

    TEST_CASE("flush makes a partial batch visible") {
        dtl::batched_spsc_channel<int> chan{100};
        chan.push(1);
        chan.push(2);
        CHECK(chan.flush());

        auto it = chan.begin();
        CHECK_EQ(*it, 1);
        ++it;
        CHECK_EQ(*it, 2);

        chan.close();
        ++it;
        CHECK(it == chan.end());
    }

    TEST_CASE("move-only elements") {
        dtl::batched_spsc_channel<std::pair<int, std::unique_ptr<int>>> chan{2};
        CHECK(chan.push(std::pair{1, std::make_unique<int>(2)}));
        CHECK(chan.emplace(3, std::make_unique<int>(4)));
        chan.close();

        int sum = 0;
        for (auto const &[num, ptr] : chan) {
            sum += num + *ptr;
        }
        CHECK_EQ(sum, 10);
    }

    TEST_CASE("cancel unblocks the producer") {
        auto [tx, rx] = dtl::make_batched_spsc_channel<int>(2);
        std::atomic<bool> ready = false;
        std::jthread producer{[tx = std::move(tx), &ready]() mutable {
            for (int ix = 0; ix < 3; ++ix) {
                CHECK(tx.push(ix));
            }
            ready = true;
            ready.notify_one();

            // The second flush blocks until the consumer calls `cancel()`.
            CHECK_FALSE(tx.push(3));
            CHECK_FALSE(tx.flush());
        }};

        ready.wait(false);
        std::this_thread::sleep_for(std::chrono::milliseconds{50}); // Let the producer block in `flush()`.
        rx.cancel();
        producer.join(); // A call to `begin()` would also wake the producer.

        // The consumer can still read the first batch.
        CHECK(std::ranges::equal(rx, std::array{0, 1}));
    }

    TEST_CASE("a closed flush destroys the dropped batch") {
        auto const value = std::make_shared<int>(1);
        dtl::batched_spsc_channel<std::shared_ptr<int>> chan{2};
        chan.cancel();
        CHECK(chan.push(value));
        CHECK_FALSE(chan.push(value));// the flush in `push()` drops the full batch
        CHECK_EQ(value.use_count(), 1);
        CHECK(chan.begin() == chan.end());
    }

    TEST_CASE("cancel by the consumer does not lose a successful push") {
        // batch size 1: every push is a flush, thus a flush runs concurrently with the cancel
        size_t lost_trials = 0;
        for (int trial = 0; trial < 5000; ++trial) {
            dtl::batched_spsc_channel<int> chan{1};
            size_t pushed = 0;
            std::jthread producer{[&] {
                while (chan.push(0)) {
                    ++pushed;
                }
            }};

            size_t received = 0;
            for (int const value : chan) {
                (void) value;
                if (++received == 16) {
                    chan.cancel();
                }
            }
            producer.join();
            lost_trials += pushed != received;
        }
        CHECK_EQ(lost_trials, 0U);
    }

    TEST_CASE("push stays false after a failed flush") {
        dtl::batched_spsc_channel<int> chan{2};
        chan.push(0);
        chan.push(1);// the slot is free, thus the flush succeeds
        chan.cancel();
        chan.push(2);// the producer detects a close only at a flush
        CHECK_FALSE(chan.push(3));// the flush fails
        CHECK_FALSE(chan.push(4));

        dtl::batched_spsc_channel<int> fresh{4};
        fresh.cancel();
        CHECK_FALSE(fresh.flush());
        CHECK_FALSE(fresh.push(1));
    }

    TEST_CASE("close reports a dropped partial batch") {
        dtl::batched_spsc_channel<int> chan{4};
        for (int ix = 0; ix < 4; ++ix) {
            CHECK(chan.push(ix));
        }
        auto it = chan.begin();// the consumer takes the first batch
        chan.cancel();
        CHECK(chan.push(4));// a partial batch does not detect the cancel
        CHECK_FALSE(chan.close());

        int received = 0;
        for (; it != chan.end(); ++it) {
            CHECK_EQ(*it, received++);
        }
        CHECK_EQ(received, 4);
    }

    TEST_CASE("close reports a delivered partial batch") {
        dtl::batched_spsc_channel<int> chan{4};
        CHECK(chan.push(0));
        CHECK(chan.close());
        CHECK_FALSE(chan.close());// the channel is already closed
    }

    TEST_CASE("begin after a break starts at the next element") {
        dtl::batched_spsc_channel<std::string> chan{4};
        for (int ix = 0; ix < 4; ++ix) {
            CHECK(chan.push(std::to_string(ix)));
        }
        std::vector<std::string> seen;
        auto take_until = [&](std::string const &stop) {
            for (std::string &value : chan) {
                seen.push_back(std::move(value));
                if (seen.back() == stop) {
                    break;
                }
            }
        };
        take_until("1");// an element in the middle of the batch
        take_until("3");// the last element of the batch
        CHECK(chan.push("4"));
        CHECK(chan.close());
        for (std::string &value : chan) {
            seen.push_back(std::move(value));
        }
        CHECK(seen == std::vector<std::string>{"0", "1", "2", "3", "4"});
    }

    TEST_CASE("the iterator constructor after a break starts at the next element") {
        using chan_t = dtl::batched_spsc_channel<std::string>;
        chan_t chan{4};
        CHECK(chan.push("0"));
        CHECK(chan.push("1"));
        CHECK(chan.close());
        for (std::string &value : chan) {
            std::string const taken = std::move(value);
            break;
        }
        chan_t::iterator it{&chan};
        REQUIRE(it != chan.end());
        CHECK_EQ(*it, "1");
    }

    TEST_CASE("begin in the loop body at the last element") {
        dtl::batched_spsc_channel<int> chan{4};
        CHECK(chan.push(7));
        CHECK(chan.close());
        int received = 0;
        for (int const value : chan) {
            CHECK_EQ(value, 7);
            CHECK(chan.begin() == chan.end());// steps over 7, and the channel is closed
            if (++received > 1) {
                break;
            }
        }
        CHECK_EQ(received, 1);
    }

    TEST_CASE("an element type that is complete only after the channel member") {
        struct actor {
            struct message;
            dtl::batched_spsc_channel<message> inbox{4};
            struct message {
                int x;
            };
        };

        actor act;
        CHECK(act.inbox.push(actor::message{5}));
        CHECK(act.inbox.close());

        int sum = 0;
        for (auto const &msg : act.inbox) {
            sum += msg.x;
        }
        CHECK_EQ(sum, 5);
    }

    TEST_CASE("bool compiles") {
        dtl::batched_spsc_channel<bool> chan;
        chan.push(true);
        chan.push(false);
        chan.close();

        CHECK(std::ranges::equal(chan, std::vector{true, false}));
    }
}
