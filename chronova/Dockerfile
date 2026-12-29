FROM gcc:13-bookworm AS builder

RUN apt-get update && apt-get install -y --no-install-recommends \
    make libpng-dev libjpeg62-turbo-dev zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src/c_backend
COPY c_backend/Makefile ./
COPY c_backend/src ./src
COPY c_backend/vendor ./vendor
COPY c_backend/tests ./tests

RUN make clean && make chronova_server && make test

FROM debian:bookworm-slim

RUN apt-get update && apt-get install -y --no-install-recommends \
    libpng16-16 libjpeg62-turbo zlib1g ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY --from=builder /src/c_backend/chronova_server /app/chronova_server
COPY c_backend/web /app/c_backend/web
COPY c_backend/demo-photos /app/static/demo-photos

RUN mkdir -p /app/instance
EXPOSE 5050

ENV PORT=5050
CMD ["/app/chronova_server", "--host", "0.0.0.0", "--root", "/app", "--db", "/app/instance/chronova.sqlite3"]
