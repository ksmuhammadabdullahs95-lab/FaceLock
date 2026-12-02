# FaceLock recovery guide

FaceLock never removes your normal sign-in options. If the Face Unlock tile misbehaves, work through these steps in order.

## A. You can still reach the sign-in screen
Click **Sign-in options** (or pick the PIN / password tile). Selecting another tile stops the camera at once.

## B. You are signed in
* Open **FaceLock -> Disable Face Sign-in** (the tile disappears at the next sign-in), or
* Run, as Administrator: `"C:\Program Files\FaceLock\recovery\FaceLock-Recovery.cmd"`
* To remove everything: **Settings -> Apps -> FaceLock -> Uninstall**. This deletes face data, the stored
  credential and the protection key.

## C. The sign-in screen is broken (black screen, loops, tile crashes)
1. Restart and boot **Safe Mode** (hold Shift while clicking Restart -> Troubleshoot -> Advanced options ->
   Startup Settings -> Restart -> press 4 or 5). Third-party credential providers do **not** load in Safe Mode.
2. Sign in with your PIN or password, then run option B.

## D. You cannot reach any desktop (offline repair)
1. Boot Windows Recovery (Shift + Restart, or installation media -> Repair your computer).
   Troubleshoot -> Advanced options -> **Command Prompt**.
2. Find your Windows drive: `dir C:\Windows`, `dir D:\Windows` ... (letters differ in recovery).
3. Run the script (copy it to a USB stick beforehand, or retype the 5 commands below):

       FaceLock-Recovery-Offline.cmd D:

   Manual equivalent (replace D:):

       reg load HKLM\FLOFF D:\Windows\System32\config\SOFTWARE
       reg delete "HKLM\FLOFF\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\{7E3B1A52-4C0D-4D88-9B6F-2A1E5C9D0F31}" /f
       reg add "HKLM\FLOFF\FaceLock" /v Enabled /t REG_DWORD /d 0 /f
       reg unload HKLM\FLOFF
4. Restart. Use your PIN / password. Windows System Restore ("Before FaceLock") is also available.

## E. Other situations
| Symptom | What to do |
|---|---|
| "Camera unavailable" | Windows Settings -> Privacy & security -> Camera: allow *desktop apps*; close other apps using the camera; try `camera_index=1` in `%ProgramData%\FaceLock\config.ini` (as admin) |
| Face not recognized in dim light | FaceLock -> **Improve Recognition**, repeated in the lighting where you sign in |
| "Paused after failed attempts" | Wait (up to 5 min, longer after repeats) or sign in with PIN/password |
| "Windows did not accept the saved password" | You changed your password. Sign in normally, then **Re-register Face** |
| Head-turn prompt is annoying | FaceLock -> Security -> **Balanced** (challenge only when passive checks look suspicious). Quick mode removes it but weakens protection against photos/videos |
| Everything to be wiped | Uninstall FaceLock; or run `FaceLock.exe --purge` as administrator |
