#!/bin/sh
# Builds linux/release/phomic_<version>_<architecture>.deb. Needs what the build needs (docs/development.md) and dpkg-dev.
set -e
cd "$(dirname "$0")"
root=$PWD/release/root
rm -rf "$root"
if [ -d build-release ]; then
  meson setup --reconfigure build-release --prefix /usr >/dev/null
else
  meson setup build-release --prefix /usr >/dev/null
fi
ninja -C build-release
DESTDIR=$root meson install -C build-release --no-rebuild --quiet
strip --strip-unneeded "$root/usr/bin/phomic"

# The licenses of what's compiled in.
doc=$root/usr/share/doc/phomic
third=../windows/third_party
mkdir -p "$doc"
{
  cat ../LICENSE
  printf '\n\nPhomic contains the following, under their own terms.\n'
  for part in "libopus:$third/opus/COPYING" "RNNoise:$third/rnnoise/COPYING" \
              "DeepFilterNet (MIT or Apache 2.0):$third/deepfilternet/LICENSE-MIT"; do
    printf '\n\n---------------- %s\n\n' "${part%%:*}"
    cat "${part#*:}"
  done
} > "$doc/copyright"
gzip -9nc ../windows/DeepFilter/THIRD-PARTY.txt > "$doc/deepfilternet-crates.txt.gz"

version=$(meson introspect build-release --projectinfo | sed -n 's/.*"version": "\([^"]*\)".*/\1/p')
architecture=$(dpkg --print-architecture)
# The libraries it links to, at the versions it needs. dpkg-shlibdeps only runs next to a debian/control.
mkdir -p release/debian
printf 'Source: phomic\n\nPackage: phomic\nArchitecture: any\n' > release/debian/control
libraries=$(cd release && dpkg-shlibdeps -O "$root/usr/bin/phomic" 2>/dev/null | sed -n 's/^shlibs:Depends=//p')
rm -r release/debian

mkdir -p "$root/DEBIAN"
cat > "$root/DEBIAN/control" <<CONTROL
Package: phomic
Version: $version
Architecture: $architecture
Maintainer: Nordohm <357163782+Nordohm@users.noreply.github.com>
Installed-Size: $(du -sk "$root/usr" | cut -f1)
Depends: $libraries, glib-networking, pipewire, pkexec
Recommends: avahi-daemon, bluez, usbmuxd, wireplumber
Section: sound
Priority: optional
Homepage: https://nordohm.com/Phomic
Description: Use your iPhone as this PC's microphone
 Phomic makes your iPhone a microphone for your PC, over Wi-Fi, Bluetooth or a
 USB cable. Other apps see it as a microphone named Phomic.
CONTROL
# Removing Phomic takes its change to Bluetooth's settings back.
cat > "$root/DEBIAN/prerm" <<'PRERM'
#!/bin/sh
set -e
if [ "$1" = remove ]; then
  /usr/libexec/phomic-bluetooth undo || true
fi
PRERM
chmod -R u=rwX,go=rX "$root"
chmod 755 "$root/DEBIAN/prerm"
package=release/phomic_${version}_${architecture}.deb
dpkg-deb --root-owner-group --build "$root" "$package" >/dev/null
rm -r "$root"
echo "linux/$package"
