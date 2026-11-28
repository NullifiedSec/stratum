#pragma once
#include <string_view>
#include <filesystem>

int volume_command(std::string_view command, const char* directory);
void require_guest();
void verify_privileged_directory(const std::filesystem::path& directory);
