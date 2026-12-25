@echo off
rem The command. tw-apkloader.exe in the folder above opens the window and can't write to the Command Prompt.
"%~dp0..\runtime\bin\java.exe" -cp "%~dp0..\app\*" io.github.wmehanna.twapkloader.cli.Main %*
