# Run the whole store (MariaDB + stored + Apache) in a Linux container.
# Useful on macOS and Windows, which cannot run the daemon natively.
#   docker build -t retail-os-store .
#   docker run --rm -p 8080:8080 retail-os-store
FROM debian:12-slim
RUN apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends \
      build-essential pkg-config libmariadb-dev libcrypt-dev mariadb-server apache2 procps curl util-linux gawk coreutils ca-certificates \
    && rm -rf /var/lib/apt/lists/* && useradd -m store
WORKDIR /home/store/app
RUN chown store:store /home/store/app
COPY --chown=store . .
USER store
RUN make -j4
ENV STORE_LISTEN=0.0.0.0:8080
EXPOSE 8080
CMD ["scripts/docker-entrypoint.sh"]
