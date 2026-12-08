@echo off
setlocal
cd /d "%~dp0"

for %%D in (build build-msvc build-mingw build-step2 .vs) do (
    if exist "%%D" rmdir /s /q "%%D"
)

del /q "*.obj" 2>nul
del /q "*.o" 2>nul
del /q "*.pdb" 2>nul
del /q "*.ilk" 2>nul
del /q "*.exp" 2>nul
del /q "*.lib" 2>nul
del /q "CMakeCache.txt" 2>nul
del /q "cmake_install.cmake" 2>nul
del /q "Makefile" 2>nul

echo Clean finished. Final EXE files were not deleted.
exit /b 0
