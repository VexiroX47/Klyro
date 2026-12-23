#include "UltimateAntiCheatRuntime.h"

#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
#include "../../ThirdParty/UltimateAntiCheat/Common/EvidenceLocker.hpp"
#include "../../ThirdParty/UltimateAntiCheat/Core/AntiCheatInitFail.hpp"
#include "../../ThirdParty/UltimateAntiCheat/Common/Settings.hpp"
#include "../../ThirdParty/UltimateAntiCheat/Process/Process.hpp"

#include <windows.h>

#include <list>
#include <new>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>
#endif

namespace klyro
{
#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
namespace
{
std::string ToUtf8(const std::wstring& value)
{
    if (value.empty())
        return {};

    const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
        value.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1)
        return {};

    std::vector<char> buffer(static_cast<std::size_t>(length));
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.c_str(), -1,
            buffer.data(), length, nullptr, nullptr) != length)
    {
        return {};
    }
    return std::string(buffer.data());
}
}
#endif

UltimateAntiCheatRuntime::UltimateAntiCheatRuntime(ApiClient& api)
    : m_api(api)
{
}

UltimateAntiCheatRuntime::~UltimateAntiCheatRuntime()
{
    try
    {
        Stop();
    }
    catch (...)
    {
    }
}

bool UltimateAntiCheatRuntime::Start(long long gameId, bool reportDeviceIdentifier,
                                     std::string& error)
{
#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
    error.clear();
    if (m_antiCheat)
    {
        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            m_reportedEventTypes.clear();
            m_gameId = gameId;
        }
        if (reportDeviceIdentifier)
            ReportDeviceIdentifier();
        m_running.store(true, std::memory_order_release);
        return true;
    }
    if (!m_api.IsLoggedIn())
    {
        error = "Sign in before starting a protected game";
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_pending.clear();
        m_reportedEventTypes.clear();
        m_stopReporter = false;
        m_gameId = gameId;
    }
    {
        std::lock_guard<std::mutex> lock(m_errorMutex);
        m_lastError.clear();
    }

    s_activeRuntime.store(this);
    EvidenceLocker::SetDetectionCallback(&UltimateAntiCheatRuntime::OnDetection);

    try
    {
        std::list<std::wstring> allowedParents = {
            L"klyro-client.exe",
            L"explorer.exe",
            L"powershell.exe",
            L"cmd.exe",
            L"WindowsTerminal.exe",
            L"devenv.exe",
            L"vsdbg.exe",
            L"VsDebugConsole.exe",
            L"Klyro-Setup.exe",
            L"KlyroInstaller.exe"
        };
        // UAC's hardware-debugger scan repeatedly suspends the other process threads.
        const bool enableAntiDebugging = false;
        m_settings = std::make_unique<Settings>(
            "", 0, false, false, false, false, enableAntiDebugging,
            true, true, false, false, false, L"", std::move(allowedParents),
            false, "");

        m_antiCheat = std::make_unique<AntiCheat>(m_settings.get());
        if (reportDeviceIdentifier)
            ReportDeviceIdentifier();
        m_reportThread = std::thread(&UltimateAntiCheatRuntime::ReportLoop, this);
    }
    catch (const AntiCheatInitFail& failure)
    {
        switch (failure.reasonEnum)
        {
        case AntiCheatInitFailReason::BadAlloc:
            error = "Not enough memory to initialize UltimateAntiCheat";
            break;
        case AntiCheatInitFailReason::PreInitializeChecksDidNotPass:
            error = "UltimateAntiCheat system prerequisites were not met";
            break;
        case AntiCheatInitFailReason::StartupFailed:
            error = "UltimateAntiCheat startup failed";
            break;
        case AntiCheatInitFailReason::ParentProcessMismatch:
        {
            const std::string parentName = ToUtf8(Process::GetLaunchParentName());
            error = parentName.empty()
                ? "UltimateAntiCheat rejected startup because it could not identify the launching process"
                : "UltimateAntiCheat rejected launcher \"" + parentName +
                    "\" because it is not allow-listed";
            break;
        }
        case AntiCheatInitFailReason::DriverNotFound:
            error = "UltimateAntiCheat driver was not found";
            break;
        case AntiCheatInitFailReason::DriverUnsigned:
            error = "UltimateAntiCheat driver is not signed";
            break;
        case AntiCheatInitFailReason::DriverLoadFail:
            error = "Could not load the UltimateAntiCheat driver";
            break;
        default:
            error = failure.what()[0] == '\0'
                ? "UltimateAntiCheat initialization failed"
                : failure.what();
            break;
        }
    }
    catch (const std::bad_alloc&)
    {
        error = "Not enough memory to start UltimateAntiCheat";
    }
    catch (const std::system_error& failure)
    {
        error = std::string("Could not start the anti-cheat report worker: ") + failure.what();
    }
    catch (const std::runtime_error& failure)
    {
        error = std::string("UltimateAntiCheat initialization failed: ") + failure.what();
    }

    if (!error.empty())
    {
        if (m_antiCheat)
        {
            m_antiCheat->Destroy();
            m_antiCheat.reset();
        }
        m_settings.reset();
        EvidenceLocker::SetDetectionCallback(nullptr);
        s_activeRuntime.store(nullptr);
        m_running.store(false, std::memory_order_release);
        return false;
    }

    m_running.store(true, std::memory_order_release);
    return true;
#else
    (void)gameId;
    (void)reportDeviceIdentifier;
    error = "UltimateAntiCheat is only available in 64-bit MSVC builds";
    return false;
#endif
}

void UltimateAntiCheatRuntime::SetGameId(long long gameId)
{
#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
    std::lock_guard<std::mutex> lock(m_queueMutex);
    m_gameId = gameId;
#else
    (void)gameId;
#endif
}

void UltimateAntiCheatRuntime::Stop()
{
#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
    m_running.store(false, std::memory_order_release);
    if (!m_antiCheat && !m_reportThread.joinable())
        return;

    // 1. Stop receiving detections first. Tearing the anti-cheat down can trip its own
    //    checks, and those callbacks must not reach a runtime that is shutting down.
    EvidenceLocker::SetDetectionCallback(nullptr);
    s_activeRuntime.store(nullptr);

    // 2. Stop and join the report thread before anything it uses goes away.
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_stopReporter = true;
    }
    m_queueChanged.notify_all();
    if (m_reportThread.joinable())
        m_reportThread.join();

    // 3. Finally destroy the anti-cheat itself.
    if (m_antiCheat)
    {
        try
        {
            m_antiCheat->Destroy();
        }
        catch (...)
        {
        }
        m_antiCheat.reset();
    }
    m_settings.reset();
#endif
}

bool UltimateAntiCheatRuntime::IsRunning() const
{
#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
    return m_running.load(std::memory_order_acquire);
#else
    return false;
#endif
}

std::string UltimateAntiCheatRuntime::TakeError()
{
    std::lock_guard<std::mutex> lock(m_errorMutex);
    std::string error = std::move(m_lastError);
    m_lastError.clear();
    return error;
}

#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
std::atomic<UltimateAntiCheatRuntime*> UltimateAntiCheatRuntime::s_activeRuntime{nullptr};

void UltimateAntiCheatRuntime::OnDetection(DetectionFlags flag)
{
    UltimateAntiCheatRuntime* runtime = s_activeRuntime.load();
    if (runtime != nullptr)
        runtime->QueueDetection(flag);
}

void UltimateAntiCheatRuntime::QueueDetection(DetectionFlags flag)
{
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        if (m_stopReporter || !m_reportedEventTypes.insert(EventTypeForFlag(flag)).second)
            return;
        m_pending.emplace_back(flag, m_gameId);
    }
    m_queueChanged.notify_one();
}

const char* UltimateAntiCheatRuntime::EventTypeForFlag(DetectionFlags flag)
{
    const int code = static_cast<int>(flag);
    if (code >= static_cast<int>(DEBUG_WINAPI_DEBUGGER) &&
        code <= static_cast<int>(DEBUG_KNOWN_DEBUGGER_PROCESS))
        return "debugger_detected";

    if (flag == PAGE_PROTECTIONS || flag == CODE_INTEGRITY || flag == DLL_TAMPERING ||
        flag == BAD_IAT || flag == MANUAL_MAPPING)
        return "process_integrity_failed";

    return "client_tampering";
}

void UltimateAntiCheatRuntime::ReportDeviceIdentifier()
{
    const std::string hardwareId = m_antiCheat->GetHardwareID();
    std::string reportError;
    if (hardwareId.size() < 3 || hardwareId.size() > 256 ||
        hardwareId == "Failed to generate HWID.")
    {
        reportError = "Could not generate the device identifier";
    }
    else
    {
        const ApiResult result = m_api.ReportAntiCheatDevice(hardwareId);
        if (!result.ok)
            reportError = "Device identifier report failed: " + result.message;
    }
    if (!reportError.empty())
    {
        std::lock_guard<std::mutex> lock(m_errorMutex);
        m_lastError = std::move(reportError);
    }
}

void UltimateAntiCheatRuntime::ReportLoop()
{
    for (;;)
    {
        DetectionFlags flag;
        long long gameId = 0;
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            m_queueChanged.wait(lock, [this]
            {
                return m_stopReporter || !m_pending.empty();
            });
            if (m_stopReporter && m_pending.empty())
                return;
            flag = m_pending.front().first;
            gameId = m_pending.front().second;
            m_pending.pop_front();
        }

        const int code = static_cast<int>(flag);
        const std::string eventType = EventTypeForFlag(flag);
        const std::string details =
            "UltimateAntiCheat detection code " + std::to_string(code);
        const ApiResult result = m_api.ReportAntiCheatEvent(eventType, details, gameId);
        if (!result.ok)
        {
            const std::string message = result.message.empty()
                ? "The server rejected an anti-cheat report"
                : result.message;
            std::lock_guard<std::mutex> lock(m_errorMutex);
            m_lastError = message;
        }
    }
}
#endif
}
