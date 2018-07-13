@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d %~dp0
if not exist out mkdir out
cl /nologo /W4 /O2 /GS- /Zi /c schedstress.c /Foout\schedstress.obj /Fdout\schedstress.pdb || exit /b 1
link /nologo /DEBUG /NODEFAULTLIB /ENTRY:SsEntry /SUBSYSTEM:WINDOWS out\schedstress.obj kernel32.lib user32.lib gdi32.lib ntdll.lib /OUT:out\schedstress.exe /PDB:out\schedstress.pdb || exit /b 1
