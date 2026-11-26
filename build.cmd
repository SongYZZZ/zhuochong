@echo off
setlocal
if not defined RTT_STUDIO_HOME set "RTT_STUDIO_HOME=D:\RT-ThreadStudio"
"%RTT_STUDIO_HOME%\platform\env_released\env-new\tools\python-3.11.9-amd64\python.exe" -X utf8 "%~dp0tools\build.py" %*
set "BUILD_RESULT=%ERRORLEVEL%"
echo Build exit code: %BUILD_RESULT%
pause
exit /b %BUILD_RESULT%
