# WolTray

A tiny Wake-on-LAN tray tool for Windows 10/11. Wake (and optionally shut down) your devices
from the system tray with one click, without a background service eating resources.

- **~34 KB** tray app + **~58 KB** manager window, plain C and the Win32 API, no runtimes, no installer
- **No background polling.** The tray app just sleeps (0% CPU). Device status is checked only
  when you hover over or click the icon
- Hover the icon: list of devices and whether each is on or off
- Click the icon: one menu item per device
  - red dot + "Name - Включить": sends a Wake-on-LAN magic packet
  - green dot + "Name - Выключить": remote shutdown (optional, per device, with confirmation)
- Classic Win32 manager window: add / edit / delete devices, MAC input mask (colons are inserted
  automatically), autostart toggle, start / stop the tray app

> The user interface is currently in Russian. Translations are welcome as pull requests.

## Quick start

1. Download `WolTray.zip` from [Releases](../../releases) and unpack it anywhere.
2. Run `WolTrayManager.exe`, add your device (name, MAC, IP), press **Save**.
3. Press **Start** (and tick the autostart box if you want it on login).
4. Look for the icon in the tray (it may be in the hidden icons area).

Settings live in `devices.txt` next to the executables (see `devices.example.txt`):

```
Name|MAC|IP|StatusPort|AllowShutdown
Smart TV|AA:BB:CC:DD:EE:FF|192.168.0.20|3389|0
```

- `StatusPort`: TCP port used to decide if the device is on (default `3389`, RDP). `0` = use ICMP ping instead.
  A refused connection also counts as "on". Windows blocks ping by default, so a TCP port is usually easier.
- `AllowShutdown`: `1` shows the shutdown item for this device, `0` hides it.
- Up to 3 devices. The tray app re-reads the file on every hover/click, so no restart is needed.

## Preparing the device you want to wake

Wake-on-LAN has to be enabled on the target itself:

- Enable *Wake on LAN* in BIOS/UEFI.
- Network adapter properties: enable *Wake on Magic Packet* and allow the device to wake the computer.
- Disable *Fast Startup* if you want to wake from a full shutdown.
- Use a wired connection. Over Wi-Fi it usually works only from sleep, if at all. Many laptops only
  wake from shutdown when plugged in.
- The PC running WolTray and the target must be on the same subnet (broadcast does not cross routers/VPNs).

## Optional: remote shutdown

Uses the built-in `shutdown /s /m \\IP /t 0`. On the **target** device, in an elevated command prompt:

```
sc config RemoteRegistry start= auto
net start RemoteRegistry
reg add HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System /v LocalAccountTokenFilterPolicy /t REG_DWORD /d 1 /f
```

The local user name and password must be the same on both machines (or store credentials with
`cmdkey /add:IP /user:USER /pass:PASSWORD`). Test with `shutdown /s /m \\IP /t 60`, abort with `shutdown /a /m \\IP`.

**Security note:** `LocalAccountTokenFilterPolicy=1` and the Remote Registry service loosen Windows'
default remote-administration restrictions. Only do this on a network you trust.

## Build from source

Requires a MinGW-w64 cross compiler (e.g. `gcc-mingw-w64-x86-64` on Ubuntu, or MSYS2 on Windows):

```
make
```

## Notes and limitations

- IPv4 only, 3 devices max, 64-bit Windows.
- The executables are not code-signed. SmartScreen may warn on first run, and some antivirus
  products flag small unsigned executables. Everything is built from the source in this repository,
  so you can review and compile it yourself.
- Provided as is, without warranty.

## License

[MIT](LICENSE)
