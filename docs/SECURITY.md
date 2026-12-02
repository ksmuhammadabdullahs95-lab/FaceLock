# FaceLock security model

This document describes what FaceLock protects, how, and - just as important - what it does **not** protect.

## 1. How a sign-in works
1. The Windows sign-in screen shows a **Face Unlock** tile (a standard Credential Provider; it is *not* a filter,
   so PIN, password and Windows Hello tiles stay available).
2. Selecting the tile starts `FaceLockAuth.exe`, which opens the webcam and runs:
   * **Identity**: YuNet face detection + SFace embedding, compared with your enrolled templates
     (cosine similarity >= 0.45 on 3 consecutive frontal frames; threshold cannot be configured below 0.35).
   * **Liveness** (default *High*): a random 2-step head-movement challenge ("turn left", "tilt up", ...).
     The face must keep matching while it moves.
3. The helper **exits and releases the camera** as soon as it has a verdict. Only then does the provider
   decrypt your saved credential and hand it to Windows (`LsaLogonUser` via the normal Negotiate package).
4. Nothing keeps running after sign-in: no service, no scheduled task, no presence detection, no auto-lock.
   Anyone can use the PC normally after it is unlocked.

## 2. What is stored, and where
| Data | Where | Protection |
|---|---|---|
| Face templates (128-float embeddings, no images) | `%ProgramData%\FaceLock\templates\<SID>.dat` | DPAPI (machine scope) + folder ACL: **SYSTEM and Administrators only** |
| Windows password | LSA secret `FaceLock_<SID>` | stored only as **AES-256-GCM ciphertext** bound to your SID; the AES key is wrapped with a **non-exportable RSA machine key** (TPM-backed *Microsoft Platform Crypto Provider* when a TPM is present, otherwise the *Microsoft Software Key Storage Provider*). No plaintext password is ever written to disk or the registry |
| Settings / lock-out counter / short event log | `%ProgramData%\FaceLock\` | same ACL; the log holds event codes only |
| Camera images | **never stored, logged or transmitted** | processed in memory frame by frame |

Everything works offline. FaceLock makes no network connections at runtime.

## 3. Hardening already in place
* Face-unlock **pauses after 5 failed scans** (doubling up to 1 hour) and the counter is stored in the admin-only folder.
* The identity threshold has a hard floor; a tampered config cannot make matching looser than 0.35.
* A verified scan is **single-use and expires after 10 seconds** (no stale auto-sign-in).
* Selecting another tile (PIN/password) **cancels the scan and releases the camera immediately**.
* Remote Desktop sessions never show the tile. Safe Mode never loads third-party credential providers.
* Builds use `/guard:cf`, ASLR/DEP, static CRT; models are verified against pinned SHA-256 values.
* Windows protections are untouched: UAC, Defender, BitLocker, Secure Boot, Credential Guard, LSA protection and
  account-lockout policy are neither changed nor weakened. (The provider runs inside LogonUI, not LSASS.)

## 4. Limitations - please read
* **A normal RGB webcam is not a Windows Hello camera.** There is no infrared or depth sensor, so FaceLock can
  not be as strong as Windows Hello for Business. Treat it as a convenience feature.
* **Liveness is software-only.** The head-movement challenge defeats photos, printed faces and *pre-recorded*
  video that cannot react to random prompts. In our simulated attack test, a replayed video that performs
  left/right/up/down in a fixed loop got through in about **15 % of 40 runs** (it can get lucky when the random
  prompts happen to match its loop). Those numbers come from synthetic data, not real attackers.
  It does **not** stop: a live person being puppeted with real-time face-swap/deepfake software, a 3-D mask,
  a close relative or identical twin who resembles you, or someone holding your head in front of the camera
  while you are asleep or coerced.
* Single-frame "passive" checks (grey prints, strong glare, screen moire) are heuristics that add weak extra
  evidence; they were only tested on synthetic images.
* Switching *Security* to **Balanced** or **Quick** reduces or removes the head-movement challenge. Quick mode
  must not be used where photos/videos of you are easy to obtain.
* Anyone who obtains **SYSTEM** rights on the running machine can call the key and recover the saved password
  (the same is true of Windows auto-logon). With a **TPM-backed** key an offline attacker with your disk cannot
  unwrap it; without a TPM the software key can be recovered from a disk image, so **use BitLocker**.
* If you change your Windows password, face sign-in fails safely ("Windows did not accept the saved password");
  sign in with your PIN/password and run *Re-register Face*.
* Windows setting *"Require Windows Hello sign-in for Microsoft accounts"* can hide password-based sign-in
  options; turn it off if the Face Unlock tile does not complete the sign-in.
* Unsigned binaries may be blocked by SmartScreen, Smart App Control or WDAC. Sign your build (see README).

## 5. Reporting problems
Please open an issue with `%ProgramData%\FaceLock\facelock.log` (contains no images or secrets).
