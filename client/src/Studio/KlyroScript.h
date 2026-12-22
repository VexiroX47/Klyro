#pragma once

#include "StudioProject.h"

#include <string>
#include <unordered_map>
#include <vector>

struct KlyroScriptTimer
{
    float remainingSeconds = 0.0f;
    std::string functionName;
};

struct KlyroScriptTouchEvent
{
    std::string partName;
    std::string functionName;
    bool touching = false;
};

struct KlyroScriptRuntime
{
    std::unordered_map<std::string, float> variables;
    std::vector<KlyroScriptTimer> timers;
    std::vector<KlyroScriptTouchEvent> touchEvents;
};

struct KlyroScriptResult
{
    bool ok = false;
    std::string output;
    std::string error;
};

KlyroScriptResult RunKlyroScript(StudioProject& project,
                                 KlyroScriptRuntime* runtime = nullptr);
KlyroScriptResult RunKlyroScriptFunction(StudioProject& project,
                                         KlyroScriptRuntime& runtime,
                                         const std::string& functionName);
