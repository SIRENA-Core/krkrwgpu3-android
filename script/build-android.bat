@echo off

cd android

echo [1/1] Building Release AAR (legacy A/B SDK)...
call gradlew.bat :sdk:assembleRelease
echo[
