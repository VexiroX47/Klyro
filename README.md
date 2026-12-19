# Klyro

A C++20 Roblox-style platform with a REST backend and an OpenGL desktop client.

## Features

- User registration and secure token-based login
- User profiles and admin roles
- Game creation, discovery, visits, and server assignment
- Asset moderation, inventory, purchasing, and balances
- Friend requests and friendships
- Groups and membership
- Direct/group chat messages
- Moderation reports and admin resolution
- SQLite persistence
- OpenGL 3D desktop client with first-person controls
- Roblox-style Klyro homepage with navigation, sidebar, recommended game cards, and click-to-launch games
- Localhost account system with login, signup, logout, profile, inventory, friends, groups, messages, economy, and game discovery API support
- Calibri-compatible Carlito UI font bundled with the desktop client
- Windows builds launch directly into the GUI without a command prompt window
- Windows artifacts include a portable folder and a `Klyro-Setup.exe` NSIS installer
- CMake builds for the backend and Windows client

## Build

### Backend

Requires CMake, a C++20 compiler, SQLite3, OpenSSL, cpp-httplib, and nlohmann-json.

```bash
cmake -S server -B build/server -DCMAKE_BUILD_TYPE=Release
cmake --build build/server -j
./build/server/klyro-backend --host 0.0.0.0 --port 8080 --database data/klyro.sqlite
```

### Windows client

The client uses the local account backend at `localhost:8080`; start the backend before signing in or creating an account. If using Docker Desktop, make sure the container publishes port `8080` to the host (for example, `127.0.0.1:8080->8080/tcp`). A running container without a port mapping is not reachable by the client.

Check backend connectivity with:

```powershell
Invoke-RestMethod http://127.0.0.1:8080/health
```

Install CMake, Visual C++, and vcpkg. With vcpkg as an environment-wide toolchain:

```powershell
vcpkg install glfw3:x64-windows-static glm:x64-windows-static cgltf:x64-windows-static stb:x64-windows-static cpp-httplib:x64-windows-static nlohmann-json:x64-windows-static openssl:x64-windows-static
cmake -S client -B build/client `
  -G "NMake Makefiles" `
  -DCMAKE_BUILD_TYPE=Release `
  -DVCPKG_TARGET_TRIPLET=x64-windows-static `
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded `
  -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build/client --config Release
.\build\client\klyro-client.exe
```

Create the branded Windows installer after the build:

```powershell
& "${env:ProgramFiles(x86)}\NSIS\makensis.exe" "/DOUTDIR=$((Resolve-Path build/client).Path)" "/DVERSION=1.0.0" installer/KlyroInstaller.nsi
```

The client loads assets from `client/assets`. Create that directory and add the expected `Shaders`, `Models`, and `Textures` folders when running custom assets.

## API

| Area | Methods |
|---|---|
| Health/docs | `GET /health`, `GET /api/v1` |
| Authentication | `POST /api/v1/auth/signup`, `POST /api/v1/auth/login`, `POST /api/v1/auth/logout` |
| Users | `GET/PATCH /api/v1/users/:id`, `GET /api/v1/users/me` |
| Games | `GET/POST /api/v1/games`, `GET/DELETE /api/v1/games/:id`, `POST /api/v1/games/:id/visit` |
| Assets | `GET/POST /api/v1/assets`, `POST /api/v1/assets/:id/purchase` |
| Friends | `GET /api/v1/friends`, `POST /api/v1/friends/:id`, `POST /api/v1/friends/:id/accept` |
| Groups | `GET/POST /api/v1/groups`, `POST /api/v1/groups/:id/join` |
| Messages | `GET/POST /api/v1/messages` |
| Economy | `GET /api/v1/economy` |
| Moderation | `POST /api/v1/reports`, `GET /api/v1/admin/reports`, `POST /api/v1/admin/reports/resolve` |

Authenticated endpoints require:

```text
Authorization: Bearer <token>
```

## Cloudflare Workers deployment

The primary deployment is now Cloudflare Workers with D1 SQLite and R2 object storage.

In Cloudflare, deploy this as a **Worker**, not as a Pages static-site project. For Workers Builds, set the build root directory to `server/worker`, leave the build command empty, and use `npm run deploy` as the deploy command. This ensures Wrangler discovers `wrangler.toml` and the Worker entry point.

If the build runs from the repository root instead, use this deploy command:

```bash
npx wrangler deploy --config server/worker/wrangler.toml
```

1. Install dependencies and authenticate (from `server/worker`):

```bash
cd server/worker
npm install
npx wrangler login
```

2. Create the Cloudflare resources:

```bash
npx wrangler d1 create klyro-db
npx wrangler r2 bucket create klyro-assets
```

Set the generated D1 `database_id` in `wrangler.toml` (replace `REPLACE_WITH_D1_DATABASE_ID`). Configure `ASSET_BASE_URL` to the public hostname used for the R2 bucket; `assets.example.com` is only a placeholder.

3. Apply the database migration and deploy:

```bash
npx wrangler d1 migrations apply klyro-db --remote
npm run deploy
```

The desktop client can use the deployed Worker by setting `KLYRO_API_URL` before launch:

```powershell
$env:KLYRO_API_URL="https://klyro-api.your-subdomain.workers.dev"
.\klyro-client.exe
```

## Contributing and Community

- [Contributing guide](CONTRIBUTING.md)
- [Code of Conduct](CODE_OF_CONDUCT.md)
- [Security policy](SECURITY.md)
- [Accessibility statement](ACCESSIBILITY.md)
- [License](LICENSE)

## Docker

Build and run the backend locally from the repository root:

```bash
docker build -t klyro-backend -f server/Dockerfile server
docker run --rm -p 127.0.0.1:8080:8080 -v klyro-data:/app/data klyro-backend
```

To use the published image:

```bash
docker run --rm -p 127.0.0.1:8080:8080 -v klyro-data:/app/data ghcr.io/klyrox101010/klyro:latest
```

Docker Desktop must show the `8080` port mapping for the container. If the container was created without one, stop it and create a new container with the mapping; Docker cannot add published ports to an existing container. The backend stores SQLite data at `/app/data/klyro.sqlite`.

Published images are available from GitHub Container Registry:

```bash
docker pull ghcr.io/klyrox101010/klyro:latest
```