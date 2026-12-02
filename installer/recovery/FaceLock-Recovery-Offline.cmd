@echo off
rem ============================================================================
rem  FaceLock OFFLINE recovery - for when you cannot reach the desktop at all.
rem  Boot from Windows Recovery (Troubleshoot > Advanced options > Command Prompt)
rem  or Windows installation media (Shift+F10), then run:
rem        FaceLock-Recovery-Offline.cmd D:
rem  where D: is the drive that contains your Windows folder (find it with: dir C:\Windows).
rem ============================================================================
if "%~1"=="" (echo Usage: %~nx0 ^<drive-letter-with-Windows^>   e.g. %~nx0 D: & exit /b 1)
set DRV=%~1
if not exist "%DRV%\Windows\System32\config\SOFTWARE" (echo No Windows installation found on %DRV% & exit /b 1)
set GUID={7E3B1A52-4C0D-4D88-9B6F-2A1E5C9D0F31}
reg load HKLM\FLOFF "%DRV%\Windows\System32\config\SOFTWARE" >nul || (echo Could not load the offline registry. & exit /b 1)
reg delete "HKLM\FLOFF\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\%GUID%" /f >nul 2>&1
reg add "HKLM\FLOFF\FaceLock" /v Enabled /t REG_DWORD /d 0 /f >nul
reg unload HKLM\FLOFF >nul
echo Done. FaceLock no longer loads at sign-in. Restart and sign in with your PIN or password.
exit /b 0
