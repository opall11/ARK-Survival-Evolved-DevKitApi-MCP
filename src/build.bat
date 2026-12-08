@echo off
rem Build DevKitApi v0 - MSVC 14.44 (VS2022 toolset v143, shipped with VS 2026), x64, /MD, C++17, PDB.
rem Output : ..\build\UE4Editor-DevKitApi.dll (+ .pdb), next to this src folder
setlocal
set SRC=%~dp0
set OUT=%~dp0..\build
if not exist "%OUT%" mkdir "%OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64 -vcvars_ver=14.44 >nul
if errorlevel 1 ( echo vcvarsall KO & exit /b 1 )
echo [cl] %_VCVARS_VER% / toolset:
cl 2>&1 | findstr /i "Version"
pushd "%OUT%"
rc /nologo /fo DevKitApi.res "%SRC%DevKitApi.rc" || ( popd & exit /b 1 )
rem /MT (static CRT), not /MD: the DevKit ships an old MSVCP140.dll 14.16 (VS2017) in
rem Projects\ShooterGame\Binaries\Win64, which the loader picks first -> crash 0xC0000005 in MSVCP140
rem with a 14.44 binary (observed on 2026-09-03). With /MT the DLL no longer imports any VC runtime.
rem Engine spy (2026-11-22): assembly entry thunks (ml64) + Detours 4.0.1 (third_party, static lib without VC runtime).
rem /INCREMENTAL:NO is MANDATORY: the thunk addresses are computed (nspy_stubs + 10*n), no linker jump table.
set DET=%~dp0..\third_party\Detours.4.0.1
ml64 /nologo /c /Fo"%OUT%\DevKitApi_NativeStubs.obj" "%SRC%DevKitApi_NativeStubs.asm" || ( popd & exit /b 1 )
cl /nologo /W4 /O2 /MT /EHsc /std:c++17 /Zi /DUNICODE /D_UNICODE /DWIN32 /D_WINDOWS /D_WIN32_WINNT=0x0601 /I"%DET%" ^
   /Fo"%OUT%\\" /Fd"%OUT%\DevKitApi_obj.pdb" /c "%SRC%DevKitApi.cpp" || ( popd & exit /b 1 )
rem /PDBALTPATH:%%_PDB%%: the DLL keeps only the .pdb NAME, not the full path of the build folder (privacy).
link /nologo /DLL /MACHINE:X64 /DEBUG:FULL /INCREMENTAL:NO /OPT:REF /OPT:ICF /PDBALTPATH:%%_PDB%% ^
   /OUT:"%OUT%\UE4Editor-DevKitApi.dll" /PDB:"%OUT%\UE4Editor-DevKitApi.pdb" /IMPLIB:"%OUT%\UE4Editor-DevKitApi.lib" ^
   "%OUT%\DevKitApi.obj" "%OUT%\DevKitApi_NativeStubs.obj" "%OUT%\DevKitApi.res" "%DET%\detours.lib" ws2_32.lib user32.lib kernel32.lib || ( popd & exit /b 1 )
popd
echo.
echo BUILD OK : %OUT%\UE4Editor-DevKitApi.dll
dir "%OUT%\UE4Editor-DevKitApi.dll" "%OUT%\UE4Editor-DevKitApi.pdb" | findstr /i "DevKitApi"
endlocal
