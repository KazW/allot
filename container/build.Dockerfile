# allot's build image: everything `mise run ci` needs, installed ahead, so a
# job can clone the repository and run the checks without installing anything.
# The release workflow publishes it to GHCR as allot-build (as a private
# package the first time: make it public once in its settings, since the
# machines that run the jobs pull it without credentials); build it by hand
# from the repository's root:
#
#   docker build -f container/build.Dockerfile -t allot-build .
#   docker run --rm --network none -v "$PWD:/src:ro" allot-build \
#     bash -c 'git clone -q /src allot && cd allot && mise run ci'
#
# It holds tools only: no allot sources or binaries, and no credentials.

# Arch, so the build and tests use the same Qt the package links against.
FROM archlinux:latest
# The packages of .github/workflows/ci.yml (keep the two lists the same), and
# mise. The package cache is dropped to keep the image small.
RUN pacman -Syu --noconfirm --needed base-devel clang clazy git qt6-base qt6-declarative qt6-wayland qt6-httpserver \
        libnotify python python-pip mise \
    && pacman -Scc --noconfirm \
    && rm -rf /var/cache/pacman/pkg/*

# Outside HOME, so the tools are found whatever user and HOME a job runs with.
# Jobs clone to a path this image can't know, so every path is trusted: the
# container runs only the code it was started for.
# ALLOT_WERROR=1 as in CI: the tests build with -Werror.
ENV MISE_DATA_DIR=/opt/mise \
    MISE_TRUSTED_CONFIG_PATHS=/ \
    ALLOT_WERROR=1 \
    PATH=/opt/hub-contract/bin:/usr/local/sbin:/usr/local/bin:/usr/bin

# The tools mise.toml pins. A GitHub token, when the build is given one as a
# secret, only raises the download rate limit and isn't kept in the image.
COPY mise.toml /opt/allot-build/mise.toml
RUN --mount=type=secret,id=github_token \
    if [ -s /run/secrets/github_token ]; then GITHUB_TOKEN="$(cat /run/secrets/github_token)"; export GITHUB_TOKEN; fi; \
    cd /opt/allot-build && mise install --yes && rm -rf /root/.cache/mise

# The hub contract test's Python packages, first on PATH.
COPY tests/cli/requirements.txt /opt/allot-build/requirements.txt
RUN python -m venv /opt/hub-contract \
    && /opt/hub-contract/bin/pip install --no-cache-dir -r /opt/allot-build/requirements.txt

# A checkout mounted from outside belongs to another user, which git refuses.
RUN git config --system --add safe.directory '*'

# Jobs run as an unprivileged user: it reads and runs the tools above, which
# stay root's, and writes only its home and the workspace.
RUN useradd --create-home --uid 1000 --shell /bin/bash build \
    && install -d -o build -g build /workspace

WORKDIR /workspace
USER build
CMD ["bash"]
