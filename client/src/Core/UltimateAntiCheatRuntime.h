#pragma once

#include "../Net/ApiClient.h"

#include <mutex>
#include <memory>
#include <string>
#include <atomic>

#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
#include "../../ThirdParty/UltimateAntiCheat/Common/DetectionFlags.hpp"
#include "../../ThirdParty/UltimateAntiCheat/Core/AntiCheatLib.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <thread>
#include <unordered_set>
#include <utility>
#endif

#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
class Settings;
#endif

namespace klyro
{
class UltimateAntiCheatRuntime
{
public:
    explicit UltimateAntiCheatRuntime(ApiClient& api);
    ~UltimateAntiCheatRuntime();

    bool Start(long long gameId, bool reportDeviceIdentifier, std::string& error);
    void SetGameId(long long gameId);
    void Stop();
    bool IsRunning() const;
    std::string TakeError();

private:
    ApiClient& m_api;
    std::mutex m_errorMutex;
    std::string m_lastError;

#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
    std::atomic<bool> m_running{false};
    static std::atomic<UltimateAntiCheatRuntime*> s_activeRuntime;
    static void OnDetection(DetectionFlags flag);
    static const char* EventTypeForFlag(DetectionFlags flag);

    void QueueDetection(DetectionFlags flag);
    void ReportLoop();
    void ReportDeviceIdentifier();

    std::mutex m_queueMutex;
    std::condition_variable m_queueChanged;
    std::deque<std::pair<DetectionFlags, long long>> m_pending;
    std::unordered_set<std::string> m_reportedEventTypes;
    std::thread m_reportThread;
    bool m_stopReporter = false;
    long long m_gameId = 0;
    std::unique_ptr<Settings> m_settings;
    std::unique_ptr<AntiCheat> m_antiCheat;
#endif
};
}
