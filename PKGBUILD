# Maintainer: Your Name <you@example.com>

pkgname=preditor
pkgver=0.1.0
pkgrel=1
pkgdesc='Ultra-minimal GTK3 image previewer with basic editing functions'
arch=('x86_64')
url='https://github.com/rabfulton/preditor'
license=('custom')
depends=('gtk3' 'gdk-pixbuf2')
makedepends=('make' 'gcc' 'pkgconf')
source=("${pkgname}-${pkgver}.tar.gz::https://github.com/rabfulton/preditor/archive/refs/tags/v${pkgver}.tar.gz")
sha256sums=('SKIP')

build() {
  cd "${srcdir}/${pkgname}-${pkgver}"
  make release
}

package() {
  cd "${srcdir}/${pkgname}-${pkgver}"

  install -Dm755 preditor "${pkgdir}/usr/bin/preditor"
  install -Dm644 README.md "${pkgdir}/usr/share/doc/preditor/README.md"
}
