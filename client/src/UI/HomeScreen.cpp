#include "UI/HomeScreen.h"
#include <imgui.h>
#include <algorithm>
#include <chrono>
#include <string>

static constexpr float kTopbarH  = 48.0f;
static constexpr float kSidebarW = 200.0f;
static constexpr float kCard     = 150.0f;
static constexpr float kGap      = 12.0f;

static ImVec4 Hex(int r, int g, int b) { return ImVec4(r / 255.f, g / 255.f, b / 255.f, 1.f); }

// The Roblox-2022 palette: charcoal backgrounds, light-grey text
static void ApplyTheme()
{
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowBorderSize = 0.0f;
    s.WindowPadding    = ImVec2(16, 12);
    s.FrameRounding    = 6.0f;
    s.ItemSpacing      = ImVec2(kGap, 14);

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg]      = Hex(35, 37, 39);
    c[ImGuiCol_Text]          = Hex(247, 247, 248);
    c[ImGuiCol_Button]        = Hex(57, 59, 61);
    c[ImGuiCol_ButtonHovered] = Hex(75, 77, 79);
    c[ImGuiCol_ButtonActive]  = Hex(51, 95, 255);
}

HomeScreen::HomeScreen(ApiClient api) : m_Api(std::move(api))
{
    ApplyTheme();
    Refresh();
}

void HomeScreen::Refresh()
{
    m_Loading = true;
    m_Pending = std::async(std::launch::async, [this] { return m_Api.FetchGames(); });
}

// One game card: a coloured square (placeholder for the icon), name, player count.
static bool GameCard(const GameInfo& g)
{
    ImGui::PushID(static_cast<int>(g.id));
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool clicked = ImGui::InvisibleButton("card", ImVec2(kCard, kCard + 44));
    bool hovered = ImGui::IsItemHovered();

    // Same game -> same colour, derived from its id
    unsigned h = static_cast<unsigned>(g.id) * 2654435761u;
    ImU32 col = IM_COL32(60 + (h & 0x7F), 60 + ((h >> 8) & 0x7F), 60 + ((h >> 16) & 0x7F), 255);

    float grow = hovered ? 3.0f : 0.0f;       // hover = card swells slightly
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(p.x - grow, p.y - grow),
                      ImVec2(p.x + kCard + grow, p.y + kCard + grow), col, 8.0f);

    dl->PushClipRect(ImVec2(p.x, p.y + kCard), ImVec2(p.x + kCard, p.y + kCard + 44), true);
    dl->AddText(ImVec2(p.x, p.y + kCard + 6), IM_COL32(247, 247, 248, 255), g.name.c_str());
    std::string meta = std::to_string(g.playing) + " playing";
    dl->AddText(ImVec2(p.x, p.y + kCard + 24), IM_COL32(189, 190, 190, 255), meta.c_str());
    dl->PopClipRect();

    ImGui::PopID();
    return clicked;
}

std::optional<GameInfo> HomeScreen::Draw(float width, float height)
{
    using namespace std::chrono_literals;
    if (m_Loading && m_Pending.valid() &&
        m_Pending.wait_for(0s) == std::future_status::ready)
    {
        m_Games = m_Pending.get();
        m_Loading = false;
    }

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings;
    std::optional<GameInfo> picked;

    // ---- Top bar ----
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(width, kTopbarH));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, Hex(25, 25, 25));
    ImGui::Begin("##topbar", nullptr, flags);
    ImGui::Text("KLYRO");
    ImGui::SameLine(0, 30); ImGui::Text("Discover");
    ImGui::SameLine(0, 20); ImGui::Text("Marketplace");
    ImGui::SameLine(0, 20); ImGui::Text("Create");
    ImGui::End();
    ImGui::PopStyleColor();

    // ---- Sidebar ----
    ImGui::SetNextWindowPos(ImVec2(0, kTopbarH));
    ImGui::SetNextWindowSize(ImVec2(kSidebarW, height - kTopbarH));
    ImGui::Begin("##sidebar", nullptr, flags);
    for (const char* label : { "Home", "Profile", "Messages", "Friends", "Avatar", "Inventory", "Groups" })
        ImGui::Selectable(label, std::string(label) == "Home");
    ImGui::End();

    // ---- Content ----
    ImGui::SetNextWindowPos(ImVec2(kSidebarW, kTopbarH));
    ImGui::SetNextWindowSize(ImVec2(width - kSidebarW, height - kTopbarH));
    ImGui::Begin("##content", nullptr, flags);

    ImGui::SetWindowFontScale(1.8f);
    ImGui::Text("Hello, Guest!");
    ImGui::SetWindowFontScale(1.0f);

    ImGui::Spacing();
    ImGui::SetWindowFontScale(1.3f);
    ImGui::Text("Recommended For You");
    ImGui::SetWindowFontScale(1.0f);

    if (m_Loading)
        ImGui::TextDisabled("Loading...");
    else if (m_Games.empty())
        ImGui::TextDisabled("No games found (is the backend running?)");

    // Wrap cards into rows, like CSS grid auto-fill
    float avail = ImGui::GetContentRegionAvail().x;
    int cols = std::max(1, static_cast<int>((avail + kGap) / (kCard + kGap)));
    for (size_t i = 0; i < m_Games.size(); ++i)
    {
        if (i % cols != 0) ImGui::SameLine(0, kGap);
        if (GameCard(m_Games[i])) picked = m_Games[i];
    }

    ImGui::End();
    return picked;
}
