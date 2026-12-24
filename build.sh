#!/bin/sh
# Cross-build for Windows ARM64 with zig (pip install ziglang pefile) and osslsigncode.
set -e
cd "$(dirname "$0")"
Z="python3 -m ziglang"
L=$(python3 -c "import ziglang,os;print(os.path.dirname(ziglang.__file__))")/lib/libc
mkdir -p out obj

# 1) kmin.h offsets must match the real x64 DDK headers
python3 tools/check_layout.py

# 2) driver
$Z cc -target aarch64-windows-gnu -c -O1 -ffreestanding -fno-builtin -mstrict-align -mgeneral-regs-only -fno-vectorize -fno-slp-vectorize \
   -fno-stack-protector -fno-sanitize=all -Wall -Wno-unknown-pragmas driver/otg.c -o obj/otg.obj
$Z dlltool -m arm64 -d tools/ntoskrnl.def -l obj/ntoskrnl.lib
$Z lld-link /nologo /driver /subsystem:native,6.02 /tsaware:no /machine:arm64 /entry:DriverEntry /nodefaultlib \
   /release /dynamicbase /nxcompat /out:obj/rivaotg.sys obj/otg.obj obj/ntoskrnl.lib

# 3) helper (hidden window program)
$Z cc -target aarch64-windows-gnu -O2 -s -municode -Wl,--subsystem,windows app/rivainput.c \
   -o out/rivainput.exe -luser32 -lkernel32

# 4) test-sign (Windows testsigning must be on)
openssl req -x509 -newkey rsa:2048 -nodes -days 3650 -subj "/CN=Riva Test" \
   -addext "extendedKeyUsage=codeSigning" -keyout obj/key.pem -out obj/cert.pem 2>/dev/null
rm -f out/rivaotg.sys
osslsigncode sign -h sha256 -certs obj/cert.pem -key obj/key.pem -in obj/rivaotg.sys -out out/rivaotg.sys
