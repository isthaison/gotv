@echo off
setlocal enabledelayedexpansion
set "ROOT=%~dp0"
for /f "usebackq delims=" %%v in ("%ROOT%..\..\..\VERSION") do set "VER=%%v"
set "VER=!VER: =!"
if "!VER!"=="" set "VER=0.9.34"
echo ============================================================
echo   Submitting GoTV !VER! to Windows Package Manager (Winget)
echo ============================================================
echo.
echo Validating local manifests...
winget validate --manifest "%ROOT%isthaison\GoTV\!VER!"
if errorlevel 1 (
    echo [ERROR] Manifest validation failed!
    exit /b 1
)

echo.
echo Submitting Pull Request to microsoft/winget-pkgs via wingetcreate...
echo (If prompted, please authenticate with your GitHub account)
wingetcreate.exe submit -p "New package: isthaison.GoTV version !VER!" "%ROOT%isthaison\GoTV\!VER!"
if errorlevel 1 (
    echo [WARNING] Direct submission failed or was cancelled.
    echo You can also create a PR manually from the files in:
    echo   %ROOT%isthaison\GoTV\!VER!
    exit /b %ERRORLEVEL%
)

echo [SUCCESS] Submitted successfully!
exit /b 0
