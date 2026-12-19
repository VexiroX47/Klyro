# Klyro Backend

A standalone C++20 REST backend for a Roblox-style platform.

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

## Build

Requires CMake, a C++20 compiler, SQLite3, OpenSSL, cpp-httplib, and nlohmann-json.

```bash
cmake -S . -B build
cmake --build build -j
./build/klyro-backend --host 0.0.0.0 --port 8080 --database data/klyro.sqlite
```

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

## Contributing and Community

- [Contributing guide](CONTRIBUTING.md)
- [Code of Conduct](CODE_OF_CONDUCT.md)
- [Security policy](SECURITY.md)
- [Accessibility statement](ACCESSIBILITY.md)
- [License](LICENSE)

## Docker

Build the image locally:

```bash
docker build -t klyro-backend .
docker run --rm -p 8080:8080 -v klyro-data:/app/data klyro-backend
```

The image listens on port `8080` and stores SQLite data at `/app/data/klyro.sqlite`.

Published images are available from GitHub Container Registry:

```bash
docker pull ghcr.io/klyrox101010/klyro:latest
```