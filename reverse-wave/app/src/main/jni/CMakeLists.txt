cmake_minimum_required(VERSION 3.22.1)
project(onda_reversa LANGUAGES CXX)

add_library(wave_processor SHARED wave_processor.cpp)
target_compile_features(wave_processor PRIVATE cxx_std_17)
target_compile_options(wave_processor PRIVATE -Wall -Wextra -Wno-unused-parameter)

# Vulkan is loaded with dlopen at runtime. A device without a Vulkan loader
# therefore still starts the app and uses the CPU implementation.
find_library(log-lib log)
target_link_libraries(wave_processor ${log-lib} dl)
