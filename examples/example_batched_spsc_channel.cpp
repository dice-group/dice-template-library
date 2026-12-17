#include <dice/template-library/batched_spsc_channel.hpp>

#include <cassert>
#include <iostream>
#include <thread>
#include <utility>

namespace dtl = dice::template_library;

void produce(dtl::batched_spsc_channel<int>::sender tx) noexcept {
    for (int x = 0; x < 1000; ++x) {
        if (!tx.push(x)) {
            return;
        }
    }
    // The sender destructor makes the last partial batch available.
}

int main() {
    auto [tx, rx] = dtl::make_batched_spsc_channel<int>(64);
    std::jthread const producer{produce, std::move(tx)};

    int expected = 0;
    for (int const x : rx) {
        assert(x == expected);
        expected = x + 1;
    }

    std::cout << "consumer received " << expected << " elements\n";
}
