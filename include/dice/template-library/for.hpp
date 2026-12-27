#ifndef DICE_TEMPLATE_LIBRARY_FOR_HPP
#define DICE_TEMPLATE_LIBRARY_FOR_HPP

#include <concepts>
#include <functional>
#include <type_traits>
#include <utility>

namespace dice::template_library {
	/**
	 * Call a templated lambda with each of the provided types Ts...
	 * @tparam Ts The types with which the lambda should be called.
	 * @tparam F Type of the lambda
	 * @param f the lambda.
	 */
	template<typename ...Ts, typename F>
	constexpr void for_types(F &&f) noexcept((noexcept(f.template operator()<Ts>()) && ...)) {
		(f.template operator()<Ts>(), ...);
	}

	/**
	 * Call a lambda with a single templated argument with each provided argument xs...
	 * @tparam xs For each element of Xs the function is called once.
	 * @tparam F Type of the lambda
	 * @param f The lambda
	 */
	template<auto ...xs, typename F>
	constexpr void for_values(F &&f) noexcept((std::is_nothrow_invocable_v<F, std::integral_constant<decltype(xs), xs>> && ...)) {
		(f(std::integral_constant<decltype(xs), xs>{}), ...);
	}

	/**
	  * Call a lambda with a single templated argument from an integral range.
	  * @tparam first start of the range
	  * @tparam last end of the range (exclusive)
	  * @tparam step positive step size in either direction (default 1)
	  * @tparam F Type of the lambda
	  * @param f The lambda
	  *
	  * @note first is allowed to be greater than last
	  */
	template<std::integral auto first, decltype(first) last, std::integral auto step, typename F>
		requires (step > 0)
	constexpr void for_range(F &&f) {
		// Preserve integral promotions while computing distances across signed limits.
		using value_type = decltype(+first);
		using U = std::make_unsigned_t<value_type>;
		constexpr auto start = static_cast<U>(first);
		constexpr auto stop = static_cast<U>(last);
		constexpr auto distance = first < last ? stop - start : start - stop;
		constexpr auto count = distance / step + (distance % step != 0);

		[&f]<U... xs>(std::integer_sequence<U, xs...>) {
			if constexpr (first < last) {
				for_values<static_cast<value_type>(start + xs * step)...>(std::forward<F>(f));
			} else {
				for_values<static_cast<value_type>(start - xs * step)...>(std::forward<F>(f));
			}
		}(std::make_integer_sequence<U, count>{});
	}

	template<std::integral auto first, decltype(first) last, typename F>
	constexpr void for_range(F &&f) {
		for_range<first, last, 1>(std::forward<F>(f));
	}
}// namespace dice::template_library
#endif//DICE_TEMPLATE_LIBRARY_FOR_HPP
