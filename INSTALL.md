# Install on Windows

## 1. Check the board

Compare the PCB markings with the [Elecrow drawings](https://github.com/Elecrow-RD/CrowPanel-Advance-7-HMI-ESP32-S3-AI-Powered-IPS-Touch-Screen-800x480). This guide targets the **Advance 7″ V1.5 ESP32-S3**, 800 × 480, GT911 touch, 16 MB flash and 8 MB octal PSRAM. Stop if the board differs. This target inherits V1.3 display settings and adds V1.5 J11 serial.

Have a Windows PC, USB-C data cable, reliable panel power, FAT32 microSD for jobs and the correct mating cable for both boards. The joystick and network are optional. Use a dedicated panel. Existing FluidTouch settings can conflict.

**Disconnect J11 and optional modules. Keep the machine powered down.** Only the display connects to the PC. The Genmitsu never receives this firmware.

## 2. Build the tagged source

In PowerShell install any missing prerequisites.

```powershell
winget install --id Git.Git -e
winget install --id Python.Python.3.11 -e --architecture x64
```

Open a new PowerShell window. Use a short writable path outside cloud folders. Allow several GB and internet access. No IDE or global PlatformIO install is required. Stop at any failed command. Check that Python prints 64.

```powershell
git --version
py -3.11 -c "import struct; print(struct.calcsize('P')*8)"
git clone --branch v0.1.0-preview.1 --depth 1 https://github.com/anienhuis/CrowCNC.git C:\CrowCNC
Set-Location C:\CrowCNC
py -3.11 -m venv .pio\fluidtouch-core\penv
$py = '.\.pio\fluidtouch-core\penv\Scripts\python.exe'
& $py -m pip install pioarduino==6.2.0 wheel uv esptool==5.1.0
& $py tools\build_fluidtouch.py
```

The first build downloads the framework and rebuilds libraries. Extraction may appear idle for several minutes. The script applies a Windows command-length workaround inside the local toolchain and may retry. Wait for **SUCCESS** for `crowpanel-grbl-bench`. Despite its name this is a real J11 sender.

```powershell
$image = '.\ports\fluidtouch\.pio\build-xip\crowpanel-grbl-bench\firmware.factory.bin'
Get-Item $image
```

## 3. Back up, then install over USB

Close serial monitors. Compare `[System.IO.Ports.SerialPort]::GetPortNames()` before and after connecting the **display**. Confirm the new port in Device Manager. In the same window replace COM7 with that port. Stop on any security warning, wrong chip, wrong capacity or backup error. This assumes a standard unencrypted development board.

```powershell
$port = 'COM7'
& $py -m esptool --chip esp32s3 --port $port flash-id
$backup = Join-Path $HOME ("CrowPanel-before-" + (Get-Date -Format yyyyMMdd-HHmmss) + ".bin")
& $py -m esptool --chip esp32s3 --port $port read-flash 0 0x1000000 $backup
Get-Item $backup
```

Require **16,777,216 bytes**. Keep this backup private and outside Git. It may contain old network settings.

The following first-install procedure **erases the entire display including existing settings**. Proceed only after verifying the backup and port. Never write the standalone `firmware.bin` at zero.

```powershell
& $py -m esptool --chip esp32s3 --port $port erase-flash
if ($LASTEXITCODE -eq 0) {
    & $py -m esptool --chip esp32s3 --port $port --baud 460800 write-flash 0x0 $image
}
```

Wait for successful verification. Reset the panel if needed. For later USB updates with identical partition layout back up again and use only the write command. Recheck settings. See [Espressif's guide](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/esptool/basic-commands.html).

## 4. Choose offline or Wi-Fi

On first boot tap **Work offline** for standalone use. No SD card is needed for setup.

For the dashboard, use an isolated trusted 2.4 GHz network. **Anyone with access could start motion, read files or delete them.** HTTP is unencrypted. Never expose this device to the internet or a shared network.

1. Join the `CrowCNC-…` network shown on the panel using its temporary password. Stay connected even without internet.
2. Type the displayed **http://** address in your browser. Open it manually even if no captive portal appears.
3. Enter your destination network name exactly and its 8–63 byte passphrase. Press **Connect panel**. The temporary network disappears. Read the result on screen.
4. Rejoin the destination network. Open [the dashboard](http://crowpanel.local/jobs) or the displayed IP followed by `/jobs`. Expect no machine connection with J11 unplugged.

The setup page looks like this on a phone. Enter network details only on the temporary setup network.

![Mobile Wi-Fi setup page showing blank network and passphrase fields](docs/images/setup.png)

Setup expires after five minutes. A successful connection saves settings in local device preferences. Treat physical access and backups as sensitive. On later boots tap **Wi-Fi setup** within four seconds to change networks, or **Forget and stay offline** to replace the profile. A failed replacement leaves the previous profile available on restart. Forgetting a profile does not securely erase flash.

## 5. Check the panel alone

Confirm orientation, touch response and disconnected status. Power down, insert a FAT32 card containing a known file and restart. Open **Files** to check the card. If anything looks wrong use [troubleshooting](TROUBLESHOOTING.md). Then proceed to [wiring and commissioning](USE.md).
