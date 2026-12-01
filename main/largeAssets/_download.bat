@echo off

REM Set Folder here (Start with "/team-folders/BigJuicyAssets/")
set Folder="/team-folders/BigJuicyAssets/_XXXXXX_G8_Template_largeAssets" 

set /p Password=Enter password: 
python _download.py %Folder% %Password%
pause