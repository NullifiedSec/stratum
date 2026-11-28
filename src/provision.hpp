#pragma once
#include <cstdint>
#include <filesystem>

void provision(const std::filesystem::path& origin,
               const std::filesystem::path& cache,
               std::uint64_t origin_size, std::uint64_t cache_size, bool filesystem = false);
