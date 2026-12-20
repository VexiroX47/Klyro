#include "AuthSessionStore.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

struct DecryptedData
{
    DATA_BLOB blob{};

    ~DecryptedData()
    {
        if (blob.pbData)
        {
            SecureZeroMemory(blob.pbData, blob.cbData);
            LocalFree(blob.pbData);
        }
    }
};

bool GetSessionPath(std::filesystem::path& path, std::string& error)
{
    const DWORD required = GetEnvironmentVariableW(L"APPDATA", nullptr, 0);
    if (required == 0)
    {
        error = "APPDATA is not available";
        return false;
    }

    std::wstring appData(required, L'\0');
    const DWORD written = GetEnvironmentVariableW(L"APPDATA", appData.data(), required);
    if (written == 0 || written >= required)
    {
        error = "Could not resolve the user data directory";
        return false;
    }

    appData.resize(written);
    path = std::filesystem::path(appData) / L"Klyro" / L"session.dat";
    return true;
}

void SetWindowsError(std::string& error, const char* operation, DWORD errorCode)
{
    error = operation;
    error += " (Windows error ";
    error += std::to_string(errorCode);
    error += ")";
}

}

AuthSessionLoadStatus LoadAuthSessionToken(const std::string& apiUrl,
                                          std::string& token,
                                          std::string& error)
{
    token.clear();
    error.clear();

    std::filesystem::path path;
    if (!GetSessionPath(path, error))
        return AuthSessionLoadStatus::Error;

    std::error_code fileError;
    if (!std::filesystem::exists(path, fileError))
    {
        if (fileError)
        {
            error = "Could not check for a saved sign-in: " + fileError.message();
            return AuthSessionLoadStatus::Error;
        }
        return AuthSessionLoadStatus::Missing;
    }

    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        error = "Could not open the saved sign-in";
        return AuthSessionLoadStatus::Error;
    }

    std::vector<char> encrypted((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
    if (input.bad() || encrypted.empty() ||
        encrypted.size() > std::numeric_limits<DWORD>::max())
    {
        error = "The saved sign-in file could not be read";
        return AuthSessionLoadStatus::Error;
    }

    DATA_BLOB inputBlob{
        static_cast<DWORD>(encrypted.size()),
        reinterpret_cast<BYTE*>(encrypted.data())
    };
    DecryptedData decrypted;
    if (!CryptUnprotectData(&inputBlob, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &decrypted.blob))
    {
        SetWindowsError(error, "Could not decrypt the saved sign-in", GetLastError());
        return AuthSessionLoadStatus::Error;
    }

    if (!decrypted.blob.pbData || decrypted.blob.cbData == 0)
    {
        error = "The saved sign-in file is invalid";
        return AuthSessionLoadStatus::Error;
    }

    const std::string_view saved(reinterpret_cast<const char*>(decrypted.blob.pbData),
                                 decrypted.blob.cbData);
    const size_t separator = saved.find('\n');
    if (separator == std::string_view::npos || separator + 1 >= saved.size())
    {
        error = "The saved sign-in file is invalid";
        return AuthSessionLoadStatus::Error;
    }
    if (saved.compare(0, separator, std::string_view(apiUrl)) != 0)
        return AuthSessionLoadStatus::EndpointMismatch;

    token.assign(saved.data() + separator + 1, saved.size() - separator - 1);
    return AuthSessionLoadStatus::Loaded;
}

bool SaveAuthSessionToken(const std::string& apiUrl,
                          const std::string& token,
                          std::string& error)
{
    error.clear();
    if (apiUrl.empty() || token.empty())
    {
        error = "Cannot save an empty API endpoint or sign-in token";
        return false;
    }

    std::filesystem::path path;
    if (!GetSessionPath(path, error))
        return false;

    const size_t maxSize = std::numeric_limits<DWORD>::max();
    if (apiUrl.size() >= maxSize || token.size() > maxSize - apiUrl.size() - 1)
    {
        error = "The sign-in token is too large to save";
        return false;
    }

    std::vector<BYTE> plaintext;
    plaintext.reserve(apiUrl.size() + token.size() + 1);
    plaintext.insert(plaintext.end(), apiUrl.begin(), apiUrl.end());
    plaintext.push_back(static_cast<BYTE>('\n'));
    plaintext.insert(plaintext.end(), token.begin(), token.end());
    DATA_BLOB inputBlob{
        static_cast<DWORD>(plaintext.size()),
        plaintext.data()
    };
    DATA_BLOB encrypted{};
    if (!CryptProtectData(&inputBlob, L"Klyro session", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &encrypted))
    {
        const DWORD errorCode = GetLastError();
        SecureZeroMemory(plaintext.data(), plaintext.size());
        SetWindowsError(error, "Could not protect the sign-in token", errorCode);
        return false;
    }
    SecureZeroMemory(plaintext.data(), plaintext.size());

    std::error_code fileError;
    std::filesystem::create_directories(path.parent_path(), fileError);
    if (fileError)
    {
        LocalFree(encrypted.pbData);
        error = "Could not create the user data directory: " + fileError.message();
        return false;
    }

    std::filesystem::path temporaryPath = path;
    temporaryPath += L".tmp";
    bool written = false;
    {
        std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
        if (output)
        {
            output.write(reinterpret_cast<const char*>(encrypted.pbData),
                         static_cast<std::streamsize>(encrypted.cbData));
            output.flush();
            written = static_cast<bool>(output);
        }
    }
    LocalFree(encrypted.pbData);

    if (!written)
    {
        std::filesystem::remove(temporaryPath, fileError);
        error = "Could not write the saved sign-in";
        return false;
    }

    if (!MoveFileExW(temporaryPath.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        const DWORD errorCode = GetLastError();
        SetWindowsError(error, "Could not store the saved sign-in", errorCode);
        DeleteFileW(temporaryPath.c_str());
        return false;
    }

    return true;
}

bool DeleteAuthSessionToken(std::string& error)
{
    error.clear();
    std::filesystem::path path;
    if (!GetSessionPath(path, error))
        return false;

    if (DeleteFileW(path.c_str()))
        return true;

    const DWORD lastError = GetLastError();
    if (lastError == ERROR_FILE_NOT_FOUND || lastError == ERROR_PATH_NOT_FOUND)
        return true;

    SetWindowsError(error, "Could not remove the saved sign-in", lastError);
    return false;
}

#else

AuthSessionLoadStatus LoadAuthSessionToken(const std::string&,
                                          std::string& token,
                                          std::string& error)
{
    token.clear();
    error.clear();
    return AuthSessionLoadStatus::Missing;
}

bool SaveAuthSessionToken(const std::string&,
                          const std::string&,
                          std::string& error)
{
    error = "Secure sign-in persistence is available only on Windows";
    return false;
}

bool DeleteAuthSessionToken(std::string& error)
{
    error.clear();
    return true;
}

#endif
