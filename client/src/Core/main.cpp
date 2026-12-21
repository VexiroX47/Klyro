#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <exception>
#include <map>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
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
#include "Scene/Character.h"
#include "Scene/Gun.h"
#include "Scene/Raycast.h"
#include "Scene/ViewModel.h"
#include "Net/ApiClient.h"
#include "Core/AuthSessionStore.h"
#include "Core/UltimateAntiCheatRuntime.h"

// A mark left on a surface where a bullet hit
struct Impact
{
    glm::vec3 position;
    glm::vec3 normal;
    float age = 0.0f;
};

struct RemoteAvatar
{
    Character character;
    glm::vec3 position{0.0f};
    glm::vec3 targetPosition{0.0f};
    glm::vec3 velocity{0.0f};
    float yaw = 0.0f;
    std::chrono::steady_clock::time_point lastUpdate{};
};

static glm::vec3 AvatarColor(const std::string& color)
{
    if (color == "purple")
        return {0.58f, 0.30f, 0.82f};
    if (color == "green")
        return {0.24f, 0.68f, 0.36f};
    if (color == "red")
        return {0.82f, 0.25f, 0.24f};
    return {0.12f, 0.38f, 0.88f};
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

    std::vector<Box> colliders;

    // The gun and the hands holding it (Assets\Models\gun.glb)
    ViewModel viewModel(assetDir, "gun.glb");

    Player player;
    Character character;
    player.position = glm::vec3(0.0f, 0.0f, 9.0f);
    player.camera.pitch = 0.0f;   // start looking straight ahead so the sun is in view
    window.SetCursorCaptured(false);
    glEnable(GL_DEPTH_TEST);

    Gun gun;
    std::vector<Impact> impacts;
    const char* configuredApiUrl = std::getenv("KLYRO_API_URL");
    const std::string apiUrl = configuredApiUrl
        ? configuredApiUrl
        : "https://klyro.lineddots.workers.dev";
    ApiClient api(apiUrl, apiUrl.rfind("https://", 0) == 0 ? 443 : 8080);
    klyro::UltimateAntiCheatRuntime antiCheat(api);
    ApiResult startupResult = api.FetchGames();
    std::string gameCatalogError = startupResult.ok ? "" : startupResult.message;
    std::string loginUsername;
    std::string loginPassword;
    std::string signupDisplayName;
    bool authScreen = true;
    bool signupMode = false;
    int activeTextField = 0;
    bool backspaceWasDown = false;
    std::string authStatus = startupResult.ok ? "" : startupResult.message;
    bool authStatusIsError = !startupResult.ok;
#ifdef _WIN32
    std::string savedToken;
    std::string sessionStoreError;
    const AuthSessionLoadStatus sessionLoad =
        LoadAuthSessionToken(apiUrl, savedToken, sessionStoreError);
    if (sessionLoad == AuthSessionLoadStatus::Loaded)
    {
        api.SetSessionToken(std::move(savedToken));
        const ApiResult sessionResult = api.FetchMe();
        if (sessionResult.ok)
        {
            authScreen = false;
            authStatus.clear();
            authStatusIsError = false;
        }
        else if (sessionResult.status == 401)
        {
            api.ClearSession();
            std::string deleteError;
            if (!DeleteAuthSessionToken(deleteError))
                std::cerr << deleteError << "\n";
            authStatus = "Your saved sign-in expired; please sign in again";
            authStatusIsError = false;
        }
        else
        {
            authStatus = sessionResult.message;
            authStatusIsError = true;
        }
    }
    else if (sessionLoad == AuthSessionLoadStatus::EndpointMismatch)
    {
        authStatus = "Your saved sign-in belongs to a different API";
        authStatusIsError = false;
    }
    else if (sessionLoad == AuthSessionLoadStatus::Error)
    {
        authStatus = "Could not load your saved sign-in";
        authStatusIsError = true;
        std::cerr << sessionStoreError << "\n";
    }
#endif
    auto saveAuthSession = [&]()
    {
        std::string error;
        if (SaveAuthSessionToken(apiUrl, api.Token(), error))
            return true;

        authStatus = "Sign-in will not be remembered on this device";
        authStatusIsError = true;
        std::cerr << error << "\n";
#ifdef _WIN32
        const std::string notice =
            "Sign-in succeeded, but Klyro could not remember it.\n" + error;
        MessageBoxA(nullptr, notice.c_str(), "Klyro", MB_OK | MB_ICONWARNING);
#endif
        return false;
    };
    bool key1WasDown = false;
    bool fireWasDown = false;
    bool keyRWasDown = false;
    bool homeScreen = true;
    bool escapeWasDown = false;
    bool mouseWasDown = false;
    int activePage = 0;
    nlohmann::json pageMessages = nlohmann::json::array();
    nlohmann::json pageFriends = nlohmann::json::array();
    nlohmann::json pageFriendRequests = nlohmann::json::array();
    nlohmann::json pageUsers = nlohmann::json::array();
    nlohmann::json pageInventory = nlohmann::json::array();
    nlohmann::json pageAssets = nlohmann::json::array();
    nlohmann::json pageGroups = nlohmann::json::array();
    nlohmann::json pageModerationActions = nlohmann::json::array();
    std::string messageInput;
    std::string friendSearch;
    std::string groupNameInput;
    std::string groupDescriptionInput;
    std::string gameNameInput;
    std::string gameDescriptionInput;
    int pageTextField = -1;
    long long selectedMessageFriend = 0;
    bool marketplaceSelected = false;
    std::string pageStatus;
    bool pageStatusIsError = false;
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
#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
    bool showDeviceConsent = false;
    bool deviceConsentDecided = false;
    bool reportDeviceIdentifier = false;
    long long pendingGameId = 0;
#endif
    std::thread gameLaunchThread;
    std::mutex gameLaunchMutex;
    bool gameLaunchPending = false;
    bool gameLaunchComplete = false;
    bool gameLaunchSucceeded = false;
    std::string gameLaunchError;
    nlohmann::json gameLaunchResponse = nlohmann::json::object();
    long long gameLaunchGameId = 0;
    std::thread multiplayerThread;
    std::atomic<bool> multiplayerStop{true};
    std::mutex multiplayerMutex;
    glm::vec3 multiplayerPosition{0.0f};
    float multiplayerYaw = 0.0f;
    nlohmann::json multiplayerSnapshot = nlohmann::json::array();
    std::string multiplayerError;
    long long activeGameId = 0;
    std::map<long long, RemoteAvatar> remoteAvatars;

    auto stopMultiplayer = [&]()
    {
        const long long gameId = activeGameId;
        if (multiplayerThread.joinable())
        {
            multiplayerStop.store(true);
            multiplayerThread.join();
        }
        else if (gameId > 0)
        {
            const ApiResult leaveResult = api.LeaveGame(gameId);
            if (!leaveResult.ok)
            {
                std::lock_guard<std::mutex> lock(multiplayerMutex);
                if (multiplayerError.empty())
                    multiplayerError = leaveResult.message;
            }
        }
        activeGameId = 0;
        remoteAvatars.clear();
        std::string error;
        {
            std::lock_guard<std::mutex> lock(multiplayerMutex);
            multiplayerSnapshot = nlohmann::json::array();
            error = std::move(multiplayerError);
            multiplayerError.clear();
        }
        if (!error.empty())
        {
            pageStatus = "Multiplayer: " + error;
            pageStatusIsError = true;
        }
    };

    auto startMultiplayer = [&](long long gameId)
    {
        multiplayerStop.store(false);
        try
        {
            multiplayerThread = std::thread([&, gameId]()
            {
                bool connectionErrorReported = false;
                while (!multiplayerStop.load())
                {
                    glm::vec3 position;
                    float yaw = 0.0f;
                    {
                        std::lock_guard<std::mutex> lock(multiplayerMutex);
                        position = multiplayerPosition;
                        yaw = multiplayerYaw;
                    }
                    const ApiResult result = api.SyncGame(
                        gameId, position.x, position.y, position.z, yaw);
                    if (!result.ok || !result.data.is_object() ||
                        !result.data.contains("players") ||
                        !result.data["players"].is_array())
                    {
                        {
                            std::lock_guard<std::mutex> lock(multiplayerMutex);
                            if (!connectionErrorReported)
                                multiplayerError = result.ok
                                    ? "The server returned invalid player data"
                                    : result.message;
                            multiplayerSnapshot = nlohmann::json::array();
                        }
                        connectionErrorReported = true;
                        for (int i = 0; i < 10 && !multiplayerStop.load(); ++i)
                            std::this_thread::sleep_for(std::chrono::milliseconds(100));
                        continue;
                    }
                    connectionErrorReported = false;
                    {
                        std::lock_guard<std::mutex> lock(multiplayerMutex);
                        multiplayerSnapshot = result.data["players"];
                    }
                    for (int i = 0; i < 5 && !multiplayerStop.load(); ++i)
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }

                const ApiResult leaveResult = api.LeaveGame(gameId);
                if (!leaveResult.ok)
                {
                    std::lock_guard<std::mutex> lock(multiplayerMutex);
                    if (multiplayerError.empty())
                        multiplayerError = leaveResult.message;
                }
            });
        }
        catch (const std::system_error& failure)
        {
            multiplayerStop.store(true);
            const ApiResult leaveResult = api.LeaveGame(gameId);
            pageStatus = std::string("Could not start multiplayer sync: ") + failure.what();
            if (!leaveResult.ok)
                pageStatus += "; could not leave game server: " + leaveResult.message;
            pageStatusIsError = true;
            activeGameId = 0;
            return false;
        }
        return true;
    };

    auto enterGame = [&]()
    {
        player.position = glm::vec3(0.0f, 0.0f, 9.0f);
        player.velocity = glm::vec3(0.0f);
        player.camera.pitch = 0.0f;
        impacts.clear();
        pageStatus.clear();
        homeScreen = false;
        menuOpen = false;
        chatOpen = false;
        fireSuppress = true;
    };

    auto launchGame = [&](long long gameId, bool includeDeviceIdentifier)
    {
        if (gameLaunchPending)
            return false;
        if (gameId <= 0)
        {
            pageStatus = "Select a game hosted on the server";
            pageStatusIsError = true;
            return false;
        }

        gameLaunchPending = true;
        pageStatus = "Starting game...";
        pageStatusIsError = false;
        try
        {
            gameLaunchThread = std::thread([&, gameId, includeDeviceIdentifier]()
            {
                bool succeeded = false;
                std::string error;
                nlohmann::json joinResponse = nlohmann::json::object();
                bool joined = false;
                try
                {
                    const ApiResult joinResult = api.JoinGame(gameId);
                    joined = joinResult.ok;
                    if (!joinResult.ok)
                    {
                        error = joinResult.message;
                    }
                    else if (!joinResult.data.is_object() ||
                             !joinResult.data.contains("players") ||
                             !joinResult.data["players"].is_array())
                    {
                        error = "The server returned invalid game room data";
                    }
                    else
                        joinResponse = joinResult.data;
                    if (error.empty() &&
                        !antiCheat.Start(gameId, includeDeviceIdentifier, error))
                        error = "Anti-cheat could not start: " + error;
                    succeeded = error.empty();
                }
                catch (const std::exception& failure)
                {
                    error = std::string("Could not start the game: ") + failure.what();
                }
                if (!error.empty() && joined)
                {
                    const ApiResult leaveResult = api.LeaveGame(gameId);
                    if (!leaveResult.ok)
                        error += "; could not leave game server: " + leaveResult.message;
                }

                std::lock_guard<std::mutex> lock(gameLaunchMutex);
                gameLaunchSucceeded = succeeded;
                gameLaunchError = std::move(error);
                gameLaunchResponse = std::move(joinResponse);
                gameLaunchGameId = gameId;
                gameLaunchComplete = true;
            });
        }
        catch (const std::system_error& failure)
        {
            gameLaunchPending = false;
            pageStatus = std::string("Could not start the game: ") + failure.what();
            pageStatusIsError = true;
            return false;
        }
        return true;
    };

    auto readPageList = [&](const ApiResult& result, nlohmann::json& target,
                            const char* key)
    {
        if (!result.ok)
        {
            pageStatus = result.message;
            pageStatusIsError = true;
            return false;
        }
        if (!result.data.is_object() || !result.data.contains(key) ||
            !result.data[key].is_array())
        {
            pageStatus = "The server returned an invalid response";
            pageStatusIsError = true;
            return false;
        }
        target = result.data[key];
        return true;
    };

    auto refreshPage = [&]()
    {
        pageStatus.clear();
        pageStatusIsError = false;
        if (activePage == 1)
        {
            ApiResult userResult = api.FetchMe();
            if (!userResult.ok)
            {
                pageStatus = userResult.message;
                pageStatusIsError = true;
                return;
            }
            readPageList(api.FetchModerationActions(), pageModerationActions, "actions");
        }
        else if (activePage == 2)
        {
            readPageList(api.FetchFriends(), pageFriends, "friends");
            readPageList(api.FetchMessages(selectedMessageFriend == 0 ? "global" : "direct"),
                         pageMessages, "messages");
        }
        else if (activePage == 3)
        {
            readPageList(api.FetchFriends(), pageFriends, "friends");
            readPageList(api.FetchFriendRequests(), pageFriendRequests, "requests");
        }
        else if (activePage == 4)
        {
            ApiResult result = api.FetchMe();
            pageStatus = result.ok ? "" : result.message;
            pageStatusIsError = !result.ok;
        }
        else if (activePage == 5)
        {
            readPageList(api.FetchInventory(), pageInventory, "assets");
            if (marketplaceSelected)
                readPageList(api.FetchAssets(), pageAssets, "assets");
        }
        else if (activePage == 6)
        {
            readPageList(api.FetchGroups(), pageGroups, "groups");
        }
    };

    // Sky / lighting settings
    const glm::vec3 ambientSky(0.45f, 0.45f, 0.70f);     // colour of the light coming from above
    const glm::vec3 groundBounce(0.25f, 0.30f, 0.22f);   // colour of light bounced up from the ground
    const float fogDensity = 0.009f;

    // Direction TOWARDS the sun: in front of you and to the left, fairly low.
    const glm::vec3 sunDirection = glm::normalize(glm::vec3(-0.45f, 0.36f, -0.82f));

    double lastTime = glfwGetTime();

    while (!window.ShouldClose())
    {
        bool launchComplete = false;
        bool launchSucceeded = false;
        std::string launchError;
        nlohmann::json launchResponse = nlohmann::json::object();
        long long launchGameId = 0;
        {
            std::lock_guard<std::mutex> lock(gameLaunchMutex);
            if (gameLaunchComplete)
            {
                launchComplete = true;
                launchSucceeded = gameLaunchSucceeded;
                launchError = std::move(gameLaunchError);
                launchResponse = std::move(gameLaunchResponse);
                launchGameId = gameLaunchGameId;
                gameLaunchComplete = false;
            }
        }
        if (launchComplete)
        {
            if (gameLaunchThread.joinable())
                gameLaunchThread.join();
            gameLaunchPending = false;
            if (launchSucceeded)
            {
                activeGameId = launchGameId;
                enterGame();
                character.SetShirtColor(AvatarColor(api.CurrentUser().avatarColor));
                {
                    std::lock_guard<std::mutex> lock(multiplayerMutex);
                    multiplayerPosition = player.position;
                    multiplayerYaw = 0.0f;
                    multiplayerSnapshot = launchResponse["players"];
                    multiplayerError.clear();
                }
                if (!startMultiplayer(activeGameId))
                    homeScreen = true;
            }
            else
            {
                pageStatus = launchError;
                pageStatusIsError = true;
            }
        }

#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
        if (homeScreen && !gameLaunchPending && antiCheat.IsRunning())
            antiCheat.SetGameId(0);

        const std::string antiCheatError = antiCheat.TakeError();
        if (!antiCheatError.empty())
        {
            const std::string message = "Anti-cheat report failed: " + antiCheatError;
            if (homeScreen)
            {
                pageStatus = message;
                pageStatusIsError = true;
            }
            else
            {
                chatLog.push_back(message);
                if (chatLog.size() > 100)
                    chatLog.erase(chatLog.begin());
                chatShowTimer = 8.0f;
            }
        }
#endif
        double now = glfwGetTime();
        float deltaTime = static_cast<float>(now - lastTime);
        lastTime = now;

        window.PollEvents();
        const float scrollDelta = window.ConsumeScrollDelta();

        const int screenWidth = window.GetWidth();
        const int screenHeight = window.GetHeight();

        glm::vec2 mousePosition = window.GetMousePosition();
        glm::vec2 mouseDelta = window.GetMouseDelta();
        bool mouseDown = window.IsMouseButtonDown(GLFW_MOUSE_BUTTON_LEFT);
        bool mousePressed = mouseDown && !mouseWasDown;
        mouseWasDown = mouseDown;
        if (gameLaunchPending)
            mousePressed = false;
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
                    stopMultiplayer();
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
            else if (homeScreen && pageTextField >= 0)
            {
                std::string* field = nullptr;
                switch (pageTextField)
                {
                case 0: field = &messageInput; break;
                case 1: field = &friendSearch; break;
                case 2: field = &groupNameInput; break;
                case 3: field = &groupDescriptionInput; break;
                case 4: field = &gameNameInput; break;
                case 5: field = &gameDescriptionInput; break;
                default: break;
                }
                if (field)
                {
                    for (char ch : typedText)
                    {
                        if (ch != '\n' && ch != '\r')
                            field->push_back(ch);
                    }
                    const size_t maxLength = pageTextField == 0 ? 4000 :
                                             pageTextField == 1 ? 32 :
                                             pageTextField == 2 || pageTextField == 4 ? 100 :
                                             pageTextField == 3 || pageTextField == 5 ? 2000 : 0;
                    if (field->size() > maxLength)
                        field->resize(maxLength);
                }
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
            else if (homeScreen && pageTextField >= 0)
            {
                std::string* field = nullptr;
                switch (pageTextField)
                {
                case 0: field = &messageInput; break;
                case 1: field = &friendSearch; break;
                case 2: field = &groupNameInput; break;
                case 3: field = &groupDescriptionInput; break;
                case 4: field = &gameNameInput; break;
                case 5: field = &gameDescriptionInput; break;
                default: break;
                }
                if (field && !field->empty())
                    field->pop_back();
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
            if (!chatOpen)
            {
                player.camera.AddZoom(scrollDelta);
            }

            player.Update(input, deltaTime, colliders);
            character.Update(player.velocity, deltaTime, player.onGround);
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

        if (!homeScreen && activeGameId > 0)
        {
            const glm::vec3 forward = player.camera.Forward();
            {
                std::lock_guard<std::mutex> lock(multiplayerMutex);
                multiplayerPosition = player.position;
                multiplayerYaw = std::atan2(-forward.x, -forward.z);
            }

            nlohmann::json snapshot;
            {
                std::lock_guard<std::mutex> lock(multiplayerMutex);
                snapshot = multiplayerSnapshot;
            }
            const auto updateTime = std::chrono::steady_clock::now();
            std::vector<long long> activeRemoteIds;
            for (const nlohmann::json& entry : snapshot)
            {
                if (!entry.is_object() || !entry.contains("userId") ||
                    !entry["userId"].is_number_integer() ||
                    !entry.contains("x") || !entry["x"].is_number() ||
                    !entry.contains("y") || !entry["y"].is_number() ||
                    !entry.contains("z") || !entry["z"].is_number() ||
                    !entry.contains("yaw") || !entry["yaw"].is_number())
                    continue;

                const long long userId = entry["userId"].get<long long>();
                if (userId == api.CurrentUser().id)
                    continue;
                const glm::vec3 nextPosition(
                    entry["x"].get<float>(), entry["y"].get<float>(),
                    entry["z"].get<float>());
                auto [avatarIt, inserted] = remoteAvatars.try_emplace(userId);
                RemoteAvatar& avatar = avatarIt->second;
                if (inserted)
                {
                    avatar.position = nextPosition;
                    avatar.targetPosition = nextPosition;
                    avatar.lastUpdate = updateTime;
                    avatar.character.SetShirtColor(AvatarColor(
                        entry.value("avatarColor", std::string("blue"))));
                }
                else if (glm::length(nextPosition - avatar.targetPosition) > 0.01f)
                {
                    const float elapsed = std::max(
                        std::chrono::duration<float>(updateTime - avatar.lastUpdate).count(),
                        0.1f);
                    avatar.velocity = (nextPosition - avatar.targetPosition) / elapsed;
                    const float speed = glm::length(avatar.velocity);
                    if (speed > 20.0f)
                        avatar.velocity *= 20.0f / speed;
                    avatar.targetPosition = nextPosition;
                    avatar.lastUpdate = updateTime;
                }
                avatar.yaw = entry["yaw"].get<float>();
                avatar.position += (avatar.targetPosition - avatar.position) *
                    std::clamp(deltaTime * 12.0f, 0.0f, 1.0f);
                avatar.velocity *= std::exp(-4.0f * std::max(deltaTime, 0.0f));
                avatar.character.Update(avatar.velocity, deltaTime,
                                        avatar.position.y <= 0.01f);
                avatar.character.SetFacingYaw(avatar.yaw);
                activeRemoteIds.push_back(userId);
            }
            for (auto avatarIt = remoteAvatars.begin(); avatarIt != remoteAvatars.end();)
            {
                if (std::find(activeRemoteIds.begin(), activeRemoteIds.end(),
                              avatarIt->first) == activeRemoteIds.end())
                    avatarIt = remoteAvatars.erase(avatarIt);
                else
                    ++avatarIt;
            }
        }

        std::string multiplayerNotice;
        {
            std::lock_guard<std::mutex> lock(multiplayerMutex);
            multiplayerNotice = std::move(multiplayerError);
            multiplayerError.clear();
        }
        if (!multiplayerNotice.empty())
        {
            const std::string message = "Multiplayer: " + multiplayerNotice;
            if (homeScreen)
            {
                pageStatus = message;
                pageStatusIsError = true;
            }
            else
            {
                chatLog.push_back(message);
                if (chatLog.size() > 100)
                    chatLog.erase(chatLog.begin());
                chatShowTimer = 8.0f;
            }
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
                            const bool sessionSaved = saveAuthSession();
                            authStatus = sessionSaved ? "Signed in" :
                                "Sign-in will not be remembered on this device";
                            authStatusIsError = !sessionSaved;
                            const ApiResult gamesResult = api.FetchGames();
                            gameCatalogError = gamesResult.ok ? "" : gamesResult.message;
                            if (!gamesResult.ok)
                            {
                                pageStatus = "Could not load server games: " + gamesResult.message;
                                pageStatusIsError = true;
                            }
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
                        const bool sessionSaved = saveAuthSession();
                        authStatus = sessionSaved ? "Signed in" :
                            "Sign-in will not be remembered on this device";
                        authStatusIsError = !sessionSaved;
                        const ApiResult gamesResult = api.FetchGames();
                        gameCatalogError = gamesResult.ok ? "" : gamesResult.message;
                        if (!gamesResult.ok)
                        {
                            pageStatus = "Could not load server games: " + gamesResult.message;
                            pageStatusIsError = true;
                        }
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

            mousePressed = false;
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

#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
        if (showDeviceConsent && mousePressed)
        {
            const float panelWidth = std::min(660.0f, screenWidth * 0.88f);
            const float panelHeight = 252.0f;
            const float panelX = (screenWidth - panelWidth) * 0.5f;
            const float panelY = (screenHeight - panelHeight) * 0.5f;
            const float buttonY = panelY + 190.0f;
            const float buttonWidth = (panelWidth - 56.0f) * 0.5f;
            const float leftButtonX = panelX + 16.0f;
            const float rightButtonX = leftButtonX + buttonWidth + 24.0f;

            if (mousePosition.x >= leftButtonX &&
                mousePosition.x <= leftButtonX + buttonWidth &&
                mousePosition.y >= buttonY && mousePosition.y <= buttonY + 40.0f)
            {
                deviceConsentDecided = true;
                reportDeviceIdentifier = true;
                showDeviceConsent = false;
                launchGame(pendingGameId, reportDeviceIdentifier);
            }
            else if (mousePosition.x >= rightButtonX &&
                     mousePosition.x <= rightButtonX + buttonWidth &&
                     mousePosition.y >= buttonY && mousePosition.y <= buttonY + 40.0f)
            {
                deviceConsentDecided = true;
                reportDeviceIdentifier = false;
                showDeviceConsent = false;
                launchGame(pendingGameId, reportDeviceIdentifier);
            }
            mousePressed = false;
        }
#endif

        if (!authScreen && homeScreen && mousePressed)
        {
            if (mousePosition.y >= 16.0f && mousePosition.y <= 48.0f)
            {
                if (mousePosition.x >= 220.0f && mousePosition.x <= 300.0f)
                {
                    activePage = 0;
                    pageStatus.clear();
                    pageTextField = -1;
                }
                else if (mousePosition.x >= 340.0f && mousePosition.x <= 470.0f)
                {
                    activePage = 5;
                    marketplaceSelected = true;
                    pageTextField = -1;
                    refreshPage();
                }
                else if (mousePosition.x >= 500.0f && mousePosition.x <= 575.0f)
                {
                    activePage = 9;
                    pageTextField = -1;
                }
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
                    pageTextField = -1;
                    if (i == 5) marketplaceSelected = false;
                    refreshPage();
                }
            }

            const float refreshX = cardStartX + contentWidth - 112.0f;
            if (activePage >= 2 && activePage <= 6 &&
                mousePosition.x >= refreshX && mousePosition.x <= refreshX + 96.0f &&
                mousePosition.y >= 84.0f && mousePosition.y <= 118.0f)
            {
                refreshPage();
            }

            if (activePage == 2)
            {
                const float paneX = cardStartX + 16.0f;
                const float paneWidth = 210.0f;
                const float inputY = screenHeight - 128.0f;
                if (mousePosition.x >= paneX && mousePosition.x <= paneX + paneWidth &&
                    mousePosition.y >= 154.0f && mousePosition.y <= 188.0f)
                {
                    selectedMessageFriend = 0;
                    refreshPage();
                }
                for (size_t i = 0; i < pageFriends.size() && i < 8; ++i)
                {
                    const float rowY = 198.0f + static_cast<float>(i) * 38.0f;
                    if (mousePosition.x >= paneX && mousePosition.x <= paneX + paneWidth &&
                        mousePosition.y >= rowY && mousePosition.y <= rowY + 32.0f)
                    {
                        selectedMessageFriend = pageFriends[i].value("id", 0LL);
                        refreshPage();
                        break;
                    }
                }
                if (mousePosition.x >= cardStartX + 250.0f &&
                    mousePosition.x <= cardStartX + contentWidth - 112.0f &&
                    mousePosition.y >= inputY && mousePosition.y <= inputY + 42.0f)
                    pageTextField = 0;
                else if (mousePosition.x >= cardStartX + contentWidth - 100.0f &&
                         mousePosition.x <= cardStartX + contentWidth - 16.0f &&
                         mousePosition.y >= inputY && mousePosition.y <= inputY + 42.0f &&
                         !messageInput.empty())
                {
                    ApiResult result = api.SendChatMessage(
                        messageInput,
                        selectedMessageFriend == 0 ? "global" : "direct",
                        selectedMessageFriend);
                    if (result.ok)
                    {
                        messageInput.clear();
                        pageTextField = -1;
                        if (readPageList(api.FetchMessages(
                                             selectedMessageFriend == 0 ? "global" : "direct"),
                                         pageMessages, "messages"))
                        {
                            pageStatus = "Message sent";
                            pageStatusIsError = false;
                        }
                        else
                        {
                            pageStatus = "Message sent; " + pageStatus;
                        }
                    }
                    else
                    {
                        pageStatus = result.message;
                        pageStatusIsError = true;
                    }
                    pageTextField = -1;
                }
            }
            else if (activePage == 3)
            {
                const float searchX = cardStartX + 20.0f;
                const float searchY = 154.0f;
                if (mousePosition.x >= searchX && mousePosition.x <= searchX + 268.0f &&
                    mousePosition.y >= searchY && mousePosition.y <= searchY + 36.0f)
                    pageTextField = 1;
                else if (mousePosition.x >= searchX + 278.0f &&
                         mousePosition.x <= searchX + 374.0f &&
                         mousePosition.y >= searchY && mousePosition.y <= searchY + 36.0f)
                {
                    pageStatus.clear();
                    pageStatusIsError = false;
                    readPageList(api.SearchUsers(friendSearch), pageUsers, "users");
                    pageTextField = -1;
                }
                const float leftActionX = cardStartX + 320.0f;
                for (size_t i = 0; i < pageUsers.size() && i < 4; ++i)
                {
                    const float rowY = 226.0f + static_cast<float>(i) * 38.0f;
                    if (mousePosition.x >= leftActionX && mousePosition.x <= leftActionX + 78.0f &&
                        mousePosition.y >= rowY && mousePosition.y <= rowY + 30.0f)
                    {
                        if (pageUsers[i].value("id", 0LL) == api.CurrentUser().id)
                            continue;
                        ApiResult result = api.SendFriendRequest(pageUsers[i].value("id", 0LL));
                        if (result.ok)
                        {
                            refreshPage();
                            pageTextField = -1;
                            if (!pageStatusIsError)
                            {
                                pageStatus = result.data.value("status", "Friend request sent");
                                pageStatusIsError = false;
                            }
                        }
                        else
                        {
                            pageStatus = result.message;
                            pageStatusIsError = true;
                        }
                        break;
                    }
                }
                const float requestActionX = cardStartX + contentWidth * 0.91f - 76.0f;
                for (size_t i = 0; i < pageFriendRequests.size() && i < 4; ++i)
                {
                    const float rowY = 408.0f + static_cast<float>(i) * 38.0f;
                    if (mousePosition.x >= requestActionX && mousePosition.x <= requestActionX + 76.0f &&
                        mousePosition.y >= rowY && mousePosition.y <= rowY + 30.0f)
                    {
                        ApiResult result = api.AcceptFriendRequest(
                            pageFriendRequests[i].value("id", 0LL));
                        if (result.ok)
                        {
                            refreshPage();
                            pageTextField = -1;
                            if (!pageStatusIsError)
                            {
                                pageStatus = "Friend request accepted";
                                pageStatusIsError = false;
                            }
                        }
                        else
                        {
                            pageStatus = result.message;
                            pageStatusIsError = true;
                        }
                        break;
                    }
                }
            }
            else if (activePage == 4)
            {
                const glm::vec2 swatchOrigin(cardStartX + contentWidth * 0.56f, 238.0f);
                static const char* colors[] = {"blue", "purple", "green", "red"};
                for (int i = 0; i < 4; ++i)
                {
                    const float x = swatchOrigin.x + i * 58.0f;
                    if (mousePosition.x >= x && mousePosition.x <= x + 42.0f &&
                        mousePosition.y >= swatchOrigin.y && mousePosition.y <= swatchOrigin.y + 42.0f)
                    {
                        ApiResult result = api.UpdateAvatarColor(colors[i]);
                        pageStatus = result.ok ? "Avatar appearance saved" : result.message;
                        pageStatusIsError = !result.ok;
                        break;
                    }
                }
            }
            else if (activePage == 5)
            {
                if (mousePosition.x >= cardStartX + 20.0f &&
                    mousePosition.x <= cardStartX + 142.0f &&
                    mousePosition.y >= 150.0f && mousePosition.y <= 186.0f)
                {
                    marketplaceSelected = false;
                    pageTextField = -1;
                    refreshPage();
                }
                else if (mousePosition.x >= cardStartX + 154.0f &&
                         mousePosition.x <= cardStartX + 286.0f &&
                         mousePosition.y >= 150.0f && mousePosition.y <= 186.0f)
                {
                    marketplaceSelected = true;
                    pageTextField = -1;
                    refreshPage();
                }
                if (marketplaceSelected)
                {
                    const float buyX = cardStartX + contentWidth - 104.0f;
                    for (size_t i = 0; i < pageAssets.size() && i < 7; ++i)
                    {
                        const float rowY = 206.0f + static_cast<float>(i) * 52.0f;
                        if (mousePosition.x >= buyX && mousePosition.x <= buyX + 84.0f &&
                            mousePosition.y >= rowY && mousePosition.y <= rowY + 36.0f)
                        {
                            bool owned = false;
                            for (const auto& item : pageInventory)
                                owned = owned || item.value("id", 0LL) ==
                                                 pageAssets[i].value("id", 0LL);
                            if (owned)
                            {
                                pageStatus = "You already own this item";
                                pageStatusIsError = false;
                                break;
                            }
                            ApiResult result = api.PurchaseAsset(pageAssets[i].value("id", 0LL));
                            if (result.ok)
                            {
                                refreshPage();
                                if (!pageStatusIsError)
                                {
                                    pageStatus = "Item purchased";
                                    pageStatusIsError = false;
                                }
                            }
                            else
                            {
                                pageStatus = result.message;
                                pageStatusIsError = true;
                            }
                            break;
                        }
                    }
                }
            }
            else if (activePage == 6)
            {
                const float formX = cardStartX + contentWidth * 0.57f;
                if (mousePosition.x >= formX && mousePosition.x <= formX + contentWidth * 0.38f &&
                    mousePosition.y >= 178.0f && mousePosition.y <= 216.0f)
                    pageTextField = 2;
                else if (mousePosition.x >= formX && mousePosition.x <= formX + contentWidth * 0.38f &&
                         mousePosition.y >= 233.0f && mousePosition.y <= 271.0f)
                    pageTextField = 3;
                else if (mousePosition.x >= formX && mousePosition.x <= formX + 120.0f &&
                         mousePosition.y >= 290.0f && mousePosition.y <= 330.0f)
                {
                    ApiResult result = api.CreateGroup(groupNameInput, groupDescriptionInput);
                    if (result.ok)
                    {
                        groupNameInput.clear();
                        groupDescriptionInput.clear();
                        refreshPage();
                        if (!pageStatusIsError)
                        {
                            pageStatus = "Group created";
                            pageStatusIsError = false;
                        }
                    }
                    else
                    {
                        pageStatus = result.message;
                        pageStatusIsError = true;
                    }
                    pageTextField = -1;
                }
                const float joinX = cardStartX + contentWidth * 0.42f;
                for (size_t i = 0; i < pageGroups.size() && i < 7; ++i)
                {
                    const float rowY = 194.0f + static_cast<float>(i) * 52.0f;
                    if (mousePosition.x >= joinX && mousePosition.x <= joinX + 82.0f &&
                        mousePosition.y >= rowY && mousePosition.y <= rowY + 36.0f)
                    {
                        ApiResult result = api.JoinGroup(pageGroups[i].value("id", 0LL));
                        refreshPage();
                        pageTextField = -1;
                        if (result.ok && !pageStatusIsError)
                            pageStatus = result.message;
                        else if (!result.ok)
                        {
                            pageStatus = result.message;
                            pageStatusIsError = true;
                        }
                        break;
                    }
                }
            }
            else if (activePage == 9)
            {
                const float formX = cardStartX + 24.0f;
                const float formWidth = contentWidth - 48.0f;
                if (mousePosition.x >= formX && mousePosition.x <= formX + formWidth &&
                    mousePosition.y >= 184.0f && mousePosition.y <= 226.0f)
                    pageTextField = 4;
                else if (mousePosition.x >= formX && mousePosition.x <= formX + formWidth &&
                         mousePosition.y >= 250.0f && mousePosition.y <= 350.0f)
                    pageTextField = 5;
                else if (mousePosition.x >= formX && mousePosition.x <= formX + 150.0f &&
                         mousePosition.y >= 380.0f && mousePosition.y <= 422.0f)
                {
                    if (gameNameInput.empty())
                    {
                        pageStatus = "Enter a game name before publishing";
                        pageStatusIsError = true;
                    }
                    else
                    {
                        const ApiResult createResult =
                            api.CreateGame(gameNameInput, gameDescriptionInput);
                        if (!createResult.ok)
                        {
                            pageStatus = createResult.message;
                            pageStatusIsError = true;
                        }
                        else
                        {
                            gameNameInput.clear();
                            gameDescriptionInput.clear();
                            pageTextField = -1;
                            const ApiResult gamesResult = api.FetchGames();
                            gameCatalogError = gamesResult.ok ? "" : gamesResult.message;
                            if (!gamesResult.ok)
                            {
                                pageStatus = "Game published, but the catalog could not be refreshed: " +
                                    gamesResult.message;
                                pageStatusIsError = true;
                            }
                            else
                            {
                                activePage = 0;
                                pageStatus = "Game published to the server";
                                pageStatusIsError = false;
                            }
                        }
                    }
                    pageTextField = -1;
                }
                else
                    pageTextField = -1;
            }

            if (activePage == 1)
            {
                float logoutY = screenHeight - 92.0f;
                if (mousePosition.x >= cardStartX &&
                    mousePosition.x <= cardStartX + 180.0f &&
                    mousePosition.y >= logoutY &&
                    mousePosition.y <= logoutY + 40.0f)
                {
                    const ApiResult logoutResult = api.Logout();
                    api.ClearSession();
                    std::string deleteError;
                    const bool tokenRemoved = DeleteAuthSessionToken(deleteError);
                    if (!tokenRemoved)
                        std::cerr << deleteError << "\n";
                    authScreen = true;
                    homeScreen = true;
                    loginPassword.clear();
#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
                    showDeviceConsent = false;
                    deviceConsentDecided = false;
                    reportDeviceIdentifier = false;
                    pendingGameId = 0;
#endif
                    authStatus = !tokenRemoved ? "Could not remove saved sign-in" :
                        logoutResult.ok ? "Signed out" : "Signed out on this device";
                    authStatusIsError = !tokenRemoved || !logoutResult.ok;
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
            for (int i = 0; i < 8 && i < static_cast<int>(api.Games().size()); ++i)
            {
                int column = i % cardColumns;
                int row = i / cardColumns;
                float cardX = cardStartX + column * (cardWidth + cardGap);
                float cardY = cardStartY + row * (cardHeight + cardGap);
                if (mousePosition.x >= cardX && mousePosition.x <= cardX + cardWidth &&
                    mousePosition.y >= cardY && mousePosition.y <= cardY + cardHeight)
                {
                    const long long launchedGameId = api.Games()[i].id;
#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
                    if (!deviceConsentDecided)
                    {
                        pendingGameId = launchedGameId;
                        showDeviceConsent = true;
                        mousePressed = false;
                        break;
                    }
#endif
                    launchGame(launchedGameId,
#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
                               reportDeviceIdentifier
#else
                               false
#endif
                    );
                    mousePressed = false;
                    break;                 // (the mouse is captured at the top of the next frame)
                }
            }
            }
        }

        // --- Pass 1: draw the world from the sun's point of view (depth only) ---
        glm::mat4 lightSpace = sunShadow.Update(player.position, sunDirection);
        const float headAlpha = glm::smoothstep(
            0.2f, 1.25f, player.camera.CurrentZoomDistance());

        shadowShader.Bind();
        shadowShader.SetMat4("lightSpaceMatrix", lightSpace);
        sunShadow.BeginPass();
        for (const auto& entry : remoteAvatars)
            entry.second.character.DrawDepth(
                shadowShader, *cube, entry.second.position, headAlpha);
        if (!homeScreen)
        {
            character.DrawDepth(shadowShader, *cube, player.position, headAlpha);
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

        for (const auto& entry : remoteAvatars)
            entry.second.character.Draw(
                shader, *cube, entry.second.position, headAlpha);
        if (!homeScreen)
        {
            character.Draw(shader, *cube, player.position, headAlpha);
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
        if (gun.Raised() > 0.01f && player.camera.CurrentZoomDistance() <= 2.15f)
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
            else if ((activePage == 5 && marketplaceSelected) || activePage == 8)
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
                if (!pageStatus.empty())
                    hud.DrawText(pageStatus, cardStartX, 112.0f, 12.0f,
                                 pageStatusIsError ? glm::vec3(1.0f, 0.48f, 0.42f) :
                                                     glm::vec3(0.50f, 0.85f, 0.60f));
                hud.DrawText("RECOMMENDED FOR YOU", cardStartX, 132.0f, 26.0f,
                             glm::vec3(1.0f));

                if (api.Games().empty() && !gameCatalogError.empty())
                {
                    std::string message = "Could not load server games: " + gameCatalogError;
                    if (message.size() > 100)
                        message = message.substr(0, 97) + "...";
                    hud.DrawText(message, cardStartX, cardStartY, 16.0f,
                                 glm::vec3(1.0f, 0.48f, 0.42f));
                }
                else if (api.Games().empty())
                    hud.DrawText("No server-hosted games yet. Select CREATE to publish one.",
                                 cardStartX, cardStartY, 16.0f, glm::vec3(0.72f));

                for (int i = 0; i < 8 && i < static_cast<int>(api.Games().size()); ++i)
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
                    hud.DrawText(api.Games()[i].name.c_str(), cardX + 20.0f,
                                 cardY + cardHeight - 48.0f,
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
                if (activePage == 5 && marketplaceSelected)
                    pageTitle = "MARKETPLACE";

                hud.DrawText(pageTitle, cardStartX, 92.0f, 18.0f, glm::vec3(0.90f));
                const bool featurePage = activePage >= 2 && activePage <= 6;
                const float pageCardHeight = activePage == 1
                    ? 300.0f
                    : activePage == 9 ? 340.0f
                    : featurePage ? std::max(230.0f, static_cast<float>(screenHeight) - 206.0f)
                                  : 230.0f;
                hud.Rect(cardStartX, 132.0f, contentWidth, pageCardHeight,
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
                    hud.DrawText("ACTIVE ACCOUNT ACTIONS", cardStartX + 30.0f, 294.0f, 14.0f,
                                 glm::vec3(0.94f, 0.68f, 0.28f));
                    if (!pageStatus.empty())
                    {
                        hud.DrawText(pageStatus, cardStartX + 30.0f, 318.0f, 12.0f,
                                     pageStatusIsError ? glm::vec3(1.0f, 0.48f, 0.42f) :
                                                         glm::vec3(0.50f, 0.85f, 0.60f));
                    }
                    else if (pageModerationActions.empty())
                    {
                        hud.DrawText("No active warnings or restrictions",
                                     cardStartX + 30.0f, 318.0f, 13.0f, glm::vec3(0.72f));
                    }
                    else
                    {
                        float actionY = 318.0f;
                        size_t displayedActions = 0;
                        for (const auto& action : pageModerationActions)
                        {
                            if (!action.is_object())
                                continue;
                            if (displayedActions == 2)
                                break;
                            const std::string name = action.value("action", "moderation");
                            const std::string reason = action.value("reason", "");
                            const std::string summary = name + ": " +
                                (reason.size() > 60 ? reason.substr(0, 57) + "..." : reason);
                            hud.DrawText(summary, cardStartX + 30.0f, actionY, 12.0f,
                                         glm::vec3(1.0f, 0.72f, 0.52f));
                            actionY += 20.0f;
                            ++displayedActions;
                        }
                    }
#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
                    hud.DrawText("UltimateAntiCheat by AlSch092; AGPL-3.0; no warranty.",
                                 cardStartX + 30.0f, 374.0f, 12.0f, glm::vec3(0.70f));
                    hud.DrawText("License: assets/Legal/UltimateAntiCheat-LICENSE.txt",
                                 cardStartX + 30.0f, 392.0f, 12.0f, glm::vec3(0.70f));
                    hud.DrawText("Source: source/UltimateAntiCheat; Klyro source: github.com/klyrox101010/klyro",
                                 cardStartX + 30.0f, 410.0f, 12.0f, glm::vec3(0.70f));
#endif
                    hud.Rect(cardStartX + 30.0f, screenHeight - 92.0f, 180.0f, 40.0f,
                             glm::vec3(0.55f, 0.20f, 0.20f), 1.0f);
                    hud.DrawTextCentered("LOG OUT", cardStartX + 120.0f,
                                         screenHeight - 79.0f, 16.0f, glm::vec3(1.0f));
                }
                else if (featurePage)
                {
                    const glm::vec3 accent(0.42f, 0.61f, 1.0f);
                    const glm::vec3 buttonColor(0.20f, 0.28f, 0.42f);
                    auto drawButton = [&](const std::string& label, float x, float y,
                                          float width, float height, bool selected)
                    {
                        hud.Rect(x, y, width, height,
                                 selected ? accent * 0.55f : buttonColor, 1.0f);
                        hud.DrawTextCentered(label, x + width * 0.5f, y + height * 0.3f,
                                             13.0f, glm::vec3(1.0f));
                    };
                    auto drawInput = [&](const std::string& value, const std::string& hint,
                                         float x, float y, float width, float height,
                                         bool focused)
                    {
                        hud.Rect(x, y, width, height,
                                 focused ? glm::vec3(0.20f, 0.25f, 0.34f) :
                                           glm::vec3(0.09f, 0.11f, 0.15f), 1.0f);
                        hud.DrawText(value.empty() ? hint : value, x + 10.0f,
                                     y + (height - 14.0f) * 0.5f, 14.0f,
                                     value.empty() ? glm::vec3(0.48f) : glm::vec3(1.0f));
                    };
                    if (!pageStatus.empty())
                        hud.DrawText(pageStatus, cardStartX, 116.0f, 12.0f,
                                     pageStatusIsError ? glm::vec3(1.0f, 0.48f, 0.42f) :
                                                         glm::vec3(0.50f, 0.85f, 0.60f));
                    drawButton("REFRESH", cardStartX + contentWidth - 112.0f, 86.0f,
                               96.0f, 32.0f, false);

                    if (activePage == 2)
                    {
                        const float paneX = cardStartX + 16.0f;
                        const float paneWidth = 210.0f;
                        const float rightX = cardStartX + 250.0f;
                        const float inputY = screenHeight - 128.0f;
                        hud.DrawText("CONVERSATIONS", paneX, 138.0f, 13.0f, accent);
                        drawButton("GLOBAL CHAT", paneX, 154.0f, paneWidth, 34.0f,
                                   selectedMessageFriend == 0);
                        for (size_t i = 0; i < pageFriends.size() && i < 8; ++i)
                        {
                            const float rowY = 198.0f + static_cast<float>(i) * 38.0f;
                            std::string name = pageFriends[i].value("displayName", "");
                            if (name.empty())
                                name = pageFriends[i].value("username", "Friend");
                            if (name.size() > 19) name.resize(19);
                            drawButton(name, paneX, rowY, paneWidth, 32.0f,
                                       selectedMessageFriend == pageFriends[i].value("id", 0LL));
                        }
                        hud.Rect(cardStartX + 236.0f, 148.0f, 1.0f,
                                 pageCardHeight - 32.0f, glm::vec3(0.25f));

                        if (selectedMessageFriend == 0)
                            hud.DrawText("GLOBAL CHAT", rightX, 153.0f, 15.0f, glm::vec3(1.0f));
                        else
                        {
                            std::string friendName = "DIRECT MESSAGE";
                            for (const auto& friendInfo : pageFriends)
                            {
                                if (friendInfo.value("id", 0LL) == selectedMessageFriend)
                                {
                                    friendName = friendInfo.value("displayName",
                                        friendInfo.value("username", friendName));
                                    break;
                                }
                            }
                            if (friendName.size() > 40) friendName.resize(40);
                            hud.DrawText(friendName, rightX, 153.0f, 15.0f, glm::vec3(1.0f));
                        }

                        std::vector<size_t> visibleMessages;
                        for (size_t i = 0; i < pageMessages.size(); ++i)
                        {
                            const auto& item = pageMessages[i];
                            if (selectedMessageFriend == 0 ||
                                (item.value("channel", "") == "direct" &&
                                 ((item.value("senderId", 0LL) == api.CurrentUser().id &&
                                   item.value("recipientId", 0LL) == selectedMessageFriend) ||
                                  (item.value("senderId", 0LL) == selectedMessageFriend &&
                                   item.value("recipientId", 0LL) == api.CurrentUser().id))))
                                visibleMessages.push_back(i);
                        }
                        const size_t firstMessage = visibleMessages.size() > 6
                            ? visibleMessages.size() - 6 : 0;
                        if (visibleMessages.empty())
                            hud.DrawText(selectedMessageFriend == 0
                                             ? "No messages yet. Start the conversation."
                                             : "No messages with this friend yet.",
                                         rightX, 190.0f, 14.0f, glm::vec3(0.65f));
                        for (size_t i = firstMessage; i < visibleMessages.size(); ++i)
                        {
                            const auto& item = pageMessages[visibleMessages[i]];
                            const float rowY = 184.0f +
                                static_cast<float>(i - firstMessage) * 56.0f;
                            const bool ownMessage =
                                item.value("senderId", 0LL) == api.CurrentUser().id;
                            std::string sender = ownMessage ? "YOU" :
                                item.value("senderName", "USER");
                            if (sender.size() > 28) sender.resize(28);
                            hud.DrawText(sender, rightX, rowY, 12.0f,
                                         ownMessage ? accent : glm::vec3(0.68f));
                            std::string body = item.value("body", "");
                            if (body.size() > 70)
                                body = body.substr(0, 67) + "...";
                            hud.DrawText(body, rightX, rowY + 18.0f, 13.0f, glm::vec3(1.0f));
                        }
                        const float inputWidth = contentWidth - 364.0f;
                        drawInput(messageInput, "Write a message...", rightX, inputY,
                                  inputWidth, 42.0f, pageTextField == 0);
                        drawButton("SEND", cardStartX + contentWidth - 100.0f,
                                   inputY, 84.0f, 42.0f, false);
                    }
                    else if (activePage == 3)
                    {
                        const float leftX = cardStartX + 20.0f;
                        const float rightX = cardStartX + contentWidth * 0.52f;
                        drawInput(friendSearch, "Search usernames...", leftX, 154.0f,
                                  268.0f, 36.0f, pageTextField == 1);
                        drawButton("SEARCH", leftX + 278.0f, 154.0f, 96.0f, 36.0f, false);
                        hud.DrawText("SEARCH RESULTS", leftX, 202.0f, 13.0f, accent);
                        for (size_t i = 0; i < pageUsers.size() && i < 4; ++i)
                        {
                            const float rowY = 226.0f + static_cast<float>(i) * 38.0f;
                            std::string name = pageUsers[i].value("displayName",
                                pageUsers[i].value("username", "User"));
                            if (name.size() > 24) name.resize(24);
                            hud.DrawText(name, leftX, rowY + 7.0f, 14.0f, glm::vec3(1.0f));
                            const bool isSelf =
                                pageUsers[i].value("id", 0LL) == api.CurrentUser().id;
                            drawButton(isSelf ? "YOU" : "ADD", leftX + 300.0f, rowY,
                                       74.0f, 30.0f, isSelf);
                        }
                        hud.Rect(cardStartX + contentWidth * 0.49f, 150.0f, 1.0f,
                                 pageCardHeight - 36.0f, glm::vec3(0.25f));
                        hud.DrawText("YOUR FRIENDS", rightX, 158.0f, 13.0f, accent);
                        for (size_t i = 0; i < pageFriends.size() && i < 4; ++i)
                        {
                            const float rowY = 184.0f + static_cast<float>(i) * 36.0f;
                            std::string name = pageFriends[i].value("displayName",
                                pageFriends[i].value("username", "Friend"));
                            if (name.size() > 36) name.resize(36);
                            hud.DrawText(name, rightX, rowY, 14.0f, glm::vec3(1.0f));
                        }
                        if (pageFriends.empty())
                            hud.DrawText("Your friends will appear here.",
                                         rightX, 184.0f, 13.0f, glm::vec3(0.62f));
                        hud.DrawText("INCOMING REQUESTS", rightX, 350.0f, 13.0f, accent);
                        for (size_t i = 0; i < pageFriendRequests.size() && i < 4; ++i)
                        {
                            const float rowY = 378.0f + static_cast<float>(i) * 38.0f;
                            std::string name = pageFriendRequests[i].value("displayName",
                                pageFriendRequests[i].value("username", "User"));
                            if (name.size() > 23) name.resize(23);
                            hud.DrawText(name, rightX, rowY + 7.0f, 14.0f, glm::vec3(1.0f));
                            drawButton("ACCEPT",
                                       cardStartX + contentWidth * 0.91f - 76.0f,
                                       rowY, 76.0f, 30.0f, false);
                        }
                        if (pageFriendRequests.empty())
                            hud.DrawText("No incoming requests.",
                                         rightX, 378.0f, 13.0f, glm::vec3(0.62f));
                    }
                    else if (activePage == 4)
                    {
                        const float avatarX = cardStartX + 64.0f;
                        const float avatarY = 190.0f;
                        const std::string colorName = api.CurrentUser().avatarColor;
                        glm::vec3 shirtColor(0.28f, 0.48f, 0.90f);
                        if (colorName == "purple") shirtColor = glm::vec3(0.60f, 0.34f, 0.83f);
                        else if (colorName == "green") shirtColor = glm::vec3(0.26f, 0.68f, 0.42f);
                        else if (colorName == "red") shirtColor = glm::vec3(0.84f, 0.30f, 0.30f);
                        hud.DrawText("AVATAR PREVIEW", avatarX, 158.0f, 14.0f, accent);
                        hud.Rect(avatarX + 78.0f, avatarY, 58.0f, 58.0f,
                                 glm::vec3(0.88f, 0.70f, 0.55f));
                        hud.Rect(avatarX + 58.0f, avatarY + 62.0f, 98.0f, 102.0f,
                                 shirtColor);
                        hud.Rect(avatarX + 63.0f, avatarY + 164.0f, 38.0f, 66.0f,
                                 glm::vec3(0.20f, 0.25f, 0.36f));
                        hud.Rect(avatarX + 113.0f, avatarY + 164.0f, 38.0f, 66.0f,
                                 glm::vec3(0.20f, 0.25f, 0.36f));

                        const float paletteX = cardStartX + contentWidth * 0.56f;
                        hud.DrawText("CHOOSE YOUR COLOR", paletteX, 198.0f, 16.0f,
                                     glm::vec3(1.0f));
                        const char* colorLabels[] = {"BLUE", "PURPLE", "GREEN", "RED"};
                        const glm::vec3 colors[] = {
                            glm::vec3(0.28f, 0.48f, 0.90f),
                            glm::vec3(0.60f, 0.34f, 0.83f),
                            glm::vec3(0.26f, 0.68f, 0.42f),
                            glm::vec3(0.84f, 0.30f, 0.30f),
                        };
                        for (int i = 0; i < 4; ++i)
                        {
                            const float x = paletteX + i * 58.0f;
                            const bool selected = colorName == std::string(
                                i == 0 ? "blue" : i == 1 ? "purple" : i == 2 ? "green" : "red");
                            if (selected)
                                hud.Rect(x - 3.0f, 235.0f, 48.0f, 48.0f, glm::vec3(1.0f));
                            hud.Rect(x, 238.0f, 42.0f, 42.0f, colors[i]);
                            hud.DrawText(colorLabels[i], x - 2.0f, 292.0f, 11.0f,
                                         selected ? glm::vec3(1.0f) : glm::vec3(0.65f));
                        }
                        hud.DrawText("Your choice is saved to your account.",
                                     paletteX, 342.0f, 14.0f, glm::vec3(0.68f));
                    }
                    else if (activePage == 5)
                    {
                        drawButton("MY ITEMS", cardStartX + 20.0f, 150.0f, 122.0f, 36.0f,
                                   !marketplaceSelected);
                        drawButton("MARKETPLACE", cardStartX + 154.0f, 150.0f, 132.0f,
                                   36.0f, marketplaceSelected);
                        if (marketplaceSelected)
                        {
                            hud.DrawText("ITEM", cardStartX + 24.0f, 195.0f, 12.0f, accent);
                            hud.DrawText("PRICE", cardStartX + contentWidth - 220.0f,
                                         195.0f, 12.0f, accent);
                            for (size_t i = 0; i < pageAssets.size() && i < 7; ++i)
                            {
                                const auto& asset = pageAssets[i];
                                const float rowY = 206.0f + static_cast<float>(i) * 52.0f;
                                std::string name = asset.value("name", "Item");
                                if (name.size() > 38) name.resize(38);
                                hud.DrawText(name, cardStartX + 24.0f, rowY + 8.0f,
                                             14.0f, glm::vec3(1.0f));
                                hud.DrawText(std::to_string(asset.value("price", 0LL)),
                                             cardStartX + contentWidth - 220.0f, rowY + 8.0f,
                                             14.0f, glm::vec3(0.82f));
                                bool owned = false;
                                for (const auto& item : pageInventory)
                                    owned = owned || item.value("id", 0LL) == asset.value("id", 0LL);
                                drawButton(owned ? "OWNED" : "BUY",
                                           cardStartX + contentWidth - 104.0f,
                                           rowY, 84.0f, 36.0f, owned);
                            }
                            if (pageAssets.empty())
                                hud.DrawText("No items are available right now.",
                                             cardStartX + 24.0f, 220.0f, 14.0f,
                                             glm::vec3(0.65f));
                        }
                        else
                        {
                            for (size_t i = 0; i < pageInventory.size() && i < 8; ++i)
                            {
                                const auto& item = pageInventory[i];
                                const float rowY = 198.0f + static_cast<float>(i) * 48.0f;
                                std::string name = item.value("name", "Item");
                                if (name.size() > 56) name.resize(56);
                                hud.DrawText(name, cardStartX + 24.0f, rowY + 9.0f,
                                             15.0f, glm::vec3(1.0f));
                                hud.DrawText(item.value("assetType", "ITEM"),
                                             cardStartX + contentWidth - 180.0f,
                                             rowY + 10.0f, 12.0f, glm::vec3(0.65f));
                            }
                            if (pageInventory.empty())
                                hud.DrawText("Your inventory is empty. Visit the marketplace to find items.",
                                             cardStartX + 24.0f, 214.0f, 14.0f,
                                             glm::vec3(0.65f));
                        }
                    }
                    else if (activePage == 6)
                    {
                        const float formX = cardStartX + contentWidth * 0.57f;
                        hud.DrawText("DISCOVER GROUPS", cardStartX + 20.0f, 158.0f,
                                     14.0f, accent);
                        for (size_t i = 0; i < pageGroups.size() && i < 7; ++i)
                        {
                            const auto& group = pageGroups[i];
                            const float rowY = 194.0f + static_cast<float>(i) * 52.0f;
                            std::string name = group.value("name", "Group");
                            if (name.size() > 28) name.resize(28);
                            hud.DrawText(name, cardStartX + 20.0f, rowY + 3.0f,
                                         14.0f, glm::vec3(1.0f));
                            hud.DrawText(std::to_string(group.value("memberCount", 0LL)) +
                                         " MEMBERS",
                                         cardStartX + 20.0f, rowY + 22.0f,
                                         11.0f, glm::vec3(0.65f));
                            drawButton("JOIN",
                                       cardStartX + contentWidth * 0.42f,
                                       rowY, 82.0f, 36.0f, false);
                        }
                        if (pageGroups.empty())
                            hud.DrawText("No groups yet. Create one to get started.",
                                         cardStartX + 20.0f, 198.0f, 13.0f,
                                         glm::vec3(0.62f));
                        hud.Rect(cardStartX + contentWidth * 0.52f, 150.0f, 1.0f,
                                 pageCardHeight - 36.0f, glm::vec3(0.25f));
                        hud.DrawText("CREATE A GROUP", formX, 158.0f, 14.0f, accent);
                        drawInput(groupNameInput, "Group name", formX, 178.0f,
                                  contentWidth * 0.38f, 38.0f, pageTextField == 2);
                        drawInput(groupDescriptionInput, "Description", formX, 233.0f,
                                  contentWidth * 0.38f, 38.0f, pageTextField == 3);
                        drawButton("CREATE", formX, 290.0f, 120.0f, 40.0f, false);
                    }
                }
                else if (activePage == 9)
                {
                    const float formX = cardStartX + 24.0f;
                    const float formWidth = contentWidth - 48.0f;
                    const glm::vec3 accent(0.42f, 0.61f, 1.0f);
                    hud.DrawText("PUBLISH A GAME ROOM", formX, 154.0f, 15.0f, accent);
                    hud.DrawText("Your game will be listed on the server and open to other players.",
                                 formX, 170.0f, 13.0f, glm::vec3(0.72f));

                    auto drawGameInput = [&](const std::string& value,
                                             const std::string& hint,
                                             float y, float height, bool focused)
                    {
                        hud.Rect(formX, y, formWidth, height,
                                 focused ? glm::vec3(0.20f, 0.25f, 0.34f) :
                                           glm::vec3(0.09f, 0.11f, 0.15f), 1.0f);
                        std::string display = value.empty() ? hint : value;
                        if (display.size() > 84)
                            display = display.substr(0, 81) + "...";
                        hud.DrawText(display, formX + 10.0f, y + 13.0f, 14.0f,
                                     value.empty() ? glm::vec3(0.48f) : glm::vec3(1.0f));
                    };
                    drawGameInput(gameNameInput, "Game name (required)", 184.0f, 42.0f,
                                  pageTextField == 4);
                    drawGameInput(gameDescriptionInput, "Description (optional)", 250.0f,
                                  100.0f, pageTextField == 5);
                    hud.Rect(formX, 380.0f, 150.0f, 42.0f,
                             glm::vec3(0.24f, 0.42f, 0.82f), 1.0f);
                    hud.DrawTextCentered("PUBLISH", formX + 75.0f, 394.0f, 15.0f,
                                         glm::vec3(1.0f));
                }
                else
                {
                    hud.DrawTextCentered("COMING SOON", cardStartX + contentWidth * 0.5f,
                                         220.0f, 32.0f, glm::vec3(0.72f));
                }
            }
        }

#ifdef KLYRO_HAS_ULTIMATE_ANTICHEAT
        if (showDeviceConsent)
        {
            const float panelWidth = std::min(660.0f, screenWidth * 0.88f);
            const float panelHeight = 252.0f;
            const float panelX = (screenWidth - panelWidth) * 0.5f;
            const float panelY = (screenHeight - panelHeight) * 0.5f;
            const float buttonY = panelY + 190.0f;
            const float buttonWidth = (panelWidth - 56.0f) * 0.5f;
            const float leftButtonX = panelX + 16.0f;
            const float rightButtonX = leftButtonX + buttonWidth + 24.0f;

            hud.Rect(0.0f, 0.0f, static_cast<float>(screenWidth),
                     static_cast<float>(screenHeight), glm::vec3(0.0f), 0.72f);
            hud.Rect(panelX, panelY, panelWidth, panelHeight,
                     glm::vec3(0.10f, 0.13f, 0.19f), 1.0f);
            hud.DrawText("OPTIONAL DEVICE IDENTIFIER REPORTING",
                         panelX + 24.0f, panelY + 24.0f, 19.0f,
                         glm::vec3(0.78f, 0.86f, 1.0f));
            hud.DrawText("UAC's device ID includes your Windows account name and",
                         panelX + 24.0f, panelY + 68.0f, 13.0f, glm::vec3(0.88f));
            hud.DrawText("system volume serial. If allowed, it is sent to your configured API.",
                         panelX + 24.0f, panelY + 91.0f, 13.0f, glm::vec3(0.88f));
            hud.DrawText("The database stores only a keyed hash, not the raw identifier.",
                         panelX + 24.0f, panelY + 114.0f, 13.0f, glm::vec3(0.88f));
            hud.DrawText("Declining still allows generic anti-cheat event reports.",
                         panelX + 24.0f, panelY + 137.0f, 13.0f, glm::vec3(0.88f));
            hud.DrawText("Reporting requires HTTPS; declining does not block the game.",
                         panelX + 24.0f, panelY + 160.0f, 13.0f, glm::vec3(0.88f));

            hud.Rect(leftButtonX, buttonY, buttonWidth, 40.0f,
                     glm::vec3(0.22f, 0.40f, 0.72f), 1.0f);
            hud.DrawTextCentered("ALLOW THIS SESSION",
                                 leftButtonX + buttonWidth * 0.5f,
                                 buttonY + 12.0f, 13.0f, glm::vec3(1.0f));
            hud.Rect(rightButtonX, buttonY, buttonWidth, 40.0f,
                     glm::vec3(0.20f, 0.23f, 0.29f), 1.0f);
            hud.DrawTextCentered("CONTINUE WITHOUT IT",
                                 rightButtonX + buttonWidth * 0.5f,
                                 buttonY + 12.0f, 13.0f, glm::vec3(1.0f));
        }
#endif

        hud.End();

        window.SwapBuffers();
    }

    // ---- Clean shutdown: the X button, Alt+F4 and the menu's quit all end up here ----
    window.SetCursorCaptured(false);

    // 1. Let a game start that is still in flight finish.
    if (gameLaunchThread.joinable())
        gameLaunchThread.join();
    if (gameLaunchComplete && gameLaunchSucceeded && gameLaunchGameId > 0)
    {
        const ApiResult leaveResult = api.LeaveGame(gameLaunchGameId);
        if (!leaveResult.ok)
            std::cerr << "Could not leave game server: " << leaveResult.message << "\n";
    }
    stopMultiplayer();
    if (pageStatusIsError && !pageStatus.empty())
        std::cerr << pageStatus << "\n";

    // 2. Stop the anti-cheat while everything else is still alive.
    try
    {
        antiCheat.Stop();
    }
    catch (const std::exception& failure)
    {
        std::cerr << "Anti-cheat shutdown failed: " << failure.what() << "\n";
    }
    catch (...)
    {
        std::cerr << "Anti-cheat shutdown failed\n";
    }

    // 3. Make sure the GPU is done before the GL objects are destroyed.
    glFinish();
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
