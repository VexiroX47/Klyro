#include "Core/ClientSettings.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

int main()
{
    ClientSettings defaults;
    ClientSettings parsed;
    std::string error;
    assert(ClientSettings::FromJson(defaults.ToJson(), parsed, error));
    assert(parsed.mouseSensitivity == defaults.mouseSensitivity);
    assert(parsed.fieldOfView == defaults.fieldOfView);
    assert(parsed.moveForwardKey == defaults.moveForwardKey);

    nlohmann::json invalid = defaults.ToJson();
    invalid["fieldOfView"] = 120.0;
    assert(!ClientSettings::FromJson(invalid, parsed, error));

    invalid = defaults.ToJson();
    invalid["jumpKey"] = invalid["moveForwardKey"];
    assert(!ClientSettings::FromJson(invalid, parsed, error));

    invalid = defaults.ToJson();
    invalid["jumpKey"] = 256;
    assert(!ClientSettings::FromJson(invalid, parsed, error));
}
