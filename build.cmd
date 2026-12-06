@echo off
setlocal
cd /d "%~dp0" || exit /b 1
if not defined VCToolsInstallDir (
    echo Run build.cmd from an x64 Native Tools Command Prompt. 1>&2
    exit /b 1
)
if defined VSCMD_ARG_TGT_ARCH if /i not "%VSCMD_ARG_TGT_ARCH%"=="x64" (
    echo The active Visual Studio target must be x64. 1>&2
    exit /b 1
)
if not "%CD: =%"=="%CD%" (
    echo EDK II requires a checkout path without spaces. 1>&2
    exit /b 1
)
for %%I in (git.exe python.exe cmake.exe ninja.exe nasm.exe) do (
    if "%%~$PATH:I"=="" (
        echo Missing %%I on PATH. 1>&2
        exit /b 1
    )
)
python source\prepare.py || exit /b 1

for %%I in (nasm.exe) do set "NASM_PREFIX=%%~dp$PATH:I"
set "WORKSPACE=%CD%\edk2"
set "PACKAGES_PATH=%CD%\edk2-libc"
set "EDK_TOOLS_PATH=%WORKSPACE%\BaseTools"
set "EDK_TOOLS_BIN=%CD%\edk2-BaseTools-win32"
set "VS2022_PREFIX=%VCToolsInstallDir%"
set "PYTHON_COMMAND=python"
cd /d "%WORKSPACE%" || exit /b 1
call edksetup.bat || exit /b 1
python BaseTools\Source\Python\build\build.py -p AppPkg/AppPkg.dsc -m AppPkg/Applications/Main/Main.inf -a X64 -b RELEASE -t VS2022 || exit /b 1
cd /d "%~dp0" || exit /b 1

cmake -S source/native -B fwgs-uefi -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build fwgs-uefi || exit /b 1
python source\native\link_native.py --msvc "%VCToolsInstallDir%bin\Hostx64\x64" || exit /b 1
exit /b 0
