#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN

#include <dice/template-library/for.hpp>

#include <doctest/doctest.h>

#include <limits>
#include <vector>
#include <cstdint>


namespace dice::template_library {
	TEST_SUITE("testing of compile time for_types") {
		TEST_CASE("sizeof fixed-sized types") {
			std::vector<size_t> sizes;

			for_types<uint8_t, uint16_t, uint32_t, uint64_t>([&sizes]<typename T>() {
				sizes.push_back(sizeof(T));
			});
			REQUIRE(sizes == std::vector<size_t>{1, 2, 4, 8});
		}
	}

	TEST_SUITE("testing of compile time for_values") {
		TEST_CASE("sum up some numbers") {
			ssize_t result = 0;
			for_values<-5, 2, 3, 4, 5, 6>([&result](auto x) {
				result += x;
			});
			REQUIRE(result == (-5 + 2 + 3 + 4 + 5 + 6));
		}

		TEST_CASE("constexpr") {
			for_values<-5, 2, 3, 4, 5, 6>([](auto x) {
				[[maybe_unused]] constexpr auto y = x;
			});
		}
	}

	TEST_SUITE("testing of compile time for_range") {
		TEST_CASE("step size and exclusive end") {
			std::vector<int> result;
			for_range<0, 17, 8>([&](auto x) {
				static_assert(std::is_same_v<decltype(x), std::integral_constant<int, x>>);
				result.push_back(x);
			});
			REQUIRE(result == std::vector<int>{0, 8, 16});

			result.clear();
			for_range<5, -7, 4>([&](auto x) { result.push_back(x); });
			REQUIRE(result == std::vector<int>{5, 1, -3});
		}

		TEST_CASE("unsigned decreasing range stops before wrapping") {
			std::vector<unsigned> result;
			for_range<17u, 0u, 8>([&](auto x) {
				static_assert(std::is_same_v<decltype(x), std::integral_constant<unsigned, x>>);
				result.push_back(x);
			});
			REQUIRE(result == std::vector<unsigned>{17, 9, 1});
		}

		TEST_CASE("step across signed limits") {
			constexpr auto min = std::numeric_limits<int>::min();
			constexpr auto max = std::numeric_limits<int>::max();
			std::vector<int> result;
			for_range<min, max, max>([&](auto x) { result.push_back(x); });
			REQUIRE(result == std::vector<int>{min, -1, max - 1});
		}

		TEST_CASE("sum up some numbers (incr.)") {
			ssize_t result = 0;
			for_range<-5, 6>([&result](auto x) {
				result += x;
			});
			REQUIRE(result == 0);
		}

		TEST_CASE("sum up some numbers (decr.)") {
			ssize_t result = 0;
			for_range<5, -6>([&result](auto x) {
				result += x;
			});
			REQUIRE(result == 0);
		}

		TEST_CASE("constexpr") {
			for_range<-5, 6>([](auto x) {
				[[maybe_unused]] constexpr auto y = x;
			});
		}
	}
}// namespace dice::template_library
