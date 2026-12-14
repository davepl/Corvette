#!/bin/sh
# Run inside the builder against a separately mounted OFFLINE copy.
set -eu
export PATH=/bin:/sbin:/usr/bin:/usr/sbin
cd "$(dirname "$0")"
test "$#" = 2 || { echo 'usage: install.sh /mountpoint /absolute/path/ibmsc.kmod'; exit 1; }
dst=$1
mod=$2
case "$dst" in /*) ;; *) exit 1;; esac
test "$(stat -f %d "$dst")" != "$(stat -f %d /)"
mount | awk -v d="$dst" '$2=="on" && $3==d && $5=="ffs" { found=1 } END {exit !found}'
test -f "$dst/ibmsc.kmod" && test ! -e "$dst/ibmsc-rw.kmod"
test -s "$dst/netbsd.plain" && test -s "$dst/boot.stock"
grep -qx 'ROOT.a / ffs ro 0 0' "$dst/etc/fstab"
strings "$mod" | grep -q 'HD4 requires a 4 GiB disk'
(cd "$dst" && cksum -c CHECK)
install -m 0444 "$mod" "$dst/ibmsc-rw.kmod"
install -m 0444 boot.cfg "$dst/boot.cfg"
install -m 0555 cvcheck "$dst/cvcheck"
echo 'ROOT.a / ffs rw 1 1' > "$dst/etc/fstab"
cd "$dst"
cksum -a sha256 boot boot.stock boot.cfg ibmsc.kmod ibmsc-rw.kmod netbsd.plain \
    netbsd-LEGACY.gz bin/sh sbin/init usr/bin/cksum cvcheck etc/fstab > CHECK
cksum -c CHECK
sync
echo 'Image updated. Unmount and check the offline filesystem before export.'
