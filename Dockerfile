# Build stage: compile kredis-server (Linux / epoll).
FROM debian:bookworm AS build
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
         build-essential cmake git ca-certificates \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY . .
RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build -j$(nproc)

# Runtime stage: minimal image with just the server (and redis-tools so the
# stock redis-cli can be used against it).
FROM debian:bookworm
RUN apt-get update \
    && apt-get install -y --no-install-recommends redis-tools \
    && rm -rf /var/lib/apt/lists/*
COPY --from=build /src/build/kredis-server /usr/local/bin/kredis-server
EXPOSE 6379
ENTRYPOINT ["kredis-server"]
