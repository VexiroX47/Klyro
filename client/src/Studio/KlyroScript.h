#pragma once

#include "StudioProject.h"

#include <string>

struct KlyroScriptResult
{
    bool ok = false;
    std::string output;
    std::string error;
};

KlyroScriptResult RunKlyroScript(StudioProject& project);
