#include "Studio/KlyroScript.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

int main()
{
    StudioProject project = CreateDefaultStudioProject();
    std::string error;
    project.script = "remove(\"SpawnPlatform\")";

    KlyroScriptResult result = RunKlyroScript(project);
    assert(result.ok);
    assert(project.parts.size() == 1);

    project.script = "remove(\"Missing\")";
    result = RunKlyroScript(project);
    assert(!result.ok);

    project = CreateDefaultStudioProject();
    project.script = "hazard(\"Part\", 25)\nspawn(\"SpawnPlatform\")";
    result = RunKlyroScript(project);
    assert(result.ok);
    assert(project.parts[1].kind == "Hazard");
    assert(project.parts[1].damage == 25);
    assert(project.parts[0].kind == "Spawn");

    project.script = "hazard(\"Part\", 0)";
    result = RunKlyroScript(project);
    assert(!result.ok);
    assert(project.parts[1].damage == 25);

    StudioProject roundTrip;
    assert(StudioProject::FromJson(project.ToJson(), roundTrip, error));
    assert(roundTrip.parts[1].kind == "Hazard");
    assert(roundTrip.parts[1].damage == 25);
    nlohmann::json legacy = CreateDefaultStudioProject().ToJson();
    for (auto& part : legacy["parts"])
    {
        part.erase("kind");
        part.erase("damage");
    }
    assert(StudioProject::FromJson(legacy, roundTrip, error));
    assert(roundTrip.parts[0].kind == "Part");

    project = CreateDefaultStudioProject();
    project.script =
        "part(\"TouchBlock\", 0, 1, 0, 2, 2, 2)\n"
        "set(\"count\", 0)\n"
        "function(\"touch\")\n"
        "add(\"count\", 1)\n"
        "printVar(\"count\")\n"
        "end()\n"
        "after(2, \"touch\")\n"
        "onTouch(\"TouchBlock\", \"touch\")";
    KlyroScriptRuntime runtime;
    result = RunKlyroScript(project, &runtime);
    assert(result.ok);
    assert(runtime.timers.size() == 1);
    assert(runtime.timers[0].remainingSeconds == 2.0f);
    assert(runtime.touchEvents.size() == 1);
    result = RunKlyroScriptFunction(project, runtime, "touch");
    assert(result.ok);
    assert(result.output == "1");
    assert(runtime.variables["count"] == 1.0f);

    project.script =
        "function(\"touch\")\nprint(\"Triggered\")\nend()\n"
        "onTouch(\"Missing\", \"touch\")";
    result = RunKlyroScript(project, &runtime);
    assert(!result.ok);
    assert(runtime.timers.size() == 1);
    assert(runtime.touchEvents.size() == 1);

    project = CreateDefaultStudioProject();
    project.script =
        "set(\"width\", 4)\n"
        "function(\"build\")\n"
        "part(\"Wall\", 0, 1, 0, width, 2, 1)\n"
        "add(\"width\", 1)\n"
        "end()\n"
        "call(\"build\")\n"
        "move(\"Part\", width, 1, 0)\n"
        "printVar(\"width\")";
    result = RunKlyroScript(project);
    assert(result.ok);
    assert(project.parts.size() == 3);
    assert(project.parts[2].name == "Wall");
    assert(project.parts[2].size.x == 4.0f);
    assert(project.parts[1].position.x == 5.0f);
    assert(result.output == "5");

    const StudioProject beforeFailure = project;
    project.script = "move(\"Part\", 9, 1, 0)\nunknown()";
    result = RunKlyroScript(project);
    assert(!result.ok);
    assert(project.parts[1].position.x == beforeFailure.parts[1].position.x);
}
