@echo off
rem ============================================================================
rem  FaceLock emergency recovery - run from an ADMINISTRATOR Command Prompt
rem  (works in normal Windows or Safe Mode). It removes FaceLock from the sign-in
rem  screen and turns Face Sign-in off. Your PIN, password and Windows Hello are
rem  untouched. Afterwards you can uninstall FaceLock normally.
rem ============================================================================
net session >nul 2>&1 || (echo Please run this from an Administrator Command Prompt. & exit /b 1)
set GUID={7E3B1A52-4C0D-4D88-9B6F-2A1E5C9D0F31}
reg delete "HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Authentication\Credential Providers\%GUID%" /f >nul 2>&1
reg add "HKLM\SOFTWARE\FaceLock" /v Enabled /t REG_DWORD /d 0 /f >nul
echo FaceLock was removed from the sign-in screen and Face Sign-in is switched off.
echo Restart the PC. To remove saved face data and credentials, uninstall FaceLock from Settings ^> Apps.
exit /b 0
