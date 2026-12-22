# Fanmaster for STM32 Blue Pill

Fanmaster controls a four-wire PWM fan with an STM32F103C8T6. Use the buttons,
the SWD console or the web panel to set a duty cycle, hold a target RPM or
follow a three-point temperature curve. An ESP8266 running ESP-AT provides
Wi-Fi. The STM32 serves the web panel from a W25Q64 SPI flash chip.

## Build in VS Code

Open the repository root in VS Code. Install the STM32Cube extension and
CMake Tools, then let STM32Cube install the bundles declared in
[`.settings/`](.settings/). The presets use Ninja and ST Arm Clang.

1. Run **CMake: Select Configure Preset** and choose **Debug** or **Release**.
2. Run **CMake: Configure**, then **CMake: Build**. If the build directory was
   configured with another compiler, run **CMake: Delete Cache and Reconfigure**.
3. Find `fanmaster-bluepill.elf` for debugging and `fanmaster-bluepill.bin`
   for flashing in `build/Debug/` or `build/Release/`.

The [CubeMX project](fanmaster-bluepill.ioc) defines the pins and peripheral
clocks. The [application](App/) contains the controller, drivers and network
service. Adjust control limits and timing in [Config.h](App/Config.h).

## Build and flash from a terminal

Run the commands from the repository root. The STM32Cube extension provides
the `cube` launcher, which selects the project's installed tools. On Apple
silicon, if zsh cannot find the launcher, use the following session alias.

```zsh
cube_bins=( ~/.vscode/extensions/stmicroelectronics.stm32cube-ide-core-*/resources/binaries/darwin/aarch64/cube(Nom) )
alias cube="${cube_bins[1]}"
```

```sh
cube cmake --preset Release
cube cmake --build --preset Release
cube programmer -c port=SWD freq=1000 -d build/Release/fanmaster-bluepill.bin 0x08000000 -v -rst
```

For a debug build, replace `Release` with `Debug` in all three commands.
Connect the ST-Link to SWDIO, SWCLK and common ground. Keep **BOOT0 low**
so the board starts the application after reset.

The STM32F103C8 has 64 KiB of internal flash. The application starts at
`0x08000000`. The final two 1 KiB pages, starting at `0x0800F800`, alternate
between CRC-checked records of fan settings and Wi-Fi credentials. The
programming command above erases the application pages it writes. A mass
erase also clears both settings pages.

## Wiring

| Function | Blue Pill connection |
| --- | --- |
| Fan PWM | PB1, TIM3 channel 4, 25 kHz |
| Fan TACH | PB0, EXTI0 falling edge, external pull-up to 3.3 V, two pulses per revolution |
| Relay module | PA15, active high, initialized low |
| K1, K2, K3, K4 | PB15, PB14, PB13, PB12 respectively, active low with external pull-ups |
| ESP8266 AT input | PA2 (USART2 TX) to NodeMCU D7 (GPIO13) |
| ESP8266 AT output | PA3 (USART2 RX) from NodeMCU D8 (GPIO15) |
| SWD and LED | PA13 for SWDIO, PA14 for SWCLK, PC13 for the speed indicator |
| SSD1306 and SHT30 | PB6 for SCL, PB7 for SDA, 100 kHz, 7-bit addresses `0x3C` and `0x44` |
| W25Q64 | SPI1 at 9 MHz, PA4 for CS, PA5 for SCK, PA6 for MISO, PA7 for MOSI |

Use 3.3 V UART signals and a common ground between the two boards. Reserve
DMA1 channel 6 for USART2 reception and TIM2 for TACH timestamps when
regenerating the project in CubeMX. The application initializes both.

## Local controls and display

After reset, press any key to power on. The fan starts at full duty for one
second and then enters manual duty mode.

| Input | Action |
| --- | --- |
| K1 or K2 | Increase or decrease duty or target RPM |
| Hold K4 while pressing K1 or K2 | Adjust in smaller steps |
| K3 | Switch between duty and RPM control, or leave thermal mode |
| K4 + K3 | Toggle the onboard speed indicator |
| Hold K4 alone for 3 seconds | Turn the fan off |
| Hold K1 + K4 for half a second | Wake the fan after shutdown |

The OLED checks for changes every 100 ms and writes only the affected pixel
ranges. The status page shows measured speed, applied duty, control mode,
the station IP address or `not connected`, temperature and humidity.

The TACH interrupt timestamps falling edges with a 1 MHz TIM2 counter. RPM
uses the last two complete revolutions once available. The first estimate
takes one revolution. After one second without an edge, the display reads
zero. The feedback controller and SHT30 sampling run once per second.

## RTT console

Use an RTT-capable debugger on SWD channel 0. The control block is
`_SEGGER_RTT`. Send one command per line.

| Command | Action |
| --- | --- |
| `status`, `wifi` | Read fan telemetry or network and resource status |
| `power on`, `power off` | Switch fan power |
| `35`, `rpm 850` | Set manual duty to 35% or target speed to 850 RPM |
| `mode duty`, `mode rpm` | Select a fixed control mode |
| `thermal on`, `thermal off` | Enable the temperature curve or return to fixed control |
| `curve 250 35 400 65 800 90` | Set duty to 35%, 65% and 90% at 25, 40 and 80 °C |

Curve temperatures use tenths of a degree Celsius. Thermal mode requires a
fresh SHT30 reading. If the sensor fails, Fanmaster restores the previous
fixed mode. It saves fixed setpoints when leaving their mode and saves the
curve when it changes.

## Wi-Fi and web panel

Use an ESP8266 running [Espressif ESP-AT](https://docs.espressif.com/projects/esp-at/en/release-v2.3.0.0_esp8266/AT_Command_Set/index.html)
with the WROOM-02 AT pin assignment. At startup, Fanmaster tries 2,250,000
baud with 8 data bits, even parity and one stop bit. It can also start at
115200 baud, 8N1 and switch with `AT+UART_CUR`. The ESP keeps this change
until reset.

1. Connect to the open `Fanmaster-Setup-xxxxxx` network and open
   [the setup page](http://192.168.4.1/setup).
2. Enter the SSID and password of a 2.4 GHz network. Once the station gets
   an IP address, the STM32 saves the credentials and closes the setup AP
   after a short grace period.
3. Rejoin the same LAN and open the address shown on the setup page or OLED.
   The RTT command `wifi` also reports the address. If the saved network
   remains unavailable for about 45 seconds, the setup AP reopens.

### Web resources

The W25Q64 holds a separate `FMASSET1` image compatible with Fanmaster 1.5.
The STM32 checks the index at startup, verifies each file's CRC on first
access and streams the file in chunks. A built-in setup form remains
available if the resource chip is missing or unreadable.

Use Python 3 to build and inspect the image from [web/](web/).

```sh
python3 scripts/assets.py pack --output build/fanmaster-assets.bin
python3 scripts/assets.py verify build/fanmaster-assets.bin
```

Use an existing compatible W25Q64 or program the image at offset zero with
an external SPI flash programmer. The SWD command above updates the STM32
application only. The single-image Blue Pill firmware reports the resident
resource updater as unavailable.
