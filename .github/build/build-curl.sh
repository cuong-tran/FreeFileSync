#!/usr/bin/env bash
# Build libcurl against the OpenSSL and libssh2 in $FFS_DEPS_PREFIX, with the Bugs.txt fixes applied.
# Usage: build-curl.sh [version]   (or set CURL_VERSION)
set -euo pipefail
# shellcheck source=./common.sh
source "$(dirname -- "${BASH_SOURCE[0]}")/common.sh"

CURL_VERSION="${1:-${CURL_VERSION:-8.21.0}}"
NAME="curl-$CURL_VERSION"

DEPS=(openssl libssh2)
[ "$FFS_TARGET" = linux ] || DEPS+=(libidn2) # macOS, Windows: libidn2 from the prefix (build-libidn2.sh), Linux: the distribution's
[ "$FFS_TARGET" != win-x86_64 ] || DEPS+=(zlib) # Windows: zlib from the prefix (build-zlib.sh), elsewhere the system's

if is_installed "$NAME" "${DEPS[@]}"; then
    log "$NAME already installed in $INSTALL_DIR"
    exit 0
fi

fetch_source "$NAME" "$NAME.tar.xz" "https://curl.se/download/$NAME.tar.xz"

cd "$(fresh_build_dir curl)"
if [ "$FFS_TARGET" = linux ]; then
    "$SOURCE_DIR/$NAME/configure" \
        --prefix="$INSTALL_DIR" \
        --with-openssl="$INSTALL_DIR" \
        --with-libssh2="$INSTALL_DIR" \
        --with-libidn2 \
        --without-libpsl \
        --disable-ldap \
        --disable-static \
        --disable-docs \
        --disable-manual \
        --enable-versioned-symbols
elif [ "$FFS_TARGET" = win-x86_64 ]; then
    # Windows: a static library, cross-compiled with llvm-mingw; the same protocols and dependencies as on macOS, zlib from the
    # prefix. Certificates: OpenSSL verifies servers against the Windows certificate store (--enable-ca-native, curl's
    # CURLSSLOPT_NATIVE_CA as default), the counterpart of macOS's --with-apple-sectrust: curl copies the ROOT store's
    # certificates, as they are at that moment, into OpenSSL, so roots an administrator or company deployed are trusted as in
    # other Windows programs. It does not trigger Windows' on-demand download of missing roots (only CryptoAPI's own chain
    # building does), so a root that Windows hasn't fetched yet is unknown to it: Resources/cacert.pem, which the app passes as
    # CURLOPT_CAINFO (libcurl/curl_wrap.cpp, for Google Drive), is searched in addition and covers that gap, so the Windows
    # package has to keep shipping it. No CA bundle path of the build machine is compiled in.
    # Schannel, WinIDN and LDAP (wldap32) stay off, so that every platform uses OpenSSL and libidn2.
    # --enable-windows-unicode: libcurl takes host names and file paths as UTF-8, which is what zen passes; otherwise as text in
    # the system's code page, and international host names fail with CURLE_URL_MALFORMAT.
    # PKG_CONFIG with --static: configure's link tests need the libraries' private dependencies (the static libcrypto needs
    # ws2_32, gdi32 and crypt32; libssh2 needs libcrypto and zlib), which plain "pkg-config --libs" leaves out.
    PKG_CONFIG="pkg-config --static" "$SOURCE_DIR/$NAME/configure" \
        --host="$AUTOCONF_HOST" \
        --prefix="$INSTALL_DIR" \
        --with-openssl="$INSTALL_DIR" \
        --enable-ca-native \
        --without-ca-bundle \
        --without-ca-path \
        --without-ca-fallback \
        --without-schannel \
        --without-winidn \
        --enable-windows-unicode \
        --with-libssh2="$INSTALL_DIR" \
        --with-libidn2="$INSTALL_DIR" \
        --with-zlib="$INSTALL_DIR" \
        --without-libpsl \
        --without-brotli \
        --without-zstd \
        --without-nghttp2 \
        --without-nghttp3 \
        --without-ngtcp2 \
        --without-librtmp \
        --without-libgsasl \
        --disable-ldap \
        --disable-shared \
        --enable-static \
        --disable-docs \
        --disable-manual
else
    # macOS: a static library for one architecture. Only what FreeFileSync uses (FTP, HTTPS for Google Drive and the update
    # check, SFTP through libssh2) plus the SDK's zlib; everything optional is switched off explicitly, so nothing is picked
    # up from Homebrew. OpenSSL verifies server certificates with the macOS trust store (--with-apple-sectrust), so no CA
    # bundle has to ship with the app.
    "$SOURCE_DIR/$NAME/configure" \
        --host="$AUTOCONF_HOST" \
        --prefix="$INSTALL_DIR" \
        --with-openssl="$INSTALL_DIR" \
        --with-apple-sectrust \
        --with-libssh2="$INSTALL_DIR" \
        --with-libidn2="$INSTALL_DIR" \
        --with-zlib \
        --without-libpsl \
        --without-brotli \
        --without-zstd \
        --without-nghttp2 \
        --without-nghttp3 \
        --without-ngtcp2 \
        --without-librtmp \
        --without-libgsasl \
        --disable-ldap \
        --disable-shared \
        --enable-static \
        --disable-docs \
        --disable-manual
fi
make -j "$JOBS"
make install
[ "$FFS_TARGET" = linux ] || verify_target_arch "$INSTALL_DIR/lib/libcurl.a"
mark_installed "$NAME" "${DEPS[@]}"
