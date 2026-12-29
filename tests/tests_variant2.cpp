#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <dice/template-library/variant2.hpp>

#include <initializer_list>
#include <string>

using namespace std::string_literals;

struct make_valueless {
    make_valueless() {
        throw std::runtime_error{"aaa"};
    }

    explicit make_valueless(std::nothrow_t) noexcept {}

    make_valueless(make_valueless const &) {
        throw std::runtime_error{"aaa"};
    }

    make_valueless(make_valueless &&) {
        throw std::runtime_error{"aaa"};
    }

    make_valueless &operator=(make_valueless const &) {
        throw std::runtime_error{"aaa"};
    }

    make_valueless &operator=(make_valueless &&) {
        throw std::runtime_error{"aaa"};
    }

    ~make_valueless() noexcept = default;

    auto operator<=>(make_valueless const &) const noexcept = default;
};

template<>
struct std::formatter<make_valueless> {
    template<typename Ctx>
    constexpr auto parse(Ctx &parse_ctx) {
        return parse_ctx.begin();
    }

    template<typename Ctx>
    auto format(make_valueless const &, Ctx &format_ctx) const {
        return std::format_to(format_ctx.out(), "make_valueluess");
    }
};

struct brace_value {
    int value = 0;

    constexpr brace_value(int, int) noexcept : value{-1} {}

    constexpr brace_value(std::initializer_list<int> elements) noexcept {
        for (const auto element : elements) {
            value += element;
        }
    }

    constexpr brace_value(brace_value const &other) noexcept : value{other.value} {}
    constexpr brace_value(brace_value &&other) noexcept : value{other.value} {}
    constexpr brace_value &operator=(brace_value const &) noexcept = default;
    constexpr brace_value &operator=(brace_value &&) noexcept = default;
    constexpr ~brace_value() noexcept {}
};

TEST_SUITE("variant2") {
	using namespace dice::template_library;

	TEST_CASE("constant evaluation keeps brace initialization when alternatives change") {
		static_assert(std::is_trivially_copyable_v<variant2<int, double>>);
		constexpr bool works = [] {
			variant2<int, brace_value> value;
			if (get<0>(value) != 0) {
				return false;
			}

			variant2<int, brace_value> in_place{std::in_place_index<1>, 1, 2};
			if (get<1>(in_place).value != 3 || value.emplace<1>(4, 5).value != 9) {
				return false;
			}

			variant2<int, brace_value> copied{value};
			variant2<int, brace_value> moved{std::move(copied)};
			value = 42;
			value = std::move(moved);
			return get<1>(value).value == 9;
		}();
		static_assert(works);
	}

	template<typename T, typename Variant>
	struct variant_index;

	template<typename T, typename U>
	struct variant_index<T, variant2<T, U>> {
		static constexpr size_t value = 0;
	};

	template<typename T, typename U>
	struct variant_index<T, variant2<U, T>> {
		static constexpr size_t value = 1;
	};

	template<typename T, typename U>
	static constexpr bool same_kind_of_type = std::is_lvalue_reference_v<T> == std::is_lvalue_reference_v<U>
		&& std::is_rvalue_reference_v<T> == std::is_rvalue_reference_v<U>
		&& std::is_const_v<std::remove_reference_t<T>> == std::is_const_v<std::remove_reference_t<U>>;


	template<typename T, typename Variant>
	void check_acessors(Variant &&x, T const &expected_val) {
		static constexpr size_t index = variant_index<T, std::remove_cvref_t<Variant>>::value;

		static_assert(same_kind_of_type<decltype(get<T>(std::forward<Variant>(x))), decltype(std::forward<Variant>(x))>);
		REQUIRE_EQ(get<T>(std::forward<Variant>(x)), expected_val);

		if constexpr (std::is_lvalue_reference_v<decltype(std::forward<Variant>(x))>) {
			static_assert(same_kind_of_type<decltype(get_if<T>(&std::forward<Variant>(x))), decltype(&std::forward<Variant>(x))>);
			REQUIRE_EQ(*get_if<T>(&std::forward<Variant>(x)), expected_val);
		}

		REQUIRE(holds_alternative<T>(x));
		REQUIRE_FALSE(x.valueless_by_exception());
		REQUIRE_EQ(x.index(), index);

		visit([&]<typename U>(U &&val) {
			static_assert(same_kind_of_type<decltype(std::forward<U>(val)), decltype(std::forward<Variant>(x))>);

			if constexpr (std::is_same_v<std::remove_cvref_t<U>, T>) {
				REQUIRE_EQ(val, expected_val);
			} else {
				FAIL("Unexpected element active");
			}
		}, std::forward<Variant>(x));

		std::remove_cvref_t<Variant> const y{std::in_place_type<T>, expected_val};

		REQUIRE(x == x);
		REQUIRE_FALSE(x != x);
		REQUIRE(x <=> x == std::strong_ordering::equal);

		REQUIRE(x == y);
		REQUIRE_FALSE(x != y);
		REQUIRE(x <=> y == std::strong_ordering::equal);

		if constexpr (requires { std::hash<std::variant_alternative_t<0, std::remove_cvref_t<Variant>>>{}; } && requires { std::hash<std::variant_alternative_t<1, std::remove_cvref_t<Variant>>>{}; }) {
			[[maybe_unused]] auto h = std::hash<std::remove_cvref_t<Variant>>{}(x); // only checking if this compiles
		}
	}

	template<typename Variant>
	void check_valuelessness(Variant const &v) {
		REQUIRE(v.valueless_by_exception());
		REQUIRE_EQ(v.index(), std::variant_npos);
		REQUIRE_THROWS((void) get<int>(v));
		REQUIRE_THROWS((void) get<make_valueless>(v));
		REQUIRE_EQ(get_if<int>(&v), nullptr);
		REQUIRE_EQ(get_if<make_valueless>(&v), nullptr);
		REQUIRE_THROWS((void) visit([](auto &&x) { }, v));
	}

	TEST_CASE("properties") {
		static_assert(std::is_same_v<std::variant_alternative_t<0, variant2<int, double>>, int>);
		static_assert(std::is_same_v<std::variant_alternative_t<1, variant2<int, double>>, double>);
		static_assert(std::variant_size_v<variant2<int, double>> == 2);
	}

	TEST_CASE("value categories") {
		variant2<int, double> const const_ref{};
		check_acessors(const_ref, 0);

		variant2<int, double> ref{};
		check_acessors(ref, 0);

		variant2<int, double> xref{};
		check_acessors(std::move(xref), 0);

		variant2<int, double> const const_xref{};
		check_acessors(std::move(const_xref), 0);
	}

	TEST_CASE("ctors") {
		variant2<int, double> const a{std::in_place_type<int>, 5};
		check_acessors(a, 5);

		variant2<int, double> const b{std::in_place_type<double>, 6.0};
		check_acessors(b, 6.0);

		variant2<int, double> const c{std::in_place_index<0>, 5};
		check_acessors(c, 5);

		variant2<int, double> const d{std::in_place_index<1>, 6.0};
		check_acessors(d, 6.0);

		variant2<int, double> const e{5};
		check_acessors(e, 5);

		variant2<int, double> const f{6.0};
		check_acessors(f, 6.0);

		variant2<int, double> const g{};
		check_acessors(g, 0);

	    variant2<int, double> h{1.0};
	    check_acessors(h, 1.0);

	    variant2<int, double> const i{h};
	    check_acessors(h, 1.0);
	    check_acessors(i, 1.0);

	    variant2<int, double> const j{std::move(h)};
	    check_acessors(j, 1.0);
	}

    TEST_CASE("copy move ctors non-trivial") {
	    variant2<int, std::string> h{"Spherical Cow"s};
	    check_acessors(h, "Spherical Cow"s);

	    variant2<int, std::string> const i{h};
	    check_acessors(h, "Spherical Cow"s);
	    check_acessors(i, "Spherical Cow"s);

	    variant2<int, std::string> const j{std::move(h)};
	    check_acessors(j, "Spherical Cow"s);
	    check_acessors(h, ""s);
	}

	TEST_CASE("assignment operators non-trivial") {
		variant2<int, std::string> x{std::in_place_type<int>, 5};
		check_acessors(x, 5);

		int const a = 6;
		x = a;
		check_acessors(x, 6);
		x = a;
		check_acessors(x, 6);

		std::string const b = "Hello";
		x = b;
		check_acessors(x, "Hello"s);
		x = b;
		check_acessors(x, "Hello"s);

		int c = 8;
		x = std::move(c);
		check_acessors(x, 8);
		x = std::move(c);
		check_acessors(x, 8);

		std::string d = "Spherical Cow";
		x = auto{d};
		check_acessors(x, "Spherical Cow"s);
		x = std::move(d);
		check_acessors(x, "Spherical Cow"s);

		variant2<int, std::string> const e{10};
		x = e;
		check_acessors(x, 10);
		x = e;
		check_acessors(x, 10);

		variant2<int, std::string> f{"Moo"};
		x = f;
		check_acessors(x, "Moo"s);
		x = std::move(f);
		check_acessors(x, "Moo"s);

		x = x;
		check_acessors(x, "Moo"s);
	}

	TEST_CASE("valueless by exception") {
		variant2<int, make_valueless> v{};
		check_acessors(v, 0);

		REQUIRE_THROWS(v.emplace<make_valueless>());
		check_valuelessness(v);

		int const a = 5;
		v = a;
		check_acessors(v, 5);

		REQUIRE_THROWS(v = make_valueless{std::nothrow});
		check_valuelessness(v);

		int b = 6;
		v = std::move(b);
		check_acessors(v, b);

		make_valueless const novalue{std::nothrow};
		REQUIRE_THROWS(v = novalue);
		check_valuelessness(v);

		variant2<int, make_valueless> const c{8};
		v = c;
		check_acessors(v, 8);

		make_valueless novalue2{std::nothrow};
		REQUIRE_THROWS(v = std::move(novalue2));
		check_valuelessness(v);

		variant2<int, make_valueless> d{9};
		v = std::move(d);
		check_acessors(v, 9);

		REQUIRE_THROWS(v.emplace<make_valueless>(make_valueless{std::nothrow}));
		check_valuelessness(v);

		variant2<int, make_valueless> const e{std::in_place_type<make_valueless>, std::nothrow};
		REQUIRE_THROWS(v = e);
		check_valuelessness(v);

		variant2<int, make_valueless> f{std::in_place_type<make_valueless>, std::nothrow};
		REQUIRE_THROWS(v = std::move(f));
		check_valuelessness(v);
	}

	TEST_CASE("variant typedef") {
		static_assert(std::is_same_v<variant<int, double>, variant2<int, double>>);
		static_assert(std::is_same_v<variant<>, std::variant<>>);
		static_assert(std::is_same_v<variant<int>, std::variant<int>>);
		static_assert(std::is_same_v<variant<int, double, float>, std::variant<int, double, float>>);
	}

    TEST_CASE("trivialness") {
	    using var1 = variant2<int, char>;
	    static_assert(std::is_trivially_copy_constructible_v<var1>);
	    static_assert(std::is_trivially_copy_assignable_v<var1>);
	    static_assert(std::is_trivially_move_constructible_v<var1>);
	    static_assert(std::is_trivially_move_assignable_v<var1>);
	    static_assert(std::is_trivially_destructible_v<var1>);
	    static_assert(std::is_trivially_copyable_v<var1>);

	    using var2 = variant2<std::vector<int>, std::string>;
	    static_assert(!std::is_trivially_copy_constructible_v<var2>);
	    static_assert(!std::is_trivially_copy_assignable_v<var2>);
	    static_assert(!std::is_trivially_move_constructible_v<var2>);
	    static_assert(!std::is_trivially_move_assignable_v<var2>);
	    static_assert(!std::is_trivially_destructible_v<var2>);
	    static_assert(!std::is_trivially_copyable_v<var2>);
	}

    TEST_CASE("formatting") {
	    CHECK(std::format("{}", variant2<int, double>{42}) == "variant(42)");
	    CHECK(std::format("{}", variant2<int, double>{1.5}) == "variant(1.5)");

	    variant2<int, make_valueless> valueless{};
	    try {
	        valueless = make_valueless{std::nothrow};
	    } catch (...) {
	    }
	    CHECK(std::format("{}", valueless) == "variant(valueless by exception)");
    }
}
