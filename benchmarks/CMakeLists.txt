add_executable(chronovault_benchmarks
    bench_engine.cpp
)

target_link_libraries(chronovault_benchmarks
    PRIVATE
        chronovault::engine
        benchmark::benchmark_main
)

chronovault_apply_warnings(chronovault_benchmarks)
