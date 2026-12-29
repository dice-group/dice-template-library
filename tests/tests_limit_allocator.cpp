#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <dice/template-library/limit_allocator.hpp>

#include <algorithm>
#include <array>
#include <barrier>
#include <thread>

TEST_SUITE("limit_allocator sanity check") {
	using namespace dice::template_library;

	template<limit_allocator_syncness syncness>
	void run_tests() {
		limit_allocator<int, std::allocator, syncness> alloc{12 * sizeof(int)};

		auto a = alloc.allocate(5);
		auto b = alloc.allocate(5);
		auto c = alloc.allocate(1);
		alloc.deallocate(c, 1);
		alloc.deallocate(b, 5);

		REQUIRE_THROWS(alloc.allocate(8));

		auto d = alloc.allocate(7);

		alloc.deallocate(a, 5);
		alloc.deallocate(d, 7);

		auto e = alloc.allocate(12);
		alloc.deallocate(e, 12);

		REQUIRE_THROWS(alloc.allocate(13));
	}

	TEST_CASE("sync") {
		run_tests<limit_allocator_syncness::sync>();
	}

	TEST_CASE("unsync") {
		run_tests<limit_allocator_syncness::unsync>();
	}

	TEST_CASE("threads contend for the same budget across allocator copies") {
		constexpr std::size_t capacity = 3;
		constexpr std::size_t contenders = 8;
		limit_allocator<int> alloc{capacity * sizeof(int)};
		std::barrier phase{static_cast<std::ptrdiff_t>(contenders)};
		std::array<bool, contenders> allocated{};
		std::array<std::thread, contenders> workers;

		for (std::size_t i = 0; i < contenders; ++i) {
			workers[i] = std::thread([&, i, local = alloc]() mutable {
				phase.arrive_and_wait();
				int *p = nullptr;
				try {
					p = local.allocate(1);
						allocated[i] = true;
				} catch (std::bad_alloc const &) {
					// A contender lost the race for a slot.
				}

				// Keep every successful allocation live through the last attempt.
				phase.arrive_and_wait();
				if (p) local.deallocate(p, 1);
			});
		}
		for (auto &worker : workers) worker.join();

		CHECK(std::count(allocated.begin(), allocated.end(), true) == capacity);
		auto *all = alloc.allocate(capacity);
		alloc.deallocate(all, capacity);
	}
}
