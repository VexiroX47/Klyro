#include "Studio/StudioHistory.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

int main()
{
    StudioProject project;
    project.parts.push_back({
        "Block", {0.0f, 1.0f, 0.0f}, {2.0f, 2.0f, 2.0f},
        glm::vec3(0.0f), {0.25f, 0.62f, 0.9f},
    });

    StudioHistory history;
    history.Record(project);
    project.parts[0].position.x = 5.0f;
    assert(history.Undo(project));
    assert(project.parts[0].position.x == 0.0f);
    assert(history.Redo(project));
    assert(project.parts[0].position.x == 5.0f);

    assert(history.Copy(project, 0));
    history.Record(project);
    const int pasted = history.Paste(project);
    assert(pasted == 1);
    assert(project.parts[1].name == "Block_copy");
    assert(project.parts[1].position.x == 5.5f);
    assert(history.Undo(project));
    assert(project.parts.size() == 1);
}
