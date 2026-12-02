# FaceLock 2.0 - face sign-in for the real Windows 10/11 sign-in screen

FaceLock adds a **Face Unlock** tile to the Windows sign-in / unlock screen using a normal webcam (built for the
HP Wide Vision HD RGB camera). It scans automatically, signs you in without another click, then **stops the camera
and does nothing else**: no background monitoring, no walk-away locking. Your PIN, password and Windows Hello
stay available. Everything works offline.

![logo](assets/logo.png)

## Status: what is done and what is not
| | |
|---|---|
| **Implemented (source complete)** | Credential Provider DLL, sign-in helper, management app with enrollment animation, CNG/TPM credential sealing, liveness challenge, lighting normalisation, lock-out, installer/uninstaller, recovery scripts, GitHub Actions workflow, build script, tests, docs |
| **Verified in the authoring environment (Linux)** | 204 logic checks incl. simulated photo/video/impostor attacks; lighting/anti-spoof image tests; mutation checks; MinGW type-check of every Windows file; workflow YAML validation |
| **NOT yet verified** | MSVC build, real-model accuracy numbers, Windows self-test, installer build/smoke test (all run in the GitHub workflow), and **all real Windows sign-in behaviour with a real camera** - see [docs/TESTING.md](docs/TESTING.md). No claim is made that the installer or Windows authentication has been tested until you (or the workflow) have run them |

## Get `FaceLock-Setup.exe` (no development tools needed on your PC)
1. Create a free GitHub account, then a new **private** repository.
2. Upload the contents of this folder (the `.github` folder must come along) - e.g. *Add file -> Upload files*,
   or `git init && git add . && git commit -m init && git push`.
3. Open the repository's **Actions** tab -> **Build FaceLock installer** -> **Run workflow**
   (it also starts automatically on every push). The first run takes ~30-40 minutes (it compiles OpenCV);
   later runs take a few minutes because the build is cached.
4. When the run turns green, open it and download the **FaceLock-Setup** artifact. It contains
   `FaceLock-Setup.exe` and `FaceLock-Setup.exe.sha256`.
5. Check the file: `Get-FileHash .\FaceLock-Setup.exe -Algorithm SHA256` must equal the value in the `.sha256` file.
6. To publish a release instead, push a tag such as `v2.0.0`; the installer is attached to the GitHub Release.

What the workflow does: sets up MSVC, downloads the AI models and **verifies their pinned SHA-256**, installs
OpenCV through vcpkg, compiles all native components, runs the automated tests, builds the installer with
Inno Setup, performs a silent install -> verify -> recovery-script -> uninstall -> verify-clean smoke test,
writes the SHA-256 checksum, and uploads everything.

> The installer is **unsigned** unless you sign it. Windows SmartScreen will warn ("unrecognized app");
> that is expected for a self-built file. To sign locally use `.\build.ps1 -SignThumbprint <cert-thumbprint>`.

## Build locally (optional)
    .\build.ps1                # installs missing Git, CMake, VS C++ Build Tools and Inno Setup via winget,
                               # fetches vcpkg + OpenCV + verified models, builds, tests, packages
    .\build.ps1 -NoInstall     # never install tools; just report what is missing
    .\build.ps1 -SkipTests -SkipInstaller
Result: `dist\FaceLock-Setup.exe` and `dist\FaceLock-Setup.exe.sha256`. Portable logic tests also run on Linux:
`./scripts/get_models.sh && cmake -S . -B build && cmake --build build && ctest --test-dir build`.

## Using FaceLock
Start menu -> **FaceLock** (asks for administrator rights because it manages credentials).
* **Register Face** - confirm your Windows password, then slowly move your head in a circle; the ring fills as you go.
* **Improve Recognition** - verifies it's you first, then adds samples for new angles/lighting. Do this where you usually sign in.
* **Test Face Sign-in** - runs the exact sign-in check without signing out. Use it to tune before relying on the lock screen.
* **Remove Face** - deletes face data and the stored credential.
* **Enable / Disable Face Sign-in** - show or hide the tile on the sign-in screen.
* **Security** - *High* (random head-turn challenge, default), *Balanced* (challenge only if something looks off), *Quick* (none; weakest).
Light and dark mode follow Windows.

## Architecture
    src/core      portable C++17: types, config, lock-out, liveness geometry, sign-in + enrollment state machines,
                  image quality/anti-spoof, YuNet+SFace engine, camera runners     (unit tested on Linux and Windows)
    src/win       DPAPI templates, LSA secrets, CNG/TPM credential sealing, ACLs, settings
    src/provider  FaceLockProvider.dll  - the Credential Provider loaded by LogonUI
    src/auth      FaceLockAuth.exe      - runs only during a sign-in scan, then exits
    src/app       FaceLock.exe          - the management app and the installer's command-line helper
    installer     Inno Setup script + recovery scripts      assets  logo, icon (generate_assets.py)
    models        pinned SHA-256 lock file                  docs    SECURITY.md, RECOVERY.md, TESTING.md

## Read before you rely on it
* A standard RGB webcam can't match Windows Hello's infrared hardware. See **[docs/SECURITY.md](docs/SECURITY.md)** for
  the threat model and honest limits (simulated video-replay success was ~15 %; live deepfakes and 3-D masks are not stopped).
* Know the way out: **[docs/RECOVERY.md](docs/RECOVERY.md)** (Safe Mode and offline repair). Test in a VM or on a spare PC first.
* Third-party components: OpenCV (Apache-2.0), YuNet and SFace models from OpenCV Zoo (MIT / Apache-2.0 licences of the
  respective projects). The logo is original to this project.
