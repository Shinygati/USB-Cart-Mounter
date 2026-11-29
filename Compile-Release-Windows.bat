@echo off
setlocal
pushd "%~dp0"
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0patcher\Start-ReleaseBuild.ps1" %*
set "USBCART_BUILD_EXIT=%ERRORLEVEL%"
popd
exit /b %USBCART_BUILD_EXIT%
