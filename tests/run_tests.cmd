@echo off
setlocal
if not defined VCINSTALLDIR call "D:\develop\vs2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
cl /nologo /utf-8 /std:c11 /W3 /TC /I..\applications test_pet.c ..\applications\pet_core.c ..\applications\nailong.c ..\applications\pet_motion.c ..\applications\pet_record.c ..\applications\pet_lights.c /Fo:build\ /Fe:build\test_pet.exe
if errorlevel 1 exit /b 1
build\test_pet.exe
if not "%ERRORLEVEL%"=="0" exit /b %ERRORLEVEL%
cl /nologo /utf-8 /std:c11 /W4 /WX /TC /I..\applications test_remote.c /Fo:build\ /Fe:build\test_remote.exe
if errorlevel 1 exit /b 1
build\test_remote.exe
if not "%ERRORLEVEL%"=="0" exit /b %ERRORLEVEL%
cl /nologo /utf-8 /std:c11 /W4 /WX /TC /D_CRT_SECURE_NO_WARNINGS /I..\applications test_frog_audio.c ..\applications\frog_audio.c ..\applications\frog_laugh_asset.c /Fo:build\ /Fe:build\test_frog_audio.exe
if errorlevel 1 exit /b 1
build\test_frog_audio.exe
if not "%ERRORLEVEL%"=="0" exit /b %ERRORLEVEL%
cl /nologo /utf-8 /std:c11 /W4 /WX /TC /D_CRT_SECURE_NO_WARNINGS /I..\applications test_pet_http.c ..\applications\pet_http.c /Fo:build\ /Fe:build\test_pet_http.exe
if errorlevel 1 exit /b 1
build\test_pet_http.exe
if not "%ERRORLEVEL%"=="0" exit /b %ERRORLEVEL%
cl /nologo /utf-8 /std:c11 /W3 /TC /D_CRT_SECURE_NO_WARNINGS /I..\applications /I..\packages\bearssl\inc /I..\packages\bearssl\src test_pet_latency.c ..\applications\pet_tts_ws.c ..\applications\pet_voice_trim.c ..\packages\bearssl\src\hash\sha1.c ..\packages\bearssl\src\codec\dec32be.c ..\packages\bearssl\src\codec\enc32be.c /Fo:build\ /Fe:build\test_pet_latency.exe
if errorlevel 1 exit /b 1
build\test_pet_latency.exe
if not "%ERRORLEVEL%"=="0" exit /b %ERRORLEVEL%
cl /nologo /utf-8 /std:c11 /W3 /TC /D_CRT_SECURE_NO_WARNINGS /I..\applications render_preview.c ..\applications\pet_core.c ..\applications\nailong.c ..\applications\pet_ui.c ..\applications\pet_assets.c ..\applications\nailong_assets.c /Fo:build\ /Fe:build\render_preview.exe
if errorlevel 1 exit /b 1
build\render_preview.exe
exit /b %ERRORLEVEL%
