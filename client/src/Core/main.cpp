#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "Window/Window.h"
#include "Rendering/Shader.h"
#include "Rendering/Mesh.h"
#include "Rendering/Material.h"
#include "Rendering/Model.h"
#include "Rendering/ShadowMap.h"
#include "Rendering/Sky.h"
#include "Rendering/Hud.h"
#include "Scene/Player.h"
#include "Scene/Gun.h"
#include "Scene/Raycast.h"
#include "Scene/ViewModel.h"
#include "Net/ApiClient.h"

struct CubeDef
{
    glm::vec3 position;   // centre of the cube's BOTTOM face
    float size;
    glm::vec3 color;
    float specStrength;
    float shininess;
};

// A mark left on a surface where a bullet hit
struct Impact
{
    glm::vec3 position;
    glm::vec3 normal;
    float age = 0.0f;
};

// Where a cube sits in the world (used for both the shadow pass and the normal pass)
static glm::mat4 CubeMatrix(const CubeDef& c)
{
    glm::mat4 matrix = glm::translate(glm::mat4(1.0f), c.position + glm::vec3(0.0f, c.size * 0.5f, 0.0f));
    return glm::scale(matrix, glm::vec3(c.size));
}

static std::string ResolveAssetDir()
{
    std::filesystem::path executableDir;
#ifdef _WIN32
    char executablePath[MAX_PATH]{};
    DWORD length = GetModuleFileNameA(nullptr, executablePath, MAX_PATH);
    if (length > 0)
    {
        executableDir = std::filesystem::path(std::string(executablePath, length)).parent_path();
    }
#else
    executableDir = std::filesystem::current_path();
#endif

    const std::filesystem::path candidates[] = {
        executableDir / "assets",
        executableDir / "client" / "assets",
        std::filesystem::current_path() / "assets",
        std::filesystem::current_path() / "client" / "assets",
    };

    for (const auto& candidate : candidates)
    {
        if (std::filesystem::exists(candidate / "Shaders" / "basic.vert") &&
            std::filesystem::exists(candidate / "Shaders" / "basic.frag"))
        {
            return candidate.string();
        }
    }

    return {};
}

static int RunApp()
{
    // The window must be created first (and so destroyed last)
    Window window(1280, 720, "Klyro");
    if (!window.IsValid())
    {
        return -1;
    }

    const std::string assetDir = ResolveAssetDir();
    if (assetDir.empty())
    {
        std::cerr << "Could not find the Klyro assets directory\n";
        return -1;
    }

    Shader shader(assetDir + "/Shaders/basic.vert", assetDir + "/Shaders/basic.frag");
    if (!shader.IsValid())
    {
        return -1;
    }

    Shader shadowShader(assetDir + "/Shaders/shadow.vert", assetDir + "/Shaders/shadow.frag");
    if (!shadowShader.IsValid())
    {
        return -1;
    }

    Sky sky(assetDir);
    if (!sky.IsValid())
    {
        return -1;
    }

    Hud hud(assetDir);
    if (!hud.IsValid())
    {
        return -1;
    }

    // 4096 x 4096 depth texture covering 100 x 100 units around the player.
    // On a weaker graphics card, try 2048.
    ShadowMap sunShadow(4096, 50.0f, 100.0f);
    if (!sunShadow.IsValid())
    {
        return -1;
    }

    // --- Ground: our own big plane, with the asset's textures tiled over it ---
    const float groundHalfSize = 300.0f;
    const float groundTileSize = 6.0f;   // world units covered by one repeat of the texture
    auto ground = Mesh::CreatePlane(groundHalfSize, groundHalfSize * 2.0f / groundTileSize);
    auto cube = Mesh::CreateCube();

    Material groundMaterial;
    std::cout << "Loading ground textures (this can take a few seconds)...\n";
    {
        auto groundAsset = Model::Load(assetDir + "/Models/ground.glb", true);
        if (groundAsset && groundAsset->GetPart(0))
        {
            groundMaterial = groundAsset->GetPart(0)->material;
        }
        else
        {
            groundMaterial.color = glm::vec3(0.40f, 0.55f, 0.30f);
            groundMaterial.specStrength = 0.02f;
            groundMaterial.shininess = 8.0f;
            groundMaterial.checker = 1.0f;
        }
    }

    // --- The cubes: one list used for drawing, shadows AND collision ---
    const std::vector<CubeDef> cubes = {
        { { 0.0f, 0.0f,  0.0f}, 2.0f, {0.85f, 0.15f, 0.15f}, 0.10f, 16.0f },  // matte red
        { { 5.0f, 0.0f, -3.0f}, 3.0f, {0.20f, 0.35f, 0.85f}, 0.80f, 48.0f },  // glossy blue
        { {-6.0f, 0.0f, -2.0f}, 4.0f, {0.90f, 0.90f, 0.90f}, 0.05f,  8.0f },  // chalk white
        { { 0.0f, 2.0f,  0.0f}, 1.0f, {0.95f, 0.75f, 0.10f}, 0.60f, 32.0f },  // gold, stacked on the red cube
        { { 0.0f, 0.0f, -14.0f}, 6.0f, {0.35f, 0.35f, 0.40f}, 0.30f, 24.0f }, // far grey block
        { { 8.0f, 0.0f,  6.0f}, 0.7f, {0.90f, 0.55f, 0.20f}, 0.10f, 16.0f },  // step 1
        { { 9.2f, 0.0f,  6.0f}, 1.4f, {0.90f, 0.40f, 0.20f}, 0.10f, 16.0f },  // step 2
    };

    // Everything the player can bump into (and shoot)
    std::vector<Box> colliders;
    for (const CubeDef& c : cubes)
    {
        float half = c.size * 0.5f;
        colliders.push_back({
            { c.position.x - half, c.position.y,          c.position.z - half },
            { c.position.x + half, c.position.y + c.size, c.position.z + half } });
    }

    // --- A model from Assets\Models (optional) ---
    const std::string modelFile = "model.glb";             // file name inside Assets\Models
    const glm::vec3 modelPosition(-12.0f, 0.0f, -4.0f);    // where it stands
    const float modelTargetHeight = 4.0f;                  // how tall it is in the world

    auto model = Model::Load(assetDir + "/Models/" + modelFile);
    glm::mat4 modelTransform(1.0f);
    if (model)
    {
        glm::vec3 minPoint = model->GetMin();
        glm::vec3 maxPoint = model->GetMax();
        float height = std::max(maxPoint.y - minPoint.y, 0.0001f);
        float scale = modelTargetHeight / height;

        modelTransform = glm::translate(glm::mat4(1.0f), modelPosition);
        modelTransform = glm::scale(modelTransform, glm::vec3(scale));
        modelTransform = glm::translate(modelTransform, glm::vec3(
            -(minPoint.x + maxPoint.x) * 0.5f,
            -minPoint.y,
            -(minPoint.z + maxPoint.z) * 0.5f));

        // A simple solid box around the model so you can't walk through it
        float halfW = (maxPoint.x - minPoint.x) * scale * 0.5f;
        float halfD = (maxPoint.z - minPoint.z) * scale * 0.5f;
        colliders.push_back({ {modelPosition.x - halfW, 0.0f, modelPosition.z - halfD},
                              {modelPosition.x + halfW, modelTargetHeight, modelPosition.z + halfD} });
    }

    // The gun and the hands holding it (Assets\Models\gun.glb)
    ViewModel viewModel(assetDir, "gun.glb");

    Player player;
    player.position = glm::vec3(0.0f, 0.0f, 9.0f);
    player.camera.pitch = 0.0f;   // start looking straight ahead so the sun is in view
    window.SetCursorCaptured(false);
    glEnable(GL_DEPTH_TEST);

    Gun gun;
    std::vector<Impact> impacts;
    const char* apiUrl = std::getenv("KLYRO_API_URL");
    ApiClient api(apiUrl ? apiUrl : "127.0.0.1", apiUrl && std::string(apiUrl).rfind("https://", 0) == 0 ? 443 : 8080);
    ApiResult startupResult = api.FetchGames();
    std::string loginUsername;
    std::string loginPassword;
    std::string signupDisplayName;
    bool authScreen = true;
    bool signupMode = false;
    int activeTextField = 0;
    bool backspaceWasDown = false;
    std::string authStatus = startupResult.ok ? "" : startupResult.message;
    bool authStatusIsError = !startupResult.ok;
    bool key1WasDown = false;
    bool fireWasDown = false;
    bool keyRWasDown = false;
    bool homeScreen = true;
    bool escapeWasDown = false;
    bool mouseWasDown = false;
    int activePage = 0;
    float hitFlash = 0.0f;     // > 0 while the crosshair is red after a hit
    float bobPhase = 0.0f;

    // --- In-game menu + chat (Roblox style) ---
    bool menuOpen = false;           // the Resume / Leave Game panel
    bool chatOpen = false;           // chat box open and taking keyboard input
    bool cursorCaptured = false;     // mirrors window.SetCursorCaptured so we only call it on changes
    bool slashWasDown = false;
    bool enterWasDown = false;
    bool fireSuppress = false;       // true after a UI click, until the mouse button is released
    std::string chatInput;
    std::vector<std::string> chatLog;   // already wrapped, one entry per line
    float chatShowTimer = 0.0f;         // recent messages stay visible for a few seconds after chatting
    const size_t chatMaxInput = 80;
    const size_t chatLineChars = 40;    // characters per chat line before wrapping
    const int chatVisibleLines = 8;

    // Sky / lighting settings
    const glm::vec3 ambientSky(0.45f, 0.45f, 0.70f);     // colour of the light coming from above
    const glm::vec3 groundBounce(0.25f, 0.30f, 0.22f);   // colour of light bounced up from the ground
    const float fogDensity = 0.009f;

    // Direction TOWARDS the sun: in front of you and to the left, fairly low.
    const glm::vec3 sunDirection = glm::normalize(glm::vec3(-0.45f, 0.36f, -0.82f));

    double lastTime = glfwGetTime();

    while (!window.ShouldClose())
    {
        double now = glfwGetTime();
        float deltaTime = static_cast<float>(now - lastTime);
        lastTime = now;

        window.PollEvents();

        const int screenWidth = window.GetWidth();
        const int screenHeight = window.GetHeight();

        glm::vec2 mousePosition = window.GetMousePosition();
        glm::vec2 mouseDelta = window.GetMouseDelta();
        bool mouseDown = window.IsMouseButtonDown(GLFW_MOUSE_BUTTON_LEFT);
        bool mousePressed = mouseDown && !mouseWasDown;
        mouseWasDown = mouseDown;
        if (!mouseDown)
        {
            fireSuppress = false;
        }

        // --- In-game UI layout (everything scales with the window height) ---
        const float ui = static_cast<float>(screenHeight) / 720.0f;
        const float btnSize = 42.0f * ui;
        const float btnGap = 8.0f * ui;
        const float btnY = 12.0f * ui;
        const float menuBtnX = 12.0f * ui;
        const float chatBtnX = menuBtnX + btnSize + btnGap;

        const float pausePanelW = 340.0f * ui;
        const float pausePanelH = 230.0f * ui;
        const float pausePanelX = (screenWidth - pausePanelW) * 0.5f;
        const float pausePanelY = (screenHeight - pausePanelH) * 0.5f;
        const float pauseBtnW = pausePanelW - 60.0f * ui;
        const float pauseBtnH = 48.0f * ui;
        const float pauseBtnX = pausePanelX + 30.0f * ui;
        const float resumeBtnY = pausePanelY + 84.0f * ui;
        const float leaveBtnY = resumeBtnY + pauseBtnH + 16.0f * ui;

        const float chatX = 12.0f * ui;
        const float chatY = btnY + btnSize + 10.0f * ui;
        const float chatW = 400.0f * ui;
        const float chatLineH = 20.0f * ui;
        const float chatBoxH = chatVisibleLines * chatLineH + 12.0f * ui;
        const float chatInputH = 30.0f * ui;

        auto inside = [&](float x, float y, float w, float h)
        {
            return mousePosition.x >= x && mousePosition.x <= x + w &&
                   mousePosition.y >= y && mousePosition.y <= y + h;
        };

        // --- Escape: close chat, otherwise open/close the menu ---
        bool escapeDown = window.IsKeyDown(GLFW_KEY_ESCAPE);
        if (escapeDown && !escapeWasDown && !homeScreen)
        {
            if (chatOpen)
            {
                chatOpen = false;
            }
            else
            {
                menuOpen = !menuOpen;
            }
        }
        escapeWasDown = escapeDown;

        // --- "/" or Enter opens chat; Enter while typing sends the message ---
        bool slashDown = window.IsKeyDown(GLFW_KEY_SLASH);
        bool enterDown = window.IsKeyDown(GLFW_KEY_ENTER);
        bool openedChatThisFrame = false;
        if (!homeScreen && !menuOpen)
        {
            if (!chatOpen && ((slashDown && !slashWasDown) || (enterDown && !enterWasDown)))
            {
                chatOpen = true;
                chatInput.clear();
                openedChatThisFrame = true;
            }
            else if (chatOpen && enterDown && !enterWasDown)
            {
                if (!chatInput.empty())
                {
                    // TODO: also send to the server once we hook up ApiClient (POST /api/v1/messages)
                    const KlyroUser& me = api.CurrentUser();
                    std::string text = (me.displayName.empty() ? std::string("GUEST") : me.displayName) +
                                       ": " + chatInput;
                    bool firstLine = true;
                    while (!text.empty())
                    {
                        size_t take = std::min(text.size(), chatLineChars);
                        chatLog.push_back((firstLine ? "" : "  ") + text.substr(0, take));
                        text.erase(0, take);
                        firstLine = false;
                    }
                    if (chatLog.size() > 100)
                    {
                        chatLog.erase(chatLog.begin(), chatLog.begin() + (chatLog.size() - 100));
                    }
                    chatShowTimer = 8.0f;
                }
                chatInput.clear();
                chatOpen = false;
            }
        }
        slashWasDown = slashDown;
        enterWasDown = enterDown;

        // --- Clicks on the in-game buttons and the menu panel ---
        // (these only work while the cursor is free: menu/chat open, or Left Alt held)
        if (!homeScreen && mousePressed && !cursorCaptured)
        {
            if (inside(menuBtnX, btnY, btnSize, btnSize))
            {
                menuOpen = !menuOpen;
                if (menuOpen) chatOpen = false;
                mousePressed = false;
                fireSuppress = true;
            }
            else if (inside(chatBtnX, btnY, btnSize, btnSize))
            {
                chatOpen = !chatOpen;
                if (chatOpen)
                {
                    menuOpen = false;
                    chatInput.clear();
                }
                mousePressed = false;
                fireSuppress = true;
            }
            else if (menuOpen)
            {
                if (inside(pauseBtnX, resumeBtnY, pauseBtnW, pauseBtnH))
                {
                    menuOpen = false;
                }
                else if (inside(pauseBtnX, leaveBtnY, pauseBtnW, pauseBtnH))
                {
                    menuOpen = false;
                    chatOpen = false;
                    homeScreen = true;
                }
                mousePressed = false;   // don't let this click fall through to the home screen
                fireSuppress = true;
            }
        }

        std::string typedText = window.ConsumeTypedText();
        if (!typedText.empty())
        {
            if (authScreen)
            {
                if (activeTextField == 0)
                    loginUsername += typedText;
                else if (activeTextField == 1)
                    loginPassword += typedText;
                else if (activeTextField == 2)
                    signupDisplayName += typedText;
                if (loginUsername.size() > 32) loginUsername.resize(32);
                if (loginPassword.size() > 128) loginPassword.resize(128);
                if (signupDisplayName.size() > 32) signupDisplayName.resize(32);
            }
            else if (chatOpen && !openedChatThisFrame)
            {
                for (char ch : typedText)
                {
                    if (ch != '\n' && ch != '\r')
                        chatInput += ch;
                }
                if (chatInput.size() > chatMaxInput) chatInput.resize(chatMaxInput);
            }
        }

        bool backspaceDown = window.IsKeyDown(GLFW_KEY_BACKSPACE);
        if (backspaceDown && !backspaceWasDown)
        {
            if (authScreen)
            {
                std::string* field = activeTextField == 0 ? &loginUsername :
                                     activeTextField == 1 ? &loginPassword :
                                     &signupDisplayName;
                if (!field->empty())
                    field->pop_back();
            }
            else if (chatOpen && !chatInput.empty())
            {
                chatInput.pop_back();
            }
        }
        backspaceWasDown = backspaceDown;

        // --- Mouse capture: only look around when no UI is open (hold Left Alt for a free cursor) ---
        bool altDown = window.IsKeyDown(GLFW_KEY_LEFT_ALT);
        bool wantCaptured = !homeScreen && !menuOpen && !chatOpen && !altDown;
        if (wantCaptured != cursorCaptured)
        {
            window.SetCursorCaptured(wantCaptured);
            cursorCaptured = wantCaptured;
        }

        PlayerInput input;
        bool fireHeld = false;
        bool firePressed = false;
        if (!homeScreen && !menuOpen)    // the menu pauses the game
        {
            if (!chatOpen)               // typing in chat must not move the player
            {
                if (window.IsKeyDown(GLFW_KEY_W)) input.move.y += 1.0f;
                if (window.IsKeyDown(GLFW_KEY_S)) input.move.y -= 1.0f;
                if (window.IsKeyDown(GLFW_KEY_D)) input.move.x += 1.0f;
                if (window.IsKeyDown(GLFW_KEY_A)) input.move.x -= 1.0f;
                input.jump = window.IsKeyDown(GLFW_KEY_SPACE);
                input.sprint = window.IsKeyDown(GLFW_KEY_LEFT_SHIFT);
            }
            if (cursorCaptured)
            {
                input.look = mouseDelta;
            }

            player.Update(input, deltaTime, colliders);
            viewModel.Update(deltaTime, input.look);

            bool keyR = window.IsKeyDown(GLFW_KEY_R);
            if (keyR && !keyRWasDown && !chatOpen)
            {
                gun.StartReload();
            }
            keyRWasDown = keyR;

            bool key1 = window.IsKeyDown(GLFW_KEY_1);
            if (key1 && !key1WasDown && !chatOpen)
            {
                gun.ToggleEquip();
            }
            key1WasDown = key1;

            fireHeld = mouseDown && cursorCaptured && !fireSuppress;
            firePressed = fireHeld && !fireWasDown;
            fireWasDown = fireHeld;
        }

        hitFlash = std::max(0.0f, hitFlash - deltaTime);
        chatShowTimer = std::max(0.0f, chatShowTimer - deltaTime);

        if (gun.Update(deltaTime, fireHeld, firePressed))
        {
            // The shot: a ray from your eye, straight through the crosshair
            RayHit hit = Raycast(player.camera.position, player.camera.Forward(), gun.range, colliders);
            if (hit.hit)
            {
                impacts.push_back({ hit.point, hit.normal, 0.0f });
                if (impacts.size() > 120)
                {
                    impacts.erase(impacts.begin());
                }
                if (hit.boxIndex >= 0)
                {
                    hitFlash = 0.15f;    // hit a solid object: flash the crosshair red
                }
            }

            // A small kick of the view
            player.camera.pitch = std::min(player.camera.pitch + 0.45f, 89.0f);
        }

        for (Impact& impact : impacts)
        {
            impact.age += deltaTime;
        }
        impacts.erase(std::remove_if(impacts.begin(), impacts.end(),
                          [](const Impact& impact) { return impact.age > 12.0f; }),
                      impacts.end());

        // The gun and hands sway while you walk, and breathe gently when you stand still
        glm::vec2 horizontalVelocity(player.velocity.x, player.velocity.z);
        float walkSpeed = glm::length(horizontalVelocity);
        bobPhase += deltaTime * walkSpeed * 1.4f;
        float bobAmount = player.onGround ? std::min(walkSpeed / 6.0f, 1.0f) : 0.0f;
        glm::vec3 bob(std::cos(bobPhase) * 0.006f * bobAmount,
                      std::sin(bobPhase * 2.0f) * 0.006f * bobAmount + std::sin(static_cast<float>(now) * 1.6f) * 0.0025f,
                      0.0f);

        if (authScreen && mousePressed)
        {
            const float panelWidth = std::min(460.0f, screenWidth * 0.75f);
            const float panelHeight = signupMode ? 430.0f : 390.0f;
            const float panelX = (screenWidth - panelWidth) * 0.5f;
            const float panelY = (screenHeight - panelHeight) * 0.5f;
            const float fieldX = panelX + 60.0f;
            const float fieldWidth = panelWidth - 120.0f;

            if (mousePosition.x >= fieldX && mousePosition.x <= fieldX + fieldWidth &&
                mousePosition.y >= panelY + 150.0f && mousePosition.y <= panelY + 190.0f)
                activeTextField = 0;
            if (mousePosition.x >= fieldX && mousePosition.x <= fieldX + fieldWidth &&
                mousePosition.y >= panelY + 210.0f && mousePosition.y <= panelY + 250.0f)
                activeTextField = 1;
            if (signupMode &&
                mousePosition.x >= fieldX && mousePosition.x <= fieldX + fieldWidth &&
                mousePosition.y >= panelY + 90.0f && mousePosition.y <= panelY + 130.0f)
                activeTextField = 2;

            if (mousePosition.x >= fieldX && mousePosition.x <= fieldX + fieldWidth &&
                mousePosition.y >= panelY + panelHeight - 92.0f &&
                mousePosition.y <= panelY + panelHeight - 52.0f)
            {
                ApiResult result;
                if (signupMode)
                {
                    result = api.Signup(loginUsername,
                                        loginPassword,
                                        signupDisplayName.empty() ? loginUsername : signupDisplayName);
                    if (result.ok)
                    {
                        result = api.Login(loginUsername, loginPassword);
                        if (result.ok)
                        {
                            authScreen = false;
                            homeScreen = true;
                            authStatus = "Signed in";
                            authStatusIsError = false;
                            api.FetchGames();
                        }
                    }
                }
                else
                {
                    result = api.Login(loginUsername, loginPassword);
                    if (result.ok)
                    {
                        authScreen = false;
                        homeScreen = true;
                        authStatus = "Signed in";
                        authStatusIsError = false;
                        api.FetchGames();
                    }
                }
                if (!result.ok)
                {
                    authStatus = result.message;
                    authStatusIsError = true;
                }
            }

            if (mousePosition.x >= panelX + 20.0f && mousePosition.x <= panelX + panelWidth - 20.0f &&
                mousePosition.y >= panelY + panelHeight - 42.0f &&
                mousePosition.y <= panelY + panelHeight - 18.0f)
                signupMode = !signupMode;
        }

        const float topbarHeight = 64.0f;
        const float sidebarWidth = 190.0f;
        const float contentMargin = 28.0f;
        const float cardGap = 18.0f;
        const float cardHeight = 170.0f;
        const float contentWidth = std::max(300.0f,
                                            static_cast<float>(screenWidth) - sidebarWidth - contentMargin * 2.0f);
        int cardColumns = std::clamp(static_cast<int>((contentWidth + cardGap) / (220.0f + cardGap)),
                                     1, 4);
        const float cardWidth = (contentWidth - cardGap * (cardColumns - 1)) / cardColumns;
        const float cardStartX = sidebarWidth + contentMargin;
        const float cardStartY = 180.0f;

        const char* gameNames[] = {
            "KLYRO PLAZA",
            "BLOCK WORLD",
            "TEST ARENA",
            "NIGHT CITY",
            "THE LAB",
            "SKY RUN",
            "CITY RP",
            "OBBY RUN",
        };
        const glm::vec3 gameColors[] = {
            glm::vec3(0.32f, 0.48f, 0.95f),
            glm::vec3(0.28f, 0.65f, 0.44f),
            glm::vec3(0.90f, 0.34f, 0.34f),
            glm::vec3(0.45f, 0.36f, 0.82f),
            glm::vec3(0.92f, 0.68f, 0.24f),
            glm::vec3(0.28f, 0.72f, 0.80f),
            glm::vec3(0.62f, 0.42f, 0.78f),
            glm::vec3(0.36f, 0.78f, 0.58f),
        };

        if (!authScreen && homeScreen && mousePressed)
        {
            if (mousePosition.y >= 16.0f && mousePosition.y <= 48.0f)
            {
                if (mousePosition.x >= 220.0f && mousePosition.x <= 300.0f)
                    activePage = 0;
                else if (mousePosition.x >= 340.0f && mousePosition.x <= 470.0f)
                {
                    activePage = 8;
                    api.FetchEconomy();
                }
                else if (mousePosition.x >= 500.0f && mousePosition.x <= 575.0f)
                    activePage = 9;
            }

            const char* sidebarLabels[] = {
                "HOME", "PROFILE", "MESSAGES", "FRIENDS", "AVATAR", "INVENTORY", "GROUPS"
            };
            for (int i = 0; i < 7; ++i)
            {
                float rowY = topbarHeight + 26.0f + i * 54.0f;
                if (mousePosition.x >= 12.0f && mousePosition.x <= sidebarWidth - 12.0f &&
                    mousePosition.y >= rowY - 8.0f &&
                    mousePosition.y <= rowY + 30.0f)
                {
                    activePage = i == 0 ? 0 : i;
                    if (i == 1) api.FetchMe();
                    else if (i == 2) api.FetchMessages();
                    else if (i == 3) api.FetchFriends();
                    else if (i == 5) api.FetchInventory();
                    else if (i == 6) api.FetchGroups();
                }
            }

            if (activePage == 1)
            {
                float logoutY = screenHeight - 92.0f;
                if (mousePosition.x >= cardStartX &&
                    mousePosition.x <= cardStartX + 180.0f &&
                    mousePosition.y >= logoutY &&
                    mousePosition.y <= logoutY + 40.0f)
                {
                    api.Logout();
                    authScreen = true;
                    homeScreen = true;
                    loginPassword.clear();
                    authStatus = "Signed out";
                    authStatusIsError = false;
                }
            }

            if (mousePosition.x >= 12.0f && mousePosition.x <= 78.0f &&
                mousePosition.y >= screenHeight - 58.0f &&
                mousePosition.y <= screenHeight - 20.0f)
            {
                window.Close();
            }

            if (activePage == 0)
            {
            for (int i = 0; i < 8; ++i)
            {
                int column = i % cardColumns;
                int row = i / cardColumns;
                float cardX = cardStartX + column * (cardWidth + cardGap);
                float cardY = cardStartY + row * (cardHeight + cardGap);
                if (mousePosition.x >= cardX && mousePosition.x <= cardX + cardWidth &&
                    mousePosition.y >= cardY && mousePosition.y <= cardY + cardHeight)
                {
                    player.position = glm::vec3(0.0f, 0.0f, 9.0f);
                    player.velocity = glm::vec3(0.0f);
                    player.camera.pitch = 0.0f;
                    impacts.clear();
                    homeScreen = false;
                    menuOpen = false;
                    chatOpen = false;
                    fireSuppress = true;   // the click that launched the game must not fire a shot
                    break;                 // (the mouse is captured at the top of the next frame)
                }
            }
            }
        }

        // --- Pass 1: draw the world from the sun's point of view (depth only) ---
        glm::mat4 lightSpace = sunShadow.Update(player.position, sunDirection);

        shadowShader.Bind();
        shadowShader.SetMat4("lightSpaceMatrix", lightSpace);
        sunShadow.BeginPass();
        for (const CubeDef& c : cubes)
        {
            shadowShader.SetMat4("model", CubeMatrix(c));
            cube->Draw();
        }
        if (model)
        {
            model->DrawDepth(shadowShader, modelTransform);
        }
        sunShadow.EndPass(screenWidth, screenHeight);

        // --- Pass 2: the sky first, then the world on top ---
        glm::mat4 view = player.camera.GetView();
        glm::mat4 projection = player.camera.GetProjection(window.GetAspect());

        glClearColor(sky.horizonColor.r, sky.horizonColor.g, sky.horizonColor.b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        sky.Draw(view, projection, sunDirection, static_cast<float>(now));

        shader.Bind();
        shader.SetMat4("view", view);
        shader.SetMat4("projection", projection);
        shader.SetVec3("viewPos", player.camera.position);
        shader.SetVec3("lightDir", sunDirection);
        shader.SetVec3("sunColor", sky.sunColor);
        shader.SetVec3("skyColor", ambientSky);
        shader.SetVec3("groundColor", groundBounce);
        shader.SetVec3("fogColor", sky.horizonColor);
        shader.SetFloat("fogDensity", fogDensity);
        shader.SetFloat("fill", 0.0f);               // no extra self-lighting for the world

        shader.SetMat4("lightSpaceMatrix", lightSpace);
        shader.SetInt("shadowMap", 3);
        sunShadow.BindTexture(3);

        // Ground
        groundMaterial.Apply(shader);
        shader.SetMat4("model", glm::mat4(1.0f));
        ground->Draw();

        // Cubes
        for (const CubeDef& c : cubes)
        {
            Material material;
            material.color = c.color;
            material.specStrength = c.specStrength;
            material.shininess = c.shininess;
            material.Apply(shader);

            shader.SetMat4("model", CubeMatrix(c));
            cube->Draw();
        }

        // Model
        if (model)
        {
            model->Draw(shader, modelTransform);
        }

        // Bullet marks: small flat squares on the surface that was hit.
        // They glow orange for a moment, then fade to dark scorch marks.
        for (const Impact& impact : impacts)
        {
            float fresh = glm::clamp(1.0f - impact.age / 0.25f, 0.0f, 1.0f);

            Material material;
            material.color = glm::mix(glm::vec3(0.05f, 0.05f, 0.06f), glm::vec3(1.0f, 0.55f, 0.15f), fresh);
            material.specStrength = 0.0f;
            material.Apply(shader);

            // Thin along the surface's direction, wider across it
            glm::vec3 markSize(std::abs(impact.normal.x) > 0.5f ? 0.02f : 0.14f,
                               std::abs(impact.normal.y) > 0.5f ? 0.02f : 0.14f,
                               std::abs(impact.normal.z) > 0.5f ? 0.02f : 0.14f);

            glm::mat4 markMatrix = glm::translate(glm::mat4(1.0f), impact.position + impact.normal * 0.012f);
            markMatrix = glm::scale(markMatrix, markSize);
            shader.SetMat4("model", markMatrix);
            cube->Draw();
        }

        // The gun and the hands holding it, drawn last and on top
        if (gun.Raised() > 0.01f)
        {
            viewModel.Draw(shader, view, gun, bob, *cube);
        }

        // --- The crosshair, on top of everything ---
        hud.Begin(screenWidth, screenHeight);
        if (!homeScreen)
        {
            if (cursorCaptured)
            {
                hud.DrawCrosshair(gun.Recoil() * 8.0f, hitFlash > 0.0f);
            }

            // Ammo counter, bottom right: rounds in the gun (big) and spare rounds (small)
            if (gun.Raised() > 0.5f)
            {
                const float uiScale = static_cast<float>(screenHeight) / 720.0f;
                const float margin = 36.0f * uiScale;
                const float bigH = 46.0f * uiScale;
                const float smallH = 24.0f * uiScale;
                const float top = screenHeight - margin - bigH;

                float reserveLeft = hud.DrawNumber(gun.Reserve(), screenWidth - margin, top + bigH - smallH,
                                                   smallH, glm::vec3(0.80f), 0.85f);
                hud.Rect(reserveLeft - 16.0f * uiScale, top + 4.0f * uiScale, 3.0f * uiScale, bigH - 8.0f * uiScale,
                         glm::vec3(1.0f), 0.55f);

                glm::vec3 ammoColor = gun.Ammo() <= 3 ? glm::vec3(1.0f, 0.30f, 0.25f) : glm::vec3(1.0f, 0.90f, 0.50f);
                hud.DrawNumber(gun.Ammo(), reserveLeft - 30.0f * uiScale, top, bigH, ammoColor,
                               gun.IsReloading() ? 0.35f : 1.0f);

                if (gun.IsReloading())
                {
                    const float barW = 150.0f * uiScale;
                    const float barH = 5.0f * uiScale;
                    const float barX = screenWidth - margin - barW;
                    const float barY = top - 14.0f * uiScale;
                    hud.Rect(barX, barY, barW, barH, glm::vec3(0.0f), 0.55f);
                    hud.Rect(barX, barY, barW * gun.ReloadProgress(), barH, glm::vec3(1.0f, 0.90f, 0.50f));
                }
            }

            // ---- Menu panel (Resume / Leave Game), drawn under the buttons ----
            if (menuOpen)
            {
                hud.Rect(0.0f, 0.0f, static_cast<float>(screenWidth),
                         static_cast<float>(screenHeight), glm::vec3(0.0f), 0.55f);
                hud.Rect(pausePanelX, pausePanelY, pausePanelW, pausePanelH,
                         glm::vec3(0.075f, 0.085f, 0.105f), 1.0f);
                hud.DrawTextCentered("MENU", screenWidth * 0.5f, pausePanelY + 26.0f * ui, 24.0f * ui,
                                     glm::vec3(0.55f, 0.70f, 1.0f));

                bool resumeHover = inside(pauseBtnX, resumeBtnY, pauseBtnW, pauseBtnH);
                hud.Rect(pauseBtnX, resumeBtnY, pauseBtnW, pauseBtnH,
                         resumeHover ? glm::vec3(0.30f, 0.50f, 0.95f) : glm::vec3(0.24f, 0.42f, 0.82f), 1.0f);
                hud.DrawTextCentered("RESUME", screenWidth * 0.5f, resumeBtnY + (pauseBtnH - 16.0f * ui) * 0.5f,
                                     16.0f * ui, glm::vec3(1.0f));

                bool leaveHover = inside(pauseBtnX, leaveBtnY, pauseBtnW, pauseBtnH);
                hud.Rect(pauseBtnX, leaveBtnY, pauseBtnW, pauseBtnH,
                         leaveHover ? glm::vec3(0.70f, 0.26f, 0.26f) : glm::vec3(0.55f, 0.20f, 0.20f), 1.0f);
                hud.DrawTextCentered("LEAVE GAME", screenWidth * 0.5f, leaveBtnY + (pauseBtnH - 16.0f * ui) * 0.5f,
                                     16.0f * ui, glm::vec3(1.0f));
            }

            // ---- The two buttons, top left ----
            const bool menuHover = !cursorCaptured && inside(menuBtnX, btnY, btnSize, btnSize);
            const bool chatHover = !cursorCaptured && inside(chatBtnX, btnY, btnSize, btnSize);
            const glm::vec3 btnIdle(0.07f, 0.08f, 0.10f);
            const glm::vec3 btnHot(0.30f, 0.32f, 0.38f);
            const glm::vec3 btnOn(0.24f, 0.42f, 0.82f);

            // Menu button: a white tile with a hole in the middle
            hud.Rect(menuBtnX, btnY, btnSize, btnSize,
                     menuOpen ? btnOn : (menuHover ? btnHot : btnIdle), 0.85f);
            {
                const float tile = 20.0f * ui;
                const float hole = 7.0f * ui;
                const float tx = menuBtnX + (btnSize - tile) * 0.5f;
                const float ty = btnY + (btnSize - tile) * 0.5f;
                hud.Rect(tx, ty, tile, tile, glm::vec3(1.0f), 1.0f);
                hud.Rect(tx + (tile - hole) * 0.5f, ty + (tile - hole) * 0.5f, hole, hole,
                         menuOpen ? btnOn : (menuHover ? btnHot : btnIdle), 1.0f);
            }

            // Chat button: a speech bubble with three text lines
            hud.Rect(chatBtnX, btnY, btnSize, btnSize,
                     chatOpen ? btnOn : (chatHover ? btnHot : btnIdle), 0.85f);
            {
                const float bw = 24.0f * ui;
                const float bh = 17.0f * ui;
                const float bx = chatBtnX + (btnSize - bw) * 0.5f;
                const float by = btnY + (btnSize - bh) * 0.5f - 2.0f * ui;
                const glm::vec3 inner = chatOpen ? btnOn : (chatHover ? btnHot : btnIdle);
                hud.Rect(bx, by, bw, bh, glm::vec3(1.0f), 1.0f);
                hud.Rect(bx + 4.0f * ui, by + bh, 5.0f * ui, 5.0f * ui, glm::vec3(1.0f), 1.0f);   // bubble tail
                hud.Rect(bx + 4.0f * ui, by + 3.5f * ui, bw - 8.0f * ui, 2.0f * ui, inner, 1.0f);
                hud.Rect(bx + 4.0f * ui, by + 7.5f * ui, bw - 8.0f * ui, 2.0f * ui, inner, 1.0f);
                hud.Rect(bx + 4.0f * ui, by + 11.5f * ui, (bw - 8.0f * ui) * 0.6f, 2.0f * ui, inner, 1.0f);
            }

            // ---- Chat window: full while typing, or briefly after a message arrives ----
            if (chatOpen || chatShowTimer > 0.0f)
            {
                const float fade = chatOpen ? 1.0f : std::min(1.0f, chatShowTimer);
                hud.Rect(chatX, chatY, chatW, chatBoxH, glm::vec3(0.0f), 0.45f * fade);

                int total = static_cast<int>(chatLog.size());
                int shown = std::min(total, chatVisibleLines);
                // Newest message sits at the bottom of the box
                float lineY = chatY + chatBoxH - 6.0f * ui - chatLineH * shown;
                for (int i = total - shown; i < total; ++i)
                {
                    hud.DrawText(chatLog[i], chatX + 10.0f * ui, lineY, 13.0f * ui, glm::vec3(0.95f * fade));
                    lineY += chatLineH;
                }

                if (chatOpen)
                {
                    const float inputY = chatY + chatBoxH + 4.0f * ui;
                    hud.Rect(chatX, inputY, chatW, chatInputH, glm::vec3(0.12f, 0.14f, 0.18f), 0.9f);
                    if (chatInput.empty())
                    {
                        hud.DrawText("TYPE A MESSAGE AND PRESS ENTER", chatX + 10.0f * ui,
                                     inputY + (chatInputH - 13.0f * ui) * 0.5f, 13.0f * ui, glm::vec3(0.55f));
                    }
                    else
                    {
                        std::string shownText = chatInput.size() > chatLineChars
                                                    ? chatInput.substr(chatInput.size() - chatLineChars)
                                                    : chatInput;
                        if (std::fmod(static_cast<float>(now), 1.0f) < 0.5f)
                            shownText += "_";
                        hud.DrawText(shownText, chatX + 10.0f * ui,
                                     inputY + (chatInputH - 13.0f * ui) * 0.5f, 13.0f * ui, glm::vec3(1.0f));
                    }
                }
            }

            // Small hint at the bottom left
            if (cursorCaptured)
            {
                hud.DrawText("ESC MENU   / CHAT   HOLD ALT FOR CURSOR", 12.0f * ui,
                             screenHeight - 24.0f * ui, 11.0f * ui, glm::vec3(0.75f));
            }
        }
        else if (authScreen)
        {
            const float panelWidth = std::min(460.0f, static_cast<float>(screenWidth) * 0.75f);
            const float panelHeight = signupMode ? 430.0f : 390.0f;
            const float panelX = (screenWidth - panelWidth) * 0.5f;
            const float panelY = (screenHeight - panelHeight) * 0.5f;
            const float fieldX = panelX + 60.0f;
            const float fieldWidth = panelWidth - 120.0f;

            hud.Rect(0.0f, 0.0f, static_cast<float>(screenWidth),
                     static_cast<float>(screenHeight), glm::vec3(0.035f, 0.055f, 0.09f), 1.0f);
            hud.Rect(panelX, panelY, panelWidth, panelHeight,
                     glm::vec3(0.075f, 0.085f, 0.105f), 1.0f);
            hud.DrawTextCentered("KLYRO", screenWidth * 0.5f, panelY + 28.0f, 34.0f,
                                 glm::vec3(0.55f, 0.70f, 1.0f));
            hud.DrawTextCentered(signupMode ? "CREATE ACCOUNT" : "SIGN IN",
                                 screenWidth * 0.5f, panelY + 74.0f, 18.0f,
                                 glm::vec3(0.90f));

            if (signupMode)
            {
                hud.Rect(fieldX, panelY + 90.0f, fieldWidth, 40.0f,
                         activeTextField == 2 ? glm::vec3(0.18f, 0.22f, 0.31f) :
                                                glm::vec3(0.12f, 0.14f, 0.18f), 1.0f);
                hud.DrawText(signupDisplayName.empty() ? "DISPLAY NAME" : signupDisplayName,
                             fieldX + 14.0f, panelY + 101.0f, 16.0f,
                             signupDisplayName.empty() ? glm::vec3(0.55f) : glm::vec3(1.0f));
            }

            hud.Rect(fieldX, panelY + 150.0f, fieldWidth, 40.0f,
                     activeTextField == 0 ? glm::vec3(0.18f, 0.22f, 0.31f) :
                                            glm::vec3(0.12f, 0.14f, 0.18f), 1.0f);
            hud.DrawText(loginUsername.empty() ? "USERNAME" : loginUsername,
                         fieldX + 14.0f, panelY + 161.0f, 16.0f,
                         loginUsername.empty() ? glm::vec3(0.55f) : glm::vec3(1.0f));

            hud.Rect(fieldX, panelY + 210.0f, fieldWidth, 40.0f,
                     activeTextField == 1 ? glm::vec3(0.18f, 0.22f, 0.31f) :
                                            glm::vec3(0.12f, 0.14f, 0.18f), 1.0f);
            std::string passwordText(loginPassword.size(), '*');
            hud.DrawText(loginPassword.empty() ? "PASSWORD" : passwordText,
                         fieldX + 14.0f, panelY + 221.0f, 16.0f,
                         loginPassword.empty() ? glm::vec3(0.55f) : glm::vec3(1.0f));

            hud.Rect(fieldX, panelY + panelHeight - 92.0f, fieldWidth, 40.0f,
                     glm::vec3(0.24f, 0.42f, 0.82f), 1.0f);
            hud.DrawTextCentered(signupMode ? "CREATE ACCOUNT" : "SIGN IN",
                                 panelX + panelWidth * 0.5f,
                                 panelY + panelHeight - 81.0f, 16.0f,
                                 glm::vec3(1.0f));
            if (!authStatus.empty())
            {
                const float statusY = panelY + 264.0f;
                hud.Rect(fieldX, statusY, fieldWidth, 24.0f,
                         authStatusIsError ? glm::vec3(0.28f, 0.09f, 0.09f) :
                                             glm::vec3(0.12f, 0.14f, 0.18f), 1.0f);
                hud.DrawTextCentered(authStatus, panelX + panelWidth * 0.5f,
                                     statusY + 5.0f, 12.0f,
                                     authStatusIsError ? glm::vec3(1.0f, 0.55f, 0.50f) :
                                                         glm::vec3(0.78f));
            }
            hud.DrawTextCentered(signupMode ? "Already have an account? SIGN IN" :
                                              "New to Klyro? CREATE ACCOUNT",
                                 panelX + panelWidth * 0.5f,
                                 panelY + panelHeight - 31.0f, 12.0f,
                                 glm::vec3(0.68f));
        }
        else
        {
            hud.Rect(0.0f, 0.0f, static_cast<float>(screenWidth),
                     static_cast<float>(screenHeight), glm::vec3(0.035f, 0.055f, 0.09f), 1.0f);

            hud.Rect(0.0f, 0.0f, static_cast<float>(screenWidth), topbarHeight,
                     glm::vec3(0.075f, 0.085f, 0.105f), 1.0f);
            hud.Rect(0.0f, 0.0f, sidebarWidth, topbarHeight,
                     glm::vec3(0.055f, 0.065f, 0.085f), 1.0f);

            hud.DrawText("KLYRO", 28.0f, 18.0f, 28.0f,
                         glm::vec3(0.55f, 0.70f, 1.0f));

            hud.DrawText("DISCOVER", 220.0f, 24.0f, 16.0f,
                         glm::vec3(0.95f));
            hud.DrawText("MARKETPLACE", 340.0f, 24.0f, 16.0f,
                         glm::vec3(0.72f));
            hud.DrawText("CREATE", 500.0f, 24.0f, 16.0f,
                         glm::vec3(0.72f));
            hud.DrawText("GUEST", screenWidth - 150.0f, 24.0f, 16.0f,
                         glm::vec3(0.95f));
            if (activePage == 0)
                hud.Rect(220.0f, 54.0f, 80.0f, 3.0f, glm::vec3(0.35f, 0.55f, 1.0f));
            else if (activePage == 8)
                hud.Rect(340.0f, 54.0f, 130.0f, 3.0f, glm::vec3(0.35f, 0.55f, 1.0f));
            else if (activePage == 9)
                hud.Rect(500.0f, 54.0f, 70.0f, 3.0f, glm::vec3(0.35f, 0.55f, 1.0f));

            hud.Rect(0.0f, topbarHeight, sidebarWidth,
                     static_cast<float>(screenHeight) - topbarHeight,
                     glm::vec3(0.055f, 0.065f, 0.085f), 1.0f);

            const char* sidebarLabels[] = {
                "HOME", "PROFILE", "MESSAGES", "FRIENDS", "AVATAR", "INVENTORY", "GROUPS"
            };
            for (int i = 0; i < 7; ++i)
            {
                float rowY = topbarHeight + 26.0f + i * 54.0f;
                bool selected = (i == 0 && activePage == 0) ||
                                (i > 0 && activePage == i);
                if (selected)
                    hud.Rect(12.0f, rowY - 8.0f, sidebarWidth - 24.0f, 38.0f,
                             glm::vec3(0.12f, 0.18f, 0.31f), 1.0f);
                hud.DrawText(sidebarLabels[i], 28.0f, rowY, 16.0f,
                             selected ? glm::vec3(0.82f, 0.90f, 1.0f) : glm::vec3(0.78f));
            }

            hud.Rect(12.0f, screenHeight - 58.0f, 66.0f, 38.0f,
                     glm::vec3(0.18f, 0.09f, 0.11f), 1.0f);
            hud.DrawText("QUIT", 25.0f, screenHeight - 48.0f, 16.0f,
                         glm::vec3(1.0f, 0.55f, 0.55f));

            if (activePage == 0)
            {
                hud.DrawText("HOME", cardStartX, 92.0f, 18.0f,
                             glm::vec3(0.90f));
                hud.DrawText("RECOMMENDED FOR YOU", cardStartX, 132.0f, 26.0f,
                             glm::vec3(1.0f));

                for (int i = 0; i < 8; ++i)
                {
                    int column = i % cardColumns;
                    int row = i / cardColumns;
                    float cardX = cardStartX + column * (cardWidth + cardGap);
                    float cardY = cardStartY + row * (cardHeight + cardGap);
                    bool hovered = mousePosition.x >= cardX &&
                                   mousePosition.x <= cardX + cardWidth &&
                                   mousePosition.y >= cardY &&
                                   mousePosition.y <= cardY + cardHeight;

                    hud.Rect(cardX, cardY, cardWidth, cardHeight,
                             glm::vec3(0.13f, 0.15f, 0.19f), 1.0f);
                    hud.Rect(cardX, cardY, cardWidth, cardHeight * 0.58f,
                             hovered ? gameColors[i] * 1.12f : gameColors[i], 1.0f);
                    hud.Rect(cardX + 12.0f, cardY + cardHeight - 62.0f, cardWidth - 24.0f, 50.0f,
                             glm::vec3(0.13f, 0.15f, 0.19f), 1.0f);
                    const char* gameName = gameNames[i];
                    if (i < static_cast<int>(api.Games().size()))
                        gameName = api.Games()[i].name.c_str();
                    hud.DrawText(gameName, cardX + 20.0f, cardY + cardHeight - 48.0f,
                                 16.0f, glm::vec3(0.95f));
                    hud.DrawText("PLAY", cardX + 20.0f, cardY + cardHeight - 25.0f,
                                 12.0f, hovered ? glm::vec3(0.55f, 0.75f, 1.0f) :
                                                  glm::vec3(0.65f));
                }
            }
            else
            {
                const char* pageTitle = "PAGE";
                if (activePage == 1) pageTitle = "PROFILE";
                else if (activePage == 2) pageTitle = "MESSAGES";
                else if (activePage == 3) pageTitle = "FRIENDS";
                else if (activePage == 4) pageTitle = "AVATAR";
                else if (activePage == 5) pageTitle = "INVENTORY";
                else if (activePage == 6) pageTitle = "GROUPS";
                else if (activePage == 8) pageTitle = "MARKETPLACE";
                else if (activePage == 9) pageTitle = "CREATE";

                hud.DrawText(pageTitle, cardStartX, 92.0f, 18.0f, glm::vec3(0.90f));
                hud.Rect(cardStartX, 132.0f, contentWidth, 230.0f,
                         glm::vec3(0.13f, 0.15f, 0.19f), 1.0f);
                if (activePage == 1)
                {
                    const KlyroUser& user = api.CurrentUser();
                    hud.DrawText("USERNAME", cardStartX + 30.0f, 170.0f, 14.0f,
                                 glm::vec3(0.55f, 0.70f, 1.0f));
                    hud.DrawText(user.username.empty() ? "GUEST" : user.username,
                                 cardStartX + 30.0f, 195.0f, 22.0f, glm::vec3(1.0f));
                    hud.DrawText("DISPLAY NAME", cardStartX + 30.0f, 235.0f, 14.0f,
                                 glm::vec3(0.55f, 0.70f, 1.0f));
                    hud.DrawText(user.displayName.empty() ? "GUEST" : user.displayName,
                                 cardStartX + 30.0f, 260.0f, 22.0f, glm::vec3(1.0f));
                    hud.Rect(cardStartX + 30.0f, screenHeight - 92.0f, 180.0f, 40.0f,
                             glm::vec3(0.55f, 0.20f, 0.20f), 1.0f);
                    hud.DrawTextCentered("LOG OUT", cardStartX + 120.0f,
                                         screenHeight - 79.0f, 16.0f, glm::vec3(1.0f));
                }
                else
                {
                    hud.DrawTextCentered("COMING SOON", cardStartX + contentWidth * 0.5f,
                                         220.0f, 32.0f, glm::vec3(0.72f));
                }
            }
        }

        hud.End();

        window.SwapBuffers();
    }

    return 0;
}

#ifdef _WIN32
int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int)
{
    return RunApp();
}
#else
int main()
{
    return RunApp();
}
#endif
