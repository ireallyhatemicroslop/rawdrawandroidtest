
APPNAME=sonora
RAWDRAWANDROID=rawdrawandroid
CFLAGS:=-I. -Irawdrawandroid/cnfa -ffunction-sections -Os -fvisibility=hidden
LDFLAGS:=-s
PACKAGENAME?=org.yourorgexample.$(APPNAME)
SRC:=test.c
BUILD_DIR:=build

ANDROIDVERSION=30
ANDROIDTARGET=30


TARGETS:=build/makecapk/lib/arm64-v8a/lib$(APPNAME).so build/makecapk/lib/armeabi-v7a/lib$(APPNAME).so # build/makecapk/lib/x86/lib$(APPNAME).so build/makecapk/lib/x86_64/lib$(APPNAME).so

include rawdrawandroid/Makefile


