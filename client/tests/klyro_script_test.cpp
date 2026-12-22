#include "Studio/KlyroScript.h"

#include <cassert>

int main()
{
    StudioProject project = CreateDefaultStudioProject();
    project.script = "remove(\"SpawnPlatform\")";

    KlyroScriptResult result = RunKlyroScript(project);
    assert(result.ok);
    assert(project.parts.size() == 1);

    project.script = "remove(\"Missing\")";
    result = RunKlyroScript(project);
    assert(!result.ok);
}
