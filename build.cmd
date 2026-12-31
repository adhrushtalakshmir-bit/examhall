@echo off
cd /d "%~dp0"
where gcc >nul 2>nul
if %errorlevel%==0 goto gcc
where clang >nul 2>nul
if %errorlevel%==0 goto clang
where zig >nul 2>nul
if %errorlevel%==0 goto zig
where cl >nul 2>nul
if %errorlevel%==0 goto cl
echo Install a C compiler or use a Visual Studio Developer Command Prompt.
exit /b 1
:gcc
gcc -std=c11 -O2 backend.c -o examhall.exe -lws2_32
exit /b %errorlevel%
:clang
clang -std=c11 -O2 backend.c -o examhall.exe -lws2_32
exit /b %errorlevel%
:zig
zig cc -O2 backend.c -o examhall.exe -lws2_32
exit /b %errorlevel%
:cl
cl /nologo /O2 /std:c11 backend.c /Fe:examhall.exe /link ws2_32.lib
exit /b %errorlevel%
