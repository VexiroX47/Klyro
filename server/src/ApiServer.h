#pragma once

#include <filesystem>
#include <string>

int RunApiServer(const std::string& host, int port,
                 const std::filesystem::path& databasePath,
                 const std::filesystem::path& migrationDirectory,
                 const std::filesystem::path& assetDirectory,
                 const std::string& publicBaseUrl,
                 const std::string& deviceIdHmacSecret);
