# Contributing to Klyro

Thank you for helping improve Klyro. Contributions of code, documentation, bug reports, and tests are welcome.

## Before You Start

- Search existing issues and pull requests before opening a new one.
- For substantial features or API changes, open an issue to discuss the design first.
- Keep changes focused. Separate unrelated fixes into separate pull requests.
- By contributing, you agree that your contribution may be distributed under the project's MIT license.

## Development Setup

Klyro requires:

- A C++20-compatible compiler
- CMake 3.16 or newer
- SQLite3
- OpenSSL
- cpp-httplib
- nlohmann-json
- GLFW (for the client)
- GLM (for the client)

```bash
cmake -S server -B build/server -DCMAKE_BUILD_TYPE=Release
cmake --build build/server -j
```

To build the Windows desktop client locally:

```powershell
vcpkg install glfw3:x64-windows-static glm:x64-windows-static cgltf:x64-windows-static stb:x64-windows-static
cmake -S client -B build/client `
  -G "NMake Makefiles" `
  -DCMAKE_BUILD_TYPE=Release `
  -DVCPKG_TARGET_TRIPLET=x64-windows-static `
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded `
  -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build/client --config Release
```

Run the backend locally:

```bash
./build/server/klyro-backend --host 0.0.0.0 --port 8080 --database data/klyro.sqlite
```

Create the `data/` directory if the database does not do so automatically.

## Making Changes

1. Create a branch from the default branch.
2. Make the smallest coherent change that solves the problem.
3. Add or update tests when testable behavior changes.
4. Run formatting or lint checks available for the project.
5. Rebuild the project and exercise the relevant API endpoints.
6. Update the README or API documentation for user-visible behavior.

Use clear commit messages that describe the change.

## Pull Requests

- Complete the pull request template.
- Link related issues with `Fixes #123` or `Closes #123` when appropriate.
- Include screenshots or command output for visible or difficult-to-reproduce changes.
- Keep database migrations backward-compatible whenever practical.
- Never include passwords, tokens, private keys, or real user data.

Maintainers may request changes or additional tests before merging.

## Dependency Updates

Dependabot checks Docker base images and GitHub Actions weekly. Dependency pull requests should be tested with the normal build and container startup checks before merging.

## Reporting Bugs

Use the bug report template and include:

- A concise description of the problem
- Reproduction steps
- Expected and actual behavior
- Environment details
- Relevant logs without secrets or personal data

## Security

Do not report vulnerabilities in public issues. Follow [SECURITY.md](SECURITY.md).
