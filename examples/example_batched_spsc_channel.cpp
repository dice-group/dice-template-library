#include <dice/template-library/batched_spsc_channel.hpp>

#include <cassert>
#include <iostream>
#include <thread>
#include <utility>

int main() {
    dice::template_library::batched_spsc_channel<int> chan{64};
    auto [tx, rx] = chan.split();

    std::jthread producer{[tx = std::move(tx)]() mutable {
        for (int x = 0; x < 1000; ++x) {
            if (!tx.push(x)) {
                return;
            }
        }
        tx.close(); // Flush the last partial batch.
    }};

    int expected = 0;
    for (int const x : rx) {
        assert(x == expected);
        expected = x + 1;
    }

    std::cout << "consumer received " << expected << " elements\n";
}
