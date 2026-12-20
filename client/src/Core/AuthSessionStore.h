#pragma once

#include <string>

enum class AuthSessionLoadStatus
{
    Missing,
    Loaded,
    EndpointMismatch,
    Error
};

AuthSessionLoadStatus LoadAuthSessionToken(const std::string& apiUrl,
                                          std::string& token,
                                          std::string& error);
bool SaveAuthSessionToken(const std::string& apiUrl,
                          const std::string& token,
                          std::string& error);
bool DeleteAuthSessionToken(std::string& error);
