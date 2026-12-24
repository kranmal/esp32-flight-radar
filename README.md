# ESP32 Flight Radar

A live flight radar for a small round touchscreen. It shows the planes around you, where they are going, what type they are and how high they are flying, and it lights up when one passes overhead.

It runs entirely on a **GUITION ESP32-2424S012** (ESP32-C3 with a round 240×240 touchscreen). There is no server to run, and no account or API key is needed.

| Radar | Nearby planes | Plane details | Overhead alert |
|:---:|:---:|:---:|:---:|
| ![Radar with planes over a map](docs/radar.png) | ![List of the closest planes](docs/nearby.png) | ![Details of one plane](docs/details.png) | ![Red ring around the radar](docs/overhead.png) |

| Zoomed out | Wi-Fi | Choose a network | Type the password |
|:---:|:---:|:---:|:---:|
| ![Radar at 62 miles](docs/radar-wide.png) | ![Current Wi-Fi network](docs/wifi.png) | ![List of networks](docs/wifi-networks.png) | ![On-screen keyboard](docs/wifi-password.png) |

*Taken from the device in demo mode: real planes over central London, made-up network names.*

## Features

- **Radar** with four zoom levels (10, 25, 50 and 100 km), over a map of coastlines, borders and towns
- **Nearby planes:** the closest three, with route, type, distance, direction and height
- **Plane details:** airline, route, aircraft type, height, speed, heading and where to look
- **Overhead alert:** a red ring when a plane is within 3 miles (5 km)
- **Wi-Fi on the device:** pick a network and type its password on the screen. The last five that worked are remembered
- **Night mode:** dims between set hours (22:00 to 07:00 by default) and wakes on a touch
- Miles or kilometres

Planes are coloured by height: orange below 5,000 ft, yellow below 20,000 ft and blue above that.

## Hardware

| Part | Details |
|---|---|
| Board | GUITION ESP32-2424S012 |
| Chip | ESP32-C3, 4 MB flash |
| Screen | 1.28" round, 240×240, GC9A01 |
| Touch | CST816D |

Other boards will need different pins or drivers in [`src/board.h`](src/board.h).

## Install

You need Python 3 and a USB-C cable that carries data.

> **This replaces whatever is on the board.** To keep the original software, back it up first (`pip install esptool`):
> ```
> esptool --port COM4 read_flash 0 0x400000 backup.bin
> ```
> Use your own port, such as `COM4` on Windows or `/dev/ttyACM0` on Linux. Don't share the backup of a board you have used, as it can contain your Wi-Fi password.

```
git clone https://github.com/kranmal/esp32-flight-radar.git
cd esp32-flight-radar
pip install platformio pyserial
pio run -t upload
```

If the upload can't connect, hold the board's BOOT button while plugging it in, then try again.

## Set it up

The first time it starts, the screen shows a QR code. Use either way:

- **Phone:** scan the code to join the radar's own Wi-Fi, then open `192.168.4.1`.
- **USB:** run `python setup_usb.py` and answer the questions. The password stays hidden as you type.

Enter your Wi-Fi, and a town (`Boston, Lincolnshire`) or coordinates (`52.98,-0.02`). The first planes usually appear within about 20 seconds.

## Use it

| Do this | To |
|---|---|
| Swipe left or right | Change screen |
| Swipe up or down on the radar | Zoom in or out |
| Tap a plane | Follow it |
| Tap the top line of the radar | Turn the overhead alert on or off |
| Hold for 3 seconds | Open phone setup, to change location, units or night hours |

To join another network, swipe to **Wi-Fi** and tap **Choose network**. On the keyboard, the letter under your finger is shown large at the top and typed when you lift off. A new network is saved only if it connects; otherwise the radar goes back to the one it was using.

Some settings can also be changed over USB:

```
python setup_usb.py --night 22-7     # or: --night off
python setup_usb.py --alert on       # or: --alert off
```

## Limits

- Only 2.4 GHz Wi-Fi. Networks that need a username or a web page sign-in, as in many hotels, won't work.
- Planes update about every 10 seconds, or once a minute while dimmed at night. Positions are estimated in between.
- Only aircraft picked up by adsb.fi's volunteers appear. Some military and private aircraft don't.
- Routes are looked up by callsign and are sometimes missing or out of date.
- Towns of about 5,000 people or more are included for the UK. Elsewhere the map shows larger places only.
- Map positions are accurate to about 600 m. **Not for navigation.**

## Privacy

- Your location, rounded to about 1 km, is sent to adsb.fi for planes and to Open-Meteo for the time zone. A town name is sent to Open-Meteo to look it up. Callsigns of planes on screen are sent to adsbdb.com.
- Wi-Fi passwords stay on the board, but are **not encrypted** there. Someone holding the board could read them, so erase it before giving it away: `pio run -t erase`.
- All connections use HTTPS with certificate checks.

## For developers

| File | Purpose |
|---|---|
| `src/main.cpp` | Start-up, network task, setup page, touch, night mode and USB commands |
| `src/flight_page.h` | Radar, nearby and details screens |
| `src/wifi_page.h` | Wi-Fi screen and keyboard |
| `src/flights.h` | Reading plane data and working out positions |
| `src/radar_map.h` | Drawing the map |
| `src/draw.h`, `src/board.h` | Drawing helpers, screen and touch drivers |
| `make_map.py` | Rebuilds `data/map.bin` (needs `certifi`) |
| `make_fonts.py` | Rebuilds `src/fonts.h` (needs `pillow` and `font-roboto`) |
| `take_screenshots.py` | Retakes the pictures above (needs `pyserial` and `pillow`) |

Commands can be sent over USB serial at 115200 baud. The useful ones are `status`, `log`, `next`, `prev`, `zoom+`, `zoom-`, `tap x y` (from the centre of the screen), `shot`, `demo on` and `demo off`. `status` never prints Wi-Fi details or your location, and `shot` hides typed passwords.

## Credits

- Planes: [adsb.fi](https://adsb.fi), for personal, non-commercial use, at up to one request a second
- Routes: [adsbdb.com](https://www.adsbdb.com)
- Place search and time zone: [Open-Meteo](https://open-meteo.com)
- Map: [Natural Earth](https://www.naturalearthdata.com), and [GeoNames](https://www.geonames.org) for UK towns
- Libraries: [LovyanGFX](https://github.com/lovyan03/LovyanGFX) and [ArduinoJson](https://arduinojson.org)

## Licence

The code is under the [MIT licence](LICENSE). The bundled font and map data have their own licences, listed in [THIRD_PARTY.md](THIRD_PARTY.md). The flight data services have their own terms, so check them before any commercial use.
