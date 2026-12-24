# rivaotg v13

Mouse/keyboard USB pada port OTG MSM8917 (Redmi 4A/5A), Windows ARM64.
usbehci kekal dinyahaktifkan (Start=4).

## Pasang
1. testsigning mesti ON (sama seperti v11).
2. Salin folder ini ke telefon, klik kanan `install.cmd` > Run as administrator.
3. Restart, log masuk, tunggu kira-kira 1 minit (driver tunggu 40 s), cucuk mouse.

## Buang
Run `uninstall.cmd` sebagai administrator, kemudian restart.

## Kembali ke v11
Salin `C:\Windows\System32\drivers\rivaotg.sys.bak` menimpa `rivaotg.sys`
(rename yang aktif dulu), kemudian restart.

## Kalau BSOD / boot loop
Driver baru bermula 40 s selepas boot. Sebelum itu, jalankan dalam cmd admin:
`sc config rivaotg start= disabled`

## Log
`C:\Windows\rivaotg.log` (dibuat semula setiap boot, maksimum 200 baris).

Yang patut ada: `rivaotg v13 start`, `ready`, `helper connected`, `mouse:`, `report len=`.

## Had
- Input hanya berfungsi selepas log masuk; tidak di lock screen atau tetingkap UAC.
- Tiada USB hub. Tiada LED Caps Lock. Skrol mendatar belum disokong.

## Ujian emulator
`python3 tools/sim.py` menjalankan `out/rivaotg.sys` dengan controller dan USB tiruan.
Ia bukan ujian pada hardware sebenar.

## Build
`sh build.sh` (Linux; zig, osslsigncode, python pefile) atau GitHub Actions (`build.ps1`).
