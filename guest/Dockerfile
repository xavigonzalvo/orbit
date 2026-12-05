FROM alpine:3.23

RUN apk add --no-cache build-base busybox-static cpio kmod linux-headers xz zstd \
    freetype-dev freetype-static font-dejavu brotli-static bzip2-static libpng-static zlib-static
COPY build-in-container.sh init start-ui inittab /usr/local/share/orbit/
COPY licenses/ /usr/local/share/orbit/licenses/
RUN chmod +x /usr/local/share/orbit/build-in-container.sh
ENTRYPOINT ["/usr/local/share/orbit/build-in-container.sh"]
