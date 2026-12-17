#include <dice/template-library/batched_spsc_channel.hpp>

#include <cassert>
#include <iostream>
#include <thread>


int main() {
    // the producer collects 64 elements, then the consumer receives them as one batch
    dice::template_library::batched_spsc_channel<int> chan{64};

    std::jthread producer{[&chan]() {
        for (int x = 0; x < 1000; ++x) {
            chan.push(x);
        }
        chan.close(); // flushes the last (partial) batch, don't forget to close
    }};

    // the consumer receives all elements in FIFO order
    int expected = 0;
    for (int const x : chan) {
        assert(x == expected);
        expected = x + 1;
    }

    std::cout << "consumer received " << expected << " elements\n";
}
