@echo off
setlocal EnableDelayedExpansion

cd /d "%~dp0"

where cl.exe >nul 2>&1
if errorlevel 1 (
    set "VCVARS="
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    if exist "!VSWHERE!" (
        for /f "usebackq delims=" %%I in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
            if exist "%%I\VC\Auxiliary\Build\vcvars64.bat" (
                set "VCVARS=%%I\VC\Auxiliary\Build\vcvars64.bat"
            )
        )
    )
    if not defined VCVARS (
        echo [ERROR] MSVC x64 toolchain ^(vcvars64.bat^) not found. Please install Visual Studio with C++ x64 build tools or run from an x64 Native Tools Command Prompt.
        exit /b 1
    )
    call "!VCVARS!" >nul
    if errorlevel 1 (
        echo [ERROR] Failed to initialize MSVC x64 environment.
        exit /b 1
    )
)

taskkill /F /IM LegacyMemMgr.exe >nul 2>&1

if not exist "obj" mkdir "obj"

echo [1/3] Compiling Win32 resources (app.rc)...
rc.exe /nologo /c65001 /fo "obj\app.res" "src\app.rc"
if errorlevel 1 exit /b 1

echo [2/3] Compiling C++ sources (MSVC x64 /O1 /Os /GL /MT)...
cl.exe /nologo /utf-8 /c /W4 /O1 /Os /GL /MT /GS- /EHs-c- /GR- /Gw /Gy ^
    /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DPSAPI_VERSION=2 /D_HAS_EXCEPTIONS=0 ^
    /I"src" ^
    /Fo"obj\\" ^
    "src\nt_engine.cpp" ^
    "src\ui_graphs.cpp" ^
    "src\alert_banner.cpp" ^
    "src\main_wnd.cpp"
if errorlevel 1 exit /b 1

echo [3/3] Linking single-file LegacyMemMgr.exe...
link.exe /nologo /SUBSYSTEM:WINDOWS /STACK:262144,65536 /LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO /MANIFEST:NO ^
    /OUT:"LegacyMemMgr.exe" ^
    "obj\nt_engine.obj" ^
    "obj\ui_graphs.obj" ^
    "obj\alert_banner.obj" ^
    "obj\main_wnd.obj" ^
    "obj\app.res" ^
    kernel32.lib user32.lib gdi32.lib comctl32.lib advapi32.lib shell32.lib
if errorlevel 1 exit /b 1

echo [OK] Built LegacyMemMgr.exe successfully.
for %%F in ("LegacyMemMgr.exe") do echo      Size: %%~zF bytes
endlocal
