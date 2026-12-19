# One benchmark binary per gravity backend. bench_fortran and bench_cuda
# compile their own copy of gravity.c with a forced threshold; because that
# copy defines newtonian_gravity(), the linker never pulls the router version
# out of forces_lib. bench_router uses the library as normal.
set(GRAVITY_SOURCE ${CMAKE_SOURCE_DIR}/src/logic/forces/gravity.c)

add_executable(bench_router bench.cpp)
target_compile_definitions(bench_router PRIVATE BENCH_BACKEND="router")

add_executable(bench_fortran bench.cpp ${GRAVITY_SOURCE})
target_compile_definitions(bench_fortran PRIVATE BENCH_BACKEND="fortran"
    USE_CUDA GRAVITY_GPU_THRESHOLD=2147483647)

add_executable(bench_cuda bench.cpp ${GRAVITY_SOURCE})
target_compile_definitions(bench_cuda PRIVATE BENCH_BACKEND="cuda"
    USE_CUDA GRAVITY_GPU_THRESHOLD=0)

# Multithreaded CPU baseline. It brings its own newtonian_gravity(), tuned for
# the machine it is built on so the CUDA speedup is measured against a strong
# CPU version.
add_executable(bench_openmp bench.cpp gravity_openmp.c)
target_compile_definitions(bench_openmp PRIVATE BENCH_BACKEND="openmp")
target_link_libraries(bench_openmp PRIVATE OpenMP::OpenMP_C m)
set_source_files_properties(gravity_openmp.c PROPERTIES
    COMPILE_OPTIONS "-O3;-march=native;-fno-math-errno")

# cudart is linked directly so bench.cpp can check for CUDA errors.
find_package(CUDAToolkit REQUIRED)
foreach(target bench_router bench_fortran bench_cuda bench_openmp)
    target_include_directories(${target} PRIVATE ${CMAKE_SOURCE_DIR}/src/logic)
    target_link_libraries(${target} PRIVATE logic_lib OpenMP::OpenMP_CXX
        CUDA::cudart)
endforeach()

# One CUDA gravity call inside a profiler capture range, for profile.sh.
add_executable(profile_gravity profile_gravity.cpp ${GRAVITY_SOURCE})
target_compile_definitions(profile_gravity PRIVATE USE_CUDA
    GRAVITY_GPU_THRESHOLD=0)
target_include_directories(profile_gravity PRIVATE
    ${CMAKE_SOURCE_DIR}/src/logic)
target_link_libraries(profile_gravity PRIVATE forces_lib CUDA::cudart)
