set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(examples_for examples_for.cpp)
target_link_libraries(examples_for
                      PRIVATE dice-template-library::dice-template-library)

add_executable(examples_switch_template_functions examples_switch_cases.cpp)
target_link_libraries(examples_switch_template_functions
                      PRIVATE dice-template-library::dice-template-library)

add_executable(examples_integral_template_tuple
               examples_integral_template_tuple.cpp)
target_link_libraries(examples_integral_template_tuple
                      PRIVATE dice-template-library::dice-template-library)

add_executable(examples_integral_template_variant
        examples_integral_template_variant.cpp)
target_link_libraries(examples_integral_template_variant
        PRIVATE dice-template-library::dice-template-library)

add_executable(example_integral_sequence
        example_integral_sequence.cpp)
target_link_libraries(example_integral_sequence
        PRIVATE dice-template-library::dice-template-library)


find_package(Boost REQUIRED COMPONENTS)

add_executable(examples_polymorphic_allocator
        examples_polymorphic_allocator.cpp)
target_link_libraries(examples_polymorphic_allocator
        PRIVATE
        dice-template-library::dice-template-library
        Boost::headers
        )

add_executable(examples_overloaded
        examples_overloaded.cpp)
target_link_libraries(examples_overloaded
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(examples_defer
        examples_defer.cpp)
target_link_libraries(examples_defer
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(examples_fmt_join
        examples_fmt_join.cpp)
target_link_libraries(examples_fmt_join
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(examples_tuple_algorithm
        examples_tuple_algorithm.cpp)
target_link_libraries(examples_tuple_algorithm
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_flex_array
        example_flex_array.cpp)
target_link_libraries(example_flex_array
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_channel
        example_channel.cpp)
target_link_libraries(example_channel
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_exchange_channel
        example_exchange_channel.cpp)
target_link_libraries(example_exchange_channel
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_batched_spsc_channel
        example_batched_spsc_channel.cpp)
target_link_libraries(example_batched_spsc_channel
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_variant2
        example_variant2.cpp)
target_link_libraries(example_variant2
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_limit_allocator
        example_limit_allocator.cpp)
target_link_libraries(example_limit_allocator
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_memfn
        example_memfn.cpp)
target_link_libraries(example_memfn
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_pool_allocator
        example_pool_allocator.cpp)
target_link_libraries(example_pool_allocator
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_ranges
        example_ranges.cpp)
target_link_libraries(example_ranges
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_mutex
        example_mutex.cpp)
target_link_libraries(example_mutex
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_shared_mutex
        example_shared_mutex.cpp)
target_link_libraries(example_shared_mutex
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_static_string
        example_static_string.cpp)
target_link_libraries(example_static_string
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_next_to_range
        example_next_to_range.cpp)
target_link_libraries(example_next_to_range
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_inplace_polymorphic
        example_inplace_polymorphic.cpp)
target_link_libraries(example_inplace_polymorphic
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_type_list
        example_type_list.cpp)
target_link_libraries(example_type_list
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(examples_lazy_conditional
        examples_lazy_conditional.cpp)
target_link_libraries(examples_lazy_conditional
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_format_to_ostream
        example_format_to_ostream.cpp)
target_link_libraries(example_format_to_ostream
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_stdint
        example_stdint.cpp)
target_link_libraries(example_stdint
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(examples_functional
        examples_functional.cpp)
target_link_libraries(examples_functional
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_dbg
        example_dbg.cpp)
target_link_libraries(example_dbg
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_opt_minmax
        example_opt_minmax.cpp)
target_link_libraries(example_opt_minmax
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_pointer_tag_pair
        example_pointer_tag_pair.cpp)
target_link_libraries(example_pointer_tag_pair
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_ipow
        example_ipow.cpp)
target_link_libraries(example_ipow
        PRIVATE
        dice-template-library::dice-template-library
)

add_executable(example_try
        example_try.cpp)
target_link_libraries(example_try
        PRIVATE
        dice-template-library::dice-template-library
)

