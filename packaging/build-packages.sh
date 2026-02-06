#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 1 ]]; then
  echo "usage: $0 <version>" >&2
  exit 1
fi

VERSION="$1"
PKGNAME="preditor"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST_DIR="${ROOT_DIR}/dist"
STAGE_DIR="${ROOT_DIR}/.pkgstage"
ARCH_RPM="$(uname -m)"
ARCH_DEB="$(dpkg --print-architecture 2>/dev/null || true)"

if [[ -z "${ARCH_DEB}" ]]; then
  case "${ARCH_RPM}" in
    x86_64) ARCH_DEB="amd64" ;;
    aarch64) ARCH_DEB="arm64" ;;
    *) ARCH_DEB="${ARCH_RPM}" ;;
  esac
fi

rm -rf "${DIST_DIR}" "${STAGE_DIR}"
mkdir -p "${DIST_DIR}" "${STAGE_DIR}/usr/bin" "${STAGE_DIR}/usr/share/doc/${PKGNAME}"

make -C "${ROOT_DIR}" release
install -m755 "${ROOT_DIR}/preditor" "${STAGE_DIR}/usr/bin/preditor"
install -m644 "${ROOT_DIR}/README.md" "${STAGE_DIR}/usr/share/doc/${PKGNAME}/README.md"

DESCRIPTION="Ultra-minimal GTK3 image previewer with basic editing functions"
URL="https://github.com/rabfulton/preditor"

fpm -s dir -t deb \
  -n "${PKGNAME}" \
  -v "${VERSION}" \
  --architecture "${ARCH_DEB}" \
  --description "${DESCRIPTION}" \
  --url "${URL}" \
  --license "custom" \
  --depends gtk3 \
  --depends libgdk-pixbuf-2.0-0 \
  -C "${STAGE_DIR}" \
  --package "${DIST_DIR}/${PKGNAME}_${VERSION}_${ARCH_DEB}.deb" \
  .

fpm -s dir -t rpm \
  -n "${PKGNAME}" \
  -v "${VERSION}" \
  --architecture "${ARCH_RPM}" \
  --description "${DESCRIPTION}" \
  --url "${URL}" \
  --license "custom" \
  --depends gtk3 \
  --depends gdk-pixbuf2 \
  -C "${STAGE_DIR}" \
  --package "${DIST_DIR}/${PKGNAME}-${VERSION}-1.${ARCH_RPM}.rpm" \
  .

echo "Packages written to ${DIST_DIR}"
ls -lh "${DIST_DIR}"
