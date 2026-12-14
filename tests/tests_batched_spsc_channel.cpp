#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <dice/template-library/batched_spsc_channel.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <ranges>
#include <string>
#include <thread>
#include <utility>
#include <vector>

TEST_SUITE("batched_spsc_channel") {
    namespace dtl = dice::template_library;

    static_assert(std::ranges::input_range<dtl::batched_spsc_channel<int>>);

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
        dtl::batched_spsc_channel<int> chan{2};
        std::atomic<bool> ready = false;
        std::jthread producer{[&] {
            for (int ix = 0; ix < 3; ++ix) {
                CHECK(chan.push(ix));
            }
            ready = true;
            ready.notify_one();

            // without a consumer, the second flush blocks until the cancel
            CHECK_FALSE(chan.push(3));
            CHECK_FALSE(chan.flush());
        }};

        ready.wait(false);
        std::this_thread::sleep_for(std::chrono::milliseconds{50});// let the producer block in flush()
        chan.cancel();
        producer.join();// before the consumer runs, because the consumer also wakes the producer

        // the batch that was flushed before the cancel is still there
        CHECK(std::ranges::equal(chan, std::array{0, 1}));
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
