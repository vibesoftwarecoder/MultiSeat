# MultiSeat

**Multi-seat headless game streaming for Windows using Moonlight/Apollo.**

MultiSeat lets you run multiple simultaneous Moonlight game-streaming sessions on a single Windows machine. Each "seat" gets its own isolated Windows user account, virtual display, its own audio endpoint, and Apollo (Sunshine) streaming instance — all managed from a single web dashboard.

---

## How It Works

1. You create or link a Windows local account for each streaming seat.
2. MultiSeat provisions a seat: launches a dedicated Apollo process in the account's RDP session, attaches a virtual display (SudoVDA), and gives it its own audio endpoint (by default the session's RDP "Remote Audio"; under `SharedHost` audio, a VB-CABLE virtual cable).
3. The Moonlight client connects to the seat's Apollo instance using the host's IP and the seat's assigned port.
4. Each seat streams independently with isolated input, audio, and display.

```
Host Machine
├── Seat 0 (MultiSeat01)  →  Apollo :48100  →  Moonlight Client A
├── Seat 1 (MultiSeat02)  →  Apollo :48130  →  Moonlight Client B
└── Seat 2 (MultiSeat03)  →  Apollo :48160  →  Moonlight Client C
```

---

## Requirements

See [REQUIREMENTS.md](REQUIREMENTS.md) for the full hardware and software requirements.

**Quick summary:**
- Windows 11 (build 26100+ recommended) or Windows 10 (build 19041+)
- x64 CPU with 2+ cores per seat; 4+ GB RAM per seat
- NVIDIA GTX 1060+ or AMD RX 580+ GPU with hardware encoding (NVENC/AMF)
- .NET 9 Runtime
- Apollo (Sunshine fork with multi-instance support)
- SudoVDA virtual display driver (one virtual display per seat)
- VB-CABLE virtual audio (one per seat) — only under `SharedHost` audio; the default `PerSession` mode needs none
- HidHide (controller isolation)
- ViGEmBus (virtual controller driver)
- RDPWrap (multi-session RDP on Windows Home/Pro)
- PowerShell 7+ (`winget install Microsoft.PowerShell`)

---

## Installation

> **All commands must be run as Administrator in PowerShell 7+.** Windows PowerShell 5 is not supported.
> Install PowerShell 7 if needed: `winget install Microsoft.PowerShell`

### Installing from a release — no SDK, no runtime, no Node

Download `multiseat-windows-x64.zip` from the [latest release](https://github.com/vibesoftwarecoder/MultiSeat/releases/latest),
extract it anywhere, and run the installer from inside:

```powershell
# from the extracted folder
.\prerequisites\install-prerequisites.ps1     # drivers - needed either way
.\scripts\install-service.ps1 -FromZip .
```

**No clone required.** The asset carries the installer scripts as well as the binary, and it is
**self-contained** — no .NET SDK, no .NET runtime and no Node. Everything the installer does
afterwards (RDP configuration, certificates, service registration) is identical to a source
install.

`-FromZip` accepts either the extracted folder (as above) or the `.zip` itself, so
`-FromZip .\multiseat-windows-x64.zip` works too if you would rather not extract it first.

The installer refuses a zip that is missing the service, the dashboard or the bundled runtime, and
it checks that **before** touching an existing install — so a bad download cannot leave you with a
half-installed host.

### Portable desktop app (native UI)

There is also a portable Windows desktop app: a native Win32 UI that starts the backend for you and
mirrors the dashboard (seats, accounts, input, system, install, settings) without a browser.

```powershell
# Build the portable package (downloads the self-contained service once, cached)
.\scripts\build-portable.ps1
# Output: dist\MultiSeat-Portable\ and dist\MultiSeat-Portable.zip
```

Unzip `dist\MultiSeat-Portable.zip` anywhere and run `MultiSeat.App.exe`. It needs no .NET SDK or
runtime on the target: `service\` carries the self-contained backend, and the app starts it (with
elevation) when the installed service is not present. The native app lives in `native-ui\` and is
built with CMake + MSVC (C++17, Win32, no WebView).

Build from source instead if you are developing MultiSeat, or want a build of a commit that has no
release. That is what the rest of this section covers.

### Step 1 — Clone the repository

```powershell
git clone https://github.com/vibesoftwarecoder/MultiSeat.git
cd MultiSeat
```

### Step 2 — Install prerequisites

```powershell
.\prerequisites\install-prerequisites.ps1
```

This script automatically downloads and installs everything:

> **Running headless (no physical monitor)?**
> If the host machine has no physical display attached, Windows may not expose a GPU output for Apollo to capture.
> Install a persistent virtual display so the machine always has an active monitor, even before any seat is provisioned:
> ```powershell
> .\prerequisites\install-virtual-display.ps1
> ```
> This downloads and installs the [Virtual Display Driver by itsmikethetech](https://github.com/itsmikethetech/Virtual-Display-Driver) — a persistent IddCx virtual monitor that appears at boot without any streaming client connected.
> A reboot may be required after installation.

| Software | Purpose |
|----------|---------|
| ViGEmBus | Virtual Xbox controller driver |
| HidHide | Hides physical controllers from the host |
| VB-CABLE (basic) | Virtual audio device for seat 0 — **`SharedHost` audio only**, skipped by default (free, auto-downloaded) |
| VoiceMeeter Potato | 3 additional virtual audio devices for seats 1–3 — **`SharedHost` audio only**, skipped by default (free, auto-downloaded) |
| RDPWrap + rdpwrap.ini | Enables concurrent RDP sessions on Windows Home/Pro |
| Apollo | Sunshine fork with multi-instance streaming support |
| SudoVDA | Virtual display driver (one display per seat) |
| .NET 9 SDK | Required only to **build from source**. Not needed with `-FromZip`, which installs a self-contained release asset. |
| Node.js LTS | Required only to **build the dashboard from source**. Not needed with `-FromZip`, which ships it prebuilt. |

#### Optional: USB forwarding driver (opt-in, off by default)

ApolloVibe can forward a USB device from a Moonlight client to the host. The host then needs the
[usbip-win2](https://github.com/vadimgrn/usbip-win2) USB/IP kernel driver. It is **never** installed by a
default or unattended run. You ask for it:

```powershell
.\prerequisites\install-prerequisites.ps1 -WithUsbForwarding
.\prerequisites\install-usbip-driver.ps1 -WhatIf     # print the steps, change nothing
```

- **Pinned and checked.** One release (`v.0.9.8.1`), downloaded over HTTPS, verified against a fixed SHA-256 and
  its Authenticode signature before it runs, then installed silently with `/NORESTART`.
- **Microsoft-signed drivers only.** After the install the script checks every installed `usbip2` kernel driver
  file. If any is not signed by "Microsoft Windows Hardware Compatibility Publisher", it stops, enables nothing
  and exits with code 2. Each file must be signed by "Microsoft Windows Hardware Compatibility Publisher", chain to
  Microsoft Root Certificate Authority 2010 and carry a hardware-driver usage. **Exit code 2 means the driver package
  is already on the machine and will load at the next boot: do not reboot until you have removed it.** The script
  prints the removal steps but never runs them, and no reboot prompt is shown. It refuses to run while Windows
  test-signing mode or disabled integrity checks are on, or if that state cannot be read, and it never turns them on.
- **Private staging.** The installer is downloaded into a new folder under `%ProgramData%` that only SYSTEM and
  Administrators can open, and the verified file stays locked while the installer runs.
- **A reboot is needed** before the driver works. The script never reboots the machine; that is your decision.
- **Seats keep USB forwarding off.** MultiSeat writes `usb_forwarding_enabled = disabled` into every seat's
  Apollo config, because a forwarded device is machine-wide, not per session. Only the console ApolloVibe can
  use it, and only when you enable it there.
- **Dashboard control of the console Apollo.** The host card has a "USB forwarding" panel: switch the tunnel on or off,
  see what is forwarded, block a client or allow it again. It talks to a Windows named pipe that ApolloVibe creates
  only when you tick "USB Forwarding Control Pipe" in its own Network tab and restart it, so the console Apollo must run
  as SYSTEM (the normal case) for the pipe to exist. MultiSeat never edits that Apollo's config, a switch made here lasts
  until that Apollo restarts, and the panel is served only to the host's own desktop (reading too, because the status
  names paired clients and their devices). See
  [security-posture.md](docs/security-posture.md#host-usb-forwarding-control-dashboard).
- **Port reservation.** ApolloVibe's USB tunnel listens on its main port + 7 (TCP). That offset is reserved in
  every seat's port block and checked against all other ports, but MultiSeat does not open it in the firewall.
  That check assumes the default console Apollo port (47989) and `PortBase` (48100). If you override either in
  config, re-check that the console Apollo's ports (its main port -5 to +26) stay outside the seat blocks.

It also enables Remote Desktop and opens the required firewall ports automatically.

> **Reboot** when prompted — HidHide and RDPWrap require it before the service will work.

### Step 3 — Install the MultiSeat service

```powershell
.\scripts\install-service.ps1
```

This script:
- Installs dashboard npm packages if needed
- Builds `MultiSeat.Service` and the web dashboard into a temporary staging folder and checks it
- Confirms the host has the .NET runtimes that build needs (before it touches the running service)
- Replaces `C:\Program Files\MultiSeat` as a whole, keeping your `appsettings.json` and
  `appsettings.local.json` and a full backup of the old folder in `C:\ProgramData\MultiSeat\install-backups`
  (it puts the old folder back if the copy fails)
- Registers `MultiSeatService` as a Windows auto-start service running as SYSTEM
- Starts the service immediately

### Step 4 — Open the dashboard

Open a browser and navigate to:

```
http://localhost:9550
```

From any other device on the same LAN:

```
http://<host-ip>:9550
```

### Step 5 — Enter your API key

The first time the service starts it auto-generates a random API key and saves it to:

```
C:\ProgramData\MultiSeat\api-key.txt
```

Read it in PowerShell:

```powershell
Get-Content "C:\ProgramData\MultiSeat\api-key.txt"
```

Then open the dashboard, click the **Settings** gear icon (top-right), paste the key, and click **Save**. The key is stored in your browser's `localStorage` — you only need to enter it once per browser.

> **Fixed key:** Set `"ApiKey": "yourkey"` in `appsettings.json` before first start and the auto-generated file will never be created.
>
> **No auth:** Set `"ApiKey": "disabled"` to skip authentication entirely. Only do this on a fully trusted private network — the API can create Windows accounts and launch executables on the host.

### Step 6 — Create accounts and provision seats

1. Go to the **Accounts** tab — create a Windows local account for each seat (e.g., `MultiSeat01`, `MultiSeat02`).
2. Go to the **Seats** tab — click **+ New Seat**, select an account, and choose resolution and FPS.
3. Wait ~15 seconds for the seat to reach **Ready** status.
4. Turn on **Auto-start** for every seat you want to keep, in the New Seat form or later on the seat's card. Seats live in the service's memory, so a seat with auto-start off is gone after the service or the PC restarts. See **A seat is gone after a restart, a reboot or hibernation** under Troubleshooting.

### Step 7 — Connect with Moonlight

**Recommended: use [MoonlightVibe](https://github.com/vibesoftwarecoder/MoonlightVibe/releases/latest)** — the companion Moonlight fork for MultiSeat. It auto-discovers all active seats from the local MultiSeat service; each seat appears as a separate server in the computer list within ~15 seconds of becoming ready. No manual host entry needed. With ApolloVibe on the host it also gives you microphone passthrough, USB forwarding on the console and a second window (see **Second screen** below).

**Standard Moonlight:** add the host manually using its IP address and the seat's assigned port:

```
<host-ip>:<seat-port>
```

The port for each seat is shown in the dashboard. Default ports:

| Seat | Port |
|------|------|
| Seat 0 | 48100 |
| Seat 1 | 48130 |
| Seat 2 | 48160 |

---

## Second screen

ApolloVibe and [MoonlightVibe](https://github.com/vibesoftwarecoder/MoonlightVibe) can show a second picture of the host in a second client window, over the same connection and pairing. The second picture is either **one window** of the host, picked by its title, or **a whole display** that the host makes. In MoonlightVibe it is under **Settings → Second Window**.

| Where | A window | A whole display |
|---|---|---|
| The console host (the standalone Apollo on the main desktop) | ✅ | ✅ |
| A MultiSeat seat | ✅ | ❌ |

A seat cannot give a whole display. A seat is an RDP session, its display list belongs to the remote-desktop display driver, and Windows will not let a new display join it. On a seat, show a window: a browser, a chat or a tool that runs in that seat.

**To turn it on for seats,** set `SecondVideoStream` to `true` in `appsettings.local.json` (see Configuration). MultiSeat then writes `second_video_stream = enabled` into every seat's Apollo config, which it rewrites on every provision, so the change reaches a seat the next time that seat is provisioned. It is one setting for all seats and is off by default. It needs an ApolloVibe build that has the second video stream. A client that asks for a display on a seat gets one stream, as before. The standalone console Apollo is configured on its own, outside MultiSeat. For the options and the limits, see the [ApolloVibe README](https://github.com/vibesoftwarecoder/ApolloVibe) and the [MoonlightVibe README](https://github.com/vibesoftwarecoder/MoonlightVibe).

---

## Configuration

Edit `appsettings.json` in `C:\Program Files\MultiSeat\` (restart the service after changes):

| Key | Default | Description |
|-----|---------|-------------|
| `MaxSeats` | `4` | Maximum concurrent seats |
| `PortBase` | `48100` | First Apollo HTTPS port (above a stock Apollo's block, so MultiSeat coexists with a standalone Apollo) |
| `ApolloExePath` | `C:\Program Files\ApolloVibe\sunshine.exe` | Path to MultiSeat's own Apollo (separate from any standalone `C:\Program Files\Apollo`) |
| `ApolloConfigDir` | `C:\ProgramData\MultiSeat\apollo` | Per-seat config directory |
| `Encoder` | `nvenc` | Apollo encoder for every seat. **AMD hosts must set this** (`amdvce` or `software`): Apollo's own fallback lands on AMF, whose startup probe runs against the seat's RDP surface and hangs *before* any port opens — the seat reports `Ready` with nothing listening. Values: `nvenc`, `quicksync`, `amdvce`, `software`. |
| `KeepaliveOnSeparateDesktop` | `true` | Run the hidden keepalive `mstsc` on its own desktop (`WinSta0\MultiSeatKeepalive`) instead of the console's. Fixes issue #18: an RDP client repositions its local cursor from the server's pointer-position message, so on the console desktop it mirrored the seat's pointer onto the console user's screen. Set `false` to revert; the launcher also falls back on its own if the desktop cannot be created. |
| `RotateSharedSeatTls` | `false` | Replace a seat's TLS identity if it is still the copy MultiSeat seeded from the console Apollo. **Off because it un-pairs every client on that seat** - a client pins the server certificate it was given at pairing. New seats always generate their own; this is only for older ones. |
| `ApolloLogLevel` | `info` | Apollo's own log level per seat. `debug` is the only way to see why a seat refuses a pairing or a client. Values: `verbose`, `debug`, `info`, `warning`, `error`. |
| `SecondVideoStream` | `false` | Let each seat's ApolloVibe offer a second video stream: a client such as MoonlightVibe can show one **window** of the seat in a second client window. Written into every seat's Apollo config as `second_video_stream`, so it reaches a seat the next time that seat is provisioned. A seat can only offer a window, never a whole display (a seat is an RDP session). It adds one more NVENC session and one more encode per seat. |
| `ApiPort` | `9550` | Dashboard port |
| `ApiKey` | *(auto-generated)* | API key required to access the dashboard. Auto-generated on first start and saved to `C:\ProgramData\MultiSeat\api-key.txt`. Set a fixed value here to override. Set to `disabled` to turn off authentication entirely (only safe on a fully trusted private network). |
| `AudioMode` | `PerSession` | `PerSession`: each seat uses its own RDP "Remote Audio" endpoint. No VB-CABLE or VoiceMeeter, no seat cap from audio, no microphone; set the client's "Play audio on host PC" **on**. `SharedHost`: host virtual cables (VB-CABLE + VoiceMeeter Potato), at most 4 seats, microphone works, client "Play audio on host PC" **off**. `SharedHost` can leave the host's own audio silent after a seat is provisioned; `scripts\fix-host-audio.ps1` repairs it. |
| `VacCableCount` | `4` | Number of installed VB-CABLE devices. Used only under `SharedHost` audio |
| `EnableKeyboardMouseIsolation` | `false` | Keyboard/mouse session isolation (no-op as architected — see Known Constraints in CLAUDE.md) |
| `EnableSharedGameLibrary` | `true` | Create a shared games/ROMs folder all seats can use |
| `SharedGameLibraryDir` | `C:\MultiSeatGames` | Root of the shared library (`\SteamLibrary` + `\ROMs`) |
| `SteamIsolationEnabled` | `false` | Wrap explicit `steam.exe` seat launches with the experimental native isolation helper. See [Steam isolation setup](docs/steam-isolation.md) for binaries, Apollo commands and limitations. |
| `SteamIsolationLauncherPath` | `C:\Program Files\MultiSeat\SteamIsolation\MultiSeat.SteamLauncher.exe` | Supervising x64 launcher; the matching x86 launcher and hooks live beside it. |
| `SteamIsolationReadyTimeoutSeconds` | `180` | How long a supervised Steam launch may take to report ready (kept between 10 and 900 seconds). The wait holds the seat's lifecycle gate. A timeout answers 504 through the API. |
| `EnableEmulatorNetplay` | `true` | Assign + open a per-seat RetroArch netplay port (seats connect over `127.0.0.1`) |
| `SeedRetroArchNetplayConfig` | `false` | Auto-write each seat's `retroarch.cfg` (netplay port + shared ROM dir) |
| `UpdateCheckEnabled` | `false` | Ask GitHub's public releases API whether newer MultiSeat, ApolloVibe and MoonlightVibe releases exist, and show the answer on the dashboard. **Off by default**: it is the only internet connection the service would make. It sends an unauthenticated GET with a generic User-Agent and nothing about your host, and never downloads or installs anything. Set it in `appsettings.local.json` or from the dashboard's System page; no restart needed. Details: `docs/security-posture.md`, "Outbound connections". |
| `UpdateCheckIntervalHours` | `12` | Hours between update checks (clamped to 1 to 168). Ignored while `UpdateCheckEnabled` is `false`. |

---

## Updating

MultiSeat never updates itself or anything else. If you turn on update checks (`UpdateCheckEnabled`, see Configuration), the dashboard tells you when a newer release exists and links to it; you run the update yourself. These are the manual steps for each component.

### MultiSeat

Run these on the host in an **elevated PowerShell 7**, **when nobody is streaming**: the service restarts and every seat drops.

1. Download `multiseat-windows-x64.zip` from the [releases page](https://github.com/vibesoftwarecoder/MultiSeat/releases/latest) and extract it to a folder.
2. Copy the install folder first, so you can roll back:
   `Copy-Item 'C:\Program Files\MultiSeat' 'C:\Program Files\MultiSeat.bak-<date>' -Recurse`
3. From the extracted folder: `.\scripts\install-service.ps1 -FromZip .\multiseat-windows-x64.zip`

Things to know:

- `-FromZip` replaces the whole install folder and puts `appsettings.json` and `appsettings.local.json` back byte for byte. Copies of both also go to `C:\ProgramData\MultiSeat\config-backups\`. That protection protects the upgrade after the one that carries it: if you are on 0.6.3 or earlier, the installer you are running deletes both files, so copy them out first.
- Release installs are updated with `-FromZip`. Do **not** run a plain `.\scripts\install-service.ps1` (a source build) over a folder that came from a release zip on 0.6.19 or earlier: it can leave a framework-dependent config beside the bundled runtime, and the service then fails to start with "No frameworks were found". From 0.6.20 on both paths build in a staging folder and replace the install folder the same way.
- The System page's "Rebuild & Redeploy" button runs that source-build path. Do not use it as an update on a release-installed host.

### ApolloVibe

The prerequisites installer does **not** update an existing ApolloVibe: it sees `sunshine.exe` and `assets\apps.json` and skips. Update by hand, when nobody is streaming:

1. Open the [ApolloVibe releases page](https://github.com/vibesoftwarecoder/ApolloVibe/releases/latest) and download `apollovibe-windows-x64.zip`.
2. Check its SHA-256 against the hash in the release notes (`Get-FileHash .\apollovibe-windows-x64.zip`).
3. Stop the MultiSeat service and anything running from `C:\Program Files\ApolloVibe`.
4. Back up `sunshine.exe` and the `assets` folder next to them (for example `sunshine.exe.bak` and `assets.bak`).
5. Extract the zip over `C:\Program Files\ApolloVibe`. The zip holds `sunshine.exe`, `assets\` and `tools\` and no `config\`, so Apollo's configuration is kept.
6. Start the MultiSeat service.

These steps are written from the zip's contents and the installer's logic and have not been run end to end on a live host. A script that does them, `scripts\update-apollovibe.ps1`, is planned but does **not exist yet**; until it does, follow the steps above.

### MoonlightVibe

MoonlightVibe runs on your other devices, not on the host, so MultiSeat cannot see which version they have. The dashboard shows only the latest release. Download it from the [MoonlightVibe releases page](https://github.com/vibesoftwarecoder/MoonlightVibe/releases/latest) and install it on the device; the app also checks GitHub itself when it starts.

---

## Uninstall

```powershell
.\scripts\install-service.ps1 -Uninstall
```

Then delete the data directories if desired:

```powershell
Remove-Item "C:\Program Files\MultiSeat" -Recurse -Force
Remove-Item "C:\ProgramData\MultiSeat"   -Recurse -Force
```

---

## Building from Source

### Prerequisites

- [.NET 9 SDK](https://dotnet.microsoft.com/download/dotnet/9.0) - **source builds only**; a release zip bundles the runtime
- [Node.js 20+](https://nodejs.org/) - **source builds only**; a release zip ships the dashboard already built
- **Optional:** [CMake 3.20+](https://cmake.org/) and [MSYS2 UCRT64](https://www.msys2.org/) with `mingw-w64-ucrt-x86_64-gcc` and `ninja` — only for the InputHook DLL, which is off by default and currently inert. Skip these unless you're working on that component; `install-service.ps1` builds it automatically if MSYS2 happens to be present at `C:\msys64`.

> If you ran `prerequisites\install-prerequisites.ps1`, .NET SDK and Node.js are already installed.

### Build and deploy

```powershell
# Builds the service and dashboard into a staging folder, verifies it, replaces the install
# folder, registers the Windows service, and starts it.
.\scripts\install-service.ps1
```

### Individual build steps

```powershell
# Restore .NET packages
dotnet restore src\MultiSeat.slnx

# Build the service
dotnet build src\MultiSeat.slnx

# Install and build the dashboard
cd src\MultiSeat.Dashboard
node install.cjs   # installs npm packages
node build.cjs     # compiles TypeScript + bundles with Vite
cd ..\..

# (Optional) Build the InputHook DLL. Not needed for a normal install: the feature is
# off by default and currently inert (see Troubleshooting), so skipping this is safe.
# install-service.ps1 builds it automatically when MSYS2 is present at C:\msys64.
# To build manually, open an MSYS2 UCRT64 terminal and run:
#   cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
```

### Run tests

```powershell
dotnet test src\MultiSeat.Tests\MultiSeat.Tests.csproj
```

---

## Architecture

```
MultiSeatService (Windows Service, SYSTEM)
├── SeatManager           — seat lifecycle (provision/teardown)
├── SessionLauncher       — RDP session + mstsc window management
├── ApolloManager         — per-seat Apollo process management
├── VirtualDisplayManager — SudoVDA display attach/detach
├── AudioRouter           — VB-CABLE assignment per seat (`SharedHost` audio only)
├── InputRouter           — XInput/ViGEm controller routing
├── HidHideConfigurator   — controller cloaking
├── InputHookManager      — keyboard/mouse session isolation
├── AccountManager        — Windows local account CRUD
├── ApiServer             — ASP.NET Core HTTP API + WebSocket
└── MultiSeat.Dashboard   — React/TypeScript web dashboard
```

The service runs as SYSTEM. Each seat's Apollo process runs inside its own RDP session, which is kept permanently Active via a managed `mstsc` connection so that the virtual display pipeline stays available to the streaming encoder.

---

## Port Layout

Each seat reserves a block of 30 ports starting at `PortBase + (seat_index × 30)`. The base is the port you give Moonlight, and Apollo's other ports sit at fixed offsets around it:

| Offset | Protocol | Use |
|--------|----------|-----|
| -5 | TCP | Apollo HTTPS (Moonlight pairing and launch) |
| 0 | TCP | Apollo HTTP, the port you add in Moonlight |
| +1 | TCP | Apollo web UI (HTTPS) |
| +7 | TCP | USB forwarding tunnel (off on seats) |
| +9 | UDP | Video. A second video stream shares this port |
| +10 | UDP | Control channel |
| +11 | UDP | Audio |
| +12 | UDP | Microphone |
| +13 | TCP | RetroArch netplay |
| +26 | TCP | RTSP session setup |

Default `PortBase` = 48100: Seat 0 = 48100, Seat 1 = 48130, Seat 2 = 48160, and so on. The base sits above a stock Apollo's port block so MultiSeat coexists with a standalone Apollo.

---

## Troubleshooting

**Moonlight shows "Failed to initialize video capture"**
The seat's RDP session became Disconnected. The health check will recover it automatically within ~5 seconds. If it persists, check the Apollo log under `C:\ProgramData\MultiSeat\apollo\`.

**A seat is gone after a restart, a reboot or hibernation**
Seats are kept in the service's memory. Only a seat with **Auto-start** on is saved, to `C:\ProgramData\MultiSeat\seat-presets.json`, and set up again by itself. Turn it on in the New Seat form or on the seat's card.

- **Restart or reboot.** When the service starts, it sets up each auto-start seat. A failed attempt is tried again, up to three attempts, 15 and then 30 seconds apart. The Event Log shows every attempt and the final result.
- **Sleep or hibernation.** These do not restart the service: Windows suspends it and resumes it. About 15 seconds after the PC resumes, the service checks every seat again. An auto-start seat whose Windows session did not survive, or that is in Error, is torn down and set up again. A seat without auto-start is marked Error with the reason. The same check also runs whenever the health check finds that a seat's session has ended, so recovery does not depend on the resume notice alone. Each seat is rebuilt automatically at most three times an hour.
- **Windows Fast Startup.** With Fast Startup on, Shut down logs off user sessions and hibernates the system session, where the service runs. The next power-on then resumes the service instead of starting it fresh, and every seat's session has been logged off. The check above handles this the same way. If a seat still does not come back, tear it down and create it again, or restart the MultiSeat service. To rule Fast Startup out, use Restart instead of Shut down, or turn it off under Control Panel > Power Options > *Choose what the power buttons do*.
- **Tearing a seat down does not turn its auto-start off.** A torn-down auto-start seat comes back when the service starts or the PC resumes. Turn auto-start off first to remove a seat for good.

If a seat does not come back, the Event Log says why: look for lines starting `Auto-start (` and `Seat reconciliation`.

**A new seat starts, but Apollo reports `Failed to Open Input Desktop [0x00000005]` (issue #96)**
Apollo cannot open the session's input desktop while another program holds it on the Secure Desktop. On the reporting host a logon-time elevation prompt did this: ASUS Armoury Crate's `ArmourySocketServer.exe` is the suspected trigger, which is a correlation from an outside trace and not yet something MultiSeat has observed directly. Windows keeps the Winlogon desktop active at logon until the shell is ready (or 30 seconds), and again whenever a UAC dialog is open. A session that is not SYSTEM gets access denied on that desktop for as long as it lasts, which was about two minutes on that host.

MultiSeat waits for this. Before it starts Apollo, a helper inside the seat's session waits until the input desktop has stayed openable for `InputDesktopStableMs` (3 seconds), watching for desktop-switch events and re-checking every 250 ms as a backstop. It gives up after `WaitForInputDesktopSeconds` (180) and starts Apollo anyway. The service log says which happened: `input desktop usable after ...ms`, or `input desktop still not usable ... starting Apollo anyway`. Both lines now also report how many desktop-switch events the wait saw and whether the event hook was installed. If a seat times out, the prompt is still there and the cure is to remove it.

To see what holds the desktop on your host, turn on the probe in `appsettings.local.json` (`"DiagnoseInputDesktopReadiness": true`, optionally `"InputDesktopReadinessProbeSeconds"`), provision a seat, and read `C:\ProgramData\MultiSeat\ms_inputdesktop_readiness_<seat id>.jsonl`. Each `sample` line lists every desktop in the session and the processes with windows on it (look for `Winlogon` with `consent` or `LogonUI` while `OpenInputDesktopSucceeded` is false). Each `desktop-switch` line is one switch event with the input desktop's name at that moment. The first line (`hook`) says whether the event hook installed, and the last (`summary`) counts the events. A run with denied samples and `EventCount` 0 means Windows did not deliver the event to that session, and the 250 ms polling did the work.

*Workaround for the Armoury Crate case (unverified on this host).* ASUS support guides describe the same fix: open Task Scheduler, go to Task Scheduler Library > ASUS > ArmourySocketServer, open the task's Properties, and change the user it runs as to `SYSTEM`. Run as SYSTEM, the task no longer asks for elevation at logon, so no consent prompt appears. This comes from ASUS forum guides and has not been tried on the reference host. It changes how an ASUS component starts, and an Armoury Crate update may put the task back. Apply it only if the probe shows `ArmourySocketServer` (or its consent prompt) on the Secure Desktop during the denied period.

**Seat stuck at Provisioning**
Check the service log (see **Where the logs are** below). Common causes: SudoVDA not installed, Apollo path wrong in `appsettings.json`, or insufficient virtual displays.

**Where the logs are**
The service writes no log files — it logs to the **Windows Event Log**. Easiest way to read everything:

```powershell
.\scripts\show-logs.ps1
```

Or directly:

```powershell
Get-WinEvent -FilterHashtable @{LogName='Application'; ProviderName='MultiSeat.Service'} -MaxEvents 50
```

`C:\ProgramData\MultiSeat\logs\` is **not** the service log. It receives only `audio-helper.log`, and only after a seat has run — an empty folder there is normal. Per-seat Apollo logs are under `C:\ProgramData\MultiSeat\apollo\<account>\apollo.log`.

**Controller input not isolated between seats**
Controller isolation is handled by HidHide, not the InputHook DLL. Ensure HidHide is installed and the service has been restarted since. Note that by default Apollo forwards the Moonlight client's controller into the seat natively (`EnableViGEmController` is off), so the dashboard shows the seat's Controller service as **Native** — XInput→seat assignment only applies when `EnableViGEmController` is on.

**Keyboard/mouse not isolated between seats**
`EnableKeyboardMouseIsolation` is off by default, and turning it on currently does nothing: the low-level hooks are installed from the service process in Session 0, where `GetForegroundWindow()` returns NULL, so the filter always passes the event through. There is also no cross-session bleed to prevent in the RDP-loopback design — physical input goes to the console session, and Moonlight input is injected inside the seat session. Making this meaningful requires re-architecting the hook to run inside the seat session; a missing `MultiSeatInputHook.dll` is therefore harmless.

**RDPWrap shows "Not supported" after a Windows update**
Re-run `prerequisites\install-prerequisites.ps1` — it will fetch the latest `rdpwrap.ini` automatically.

**Multiple VB-CABLE devices needed** (`SharedHost` audio only)
Under `SharedHost`, each seat requires one VB-CABLE. The default `PerSession` mode needs none. After installing the first one via the prerequisites script, run `VBCABLE_Setup_x64.exe` manually for each additional seat (found in the extracted `VBCABLE_Driver_Pack45.zip`).

---

## A Note from the Author

MultiSeat started as a personal project — I built it because I wanted to run multiple game streaming sessions on one machine for myself and couldn't find anything that did exactly what I needed. I never expected others to find it useful, so I'm genuinely glad if it's working for you too.

Since I use this daily, it gets real-world testing every day. When something breaks I feel it immediately, so bugs tend to get fixed fast. If you run into an issue, open a GitHub issue and I'll take a look — no promises on timelines, but if it's something I can reproduce it'll get fixed.

Thanks for trying it out.

---

## License

MIT — see [LICENSE](LICENSE) for details.

---

## Support

If you find this project useful, consider sending a tip:

**Bitcoin:** `12uGJ1YBFZGprhw9JrVSEEjEWkAHLaaaMU`
