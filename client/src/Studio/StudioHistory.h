#pragma once

#include "StudioProject.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class StudioHistory
{
public:
    static constexpr size_t MaxSnapshots = 100;

    void Reset()
    {
        m_Undo.clear();
        m_Redo.clear();
    }

    void Record(const StudioProject& project)
    {
        if (m_Undo.size() == MaxSnapshots)
            m_Undo.erase(m_Undo.begin());
        m_Undo.push_back(project.parts);
        m_Redo.clear();
    }

    bool Undo(StudioProject& project)
    {
        if (m_Undo.empty())
            return false;
        m_Redo.push_back(project.parts);
        project.parts = std::move(m_Undo.back());
        m_Undo.pop_back();
        return true;
    }

    bool Redo(StudioProject& project)
    {
        if (m_Redo.empty())
            return false;
        m_Undo.push_back(project.parts);
        project.parts = std::move(m_Redo.back());
        m_Redo.pop_back();
        return true;
    }

    bool Copy(const StudioProject& project, int selected)
    {
        if (selected < 0 || static_cast<size_t>(selected) >= project.parts.size())
            return false;
        m_Clipboard = project.parts[static_cast<size_t>(selected)];
        return true;
    }

    bool CanPaste(const StudioProject& project) const
    {
        return m_Clipboard.has_value() && project.parts.size() < 256;
    }

    int Paste(StudioProject& project)
    {
        if (!m_Clipboard || project.parts.size() >= 256)
            return -1;

        StudioPart copy = *m_Clipboard;
        const std::string base = copy.name.substr(0, 40) + "_copy";
        copy.name = base;
        int suffix = 2;
        while (std::any_of(project.parts.begin(), project.parts.end(),
                           [&](const StudioPart& part) { return part.name == copy.name; }))
        {
            const std::string ending = "_" + std::to_string(suffix++);
            copy.name = base.substr(0, 48 - ending.size()) + ending;
        }
        copy.position.x = std::min(copy.position.x + 0.5f, 10000.0f);
        project.parts.push_back(std::move(copy));
        return static_cast<int>(project.parts.size()) - 1;
    }

private:
    std::vector<std::vector<StudioPart>> m_Undo;
    std::vector<std::vector<StudioPart>> m_Redo;
    std::optional<StudioPart> m_Clipboard;
};
