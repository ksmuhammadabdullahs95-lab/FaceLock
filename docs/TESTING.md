# Test status and Windows runtime checklist

## Automated (run by `ctest` and by GitHub Actions)
| Test | Covers | Where it runs |
|---|---|---|
| `core_logic` (204 checks) | config clamping, cosine/best-match, lock-out back-off, pose geometry (photo vs 3-D head, roll invariance), sign-in session: live person passes, **photo / replayed video / left-only video / impostor / identity swap / no face / passive veto / crowded & distant faces** are handled, enrollment circle, improve-mode impostor rejection | Linux + Windows |
| `vision_and_models` | lighting normalisation on dark/over-exposed frames, passive anti-spoof heuristics (grey print, glare, moire, dark-but-real), and - when the pinned models are present - real YuNet/SFace detection, landmark order, self-match, different-person rejection, lighting robustness | Linux + Windows |
| `windows_selftest` | CNG seal/unseal round trip, account binding, randomisation, DPAPI, folder ACL, template round trip, models load, webcam opens (warn only) | Windows (elevated) |
| Installer smoke test (CI step) | silent install -> files present, provider registered -> recovery script unhooks it -> silent uninstall -> provider, data folder and registry removed | Windows CI |

## What has been executed so far
* Done in the authoring environment (Linux): `core_logic` and the model-free part of `vision_and_models`
  (all passing), mutation checks proving the tests fail when liveness/identity checks are broken, syntax/type
  checking of every Windows source file with a MinGW cross compiler, YAML validation of the workflow.
* **Not executed anywhere yet** (needs the Windows build): compiling with MSVC/vcpkg OpenCV, the real-model tests,
  `windows_selftest`, the installer build and smoke test, and everything below.

## Manual Windows runtime checklist (pending - please run on a VM or spare PC first)
- [ ] Install `FaceLock-Setup.exe` (note the restore point is created).
- [ ] Open FaceLock, **Register Face** (password check, circle animation completes, "Face registered").
- [ ] **Test Face Sign-in** succeeds in normal light; fails when someone else tries; fails with a photo on a phone.
- [ ] Lock (Win+L): Face Unlock tile appears selected, scans by itself, completes the head-turn prompts, signs in with no click.
- [ ] Restart and sign in from a cold boot at the full sign-in screen.
- [ ] Camera light turns **off** right after sign-in (Task Manager: no FaceLockAuth.exe running).
- [ ] Choose PIN/password tile while scanning -> scan stops, PIN/password works.
- [ ] Cover the camera / unplug webcam -> friendly message, PIN/password works.
- [ ] 5 wrong scans -> pause message; recovers after the pause.
- [ ] Change the Windows password -> face sign-in shows the "re-register" message; PIN/password works.
- [ ] Dim room and backlit window: try **Improve Recognition**.
- [ ] Disable Face Sign-in -> tile gone after lock; Enable -> back.
- [ ] Remove Face -> tile gone; templates and secret deleted.
- [ ] Safe Mode: normal sign-in works.
- [ ] Uninstall: provider unregistered, `%ProgramData%\FaceLock` gone; restart prompt handled.
- [ ] HP Wide Vision HD (built-in RGB camera) specifically: `camera_index`, frame rate, start-up time.
- [ ] Tune `threshold`, `challenge_steps` and head-turn sensitivity from real results; report findings.
