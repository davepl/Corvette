# Disposable VM only. Never preload this with a real disk controller.
KMOD=cvtest
SRCS=vhba.c
S?=/usr/src/sys
USETOOLS=no
USE_FORT=no
MKCTF=no
WARNS=3
COPTS+=-march=i486 -fno-pic -fno-pie
.include <bsd.kmodule.mk>
