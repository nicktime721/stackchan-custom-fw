@echo off
chcp 65001 >nul
setlocal

echo ==============================================================
echo   StackChan 自定义大脸皮肤固件 安全烧录脚本（绝不动 NVS 分区）
echo ==============================================================
echo.
echo [安全说明] 本脚本只烧录：
echo   - 0x20000  ^<- stack-chan.bin       (主程序 ota_0)
echo   - 0xA00000 ^<- generated_assets.bin (4MB 皮肤与字体资产)
echo   绝不触碰 0x9000 NVS（你的 Wi-Fi / 飞牛 OTA / 舵机零点全保留）！
echo.

if not exist "%~dp0stack-chan.bin" (
  echo [错误] 当前目录缺少 stack-chan.bin，请先解压 GitHub Actions 下载的固件包。
  pause
  exit /b 1
)
if not exist "%~dp0generated_assets.bin" (
  echo [错误] 当前目录缺少 generated_assets.bin，请先解压 GitHub Actions 下载的固件包。
  pause
  exit /b 1
)

echo 请用 Type-C 线连接机器人【底座 Type-C 口】，长按复位键 3 秒至绿灯松开进入下载模式。
echo.
set /p PORT=请输入设备管理器中的串口号（例如 COM5）：
if "%PORT%"=="" (
  echo 未输入串口号，已取消。
  pause
  exit /b 1
)

echo.
echo 即将烧录到 %PORT% ...
python -m esptool --chip esp32s3 --port %PORT% --baud 921600 write-flash 0x20000 "%~dp0stack-chan.bin" 0xA00000 "%~dp0generated_assets.bin"
if errorlevel 1 (
  echo.
  echo [失败] 烧录出错，请确认串口号正确、没有串口监视器占用、且已长按复位键进下载模式。
  pause
  exit /b 1
)

echo.
echo [完成] 烧录成功！请短按复位键重启机器人即可看到新大脸皮肤与状态胶囊。
pause
