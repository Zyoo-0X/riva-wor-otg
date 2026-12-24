# rivaotg: USB OTG mouse and keyboard for Windows on ARM (Redmi 5A)

An experimental driver that makes a USB OTG mouse and keyboard work in Windows 11 ARM64 on the Xiaomi Redmi 5A (`riva`, Snapdragon 425 / MSM8917).

> **Warning:** this is an unofficial, test-signed kernel driver that writes directly to the USB controller. It can cause a blue screen or a boot loop. Back up your data and use it at your own risk.

## What is in the package

| File | Purpose |
|---|---|
| `rivaotg.sys` | Kernel driver that runs the USB host controller and reads the device |
| `rivainput.exe` | Helper that passes the input to Windows |
| `install.cmd`, `install.ps1` | Installer |
| `uninstall.cmd`, `uninstall.ps1` | Uninstaller |

## Tested setup

- Redmi 5A, 2 GB RAM / 16 GB storage
- Windows 11 ARM64 21H2 (build 22000.318)
- UEFI built from Mu-Silicium
- TWRP recovery

Other devices and Windows builds are untested. Do not use this on other phones: the hardware addresses are specific to MSM8917.

## Requirements

1. Windows on the phone is already booting, with a working touchscreen.
2. **You must install the `RivaBattery` driver** from the [woa-riva](https://github.com/skglab-dev/woa-riva) project (find the driver files in their Telegram). It provides 5 V power on the OTG port. It is not included in this repository. **rivaotg is untested without it.**
3. Test signing is enabled. In an Administrator Command Prompt:
   ```
   bcdedit /set testsigning on
   ```

## Installation

1. Download the build from **Releases** (or the **Actions** artifact) and extract it.
2. Copy the folder to the phone, for example to `C:\rivaotg`.
3. Disable the built-in EHCI driver, which would otherwise compete for the same controller. In an Administrator Command Prompt:
   ```
   sc.exe config usbehci start= disabled
   ```
4. Right-click (or press and hold) `install.cmd` and choose **Run as administrator**.
5. Wait for `Done`, then restart.
6. Log in, wait about 1 minute, then plug in your mouse or keyboard with an OTG adapter.

The helper starts at logon, so input does not work on the login screen or during Windows setup.

## Uninstall

1. Run `uninstall.cmd` as administrator.
2. Restore the Windows USB driver:
   ```
   sc.exe config usbehci start= demand
   ```
3. Restart.

## Recovery if Windows will not boot

Boot TWRP, expose `userdata` to your PC as USB mass storage, give it a drive letter (`X:` below), then run as Administrator:

```
reg load HKLM\RIVA X:\Windows\System32\config\SYSTEM
reg add HKLM\RIVA\ControlSet001\Services\rivaotg /v Start /t REG_DWORD /d 4 /f
reg add HKLM\RIVA\ControlSet001\Services\usbehci /v Start /t REG_DWORD /d 3 /f
reg unload HKLM\RIVA
```

## Troubleshooting

- Driver log: `C:\Windows\rivaotg.log`. Please attach it to any issue you open.
- No LED and no input: check that `RivaBattery` is installed, and unplug any PC or charger cable.
- Cursor does not move but the log shows data: check that the `rivainput` scheduled task is running.

## Limitations

- Experimental and tested on a single phone.
- Input works only after logon, not on the lock screen or in UAC prompts.
- No Caps Lock LED and no horizontal scrolling.
- USB hubs, flash drives and other USB devices are not supported or untested.
- Wi-Fi, Bluetooth, audio and camera are not part of this project.

## Source and building

- `driver/`: kernel driver source
- `app/`: `rivainput` helper source
- `build.ps1`: Windows build, also used by GitHub Actions
- `build.sh`: Linux cross-build (zig, osslsigncode, Python `pefile`)
- `tools/`: layout check and an emulator test (not a substitute for real hardware)

The two build methods use different compilers, so their binaries differ. Test a build on the phone before releasing it.

## Credits

- The Windows on ARM and Mu-Silicium projects for the groundwork on `riva`.
- Developed with AI assistance and tested on real hardware by the repository owner.
