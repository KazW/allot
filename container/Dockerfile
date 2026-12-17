# allot's fleet hub (`allot hub serve`) as a container image. The release
# workflow publishes it to GHCR (as a private package the first time: make it
# public once in its settings); build it by hand from the repository's root:
#
#   docker build -f container/Dockerfile --build-arg ALLOT_VERSION=1.2.3 -t allot-hub .
#
# Nothing here names a deployment: the listeners, certificates and SAN suffix
# are `allot hub serve` flags given as the command, and the database is
# ALLOT_HUB_DB on the /data volume. See the README's "A fleet hub".

# Arch, so the binary is built against the same Qt the packages link.
FROM archlinux:latest AS build
RUN pacman -Syu --noconfirm --needed base-devel qt6-base qt6-declarative qt6-httpserver \
    && pacman -Scc --noconfirm
WORKDIR /src
COPY . .
# The release tag without its "v"; the build asks git when it is empty.
ARG ALLOT_VERSION=dev
RUN ALLOT_VERSION="${ALLOT_VERSION}" ./.mise/tasks/build

FROM archlinux:latest
# The hub runs without a display (a QCoreApplication), but the one binary
# links Qt Quick too. curl is for the health check.
RUN pacman -Syu --noconfirm --needed qt6-base qt6-declarative qt6-httpserver curl \
    && pacman -Scc --noconfirm \
    && rm -rf /var/cache/pacman/pkg/* \
    && useradd --system --uid 10001 --user-group --home-dir /data --no-create-home --shell /usr/bin/nologin allot \
    && install -d -o allot -g allot -m 0700 /data
COPY --from=build /src/build/app/allot /usr/bin/allot

# The database lives on the volume; HOME too, so nothing is written elsewhere.
# The hub runs as uid 10001: a named volume takes this directory's owner, but
# a host directory bind-mounted on /data must be writable by it first
# (`chown 10001:10001 DIR`).
# ALLOT_HUB_HEALTH_URL is what the health check asks: change it with the
# listener (an https:// URL when the key listener has --tls-cert).
ENV ALLOT_HUB_DB=/data/hub.db \
    HOME=/data \
    ALLOT_HUB_HEALTH_URL=http://127.0.0.1:17300/v1/health
VOLUME ["/data"]
USER allot
WORKDIR /data
EXPOSE 17300

# 200 while the database file is still there and answers, 503 once it doesn't
# (a full or read-only disk isn't noticed: the check only reads). -k: the health check
# asks over the loopback, where a certificate's name wouldn't match.
HEALTHCHECK --interval=30s --timeout=5s --start-period=10s --retries=3 \
    CMD curl -fsSk --max-time 4 -o /dev/null "$ALLOT_HUB_HEALTH_URL" || exit 1

# Any `allot hub` command: `docker run IMAGE key add laptop`, or
# `docker exec CONTAINER allot hub backup /data/backup.db`.
ENTRYPOINT ["/usr/bin/allot", "hub"]
# The key listener in plain HTTP, for a proxy in front to terminate TLS.
CMD ["serve", "--listen", "0.0.0.0:17300"]
