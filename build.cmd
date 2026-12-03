@echo off
setlocal
set "tool_dir=%~dp0"
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" (
    echo Visual Studio Installer's vswhere.exe was not found.>&2
    exit /b 1
)
for /f "usebackq delims=" %%I in (`"%vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vs_root=%%I"
if not defined vs_root (
    echo Visual Studio with the x64 C++ toolchain was not found.>&2
    exit /b 1
)
call "%vs_root%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
set "dev_env=%tool_dir%..\head\DevEnv"
if not exist "%dev_env%\CUDA\v11.1\include\nvml.h" set "dev_env=%tool_dir%..\jx3_hd\head\DevEnv"
set "nvml=%GPU_CLOCK_NVML_INCLUDE%"
if not defined nvml set "nvml=%dev_env%\CUDA\v11.1\include"
set "nvapi_include=%GPU_CLOCK_NVAPI_INCLUDE%"
if not defined nvapi_include set "nvapi_include=%dev_env%\3rd_lib\nvapi-R510\Windows\x64\include"
set "nvapi_library=%GPU_CLOCK_NVAPI_LIBRARY%"
if not defined nvapi_library set "nvapi_library=%dev_env%\3rd_lib\nvapi-R510\Windows\x64\lib\all\nvapi64.lib"
set "adlx=%tool_dir%build\adlx-include"
if not exist "%nvml%\nvml.h" (
    echo nvml.h was not found. Set GPU_CLOCK_NVML_INCLUDE to the containing directory.>&2
    exit /b 1
)
if not exist "%nvapi_include%\nvapi.h" (
    echo nvapi.h was not found. Set GPU_CLOCK_NVAPI_INCLUDE to the containing directory.>&2
    exit /b 1
)
if not exist "%nvapi_library%" (
    echo nvapi64.lib was not found. Set GPU_CLOCK_NVAPI_LIBRARY to its full path.>&2
    exit /b 1
)
set "adlx_pin="
if exist "%adlx%\.sdk-pin" set /p adlx_pin=<"%adlx%\.sdk-pin"
if not "%adlx_pin%"=="32b5a740d42295c5dfe9026b9f52683da0f3af91" (
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%tool_dir%fetch-adlx.ps1"
    if errorlevel 1 exit /b 1
)
pushd "%tool_dir%build"
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /W4 /WX /O2 /MT /I"%nvml%" /I"%nvapi_include%" /external:I"%adlx%" /external:W0 "%tool_dir%gpu_clock.cpp" "%tool_dir%nvidia.cpp" "%tool_dir%amd.cpp" /link /out:gpu-clock.exe "%nvapi_library%" setupapi.lib advapi32.lib uuid.lib
set "build_result=%errorlevel%"
popd
exit /b %build_result%
