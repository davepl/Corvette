# Native NetBSD/i386 module. Use a clean directory when changing profiles.
KMOD=ibmsc
SRCS=ibmsc.c
S?=/usr/src/sys
USETOOLS=no
USE_FORT=no
MKCTF=no
WARNS=3
COPTS+=-march=i486 -fno-pic -fno-pie
.if defined(HD4) && ${HD4} == "yes"
CPPFLAGS+=-DIBMSC_HD4
.endif
.include <bsd.kmodule.mk>
