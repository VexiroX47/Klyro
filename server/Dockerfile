FROM debian:bookworm-slim AS build

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        cmake \
        g++ \
        make \
        libcpp-httplib-dev \
        libsqlite3-dev \
        libssl-dev \
        nlohmann-json3-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY CMakeLists.txt ./
COPY src ./src

RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build -j"$(nproc)" \
    && test -x build/klyro-backend

FROM debian:bookworm-slim AS runtime

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        ca-certificates \
        curl \
        libcpp-httplib0.11 \
        libsqlite3-0 \
        libssl3 \
    && rm -rf /var/lib/apt/lists/* \
    && groupadd --system klyro \
    && useradd --system --gid klyro --create-home klyro

WORKDIR /app

COPY --from=build --chown=klyro:klyro /src/build/klyro-backend /app/klyro-backend
RUN mkdir -p /app/data && chown klyro:klyro /app/data && chmod 700 /app/data

USER klyro

EXPOSE 8080

HEALTHCHECK --interval=30s --timeout=3s --start-period=5s --retries=3 \
    CMD curl --fail --silent http://127.0.0.1:8080/health >/dev/null || exit 1

CMD ["./klyro-backend", "--host", "0.0.0.0", "--port", "8080", "--database", "/app/data/klyro.sqlite"]
