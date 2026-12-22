#include "UpdateChecker.h"

#ifdef _WIN32

#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <httplib.h>
#include <nlohmann/json.hpp>

#include <windows.h>
#include <shellapi.h>
#include <urlmon.h>

#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#ifndef KLYRO_CLIENT_VERSION
#define KLYRO_CLIENT_VERSION "0.0.0"
#endif

namespace
{
using Version = std::array<unsigned int, 3>;

bool ParseVersion(const std::string& text, Version& version)
{
    std::size_t start = 0;
    for (std::size_t index = 0; index < version.size(); ++index)
    {
        const std::size_t end = index + 1 == version.size()
            ? text.size()
            : text.find('.', start);
        if (end == std::string::npos || end == start)
        {
            return false;
        }
        const auto result = std::from_chars(text.data() + start, text.data() + end,
            version[index]);
        if (result.ec != std::errc{} || result.ptr != text.data() + end)
        {
            return false;
        }
        start = end + 1;
    }
    return start == text.size() + 1;
}

bool ToWide(const std::string& value, std::wstring& result)
{
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        value.c_str(), -1, nullptr, 0);
    if (length <= 0)
    {
        return false;
    }
    std::vector<wchar_t> buffer(static_cast<std::size_t>(length));
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.c_str(), -1,
            buffer.data(), length) != length)
    {
        return false;
    }
    result.assign(buffer.data());
    return true;
}

void LogUpdateFailure(const char* message)
{
    OutputDebugStringA(message);
    OutputDebugStringA("\n");
}

bool DownloadInstaller(const std::string& url, std::filesystem::path& installerPath)
{
    std::wstring wideUrl;
    if (!ToWide(url, wideUrl))
    {
        return false;
    }

    wchar_t tempDirectory[MAX_PATH];
    const DWORD directoryLength = GetTempPathW(MAX_PATH, tempDirectory);
    if (directoryLength == 0 || directoryLength >= MAX_PATH)
    {
        return false;
    }
    wchar_t tempName[MAX_PATH];
    if (GetTempFileNameW(tempDirectory, L"Kly", 0, tempName) == 0)
    {
        return false;
    }

    installerPath = tempName;
    installerPath += L".exe";
    if (!DeleteFileW(tempName))
    {
        return false;
    }
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(comResult) && comResult != RPC_E_CHANGED_MODE)
    {
        DeleteFileW(installerPath.c_str());
        return false;
    }
    const HRESULT result = URLDownloadToFileW(nullptr, wideUrl.c_str(),
        installerPath.c_str(), 0, nullptr);
    if (SUCCEEDED(comResult))
    {
        CoUninitialize();
    }
    if (FAILED(result))
    {
        DeleteFileW(installerPath.c_str());
        return false;
    }
    std::ifstream installer(installerPath, std::ios::binary);
    char signature[2]{};
    if (!installer.read(signature, sizeof(signature))
        || signature[0] != 'M' || signature[1] != 'Z')
    {
        DeleteFileW(installerPath.c_str());
        return false;
    }
    return true;
}
}

bool CheckForUpdatesAndLaunch()
{
    httplib::SSLClient http("api.github.com");
    http.set_connection_timeout(3, 0);
    http.set_read_timeout(5, 0);
    http.set_follow_location(true);
    const httplib::Headers headers{
        {"Accept", "application/vnd.github+json"},
        {"User-Agent", "Klyro-Updater"}
    };
    const auto response = http.Get(
        "/repos/klyrox101010/klyro/releases/latest", headers);
    if (!response || response->status != 200)
    {
        LogUpdateFailure("Klyro updater: could not check the latest GitHub release");
        return false;
    }

    const nlohmann::json release = nlohmann::json::parse(response->body, nullptr, false);
    if (release.is_discarded() || !release.is_object()
        || !release.contains("tag_name") || !release["tag_name"].is_string()
        || !release.contains("assets") || !release["assets"].is_array())
    {
        LogUpdateFailure("Klyro updater: GitHub returned invalid release metadata");
        return false;
    }

    std::string latestTag = release["tag_name"].get<std::string>();
    if (!latestTag.empty() && latestTag.front() == 'v')
    {
        latestTag.erase(latestTag.begin());
    }
    Version currentVersion{};
    Version latestVersion{};
    if (!ParseVersion(KLYRO_CLIENT_VERSION, currentVersion)
        || !ParseVersion(latestTag, latestVersion))
    {
        LogUpdateFailure("Klyro updater: release version is not a three-part version");
        return false;
    }
    if (latestVersion <= currentVersion)
    {
        return false;
    }

    std::string downloadUrl;
    for (const auto& asset : release["assets"])
    {
        if (asset.is_object() && asset.value("name", std::string{}) == "Klyro-Setup.exe"
            && asset.contains("browser_download_url")
            && asset["browser_download_url"].is_string())
        {
            downloadUrl = asset["browser_download_url"].get<std::string>();
            break;
        }
    }
    constexpr char expectedUrlPrefix[] =
        "https://github.com/klyrox101010/klyro/releases/download/";
    if (downloadUrl.rfind(expectedUrlPrefix, 0) != 0)
    {
        LogUpdateFailure("Klyro updater: the release does not contain a valid setup download");
        MessageBoxW(nullptr,
            L"A Klyro update is available, but its installer is missing. The current version will start.",
            L"Klyro Update", MB_OK | MB_ICONWARNING);
        return false;
    }

    MessageBoxW(nullptr,
        (L"A Klyro update is available (version " + std::wstring(latestTag.begin(), latestTag.end())
            + L"). The game will restart after updating.").c_str(),
        L"Klyro Update", MB_OK | MB_ICONINFORMATION);

    std::filesystem::path installerPath;
    if (!DownloadInstaller(downloadUrl, installerPath))
    {
        MessageBoxW(nullptr,
            L"Klyro found an update but could not download it. The current version will start.",
            L"Klyro Update", MB_OK | MB_ICONWARNING);
        return false;
    }

    wchar_t executablePath[MAX_PATH];
    const DWORD executableLength = GetModuleFileNameW(nullptr, executablePath, MAX_PATH);
    if (executableLength == 0 || executableLength >= MAX_PATH)
    {
        DeleteFileW(installerPath.c_str());
        LogUpdateFailure("Klyro updater: could not locate the running executable");
        return false;
    }
    const std::filesystem::path installDirectory =
        std::filesystem::path(executablePath).parent_path();
    const std::wstring parameters = L"/update "
        + std::to_wstring(GetCurrentProcessId()) + L" \""
        + installDirectory.native() + L"\"";
    const HINSTANCE launchResult = ShellExecuteW(nullptr, L"open",
        installerPath.c_str(), parameters.c_str(), nullptr, SW_HIDE);
    if (reinterpret_cast<INT_PTR>(launchResult) <= 32)
    {
        DeleteFileW(installerPath.c_str());
        MessageBoxW(nullptr,
            L"Klyro downloaded the update but could not start setup. The current version will start.",
            L"Klyro Update", MB_OK | MB_ICONWARNING);
        return false;
    }
    return true;
}

#else

bool CheckForUpdatesAndLaunch()
{
    return false;
}

#endif
