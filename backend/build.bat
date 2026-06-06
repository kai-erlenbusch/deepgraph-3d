@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cd /d D:\exploratory\duckdb-extension\deepgraph-3d\backend
cmake -B build -S .
cmake --build build --config Release
