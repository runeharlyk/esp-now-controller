# ESP-NOW Controller

A handheld controller built on an **ESP32-S3 Super Mini**. It reads two
two-axis analog joysticks (plus their push-switches), applies per-axis
calibration / deadzone / inversion, and **broadcasts** the normalized state
over ESP-NOW at 50 Hz. No pairing is required - any receiver that adds the
broadcast address as an ESP-NOW peer (on the same Wi-Fi channel) will hear it.

Calibration and tuning are configured at runtime through a small text **CLI**
on the native USB port. The Svelte web app in [`app/`](app/) drives that CLI
over the **Web Serial API** and visualizes the joysticks live - see
[App](#web-app-app).

> Planned later: OLED status screen (SSD1306), MPU6050 IMU, and a magnetometer.
> The wire format in [`include/controller_packet.h`](include/controller_packet.h)
> is versioned so it can grow without breaking receivers.

## Printed board

The board is 3D printed rather than etched or ordered from a fab.
The copper pattern is embossed into the print as ridges standing 0.6 mm proud of a 1.6 mm plate.
Copper tape is applied over it, scored along each ridge with a craft knife, and the surrounding foil is peeled away.
Components are then soldered directly to the remaining tape.
Traces are 1.5 mm and 2.0 mm wide and there are no vias, which is what makes the pattern cuttable by hand.

| Front | Back | Side |
|-------|------|------|
| ![Front](images/front.jpg) | ![Back](images/back.jpg) | ![Side](images/side.jpg) |

The sticks, module and power switch mount on the front; the copper tape and the battery and charger modules sit on the back.

Print [`esp-controller-pcb/esp-controller-pcb.stl`](esp-controller-pcb/esp-controller-pcb.stl) flat with the ridges facing up, no supports.
A 0.4 mm nozzle resolves the 1.5 mm minimum feature comfortably.
Prefer PETG or ABS over PLA: soldering conducts heat into the substrate through the foil, and PLA softens near 60 C, which lets pads shift.
Low-temperature bismuth solder (Sn42Bi58, melting near 138 C) reduces that further, and any wire leaving the board should be strain-relieved because tape pads have little peel strength.

Also published on Thingiverse: <https://www.thingiverse.com/thing:7397920>

### Regenerating the STL

[`tools/kicad_pcb_to_stl.py`](tools/kicad_pcb_to_stl.py) builds the solid straight from the `.kicad_pcb`: outline from `Edge.Cuts`, copper buffered to its real width and extruded, pad and via holes drilled with an FDM margin, then unioned into one watertight body.
It carries its own dependency metadata, so `uv` resolves everything on first run:

```bash
uv run tools/kicad_pcb_to_stl.py esp-controller-pcb/esp-controller-pcb.kicad_pcb   -o esp-controller-pcb/esp-controller-pcb.stl --copper-side top --rotate180
```

`--copper-side top` makes the copper protrude from the top face, which is the one you tape; `--rotate180` negates X and Y to spin the board in plane.
Together they give the orientation of the committed STL.
A fresh run places the solid at the origin and can differ by a couple of triangles, since the boolean triangulation is not deterministic; the geometry is unchanged.
Pass `--step out.step` for a BREP solid instead, which is the useful form for designing a grip or enclosure against.


## Wiring

All four joystick axes **must** be on **ADC1** - ESP-NOW uses the Wi-Fi radio,
which permanently takes over ADC2, so ADC2 pins read garbage while running.

| Signal              | GPIO  | Notes                          |
|---------------------|-------|--------------------------------|
| Left joystick  X    | GPIO1 | ADC1_CH0                       |
| Left joystick  Y    | GPIO2 | ADC1_CH1                       |
| Right joystick X    | GPIO3 | ADC1_CH2                       |
| Right joystick Y    | GPIO4 | ADC1_CH3                       |
| Left joystick  SW   | GPIO5 | digital, active-low, pull-up   |
| Right joystick SW   | GPIO6 | digital, active-low, pull-up   |
| Aux button A        | GPIO7 | digital, active-low, pull-up   |
| Aux button B        | GPIO10| digital, active-low, pull-up   |
| Aux button C        | GPIO11| digital, active-low, pull-up   |
| Both joysticks VCC  | 3V3   | do **not** use 5V (ADC is 3.3V)|
| Both joysticks GND  | GND   |                                |

Joystick push-switches use the internal pull-up; pressing pulls the pin to GND.

To change a pin, edit the `AXIS_*` / `PIN_BTN_*` defines at the top of
[`src/main.c`](src/main.c).

## Wire format (v2)

Broadcast packet (little-endian, packed) - see `controller_packet.h`:

| Field   | Type     | Meaning                                          |
|---------|----------|--------------------------------------------------|
| version | u8       | protocol version (currently **2**)               |
| buttons | u8       | bit0=left SW, bit1=right SW, bit2=A, bit3=B, bit4=C |
| left_x  | i16      | calibrated/normalized −1000..1000 (0 = centered) |
| left_y  | i16      |                                                  |
| right_x | i16      |                                                  |
| right_y | i16      |                                                  |
| seq     | u32      | increments every send                            |

The receiver project should include the **same** `controller_packet.h`.
v2 sends *normalized* signed axes (deadzone + calibration applied on the
controller) instead of the raw ADC counts that v1 sent.

## Configuration CLI

The device exposes a line-based CLI on the USB Serial/JTAG port (115200).
Type commands in `pio device monitor`, or let the [web app](#web-app-app)
send them. Responses are emitted as one JSON object per line
(`{"t":"cfg"|"tlm"|"ok"|"err"|"log"|"hello",...}`).

| Command | Description |
|---------|-------------|
| `help` | list commands |
| `get` | print current config (`{"t":"cfg",...}`) |
| `save` | persist config to flash (NVS) |
| `reset` | restore default config (then `save` to keep) |
| `deadzone <n>` | deadzone in raw counts (0..2000) |
| `invert <lx\|ly\|rx\|ry> <0\|1>` | invert an axis |
| `expo <n>` | response curve strength, 0..100 (0 = linear) |
| `streamhz <n>` | telemetry rate, 1..100 Hz |
| `stream <on\|off>` | toggle JSON telemetry streaming |
| `cal start` | begin min/max capture |
| `cal center` | capture current rest position as center |
| `cal stop` | end capture |
| `cal save` | persist calibration |
| `cal reset` | restore defaults |

**Calibration flow:** `cal start` → sweep both sticks to every extreme →
release and `cal center` → `cal stop` → `cal save`. Config is stored in NVS
and reloaded on boot.

## Build / flash / monitor

> **Important:** ESP-IDF cannot build under a path that contains spaces, and
> its tooling does not support the MSYS/Git-Bash shell. Build from PowerShell
> or `cmd`, in a space-free path.

```powershell
pio run                 # build
pio run -t upload       # flash over the native USB-C port
pio device monitor      # serial console (115200) over USB Serial/JTAG
```

The Super Mini exposes only its native USB port, so the console is routed over
USB Serial/JTAG (configured in [`sdkconfig.defaults`](sdkconfig.defaults)).
On boot the firmware logs its STA MAC address and channel, then prints a
heartbeat with the live joystick values about once per second.

## Web app (`app/`)

A Vite + Svelte 5 single-page app that connects to the controller over the
**Web Serial API**, visualizes both joysticks live, and exposes the calibration
CLI as buttons/sliders plus a raw console.

**Hosted at <https://runeharlyk.github.io/esp-now-controller/>** - plug the controller in and use it there, no checkout required.
Web Serial needs a secure context, which the Pages origin provides.

```bash
cd app
pnpm install
pnpm dev         # open the printed http://localhost:5173
```

Then click **Connect device** and pick the controller's serial port. Web Serial
requires a Chromium browser (**Chrome/Edge**, desktop) served over **https** or
**localhost** (the dev server is fine). On connect the app fetches the config
and turns telemetry streaming on so the sticks animate immediately.

`pnpm build` emits a static bundle in `app/dist/` (relative asset paths, so it
can be hosted anywhere - or later served from the device itself).
[`.github/workflows/deploy.yml`](.github/workflows/deploy.yml) builds that bundle on every push to `main` and publishes it to GitHub Pages.

## Receiver quick-start

A matching receiver needs to: init Wi-Fi in STA mode on **channel 1**, init
ESP-NOW, add the broadcast peer (`FF:FF:FF:FF:FF:FF`), register a receive
callback, and `memcpy` the incoming bytes into a `controller_packet_t`.
